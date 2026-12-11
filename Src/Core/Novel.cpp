#include "Core/Novel.hpp"
#include "Core/GameplayModules.hpp"

#include <libxml/xmlstring.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <deque>
#include <set>
#include <stdexcept>
#include <utility>

namespace cn {

NovelSourceError::NovelSourceError(const fs::path& file,int line,const std::string& message)
    :std::runtime_error(file.string()+":"+std::to_string(line)+": "+message),file(file),line(line),detail(message) {}

namespace {
using Kind=NovelInstruction::Kind;

[[noreturn]] void error(const fs::path& file,int line,const std::string& message) {
    throw NovelSourceError(file,line,message);
}

struct Token {
    std::string text;
    bool quoted=false;
};

struct Line {
    int number, indent;
    std::vector<Token> tokens;
};

bool is(const Token& token,std::string_view word) {
    return !token.quoted && token.text==word;
}

std::vector<Line> tokenize(std::string_view source,const fs::path& file) {
    if (source.starts_with("\xEF\xBB\xBF")) source.remove_prefix(3);
    std::vector<Line> result;
    for (int number=1; !source.empty(); ++number) {
        const auto end=source.find('\n');
        const auto text=source.substr(0,end);
        source.remove_prefix(end==source.npos?source.size():end+1);
        auto indent=text.find_first_not_of(' ');
        if (indent==text.npos || text[indent]=='#') continue;
        if (text[indent]=='\t') error(file,number,"Indent with spaces");
        if (indent>128) error(file,number,"Indentation exceeds 128 spaces");
        Line line{number,int(indent),{}};
        for (auto pos=indent; pos<text.size();) {
            const char ch=text[pos];
            if (ch=='#') break;
            if (ch==' ' || ch=='\t' || ch=='\r') { ++pos; continue; }
            const auto start=pos++;
            if (ch=='"') {
                while (pos<text.size() && text[pos]!='"') {
                    if (text[pos]=='\\' && pos+1<text.size()) ++pos;
                    ++pos;
                }
                if (pos==text.size()) error(file,number,"Unterminated string");
                const auto value=Json::parse(text.substr(start,++pos-start),nullptr,false);
                if (!value.is_string()) error(file,number,"Invalid string escape");
                line.tokens.push_back({value.get<std::string>(),true});
            } else {
                if ((ch=='=' || ch=='!') && pos<text.size() && text[pos]=='=') ++pos;
                else if (ch!=':' && ch!='=' && ch!='!')
                    while (pos<text.size() && std::string_view(" \t\r#\":=!").find(text[pos])==text.npos) ++pos;
                line.tokens.push_back({std::string(text.substr(start,pos-start))});
            }
        }
        if (!line.tokens.empty()) result.push_back(std::move(line));
    }
    return result;
}

bool identifier(const Token& token) {
    constexpr auto letters="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    constexpr auto characters="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
    return !token.quoted && !token.text.empty() && token.text.find_first_of(letters)==0 &&
           token.text.find_first_not_of(characters)==std::string::npos;
}

VariableRef readReference(const Token& token) {
    auto split=token.text.find('.');
    if (token.quoted || split==std::string::npos)
        throw std::runtime_error("Expected a game.name or scene.name variable");
    const auto scope=token.text.substr(0,split);
    auto reference=readVariableRef({{"scope",scope=="profile"?"game":scope},{"name",token.text.substr(split+1)}});
    if (scope=="profile") reference.scope=VariableRef::Scope::Profile;
    return reference;
}

const Json& novelVariable(const VariableRef& ref,const Json& game,const Json& scene,const Json& profile) {
    if (ref.scope!=VariableRef::Scope::Profile) return variable(ref,game,scene);
    const auto value=profile.find(ref.name);
    if (value==profile.end()) throw std::runtime_error("Unknown profile variable: "+ref.name);
    return *value;
}

std::string variableName(const VariableRef& ref) {
    const auto prefix=ref.scope==VariableRef::Scope::Game?"game.":ref.scope==VariableRef::Scope::Scene?"scene.":"profile.";
    return prefix+ref.name;
}

struct FoldRange { int first,last,delta; };
struct FoldExpansion { int point; const char* text; };
#include "NovelCaseFold.inc"

bool nameSpace(int point) {
    return (point>=0x9 && point<=0xd) || point==0x20 || point==0x85 || point==0xa0 || point==0x1680 ||
        (point>=0x2000 && point<=0x200a) || point==0x2028 || point==0x2029 || point==0x202f ||
        point==0x205f || point==0x3000;
}

void appendCodePoint(std::string& value,int point) {
    if (point<0x80) {
        value+=static_cast<char>(point);
        return;
    }
    const int continuation=point<0x800?1:point<0x10000?2:3;
    const int prefix=continuation==1?0xc0:continuation==2?0xe0:0xf0;
    value+=static_cast<char>(prefix | (point>>(6*continuation)));
    for (int i=continuation-1;i>=0;--i) value+=static_cast<char>(0x80 | ((point>>(6*i)) & 0x3f));
}

std::string foldName(std::string_view text) {
    std::string result, spaces;
    while (!text.empty()) {
        int length=static_cast<int>(std::min(text.size(),std::size_t{4}));
        const auto point=xmlGetUTF8Char(reinterpret_cast<const unsigned char*>(text.data()),&length);
        if (point<0 || length<=0) return {};
        const auto bytes=text.substr(0,static_cast<std::size_t>(length));
        text.remove_prefix(static_cast<std::size_t>(length));
        if (nameSpace(point)) {
            if (!result.empty()) spaces+=bytes;
            continue;
        }
        result+=std::exchange(spaces,{});
        const auto expansion=std::ranges::lower_bound(caseFoldExpansions,point,{},&FoldExpansion::point);
        if (expansion!=std::end(caseFoldExpansions) && expansion->point==point) {
            result+=expansion->text;
            continue;
        }
        const auto range=std::ranges::lower_bound(caseFoldRanges,point,{},&FoldRange::last);
        if (range!=std::end(caseFoldRanges) && range->first<=point) {
            appendCodePoint(result,point+range->delta);
        } else result+=bytes;
    }
    return result;
}

bool matches(const NovelCondition& condition,const Json& game,const Json& scene,const Json& profile) {
    const auto& value=novelVariable(condition.variable,game,scene,profile);
    if (condition.test==NovelCondition::Test::In)
        return std::ranges::find(condition.value,value)!=condition.value.end();
    if (condition.test==NovelCondition::Test::NameMatches)
        return std::ranges::find(condition.value,Json(foldName(value.get_ref<const std::string&>())))!=condition.value.end();
    return (value==condition.value)==(condition.test==NovelCondition::Test::Equal);
}

void validateVariable(const VariableRef& ref,const Json& expected,bool stringRequired,const Json& game,const Json& scene,const Json& profile) {
    const auto& initial=novelVariable(ref,game,scene,profile);
    const bool sameType=initial.type()==expected.type() || (initial.is_number_integer() && expected.is_number_integer());
    if (stringRequired?!initial.is_string():!sameType)
        throw std::runtime_error("Variable type mismatch: "+ref.name);
}

template<typename Replace>
std::string substitute(std::string_view text,Replace replace) {
    std::string result;
    while (!text.empty()) {
        const auto start=text.find('{');
        if (start==text.npos) { result+=text; break; }
        result+=text.substr(0,start);
        text.remove_prefix(start);
        const auto end=text.find_first_of("{}",1);
        if (end!=text.npos && text[end]=='}') {
            const auto key=text.substr(1,end-1);
            if (key.starts_with("game.") || key.starts_with("scene.")) {
                if (const auto value=replace(key)) result+=*value;
                else result+=text.substr(0,end+1);
                text.remove_prefix(end+1);
                continue;
            }
        }
        result+='{';
        text.remove_prefix(1);
    }
    return result;
}

bool textStyleName(std::string_view name) {
    return !name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==name.npos;
}

void appendNovelText(NovelText& result,std::string_view text) {
    result.plain+=text;
    const bool whitespaceOnly=text.find_first_not_of(" \n\t\r")==text.npos;
    for (const char ch:text) {
        switch (ch) {
            case '&': result.rml+="&amp;"; break;
            case '<': result.rml+="&lt;"; break;
            case '>': result.rml+="&gt;"; break;
            case '{': result.rml+="&#x7b;"; break;
            case '}': result.rml+="&#x7d;"; break;
            case ' ': result.rml+=whitespaceOnly?"&#x20;":" "; break;
            case '\n': result.rml+="&#xa;"; break;
            case '\t': result.rml+="&#x9;"; break;
            default: result.rml+=ch; break;
        }
    }
}

Json literal(const Token& token) {
    if (token.quoted) return token.text;
    auto value=Json::parse(token.text,nullptr,false);
    if (!value.is_boolean() && !value.is_number_integer())
        throw std::runtime_error("Expected a boolean, integer or quoted string");
    return value;
}

NovelTransition transition(std::string_view mode,std::optional<float> seconds) {
    if (mode=="cut" && !seconds) return {};
    if (mode!="fade" && mode!="crossfade")
        throw std::runtime_error("Expected cut, fade or crossfade (cut takes no duration)");
    const auto duration=seconds.value_or(.3f);
    if (!std::isfinite(duration) || duration<=0.f || duration>10.f)
        throw std::runtime_error("Novel transition duration must be in (0, 10] seconds");
    return {mode=="fade"?NovelTransition::Mode::Fade:NovelTransition::Mode::Crossfade,duration};
}

class Compiler {
public:
    Compiler(std::string_view source,const fs::path& file,const NovelTextStyles& styles,const Json& cast)
        : lines_(tokenize(source,file)),styles_(styles),cast_(cast) { result_.file=file; }

