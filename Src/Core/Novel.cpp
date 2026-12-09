#include "Core/Novel.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace cn {
namespace {
using Kind=NovelInstruction::Kind;

[[noreturn]] void error(const fs::path& file,int line,const std::string& message) {
    throw std::runtime_error(file.string()+":"+std::to_string(line)+": "+message);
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
    return readVariableRef({{"scope",token.text.substr(0,split)},{"name",token.text.substr(split+1)}});
}

Json literal(const Token& token) {
    if (token.quoted) return token.text;
    auto value=Json::parse(token.text,nullptr,false);
    if (!value.is_boolean() && !value.is_number_integer())
        throw std::runtime_error("Expected a boolean, integer or quoted string");
    return value;
}

class Compiler {
public:
    Compiler(std::string_view source,const fs::path& file): lines_(tokenize(source,file)) { result_.file=file; }

    NovelProgram compile() {
        while (position_<lines_.size()) {
            const auto& line=lines_[position_++];
            const auto& t=line.tokens;
            if (line.indent!=0) fail(line,"Unexpected indentation");
            if (is(t[0],"label") && t.size()==3 && identifier(t[1]) && is(t[2],":")) {
                if (!result_.entries.emplace(t[1].text,result_.instructions.size()).second)
                    fail(line,"Duplicate label: "+t[1].text);
                result_.labels.push_back(t[1].text);
                block(line);
            } else if ((is(t[0],"character") || is(t[0],"image")) && t.size()==3 && identifier(t[1]) && t[2].quoted) {
                if (!result_.labels.empty()) fail(line,"Declare characters and images before the first label");
                auto& names=is(t[0],"character")?speakers_:images_;
                if (t[2].text.empty() || !names.emplace(t[1].text,t[2].text).second)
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
        return std::move(result_);
    }

private:
    std::vector<Line> lines_;
    std::size_t position_=0;
    NovelProgram result_;
    std::map<std::string,std::string,std::less<>> speakers_,images_;

    [[noreturn]] void fail(const Line& line,const std::string& message) const { error(result_.file,line.number,message); }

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

    void statement(const Line& line) {
        const auto& t=line.tokens;
        const auto keyword=[&](std::string_view word){ return is(t[0],word); };
        if (keyword("if")) { condition(line); return; }
        if (keyword("menu") && t.size()==2 && is(t[1],":")) { menu(line); return; }
        if (keyword("set") && t.size()==4 && is(t[2],"=")) {
            auto& command=result_.instructions[emit(Kind::Set,line)];
            try { command.variable=readReference(t[1]); command.value=literal(t[3]); }
            catch (const std::exception& e) { fail(line,e.what()); }
        } else if ((keyword("scene") || keyword("portrait")) && t.size()==2) {
            result_.instructions[emit(keyword("scene")?Kind::Scene:Kind::Portrait,line)].text=
                is(t[1],"none")?std::string{}:image(line,t[1]);
        } else if (keyword("show") && (t.size()==2 || (t.size()==4 && is(t[2],"at")))) {
            auto& command=result_.instructions[emit(Kind::Show,line)];
            command.text=image(line,t[1]);
            command.target=t.size()==2?1:slot(line,t[3]);
        } else if (keyword("hide") && t.size()==2) {
            result_.instructions[emit(Kind::Hide,line)].target=slot(line,t[1]);
        } else if ((keyword("call") || keyword("jump")) && t.size()==2 && identifier(t[1])) {
            result_.instructions[emit(keyword("call")?Kind::Call:Kind::Jump,line)].name=t[1].text;
        } else if ((keyword("voice") || keyword("load_scene")) && t.size()==2 && t[1].quoted && !t[1].text.empty()) {
            result_.instructions[emit(keyword("voice")?Kind::Voice:Kind::LoadScene,line)].text=t[1].text;
        } else if (keyword("return") && t.size()==1) {
            emit(Kind::Return,line);
        } else {
            say(line);
        }
    }

    void say(const Line& line) {
        const auto& t=line.tokens;
        const auto textIndex=t[0].quoted?0u:1u;
        if (t.size()<=textIndex || !t[textIndex].quoted) fail(line,"Unknown statement: "+t[0].text);
        auto& command=result_.instructions[emit(Kind::Say,line)];
        if (textIndex) {
            const auto it=speakers_.find(t[0].text);
            if (it==speakers_.end()) fail(line,"Unknown character: "+t[0].text);
            command.name=it->second;
        }
        command.text=t[textIndex].text;
        if (t.size()==textIndex+1) return;
        if (t.size()!=textIndex+3 || !is(t[textIndex+1],"for") || t.back().quoted)
            fail(line,"Expected 'for' followed by the number of seconds");
        const auto& seconds=t.back().text;
        const auto end=seconds.data()+seconds.size();
        const auto value=std::from_chars(seconds.data(),end,command.seconds);
        if (value.ec!=std::errc{} || value.ptr!=end || !std::isfinite(command.seconds) ||
            command.seconds<=0.f || command.seconds>120.f) fail(line,"Line duration must be in (0, 120] seconds");
    }

    void condition(const Line& line) {
        const auto& t=line.tokens;
        const auto test=emit(Kind::If,line);
        auto& command=result_.instructions[test];
        if (!is(t.back(),":")) fail(line,"Expected ':' after condition");
        try {
            if (t.size()==3 || (t.size()==4 && is(t[1],"not"))) {
                command.variable=readReference(t[t.size()-2]);
                command.value=t.size()==3;
            } else if (t.size()==5 && (is(t[2],"==") || is(t[2],"!="))) {
                command.variable=readReference(t[1]);
                command.value=literal(t[3]);
                if (is(t[2],"!=")) command.name="!=";
            } else throw std::runtime_error("Expected a variable, 'not' or a comparison");
        } catch (const std::exception& e) { fail(line,e.what()); }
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
        const auto indent=childIndent(line);
        std::vector<std::size_t> ends;
        while (position_<lines_.size() && lines_[position_].indent>=indent) {
            const auto& option=lines_[position_++];
            if (option.indent!=indent || option.tokens.size()!=2 || !option.tokens[0].quoted || !is(option.tokens[1],":"))
                fail(option,"Expected a quoted choice followed by ':'");
            result_.instructions[choice].options.push_back({option.tokens[0].text,result_.instructions.size()});
            block(option);
            ends.push_back(emit(Kind::Jump,option));
        }
        for (const auto end:ends) result_.instructions[end].target=result_.instructions.size();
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

NovelProgram compileNovel(std::string_view source,const fs::path& file) {
    return Compiler(source,file).compile();
}

void validateNovel(const NovelProgram& program,const Project& project,NovelMode mode,
                   const Json& game,const Json& scene,std::string_view entry) {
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
                    case Kind::Scene: case Kind::Show: case Kind::Portrait: case Kind::Voice:
                        if (!command.text.empty() && !fs::is_regular_file(project.asset(command.text)))
                            throw std::runtime_error("Missing asset: "+command.text);
                        break;
                    case Kind::If: case Kind::Set: {
                        const auto& initial=variable(command.variable,game,scene);
                        if (initial.type()!=command.value.type() && !(initial.is_number_integer() && command.value.is_number_integer()))
                            throw std::runtime_error("Variable type mismatch: "+command.variable.name);
                        if (command.kind==Kind::If) pending.push_back(command.target);
                        break;
                    }
                    case Kind::Menu:
                        for (const auto& option:command.options) pending.push_back(option.target);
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
            } catch (const std::exception& e) { error(program.file,command.line,e.what()); }
            if (mode==NovelMode::Overlay && command.kind==Kind::Menu)
                error(program.file,command.line,"Radio cannot stop for a choice");
        }
    }
}

NovelSession::NovelSession(const NovelProgram& program,std::string_view entry):cursor_(program.entry(entry)) {}

void NovelSession::advance(const NovelProgram& program,Json& game,Json& scene) {
    if (!choices_.empty()) return;
    frame_.wait=NovelFrame::Wait::End;
    frame_.speaker.clear();
    frame_.text.clear();
    frame_.voice.clear();
    frame_.choices.clear();
    frame_.seconds=0.f;
    changedVariables_=false;
    for (int steps=0; cursor_<program.instructions.size(); ++steps) {
        const auto& command=program.instructions[cursor_++];
        if (steps==10000 || returns_.size()>128) error(program.file,command.line,"Execution reached a loop without dialogue");
        frame_.line=command.line;
        switch (command.kind) {
            case Kind::Say:
                frame_.wait=NovelFrame::Wait::Line;
                frame_.speaker=command.name;
                frame_.text=command.text;
                frame_.seconds=command.seconds;
                return;
            case Kind::Scene: frame_.background=command.text; frame_.sprites={}; break;
            case Kind::Show: frame_.sprites.at(command.target)=command.text; break;
            case Kind::Hide: frame_.sprites.at(command.target).clear(); break;
            case Kind::Portrait: frame_.portrait=command.text; break;
            case Kind::Voice: frame_.voice=command.text; break;
            case Kind::Set:
                setVariable(command.variable,game,scene,command.value);
                changedVariables_=true;
                break;
            case Kind::If: {
                const bool equal=variable(command.variable,game,scene)==command.value;
                if (equal==(command.name=="!=")) cursor_=command.target;
                break;
            }
            case Kind::Menu:
                frame_.wait=NovelFrame::Wait::Choice;
                choices_=command.options;
                for (const auto& option:choices_) frame_.choices.push_back(option.text);
                return;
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

bool NovelSession::choose(std::size_t option) {
    if (option>=choices_.size()) return false;
    cursor_=choices_[option].target;
    choices_.clear();
    return true;
}

}