    NovelProgram compile() {
        while (position_<lines_.size()) {
            const auto& line=lines_[position_++];
            const auto& t=line.tokens;
            if (line.indent!=0) fail(line,"Unexpected indentation");
            if (is(t[0],"label") && t.size()==3 && identifier(t[1]) && is(t[2],":")) {
                if (!result_.entries.emplace(t[1].text,result_.instructions.size()).second)
                    fail(line,"Duplicate label: "+t[1].text);
                result_.labels.push_back(t[1].text);
                result_.labelLines.emplace(t[1].text,line.number);
                block(line);
            } else if (is(t[0],"character") && (t.size()==2 || (t.size()==3 && t[2].quoted)) && identifier(t[1])) {
                if (!result_.labels.empty()) fail(line,"Declare characters and images before the first label");
                const auto name=t.size()==3?t[2].text:cast_.value(t[1].text,Json::object()).value("name",std::string{});
                if (name.empty() || !speakers_.emplace(t[1].text,name).second)
                    fail(line,"Empty or duplicate character: "+t[1].text);
            } else if (is(t[0],"image") && t.size()==3 && identifier(t[1]) && t[2].quoted) {
                if (!result_.labels.empty()) fail(line,"Declare characters and images before the first label");
                if (t[2].text.empty() || !images_.emplace(t[1].text,t[2].text).second)
                    fail(line,"Empty or duplicate declaration: "+t[1].text);
            } else fail(line,"Expected character, image or label declaration");
        }
        if (result_.labels.empty()) error(result_.file,1,"Declare at least one label");
        for (auto& command:result_.instructions) {
            if (command.name.empty() || (command.kind!=Kind::Jump && command.kind!=Kind::Call)) continue;
            const auto target=result_.entries.find(command.name);
            if (target==result_.entries.end()) error(result_.file,command.line,"Unknown label: "+command.name);
            command.target=target->second;
        }
        result_.characters=std::move(speakers_);
        return std::move(result_);
    }

private:
    std::vector<Line> lines_;
    const NovelTextStyles& styles_;
    const Json& cast_;
    std::size_t position_=0;
    NovelProgram result_;
    std::map<std::string,std::string,std::less<>> speakers_,images_;
    std::set<std::string,std::less<>> textKeys_;

    [[noreturn]] void fail(const Line& line,const std::string& message) const { error(result_.file,line.number,message); }

    void validateText(const Line& line,std::string_view text) const {
        try { formatNovelMarkup(text,Json::object(),styles_); }
        catch (const std::runtime_error& failure) { fail(line,failure.what()); }
    }

    std::string textKey(const Line& line,const Token& token) {
        if (!identifier(token)) fail(line,"Expected a translation ID");
        if (!textKeys_.insert(token.text).second) fail(line,"Duplicate translation ID: "+token.text);
        return token.text;
    }

    std::size_t emit(Kind kind,const Line& line) {
        result_.instructions.push_back({kind,line.number});
        return result_.instructions.size()-1;
    }

    int childIndent(const Line& parent) const {
        if (position_==lines_.size() || lines_[position_].indent<=parent.indent) fail(parent,"Expected an indented block");
        return lines_[position_].indent;
    }

    void block(const Line& parent) {
        const auto indent=childIndent(parent);
        while (position_<lines_.size() && lines_[position_].indent>=indent) {
            const auto& line=lines_[position_++];
            if (line.indent!=indent) fail(line,"Unexpected indentation");
            statement(line);
        }
    }

    std::string image(const Line& line,const Token& token) const {
        if (token.quoted && !token.text.empty()) return token.text;
        if (const auto found=images_.find(token.text); found!=images_.end()) return found->second;
        fail(line,"Unknown image: "+token.text);
    }

    std::size_t slot(const Line& line,const Token& token) const {
        constexpr std::array names{"left","center","right"};
        const auto it=std::ranges::find(names,token.text);
        if (token.quoted || it==names.end()) fail(line,"Expected left, center or right");
        return std::size_t(it-names.begin());
    }

    std::string actor(const Line& line,const Token& token) const {
        if (token.quoted || !speakers_.contains(token.text)) fail(line,"Unknown character: "+token.text);
        return token.text;
    }

    std::string expression(const Line& line,const std::string& character,const Token& token) const {
        if (!token.quoted) {
            const auto config=cast_.find(character);
            if (config!=cast_.end()) {
                const auto poses=config->value("expressions",Json::object());
                if (const auto pose=poses.find(token.text);pose!=poses.end()) return pose->at("sprite").get<std::string>();
            }
        }
        return image(line,token);
    }

    template<typename Number>
    Number number(const Line& line,const Token& token,std::string_view field) const {
        Number value{};
        const auto end=token.text.data()+token.text.size();
        const auto parsed=std::from_chars(token.text.data(),end,value);
        if (token.quoted || parsed.ec!=std::errc{} || parsed.ptr!=end || !std::isfinite(value))
            fail(line,"Expected a number for "+std::string(field));
        return value;
    }

    float actorFade(const Line& line,std::size_t start) const {
        const auto& t=line.tokens;
        if (start==t.size()) return 0.f;
        if ((t.size()!=start+2 && t.size()!=start+3) || !is(t[start],"with") || !is(t[start+1],"fade"))
            fail(line,"Expected 'with fade' and optional duration");
        const auto duration=t.size()==start+3?number<float>(line,t[start+2],"fade duration"):.3f;
        if (duration<=0.f || duration>10.f) fail(line,"Actor fade duration must be in (0, 10] seconds");
        return duration;
    }

    void statement(const Line& line) {
        const auto& t=line.tokens;
        const auto keyword=[&](std::string_view word){ return is(t[0],word); };
        if (keyword("if")) { condition(line); return; }
        if (keyword("menu") && is(t.back(),":")) { menu(line); return; }
        if (keyword("chapter") && t.size()>=2 && t[1].quoted) { say(line,Kind::Title); return; }
        if (keyword("set") && t.size()==4 && is(t[2],"=")) {
            auto& command=result_.instructions[emit(Kind::Set,line)];
            try { command.variable=readReference(t[1]); command.value=literal(t[3]); }
            catch (const std::exception& e) { fail(line,e.what()); }
        } else if (keyword("input") && t.size()==3 && t[2].quoted) {
            auto& command=result_.instructions[emit(Kind::Input,line)];
            try { command.variable=readReference(t[1]); }
            catch (const std::exception& e) { fail(line,e.what()); }
            command.text=t[2].text;
            validateText(line,command.text);
        } else if ((keyword("bgm") || keyword("sfx")) && t.size()==2 &&
                   ((t[1].quoted && !t[1].text.empty()) || (keyword("bgm") && is(t[1],"stop")))) {
            result_.instructions[emit(keyword("bgm")?Kind::Music:Kind::Sound,line)].text=t[1].quoted?t[1].text:"";
        } else if (keyword("scene") || keyword("background")) {
            if (t.size()!=2 && ((t.size()!=4 && t.size()!=5) || !is(t[2],"with") || t[3].quoted))
                fail(line,"Expected an image and optional 'with' transition");
            auto& command=result_.instructions[emit(keyword("scene")?Kind::Scene:Kind::Background,line)];
            command.text=is(t[1],"none")?std::string{}:image(line,t[1]);
            if (t.size()>2) {
                std::optional<float> seconds;
                if (t.size()==5) {
                    float duration=0;
                    const auto end=t[4].text.data()+t[4].text.size();
                    const auto number=std::from_chars(t[4].text.data(),end,duration);
                    if (t[4].quoted || number.ec!=std::errc{} || number.ptr!=end) fail(line,"Expected transition duration in seconds");
                    seconds=duration;
                }
                try { command.transition=transition(t[3].text,seconds); }
                catch (const std::runtime_error& failure) { fail(line,failure.what()); }
            }
        } else if (keyword("portrait") && t.size()==2) {
            result_.instructions[emit(Kind::Portrait,line)].text=
                is(t[1],"none")?std::string{}:image(line,t[1]);
        } else if (keyword("show") && t.size()>=6 && is(t[3],"at")) {
            auto& command=result_.instructions[emit(Kind::Show,line)];
            command.name=actor(line,t[1]);
            command.text=expression(line,command.name,t[2]);
            NovelPosition position{number<float>(line,t[4],"x"),number<float>(line,t[5],"y")};
            if (position.x<0.f || position.x>100.f || position.y<0.f || position.y>100.f)
                fail(line,"Actor coordinates must be percentages from 0 to 100");
            std::size_t next=6;
            if (t.size()>next && is(t[next],"layer")) {
                if (t.size()<=next+1) fail(line,"Expected a draw order after layer");
                position.layer=number<int>(line,t[next+1],"layer");
                next+=2;
            }
            command.position=position;
            command.seconds=actorFade(line,next);
        } else if (keyword("show") && (t.size()==2 || (t.size()==4 && is(t[2],"at")))) {
            auto& command=result_.instructions[emit(Kind::Show,line)];
            command.text=image(line,t[1]);
            command.target=t.size()==2?1:slot(line,t[3]);
        } else if (keyword("show") && (t.size()==3 || (t.size()==5 && is(t[3],"at")))) {
            auto& command=result_.instructions[emit(Kind::Show,line)];
            command.name=actor(line,t[1]);
            command.text=expression(line,command.name,t[2]);
            command.target=t.size()==3?1:slot(line,t[4]);
        } else if (keyword("pose") && t.size()==3) {
            auto& command=result_.instructions[emit(Kind::Pose,line)];
            command.name=actor(line,t[1]);
            command.text=expression(line,command.name,t[2]);
        } else if (keyword("animate") && t.size()==3 && is(t[2],"hop")) {
            result_.instructions[emit(Kind::Hop,line)].name=actor(line,t[1]);
        } else if (keyword("hide") && t.size()>=2) {
            auto& command=result_.instructions[emit(Kind::Hide,line)];
            const auto named=is(t[1],"actor") && t.size()>=3?2u:1u;
            if (t.size()==2 && (is(t[1],"left") || is(t[1],"center") || is(t[1],"right")))
                command.target=slot(line,t[1]);
            else {
                command.name=actor(line,t[named]);
                command.seconds=actorFade(line,named+1);
            }
        } else if ((keyword("call") || keyword("jump")) && t.size()>=2 && identifier(t[1])) {
            if (t.size()!=2 && (!keyword("call") || t.size()!=4 || !is(t[2],"from")))
                fail(line,"Expected a label and optional 'from' ID for a call");
            auto& command=result_.instructions[emit(keyword("call")?Kind::Call:Kind::Jump,line)];
            command.name=t[1].text;
            if (t.size()==4) command.resumeKey=textKey(line,t[3]);
        } else if ((keyword("voice") || keyword("load_scene")) && t.size()==2 && t[1].quoted && !t[1].text.empty()) {
            result_.instructions[emit(keyword("voice")?Kind::Voice:Kind::LoadScene,line)].text=t[1].text;
        } else if (keyword("action") && t.size()==3 && !t[1].quoted && t[2].quoted && !t[2].text.empty()) {
            auto& command=result_.instructions[emit(Kind::ModuleAction,line)];
            command.name=t[1].text;
            command.text=t[2].text;
        } else if (keyword("ending") && t.size()==2 && identifier(t[1])) {
            result_.instructions[emit(Kind::Ending,line)].name=t[1].text;
        } else if (keyword("return") && t.size()==1) {
            emit(Kind::Return,line);
        } else {
            say(line);
        }
    }

    void say(const Line& line,Kind kind=Kind::Say) {
        const auto& t=line.tokens;
        const auto textIndex=t[0].quoted?0u:1u;
        if (t.size()<=textIndex || !t[textIndex].quoted) fail(line,"Unknown statement: "+t[0].text);
        auto& command=result_.instructions[emit(kind,line)];
        if (textIndex && kind==Kind::Say) command.name=actor(line,t[0]);
        if (kind==Kind::Title) command.seconds=1.5f;
        command.text=t[textIndex].text;
        validateText(line,command.text);
        auto next=textIndex+1;
        if (t.size()>=next+2 && is(t[next],"id")) {
            command.textKey=textKey(line,t[next+1]);
            command.resumeKey=command.textKey;
            next+=2;
        }
        if (t.size()==next) return;
        if (t.size()!=next+2 || !is(t[next],"for") || t.back().quoted)
            fail(line,"Expected 'for' followed by the number of seconds");
        const auto seconds=parseDecimalFloat(t.back().text);
        if (!seconds || *seconds<=0.f || *seconds>120.f) fail(line,"Line duration must be in (0, 120] seconds");
        command.seconds=*seconds;
    }

    NovelCondition readCondition(const Line& line,std::size_t start,std::size_t end) const {
        const auto& t=line.tokens;
        NovelCondition condition;
        try {
            const auto count=end-start;
            if (count==1 || (count==2 && is(t[start],"not"))) {
                condition.variable=readReference(t[end-1]);
                condition.value=count==1;
            } else if (count==3 && (is(t[start+1],"==") || is(t[start+1],"!="))) {
                condition.variable=readReference(t[start]);
                condition.value=literal(t[start+2]);
                if (is(t[start+1],"!=")) condition.test=NovelCondition::Test::NotEqual;
            } else if (count>=3 && is(t[start+1],"in")) {
                condition.variable=readReference(t[start]);
                condition.test=NovelCondition::Test::In;
                condition.value=Json::array();
                for (std::size_t i=start+2;i<end;++i) {
                    if (!t[i].quoted) throw std::runtime_error("Expected quoted answers after 'in'");
                    condition.value.push_back(t[i].text);
                }
            } else if (count==3 && is(t[start+1],"matches") && identifier(t[start+2])) {
                condition.variable=readReference(t[start]);
                condition.test=NovelCondition::Test::NameMatches;
                const auto& character=cast_.at(t[start+2].text);
                condition.value=Json::array();
                for (const auto& alias:character.value("aliases",std::vector<std::string>{})) {
                    if (const auto folded=foldName(alias);!folded.empty()) condition.value.push_back(folded);
                }
                if (const auto folded=foldName(character.value("name",std::string{}));!folded.empty()) condition.value.push_back(folded);
                if (condition.value.empty()) throw std::runtime_error("Character has no accepted names: "+t[start+2].text);
            } else throw std::runtime_error("Expected a variable, 'not' or a comparison");
        } catch (const std::exception& e) { fail(line,e.what()); }
        return condition;
    }

    void condition(const Line& line) {
        const auto& t=line.tokens;
        const auto test=emit(Kind::If,line);
        if (!is(t.back(),":")) fail(line,"Expected ':' after condition");
        result_.instructions[test].condition=readCondition(line,1,t.size()-1);
        block(line);
        if (position_<lines_.size() && lines_[position_].indent==line.indent) {
            const auto& alternate=lines_[position_];
            if (is(alternate.tokens[0],"else")) {
                ++position_;
                if (alternate.tokens.size()!=2 || !is(alternate.tokens[1],":")) fail(alternate,"Expected 'else:'");
                const auto end=emit(Kind::Jump,alternate);
                result_.instructions[test].target=result_.instructions.size();
                block(alternate);
                result_.instructions[end].target=result_.instructions.size();
                return;
            }
        }
        result_.instructions[test].target=result_.instructions.size();
    }

    void menu(const Line& line) {
        const auto choice=emit(Kind::Menu,line);
        const auto& header=line.tokens;
        const auto boundary=header.size()-1;
        std::size_t item=1;
        if (item+1<boundary && is(header[item],"id")) {
            result_.instructions[choice].resumeKey=textKey(line,header[item+1]);
            item+=2;
        }
        if (item+1<boundary && is(header[item],"for")) {
            const auto time=number<float>(line,header[item+1],"menu timer");
            if (time<=0.f || time>120.f) fail(line,"Menu timer must be in (0, 120] seconds");
            result_.instructions[choice].seconds=time;
            item+=2;
        }
        if (item!=boundary) fail(line,"Expected optional menu 'id' and 'for' before ':'");
        const auto indent=childIndent(line);
        std::vector<std::size_t> ends;
        bool fallback=false;
        while (position_<lines_.size() && lines_[position_].indent>=indent) {
            const auto& option=lines_[position_++];
            const auto& t=option.tokens;
            if (option.indent==indent && t.size()==2 && is(t.back(),":") && (is(t.front(),"else") || is(t.front(),"timeout"))) {
                if (ends.empty()) fail(option,"A menu must contain a choice before its fallback blocks");
                auto& menu=result_.instructions[choice];
                if (is(t.front(),"timeout")) {
                    if (menu.seconds==0.f || menu.timeoutTarget) fail(option,"Unexpected menu timeout block");
                    menu.timeoutTarget=result_.instructions.size();
                } else {
                    if (menu.target) fail(option,"Duplicate menu 'else' block");
                    menu.target=result_.instructions.size();
                }
                fallback=true;
                block(option);
                ends.push_back(emit(Kind::Jump,option));
                continue;
            }
            if (fallback || option.indent!=indent || !t.front().quoted || !is(t.back(),":"))
                fail(option,"Expected a quoted choice followed by ':'");
            validateText(option,t[0].text);
            NovelInstruction::Option entry{t[0].text,result_.instructions.size(),{},std::to_string(ends.size()+1),option.number};
            std::size_t next=1;
            const auto last=t.size()-1;
            if (next+1<last && is(t[next],"id")) {
                entry.id=entry.textKey=textKey(option,t[next+1]);
                next+=2;
            }
            if (next<last && is(t[next],"image")) {
                if (next+1>=last) fail(option,"Expected an image for this choice");
                entry.image=image(option,t[next+1]);
                next+=2;
                if (next<last && is(t[next],"alt")) {
                    if (next+1>=last || !t[next+1].quoted) fail(option,"Expected a quoted image description");
                    entry.alt=t[next+1].text;
                    next+=2;
                }
                if (entry.alt.empty() && entry.text.empty()) fail(option,"Give the image choice a description");
            }
            if (next<last && is(t[next],"if")) {
                if (entry.textKey.empty()) fail(option,"Give a conditional choice an explicit id");
                auto end=last;
                if (last>=next+3 && is(t[last-2],"disable") && t[last-1].quoted) {
                    if (t[last-1].text.empty()) fail(option,"Give the disabled choice a reason");
                    validateText(option,t[last-1].text);
                    entry.lockedReason=t[last-1].text;
                    end-=2;
                }
                entry.condition=readCondition(option,next+1,end);
                next=last;
            }
            if (next!=last) fail(option,"Expected optional 'id', 'image' or 'if' before ':'");
            result_.instructions[choice].options.push_back(std::move(entry));
            block(option);
            ends.push_back(emit(Kind::Jump,option));
        }
        for (const auto end:ends) result_.instructions[end].target=result_.instructions.size();
        if (result_.instructions[choice].seconds>0.f && !result_.instructions[choice].timeoutTarget)
            fail(line,"A timed menu requires a timeout block");
        if (!result_.instructions[choice].target) result_.instructions[choice].target=result_.instructions.size();
    }
};
}

NovelMode novelMode(std::string_view mode) {
    if (mode=="fullscreen") return NovelMode::Fullscreen;
    if (mode=="modal") return NovelMode::Modal;
    if (mode=="overlay") return NovelMode::Overlay;
    throw std::runtime_error("Unknown Visual Novel mode: "+std::string(mode));
}

bool isTextNovel(std::string_view source) {
    if (source.starts_with("\xEF\xBB\xBF")) source.remove_prefix(3);
    const auto first=source.find_first_not_of(" \t\r\n");
    return first==source.npos || source[first]!='{';
}

Json readLegacyNovel(std::string_view source) {
    auto script=Json::parse(source);
    if (!script.contains("blocks")) {
        if (!script.at("lines").is_array()) throw std::runtime_error("Novel lines must be an array");
    } else {
        const auto& blocks=script.at("blocks");
        for (const auto& [id,block]:blocks.items())
            if (!block.at("lines").is_array()) throw std::runtime_error(id+": lines must be an array");
        blocks.at(script.at("entry").get<std::string>());
    }
    return script;
}

std::size_t NovelProgram::entry(std::string_view label) const {
    if (label.empty()) label=entries.contains("start")?std::string_view("start"):std::string_view(labels.front());
    const auto it=entries.find(label);
    if (it==entries.end()) error(file,1,"Unknown entry label: "+std::string(label));
    return it->second;
}

namespace {
// The public 0.2.6 slots use instruction offsets and this compatibility hash.
std::optional<std::uint64_t> legacySaveCompatibility(const NovelProgram& program) {
    auto hash=14695981039346656037ull;
    const auto append=[&](const Json& value) {
        auto bytes=value.dump();
        bytes+='\n';
        for (unsigned char byte:bytes) hash=(hash^byte)*1099511628211ull;
    };
    append(Json::array({program.labels,program.entries}));
    for (const auto& command:program.instructions) {
        if (command.kind==Kind::Title || command.kind==Kind::Background || command.kind>Kind::CanvasAction)
            return std::nullopt;
        const auto kind=static_cast<int>(command.kind)-(command.kind>=Kind::Show?2:command.kind==Kind::Scene?1:0);
        auto name=command.name;
        auto variable=command.variable;
        auto value=command.value;
        if (command.condition) {
            const auto& condition=*command.condition;
            if (condition.test!=NovelCondition::Test::Equal && condition.test!=NovelCondition::Test::NotEqual)
                return std::nullopt;
            variable=condition.variable;
            value=condition.value;
            if (condition.test==NovelCondition::Test::NotEqual) name="!=";
        }
        auto options=Json::array();
        for (const auto& choice:command.options) {
            if (choice.condition || choice.lockedReason || !choice.image.empty()) return std::nullopt;
            options.push_back(Json::array({choice.text,choice.target}));
        }
        append(Json::array({kind,name,command.kind==Kind::Say?std::string{}:command.text,
            static_cast<int>(variable.scope),variable.name,value,command.target,command.seconds,std::move(options)}));
    }
    return hash;
}

std::uint64_t saveStructure(const NovelProgram& program) {
    const auto condition=[](const std::optional<NovelCondition>& value) -> Json {
        return value?Json::array({variableName(value->variable),value->value,static_cast<int>(value->test)}):Json(nullptr);
    };
    auto hash=14695981039346656037ull;
    const auto add=[&](const Json& value) {
        auto bytes=value.dump();
        bytes+='\n';
        for (unsigned char byte:bytes) hash=(hash^byte)*1099511628211ull;
    };
    add(program.entries);
    for (const auto& command:program.instructions) {
        const auto text=command.kind==Kind::Say || command.kind==Kind::Title || command.kind==Kind::Input?
            std::string{}:command.text;
        auto options=Json::array();
        for (const auto& choice:command.options)
            options.push_back(Json::array({choice.id,choice.target,condition(choice.condition),choice.lockedReason.has_value(),choice.image}));
        const auto position=command.position?Json::array({command.position->x,command.position->y,command.position->layer}):Json(nullptr);
        const auto transition=command.transition?Json::array({static_cast<int>(command.transition->mode),command.transition->seconds}):Json(nullptr);
        add(Json::array({static_cast<int>(command.kind),command.name,text,command.resumeKey,command.target,
            variableName(command.variable),command.value,condition(command.condition),command.seconds,std::move(options),position,transition,
            command.timeoutTarget?Json(*command.timeoutTarget):Json(nullptr)}));
    }
    return hash;
}

NovelProgram compileStyledNovel(std::string_view source,const fs::path& file,const NovelTextStyles& styles,const Json& cast) {
    auto program=Compiler(source,file,styles,cast).compile();
    const auto hashBytes=[](std::uint64_t& hash,std::string_view bytes) {
        for (unsigned char byte:bytes) hash=(hash^byte)*1099511628211ull;
    };
    auto& [lf,crlf]=program.lineEndingRevisions;
    program.revision=lf=crlf=14695981039346656037ull;
    hashBytes(program.revision,source);
    // Older slots identify the script by its bytes. Accept either checkout's line endings.
    for (auto newline=source.find('\n');newline!=source.npos;newline=source.find('\n')) {
        auto line=source.substr(0,newline);
        if (line.ends_with('\r')) line.remove_suffix(1);
        hashBytes(lf,line);
        hashBytes(lf,"\n");
        hashBytes(crlf,line);
        hashBytes(crlf,"\r\n");
        source.remove_prefix(newline+1);
    }
    hashBytes(lf,source);
    hashBytes(crlf,source);
    return program;
}
}

NovelProgram compileNovel(std::string_view source,const fs::path& file) {
    auto program=compileStyledNovel(source,file,{},Json::object());
    program.saveStructure=saveStructure(program);
    program.legacySaveCompatibility=legacySaveCompatibility(program);
    return program;
}

NovelProgram compileProjectNovel(std::string_view source,const fs::path& file,const Json& manifest) {
    auto program=compileStyledNovel(source,file,novelTextStyles(manifest),manifest.value("novelCharacters",Json::object()));
    const auto endings=novelEndings(manifest);
    if (const auto settings=manifest.find("novelBackgroundTransition");settings!=manifest.end()) {
        std::optional<float> duration;
        if (settings->contains("seconds")) duration=settings->at("seconds").get<float>();
        program.backgroundTransition=transition(settings->at("mode").get<std::string>(),duration);
    }
    for (auto& command:program.instructions) {
        if (command.kind==Kind::Ending && !endings.contains(command.name))
            error(file,command.line,"Unknown novel ending: "+command.name);
        if (command.kind!=Kind::ModuleAction) continue;
        if (canvasAction(command.name)) {
            command.kind=Kind::CanvasAction;
            continue;
        }
        try {
            const auto action=resolveModuleAction(manifest,command.name,command.text);
            if (!action) throw std::runtime_error("Unknown module action: "+command.name);
            if (action->kind!=InteractionAction::Kind::SetVariable)
                throw std::runtime_error("Module action is not available in a novel: "+command.name);
            command.kind=Kind::Set;
            command.variable=action->variable;
            command.value=action->value;
        } catch (const std::exception& failure) {
            error(file,command.line,failure.what());
        }
    }
    program.saveStructure=saveStructure(program);
    program.legacySaveCompatibility=legacySaveCompatibility(program);
    return program;
}

Json novelProfileDefaults(const Json& manifest) {
    auto values=variableDefaults({{"variables",manifest.value("profileVariables",Json::object())}});
    for (const auto& [key,value]:values.items())
        if (!value.is_boolean()) throw std::runtime_error("Profile variable must be boolean: "+key);
    return values;
}

Json novelTextArguments(std::string_view text,const Json& game,const Json& scene) {
    auto arguments=Json::object();
    substitute(text,[&](std::string_view key)->std::optional<std::string> {
        const auto& variables=key.starts_with("game.")?game:scene;
        const auto value=variables.find(key.substr(key.find('.')+1));
        if (value!=variables.end()) arguments[std::string(key)]=value->is_string()?value->get<std::string>():value->dump();
        return std::nullopt;
    });
    return arguments;
}

std::string formatNovelText(std::string_view text,const Json& arguments) {
    return substitute(text,[&](std::string_view key)->std::optional<std::string> {
        const auto found=arguments.find(key);
        if (found==arguments.end() || !found->is_string()) return std::nullopt;
        return found->get<std::string>();
    });
}

NovelTextStyles novelTextStyles(const Json& manifest) {
    const auto palette=manifest.value("novelTextStyles",Json::object());
    if (!palette.is_object()) throw std::runtime_error("novelTextStyles must be an object");
    NovelTextStyles styles;
    for (const auto& [name,value]:palette.items()) {
        const auto color=value.is_string()?value.get<std::string>():std::string{};
        if (!textStyleName(name) || color.size()!=7 || color.front()!='#' ||
            color.find_first_not_of("0123456789abcdefABCDEF",1)!=std::string::npos)
            throw std::runtime_error("Invalid novelTextStyles color for "+name+" (expected #RRGGBB)");
        styles.emplace(name,color);
    }
    return styles;
}

std::map<std::string,std::string,std::less<>> novelEndings(const Json& manifest) {
    const auto catalog=manifest.value("novelEndings",Json::object());
    if (!catalog.is_object()) throw std::runtime_error("novelEndings must be an object");
    std::map<std::string,std::string,std::less<>> endings;
    for (const auto& [id,title]:catalog.items()) {
        if (!identifier({id,false}) || !title.is_string() || title.get_ref<const std::string&>().empty())
            throw std::runtime_error("Invalid novel ending: "+id);
        endings.emplace(id,title.get<std::string>());
    }
    return endings;
}

namespace {
void applyDelivery(NovelDelivery& delivery,const Json& value) {
    if (!value.is_object()) throw std::runtime_error("Novel delivery preset must be an object");
    delivery.configured|=!value.empty();
    delivery.cps=value.value("cps",delivery.cps);
    delivery.sound=value.value("sound",delivery.sound);
    delivery.soundGain=value.value("soundGain",delivery.soundGain);
    delivery.soundEvery=value.value("soundEvery",delivery.soundEvery);
    delivery.waitVoice=value.value("waitVoice",delivery.waitVoice);
    delivery.duration=value.value("duration",delivery.duration);
    delivery.height=value.value("height",delivery.height);
    delivery.accentFlash=value.value("accentFlash",delivery.accentFlash);
    delivery.pitchVariation=value.value("pitchVariation",delivery.pitchVariation);
    if (const auto effect=value.find("effect");effect!=value.end()) {
        if (*effect=="type") delivery.effect=NovelDelivery::Effect::Type;
        else if (*effect=="fade") delivery.effect=NovelDelivery::Effect::Fade;
        else if (*effect=="bounce") delivery.effect=NovelDelivery::Effect::Bounce;
        else throw std::runtime_error("Expected type, fade or bounce for the novel text effect");
    }
    if (!(delivery.cps>=0.f && delivery.cps<=240.f) || !(delivery.soundGain>=0.f && delivery.soundGain<=1.f) ||
        delivery.soundEvery<1 || delivery.soundEvery>64 || (!delivery.sound.empty() && !isAudioAsset(delivery.sound)) ||
        !(delivery.duration>=.05f && delivery.duration<=1.f) || !(delivery.height>=0.f && delivery.height<=40.f) ||
        !(delivery.accentFlash>=0.f && delivery.accentFlash<=1.f) || !(delivery.pitchVariation>=0.f && delivery.pitchVariation<=.25f))
        throw std::runtime_error("Invalid novel delivery speed, sound, gain or frequency");
}
}

NovelDelivery novelDelivery(const Json& manifest,std::string_view novel,std::string_view character,std::string_view line) {
    NovelDelivery result;
    const auto settings=manifest.find("novelDelivery");
    if (settings==manifest.end()) return result;
    if (const auto base=settings->find("default");base!=settings->end()) applyDelivery(result,*base);
    const auto apply=[&](const char* group,std::string_view id) {
        if (id.empty() || !settings->contains(group)) return;
        const auto& presets=settings->at(group);
        if (const auto preset=presets.find(id);preset!=presets.end()) applyDelivery(result,*preset);
    };
    apply("novels",novel);
    apply("characters",character);
    apply("lines",line);
    return result;
}

std::vector<std::string> novelDeliveryAssets(const Json& manifest) {
    const auto settings=manifest.find("novelDelivery");
    if (settings==manifest.end()) return {};
    if (!settings->is_object()) throw std::runtime_error("novelDelivery must be an object");
    std::set<std::string,std::less<>> sounds;
    const auto collect=[&](const Json& value) {
        NovelDelivery delivery;
        applyDelivery(delivery,value);
        if (!delivery.sound.empty()) sounds.insert(delivery.sound);
    };
    if (const auto base=settings->find("default");base!=settings->end()) collect(*base);
    for (const auto* group:{"novels","characters","lines"}) {
        const auto presets=settings->value(group,Json::object());
        if (!presets.is_object()) throw std::runtime_error("Invalid novelDelivery group: "+std::string(group));
        for (const auto& [id,value]:presets.items()) collect(value);
    }
    return {sounds.begin(),sounds.end()};
}

std::string novelAutoVoice(const Json& manifest,std::string_view id,std::string_view language,std::string_view fallback) {
    const auto voices=manifest.find("novelVoices");
    if (id.empty() || voices==manifest.end()) return {};
    const auto files=voices->find(id);
    if (files==voices->end()) return {};
    for (auto locale:{language,fallback}) {
        while (!locale.empty()) {
            if (const auto file=files->find(locale);file!=files->end()) return file->get<std::string>();
            const auto split=locale.rfind('-');
            if (split==locale.npos) break;
            locale=locale.substr(0,split);
        }
    }
    return {};
}

std::vector<std::string> novelAutoVoiceAssets(const Json& manifest) {
    const auto voices=manifest.value("novelVoices",Json::object());
    if (!voices.is_object()) throw std::runtime_error("novelVoices must be an object");
    std::set<std::string,std::less<>> paths;
    for (const auto& [id,files]:voices.items()) {
        if (!identifier({id,false}) || !files.is_object()) throw std::runtime_error("Invalid novel voice ID: "+id);
        for (const auto& [locale,file]:files.items()) {
            if (locale.empty() || !file.is_string() || !isAudioAsset(file.get_ref<const std::string&>()))
                throw std::runtime_error("Invalid novel voice file: "+id+"."+locale);
            paths.insert(file.get<std::string>());
        }
    }
    return {paths.begin(),paths.end()};
}

NovelText formatNovelLiteral(std::string_view text) {
    NovelText result;
    appendNovelText(result,text);
    return result;
}

NovelText NovelText::slice(std::size_t begin,std::size_t end,float accentFlash) const {
    NovelText result;
    if (begin>=end) return result;
    std::vector<const Tag*> active;
    auto tag=tags.begin();
    for (;tag!=tags.end() && tag->offset<=begin;++tag) {
        if (tag->opening.empty()) active.pop_back();
        else active.push_back(&*tag);
    }
    const auto openTag=[&](const Tag& tag) {
        if (accentFlash<=0.f || tag.color.empty()) {
            result.rml+=tag.opening;
            return;
        }
        std::string color="#";
        constexpr std::string_view hex="0123456789abcdef";
        for (std::size_t channel=1;channel<tag.color.size();channel+=2) {
            unsigned value=0;
            std::from_chars(tag.color.data()+channel,tag.color.data()+channel+2,value,16);
            value+=static_cast<unsigned>((255.f-float(value))*accentFlash);
            color+=hex[value/16];
            color+=hex[value%16];
        }
        result.rml+="<span style=\"color:"+color+"\">";
    };
    for (const auto* open:active) openTag(*open);
    auto offset=begin;
    for (;tag!=tags.end() && tag->offset<end;++tag) {
        appendNovelText(result,std::string_view(plain).substr(offset,tag->offset-offset));
        offset=tag->offset;
        if (tag->opening.empty()) {
            result.rml+=active.back()->closing;
            active.pop_back();
        } else {
            openTag(*tag);
            active.push_back(&*tag);
        }
    }
    appendNovelText(result,std::string_view(plain).substr(offset,end-offset));
    for (auto open=active.rbegin();open!=active.rend();++open) result.rml+=(*open)->closing;
    return result;
}

NovelText formatNovelMarkup(std::string_view text,const Json& arguments,const NovelTextStyles& styles) {
    NovelText result;
    std::vector<std::string_view> tags;
    std::optional<std::size_t> rubyStart;
    while (!text.empty()) {
        const auto start=text.find('[');
        appendNovelText(result,formatNovelText(text.substr(0,start),arguments));
        if (start==text.npos) break;
        text.remove_prefix(start);
        if (text.starts_with("[[")) {
            appendNovelText(result,"[");
            text.remove_prefix(2);
            continue;
        }
        const auto end=text.find_first_of("[]",1);
        if (end==text.npos || text[end]=='[') {
            const auto incomplete=text.substr(1,end==text.npos?end:end-1);
            if (incomplete=="b" || incomplete=="i" || incomplete=="/b" || incomplete=="/i" || incomplete=="page" ||
                incomplete=="/style" || incomplete=="/ruby" || incomplete.starts_with("style=") || incomplete.starts_with("ruby="))
                throw std::runtime_error("Unterminated novel text tag: ["+std::string(incomplete));
            appendNovelText(result,"[");
            text.remove_prefix(1);
            continue;
        }
        const auto tag=text.substr(1,end-1);
        if (tag=="b" || tag=="i") {
            tags.push_back(tag);
            result.tags.push_back({result.plain.size(),"<"+std::string(tag)+">","</"+std::string(tag)+">"});
            result.rml+=result.tags.back().opening;
        } else if (tag.starts_with("style=")) {
            const auto name=tag.substr(6);
            const auto style=styles.find(name);
            if (style==styles.end()) throw std::runtime_error("Unknown novel text style: "+std::string(name));
            tags.push_back("style");
            result.tags.push_back({result.plain.size(),"<span style=\"color:"+style->second+"\">","</span>",style->second});
            result.rml+=result.tags.back().opening;
        } else if (tag.starts_with("ruby=")) {
            const auto annotation=tag.substr(5);
            if (annotation.empty()) throw std::runtime_error("A ruby annotation requires text");
            if (rubyStart) throw std::runtime_error("Ruby annotations cannot be nested");
            rubyStart=result.plain.size();
            tags.push_back("ruby");
            result.tags.push_back({result.plain.size(),
                "<span style=\"display:inline-block;vertical-align:bottom;text-align:center\"><span style=\"display:block;font-size:65%\">"+
                formatNovelLiteral(annotation).rml+"</span><span style=\"display:block\">","</span></span>"});
            result.rml+=result.tags.back().opening;
        } else if (tag=="/b" || tag=="/i" || tag=="/style" || tag=="/ruby") {
            if (tags.empty() || tags.back()!=tag.substr(1))
                throw std::runtime_error("Unexpected novel text tag: ["+std::string(tag)+"]");
            tags.pop_back();
            result.tags.push_back({result.plain.size(),{},{}});
            if (tag=="/ruby") {
                if (*rubyStart<result.plain.size()) result.rubyRanges.emplace_back(*rubyStart,result.plain.size());
                rubyStart.reset();
                result.rml+="</span></span>";
            }
            else result.rml+=tag=="/style"?"</span>":"<"+std::string(tag)+">";
        } else if (tag=="page") {
            if (rubyStart) throw std::runtime_error("A page break cannot split a ruby annotation");
            result.plain+='\n';
            result.rml+="<br/>";
            result.pageBreaks.push_back(result.plain.size());
        } else {
            appendNovelText(result,formatNovelText(text.substr(0,end+1),arguments));
        }
        text.remove_prefix(end+1);
    }
    if (!tags.empty()) throw std::runtime_error("Unclosed novel text tag: ["+std::string(tags.back())+"]");
    return result;
}

void validateNovelTranslations(const NovelProgram& program,const Project& project,std::string_view controller) {
    const auto directory=project.root()/"Assets/Locales";
    if (!fs::is_directory(directory)) return;
    const auto styles=novelTextStyles(project.data);
    for (const auto& locale:fs::directory_iterator(directory)) {
        if (locale.path().extension()!=".json" || !locale.is_regular_file()) continue;
        const auto translations=readJson(locale.path());
        const auto validate=[&](std::string_view text,std::string_view id,int line) {
            const auto key=id.empty()?"novel."+std::string(controller)+"."+std::string(text):"novel."+std::string(id);
            const auto translated=translations.find(key);
            if (translated==translations.end() || !translated->is_string()) return;
            try { formatNovelMarkup(translated->get_ref<const std::string&>(),Json::object(),styles); }
            catch (const std::runtime_error& failure) {
                error(program.file,line,locale.path().filename().string()+" ("+key+"): "+failure.what());
            }
        };
        for (const auto& command:program.instructions) {
            if (command.kind==Kind::Say || command.kind==Kind::Title || command.kind==Kind::Input)
                validate(command.text,command.textKey,command.line);
            if (command.kind==Kind::Menu)
                for (const auto& choice:command.options) {
                    validate(choice.text,choice.textKey,choice.line);
                    if (choice.lockedReason) validate(*choice.lockedReason,choice.id+".locked",choice.line);
                }
        }
    }
}

void validateNovel(const NovelProgram& program,const Project& project,NovelMode mode,
                   const Json& game,const Json& scene,std::string_view entry) {
    const auto profile=novelProfileDefaults(project.data);
    std::vector<bool> visited(program.instructions.size());
    std::vector pending{program.entry(entry)};
    while (!pending.empty()) {
        auto cursor=pending.back();
        pending.pop_back();
        while (cursor<visited.size() && !visited[cursor]) {
            visited[cursor]=true;
            const auto& command=program.instructions[cursor++];
            try {
                switch (command.kind) {
                    case Kind::Voice: case Kind::Music: case Kind::Sound:
                        if (!command.text.empty() && !isAudioAsset(command.text))
                            throw std::runtime_error("Expected a WAV, OGG Vorbis or FLAC audio asset: "+command.text);
                        [[fallthrough]];
                    case Kind::Scene: case Kind::Background: case Kind::Show: case Kind::Pose: case Kind::Portrait:
                        if (!command.text.empty() && !fs::is_regular_file(project.asset(command.text)))
                            throw std::runtime_error("Missing asset: "+command.text);
                        break;
                    case Kind::Set: case Kind::Input:
                        validateVariable(command.variable,command.value,command.kind==Kind::Input,game,scene,profile);
                        break;
                    case Kind::If: {
                        const auto& test=*command.condition;
                        validateVariable(test.variable,test.value,test.test==NovelCondition::Test::In || test.test==NovelCondition::Test::NameMatches,game,scene,profile);
                        pending.push_back(command.target);
                        break;
                    }
                    case Kind::Menu:
                        for (const auto& option:command.options) {
                            if (!option.image.empty() && !fs::is_regular_file(project.asset(option.image)))
                                error(program.file,option.line,"Missing choice image: "+option.image);
                            if (option.condition) {
                                const auto& test=*option.condition;
                                try { validateVariable(test.variable,test.value,test.test==NovelCondition::Test::In ||
                                        test.test==NovelCondition::Test::NameMatches,game,scene,profile); }
                                catch (const std::exception& failure) { error(program.file,option.line,failure.what()); }
                            }
                            pending.push_back(option.target);
                        }
                        pending.push_back(command.target);
                        if (command.timeoutTarget) pending.push_back(*command.timeoutTarget);
                        cursor=visited.size();
                        break;
                    case Kind::Call: pending.push_back(command.target); break;
                    case Kind::Jump: cursor=command.target; break;
                    case Kind::LoadScene:
                        project.scenePath(command.text);
                        [[fallthrough]];
                    case Kind::Return: cursor=visited.size(); break;
                    default: break;
                }
            } catch (const NovelSourceError&) { throw; }
            catch (const std::exception& e) { error(program.file,command.line,e.what()); }
            if (mode==NovelMode::Overlay && (command.kind==Kind::Menu || command.kind==Kind::Input))
                error(program.file,command.line,"Radio cannot stop for an interactive prompt");
        }
    }
}

NovelSession::NovelSession(const NovelProgram& program,std::string_view entry):cursor_(program.entry(entry)) {}

Json NovelSession::snapshot(const NovelProgram& program) const {
    if (frame_.wait!=NovelFrame::Wait::Line && frame_.wait!=NovelFrame::Wait::Choice &&
        frame_.wait!=NovelFrame::Wait::Input)
        throw std::runtime_error("The novel is not waiting at a saveable position");
    auto result=Json{{"version",1},{"revision",program.revision},{"cursor",cursor_},{"returns",returns_},
            {"background",frame_.background},{"portrait",frame_.portrait},{"voice",frame_.voice},
            {"sprites",frame_.sprites},{"actors",frame_.actors}};
    if (program.legacySaveCompatibility) result["compatibility"]=*program.legacySaveCompatibility;
    const auto& resume=program.instructions.at(cursor_-1).resumeKey;
    if (!resume.empty()) {
        std::vector<std::string> calls;
        for (const auto address:returns_) calls.push_back(program.instructions.at(address-1).resumeKey);
        if (std::ranges::none_of(calls,[](const auto& key){return key.empty();})) {
            result["structure"]=program.saveStructure;
            result["resumeKey"]=resume;
            result["returnKeys"]=std::move(calls);
        }
    }
    if (frame_.music) result["music"]=*frame_.music;
    if (frame_.wait==NovelFrame::Wait::Input) result["inputDraft"]=frame_.inputDraft;
    if (frame_.wait==NovelFrame::Wait::Choice) {
        auto choices=Json::array();
        for (std::size_t i=0;i<choices_.size();++i)
            choices.push_back({{"id",frame_.choiceIds[i]},{"enabled",bool(frame_.choiceEnabled[i])}});
        result["choices"]=std::move(choices);
    }
    if (!frame_.placedActors.empty()) {
        auto actors=Json::array();
        for (const auto& actor:frame_.placedActors)
            actors.push_back({{"id",actor.id},{"image",actor.image},{"x",actor.position.x},{"y",actor.position.y},{"layer",actor.position.layer}});
        result["placedActors"]=std::move(actors);
    }
    return result;
}

NovelSession NovelSession::restore(const NovelProgram& program,const Json& snapshot) {
    const auto& revision=snapshot.at("revision");
    const auto matches=[&](auto hash){ return revision==hash; };
    const bool sameRevision=matches(program.revision) || std::ranges::any_of(program.lineEndingRevisions,matches);
    const auto legacy=snapshot.find("compatibility");
    const bool legacyMatch=legacy!=snapshot.end() && program.legacySaveCompatibility &&
        *legacy==*program.legacySaveCompatibility;
    const bool stableIdsRequired=!sameRevision && !legacyMatch;
    if (snapshot.at("version")!=1 || (stableIdsRequired && snapshot.value("structure",std::uint64_t{})!=program.saveStructure))
        throw std::runtime_error("The save uses a different revision of the novel");
    const auto address=[&](const Json& value) {
        if (!value.is_number_integer() || value<1 || value>program.instructions.size())
            throw std::runtime_error("Invalid novel instruction address");
        return value.get<std::size_t>();
    };
    NovelSession session(program,{});
    session.cursor_=address(snapshot.at("cursor"));
    const auto& stack=snapshot.at("returns");
    if (!stack.is_array() || stack.size()>128) throw std::runtime_error("Invalid novel call stack");
    const auto stableReturns=!stableIdsRequired?std::vector<std::string>{}:snapshot.at("returnKeys").get<std::vector<std::string>>();
    if (stableIdsRequired && stableReturns.size()!=stack.size()) throw std::runtime_error("Invalid saved return IDs");
    for (const auto& saved:stack) {
        const auto next=address(saved);
        if (program.instructions[next-1].kind!=Kind::Call) throw std::runtime_error("Invalid novel return address");
        if (stableIdsRequired && (stableReturns[session.returns_.size()].empty() ||
            stableReturns[session.returns_.size()]!=program.instructions[next-1].resumeKey))
            throw std::runtime_error("The saved novel return ID has changed");
        session.returns_.push_back(next);
    }

    auto& frame=session.frame_;
    const auto& command=program.instructions[session.cursor_-1];
    if (stableIdsRequired && (command.resumeKey.empty() || snapshot.at("resumeKey")!=command.resumeKey))
        throw std::runtime_error("The saved novel resume ID has changed");
    frame.line=command.line;
    if (command.kind==Kind::Say || command.kind==Kind::Title) {
        frame.wait=NovelFrame::Wait::Line;
        frame.speakerId=command.name;
        if (!command.name.empty()) frame.speaker=program.characters.at(command.name);
        frame.text=command.text;
        frame.textKey=command.textKey;
        frame.seconds=command.seconds;
        frame.titleCard=command.kind==Kind::Title;
    } else if (command.kind==Kind::Menu) {
        frame.wait=NovelFrame::Wait::Choice;
        frame.menuKey=command.resumeKey;
        frame.seconds=command.seconds;
        session.timeoutChoice_=command.timeoutTarget;
        const auto saved=snapshot.find("choices");
        if (saved==snapshot.end()) {
            for (const auto& option:command.options) {
                if (option.condition) throw std::runtime_error("Conditional menu state is missing in the save");
                session.addChoice(option,true);
            }
        } else {
            if (!saved->is_array() || saved->size()>command.options.size())
                throw std::runtime_error("Invalid saved novel choices");
            auto next=command.options.begin();
            for (const auto& row:*saved) {
                const auto id=row.at("id").get<std::string>();
                const auto option=std::find_if(next,command.options.end(),[&](const auto& item){return item.id==id;});
                const auto enabled=row.at("enabled").get<bool>();
                if (option==command.options.end() || (!enabled && !option->lockedReason))
                    throw std::runtime_error("Invalid saved novel choice: "+id);
                session.addChoice(*option,enabled);
                next=option+1;
            }
        }
        if (std::ranges::none_of(frame.choiceEnabled,[](bool enabled){return enabled;}))
            throw std::runtime_error("The saved novel menu has no available choice");
    } else if (command.kind==Kind::Input) {
        frame.wait=NovelFrame::Wait::Input;
        frame.text=command.text;
        session.editInput(snapshot.value("inputDraft",std::string{}));
    } else throw std::runtime_error("The saved novel position is not a line, choice or input");
    frame.background=snapshot.at("background");
    frame.portrait=snapshot.at("portrait");
    frame.voice=snapshot.at("voice");
    if (snapshot.contains("music")) frame.music=snapshot.at("music").get<std::string>();
    if (snapshot.at("sprites").size()!=frame.sprites.size() || snapshot.at("actors").size()!=frame.actors.size())
        throw std::runtime_error("Invalid saved novel stage");
    frame.sprites=snapshot.at("sprites");
    frame.actors=snapshot.at("actors");
    if (const auto saved=snapshot.find("placedActors");saved!=snapshot.end()) {
        if (!saved->is_array() || saved->size()>program.characters.size()) throw std::runtime_error("Invalid saved novel actors");
        std::set<std::string,std::less<>> seen;
        for (const auto& entry:*saved) {
            NovelPlacedActor actor{entry.at("id"),entry.at("image"),{entry.at("x"),entry.at("y"),entry.at("layer")}};
            if (!program.characters.contains(actor.id) || !seen.insert(actor.id).second || actor.image.empty() ||
                std::ranges::find(frame.actors,actor.id)!=frame.actors.end() ||
                !(actor.position.x>=0.f && actor.position.x<=100.f && actor.position.y>=0.f && actor.position.y<=100.f))
                throw std::runtime_error("Invalid saved novel actor");
            frame.placedActors.push_back(std::move(actor));
        }
    }
    return session;
}

void NovelSession::advance(const NovelProgram& program,Json& game,Json& scene,Json* profile) {
    bool reached=false;
    auto empty=Json::object();
    run(program,game,scene,profile?*profile:empty,program.instructions.size(),reached);
}

void NovelSession::seek(const NovelProgram& program,Json& game,Json& scene,int sourceLine,const Json& profile) {
    auto target=program.instructions.size();
    int nearest=0;
    for (std::size_t i=0;i<program.instructions.size();++i) {
        const auto& command=program.instructions[i];
        if (command.line<sourceLine || (nearest && command.line>=nearest) ||
            (command.kind==Kind::Jump && command.name.empty())) continue;
        target=i;
        nearest=command.line;
    }
    if (!nearest) error(program.file,sourceLine,"No story statement at or after the cursor");

    struct Route { NovelSession session; Json game,scene,profile; bool reached=false; };
    std::deque<Route> pending{{*this,game,scene,profile}};
    constexpr int limit=4096;
    for (int steps=0;!pending.empty() && steps<limit;++steps) {
        auto route=std::move(pending.front());
        pending.pop_front();
        route.session.run(program,route.game,route.scene,route.profile,target,route.reached);
        const auto& frame=route.session.frame();
        if (frame.wait!=NovelFrame::Wait::Line && frame.wait!=NovelFrame::Wait::Choice &&
            frame.wait!=NovelFrame::Wait::Input) continue;
        if (route.reached) {
            *this=std::move(route.session);
            changedVariables_=false;
            game=std::move(route.game);
            scene=std::move(route.scene);
            return;
        }
        if (frame.wait==NovelFrame::Wait::Line) pending.push_back(std::move(route));
        else {
            for (std::size_t i=0;i<frame.choices.size() && pending.size()<limit;++i) {
                auto branch=route;
                if (branch.session.choose(i)) pending.push_back(std::move(branch));
            }
        }
    }
    error(program.file,sourceLine,"Could not reach an interactive frame from the entry label");
}

void NovelSession::run(const NovelProgram& program,Json& game,Json& scene,Json& profile,std::size_t target,bool& reached) {
    if (!choices_.empty() || frame_.wait==NovelFrame::Wait::Input) return;
    frame_.wait=NovelFrame::Wait::End;
    frame_.speaker.clear();
    frame_.speakerId.clear();
    frame_.text.clear();
    frame_.textKey.clear();
    frame_.voice.clear();
    frame_.backgroundTransition.reset();
    frame_.choices.clear();
    frame_.choiceKeys.clear();
    frame_.menuKey.clear();
    frame_.choiceIds.clear();
    frame_.choiceEnabled.clear();
    frame_.choiceReasons.clear();
    frame_.choiceImages.clear();
    frame_.choiceAlts.clear();
    frame_.sounds.clear();
    frame_.endings.clear();
    frame_.canvases.clear();
    frame_.hops={};
    frame_.actorFades.clear();
    frame_.placedHops.clear();
    frame_.stageCleared=false;
    frame_.titleCard=false;
    frame_.seconds=0.f;
    changedVariables_=false;
    const auto actorSlot=[&](const NovelInstruction& command) {
        const auto at=std::ranges::find(frame_.actors,command.name);
        if (at==frame_.actors.end()) error(program.file,command.line,"Character is not on stage: "+command.name);
        return std::size_t(at-frame_.actors.begin());
    };
    const auto clearSlot=[this](std::size_t slot) {
        frame_.actors[slot].clear();
        frame_.sprites[slot].clear();
        frame_.hops[slot]=false;
    };
    const auto placed=[this](std::string_view id) { return std::ranges::find(frame_.placedActors,id,&NovelPlacedActor::id); };
    const auto clearFade=[this](std::string_view id) {
        std::erase_if(frame_.actorFades,[id](const auto& fade){ return fade.actor.id==id; });
    };
    for (int steps=0; cursor_<program.instructions.size(); ++steps) {
        reached|=cursor_==target;
        const auto& command=program.instructions[cursor_++];
        if (steps==10000 || returns_.size()>128) error(program.file,command.line,"Execution reached a loop without dialogue");
        frame_.line=command.line;
        switch (command.kind) {
            case Kind::Say: case Kind::Title:
                frame_.wait=NovelFrame::Wait::Line;
                frame_.speakerId=command.name;
                if (!command.name.empty()) frame_.speaker=program.characters.at(command.name);
                frame_.text=command.text;
                frame_.textKey=command.textKey;
                frame_.seconds=command.seconds;
                frame_.titleCard=command.kind==Kind::Title;
                return;
            case Kind::Scene:
                frame_.sprites={};
                frame_.actors={};
                frame_.hops={};
                frame_.placedActors.clear();
                frame_.actorFades.clear();
                frame_.placedHops.clear();
                frame_.stageCleared=true;
                [[fallthrough]];
            case Kind::Background:
                frame_.background=command.text;
                frame_.backgroundTransition=command.transition.value_or(program.backgroundTransition);
                break;
            case Kind::Show: {
                const auto existing=placed(command.name);
                clearFade(command.name);
                if (!command.name.empty()) {
                    const auto from=std::ranges::find(frame_.actors,command.name);
                    if (from!=frame_.actors.end() && (command.position || std::size_t(from-frame_.actors.begin())!=command.target))
                        clearSlot(std::size_t(from-frame_.actors.begin()));
                }
                if (command.position) {
                    NovelPlacedActor actor{command.name,command.text,*command.position};
                    if (existing==frame_.placedActors.end()) {
                        frame_.placedActors.push_back(actor);
                        if (command.seconds>0.f) frame_.actorFades.push_back({std::move(actor),command.seconds,true});
                    } else *existing=std::move(actor);
                    break;
                }
                if (existing!=frame_.placedActors.end()) frame_.placedActors.erase(existing);
                if (frame_.actors[command.target]!=command.name) clearSlot(command.target);
                frame_.actors[command.target]=command.name;
                frame_.sprites[command.target]=command.text;
                break;
            }
            case Kind::Pose: {
                const auto actor=placed(command.name);
                if (actor!=frame_.placedActors.end()) actor->image=command.text;
                else frame_.sprites[actorSlot(command)]=command.text;
                break;
            }
            case Kind::Hop:
                if (placed(command.name)!=frame_.placedActors.end()) frame_.placedHops.push_back(command.name);
                else frame_.hops[actorSlot(command)]=true;
                break;
            case Kind::Hide: {
                if (command.name.empty()) clearSlot(command.target);
                else if (const auto actor=placed(command.name);actor!=frame_.placedActors.end()) {
                    clearFade(command.name);
                    if (command.seconds>0.f) frame_.actorFades.push_back({*actor,command.seconds,false});
                    frame_.placedActors.erase(actor);
                } else clearSlot(actorSlot(command));
                break;
            }
            case Kind::Portrait: frame_.portrait=command.text; break;
            case Kind::Voice: frame_.voice=command.text; break;
            case Kind::Music: frame_.music=command.text; break;
            case Kind::Sound: frame_.sounds.push_back(command.text); break;
            case Kind::Ending: frame_.endings.push_back(command.name); break;
            case Kind::Input:
                frame_.wait=NovelFrame::Wait::Input;
                frame_.text=command.text;
                frame_.inputDraft=variable(command.variable,game,scene).get<std::string>();
                return;
            case Kind::Set:
                if (novelVariable(command.variable,game,scene,profile)!=command.value)
                    variableWrites_[variableName(command.variable)]=command.line;
                if (command.variable.scope==VariableRef::Scope::Profile)
                    profile.at(command.variable.name)=command.value;
                else setVariable(command.variable,game,scene,command.value);
                changedVariables_=true;
                break;
            case Kind::ModuleAction:
                error(program.file,command.line,"Compile this novel with the project module settings");
            case Kind::CanvasAction:
                frame_.canvases.emplace_back(*canvasAction(command.name),command.text);
                break;
            case Kind::If: {
                if (!matches(*command.condition,game,scene,profile)) cursor_=command.target;
                break;
            }
            case Kind::Menu: {
                std::vector<bool> availability;
                for (const auto& option:command.options)
                    availability.push_back(!option.condition || matches(*option.condition,game,scene,profile));
                if (std::ranges::none_of(availability,[](bool enabled){return enabled;})) {
                    cursor_=command.target;
                    break;
                }
                frame_.wait=NovelFrame::Wait::Choice;
                frame_.menuKey=command.resumeKey;
                frame_.seconds=command.seconds;
                timeoutChoice_=command.timeoutTarget;
                for (std::size_t i=0;i<command.options.size();++i) {
                    const auto& option=command.options[i];
                    if (availability[i] || option.lockedReason) addChoice(option,availability[i]);
                }
                return;
            }
            case Kind::Jump: cursor_=command.target; break;
            case Kind::Call: returns_.push_back(cursor_); cursor_=command.target; break;
            case Kind::Return:
                if (returns_.empty()) { cursor_=program.instructions.size(); return; }
                cursor_=returns_.back();
                returns_.pop_back();
                break;
            case Kind::LoadScene:
                frame_.wait=NovelFrame::Wait::LoadScene;
                frame_.scene=command.text;
                return;
        }
    }
}

void NovelSession::addChoice(const NovelInstruction::Option& option,bool enabled) {
    choices_.push_back(option);
    frame_.choices.push_back(option.text);
    frame_.choiceKeys.push_back(option.textKey);
    frame_.choiceIds.push_back(option.id);
    frame_.choiceReasons.push_back(enabled?std::string{}:option.lockedReason.value_or(std::string{}));
    frame_.choiceEnabled.push_back(enabled);
    frame_.choiceImages.push_back(option.image);
    frame_.choiceAlts.push_back(option.alt);
}

bool NovelSession::choose(std::size_t option) {
    if (option>=choices_.size() || !frame_.choiceEnabled[option]) return false;
    cursor_=choices_[option].target;
    choices_.clear();
    timeoutChoice_.reset();
    return true;
}

bool NovelSession::timeoutChoice() {
    if (!timeoutChoice_ || choices_.empty()) return false;
    cursor_=*timeoutChoice_;
    choices_.clear();
    timeoutChoice_.reset();
    return true;
}

void NovelSession::editInput(std::string value) {
    if (frame_.wait==NovelFrame::Wait::Input && value.size()<=4096) frame_.inputDraft=std::move(value);
}

bool NovelSession::submitInput(const NovelProgram& program,Json& game,Json& scene,bool accept) {
    if (frame_.wait!=NovelFrame::Wait::Input) return false;
    if (accept) {
        const auto& input=program.instructions.at(cursor_-1);
        if (variable(input.variable,game,scene)!=frame_.inputDraft) variableWrites_[variableName(input.variable)]=input.line;
        setVariable(input.variable,game,scene,frame_.inputDraft);
    }
    frame_.inputDraft.clear();
    frame_.wait=NovelFrame::Wait::End;
    return true;
}

}
