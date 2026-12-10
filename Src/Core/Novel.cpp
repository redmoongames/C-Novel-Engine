#include "Core/Novel.hpp"
#include "Core/GameplayModules.hpp"

#include <algorithm>
#include <deque>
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
        result_.characters=std::move(speakers_);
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

    std::string actor(const Line& line,const Token& token) const {
        if (token.quoted || !speakers_.contains(token.text)) fail(line,"Unknown character: "+token.text);
        return token.text;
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
        } else if (keyword("show") && (t.size()==3 || (t.size()==5 && is(t[3],"at")))) {
            auto& command=result_.instructions[emit(Kind::Show,line)];
            command.name=actor(line,t[1]);
            command.text=image(line,t[2]);
            command.target=t.size()==3?1:slot(line,t[4]);
        } else if (keyword("pose") && t.size()==3) {
            auto& command=result_.instructions[emit(Kind::Pose,line)];
            command.name=actor(line,t[1]);
            command.text=image(line,t[2]);
        } else if (keyword("animate") && t.size()==3 && is(t[2],"hop")) {
            result_.instructions[emit(Kind::Hop,line)].name=actor(line,t[1]);
        } else if (keyword("hide") && t.size()==2) {
            result_.instructions[emit(Kind::Hide,line)].target=slot(line,t[1]);
        } else if ((keyword("call") || keyword("jump")) && t.size()==2 && identifier(t[1])) {
            result_.instructions[emit(keyword("call")?Kind::Call:Kind::Jump,line)].name=t[1].text;
        } else if ((keyword("voice") || keyword("load_scene")) && t.size()==2 && t[1].quoted && !t[1].text.empty()) {
            result_.instructions[emit(keyword("voice")?Kind::Voice:Kind::LoadScene,line)].text=t[1].text;
        } else if (keyword("action") && t.size()==3 && !t[1].quoted && t[2].quoted && !t[2].text.empty()) {
            auto& command=result_.instructions[emit(Kind::ModuleAction,line)];
            command.name=t[1].text;
            command.text=t[2].text;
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
        if (textIndex) command.name=actor(line,t[0]);
        command.text=t[textIndex].text;
        if (t.size()==textIndex+1) return;
        if (t.size()!=textIndex+3 || !is(t[textIndex+1],"for") || t.back().quoted)
            fail(line,"Expected 'for' followed by the number of seconds");
        const auto seconds=parseDecimalFloat(t.back().text);
        if (!seconds || *seconds<=0.f || *seconds>120.f) fail(line,"Line duration must be in (0, 120] seconds");
        command.seconds=*seconds;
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

namespace {

constexpr std::uint64_t novelHashSeed=14695981039346656037ull;

void hashNovelBytes(std::uint64_t& hash,std::string_view bytes) {
    for (unsigned char byte:bytes) hash=(hash^byte)*1099511628211ull;
}

NovelProgram parseNovel(std::string_view source,const fs::path& file) {
    auto program=Compiler(source,file).compile();
    program.revision=novelHashSeed;
    hashNovelBytes(program.revision,source);

    // Older slots hashed the file bytes. Match either newline convention after a checkout or copy.
    auto& [lf,crlf]=program.lineEndingRevisions;
    lf=crlf=novelHashSeed;
    for (auto newline=source.find('\n');newline!=source.npos;newline=source.find('\n')) {
        auto line=source.substr(0,newline);
        if (line.ends_with('\r')) line.remove_suffix(1);
        hashNovelBytes(lf,line);
        hashNovelBytes(lf,"\n");
        hashNovelBytes(crlf,line);
        hashNovelBytes(crlf,"\r\n");
        source.remove_prefix(newline+1);
    }
    hashNovelBytes(lf,source);
    hashNovelBytes(crlf,source);
    return program;
}

std::uint64_t novelSaveCompatibility(const NovelProgram& program) {
    // Slots store instruction offsets and stage state. Source positions and spoken text
    // can change while those offsets and the instructions' effects stay the same.
    auto hash=novelHashSeed;
    const auto append=[&](const Json& value) {
        hashNovelBytes(hash,value.dump());
        hashNovelBytes(hash,"\n");
    };
    append(Json::array({program.labels,program.entries}));
    for (const auto& command:program.instructions) {
        auto options=Json::array();
        for (const auto& option:command.options) options.push_back(Json::array({option.text,option.target}));
        append(Json::array({static_cast<int>(command.kind),command.name,
            command.kind==Kind::Say?std::string{}:command.text,static_cast<int>(command.variable.scope),
            command.variable.name,command.value,command.target,command.seconds,std::move(options)}));
    }
    return hash;
}

}

NovelProgram compileNovel(std::string_view source,const fs::path& file) {
    auto program=parseNovel(source,file);
    program.saveCompatibility=novelSaveCompatibility(program);
    return program;
}

NovelProgram compileProjectNovel(std::string_view source,const fs::path& file,const Json& manifest) {
    auto program=parseNovel(source,file);
    for (auto& command:program.instructions) {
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
    program.saveCompatibility=novelSaveCompatibility(program);
    return program;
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
                    case Kind::Scene: case Kind::Show: case Kind::Pose: case Kind::Portrait: case Kind::Voice:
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

Json NovelSession::snapshot(const NovelProgram& program) const {
    if (frame_.wait!=NovelFrame::Wait::Line && frame_.wait!=NovelFrame::Wait::Choice)
        throw std::runtime_error("The novel is not waiting at a line or choice");
    return {{"version",1},{"revision",program.revision},{"compatibility",program.saveCompatibility},
            {"cursor",cursor_},{"returns",returns_},
            {"background",frame_.background},{"portrait",frame_.portrait},{"voice",frame_.voice},
            {"sprites",frame_.sprites},{"actors",frame_.actors}};
}

NovelSession NovelSession::restore(const NovelProgram& program,const Json& snapshot) {
    const auto compatibility=snapshot.find("compatibility");
    const bool revisionMatches=compatibility==snapshot.end()?
        snapshot.at("revision")==program.revision || std::ranges::any_of(program.lineEndingRevisions,[&](auto hash) {
            return snapshot.at("revision")==hash;
        }):*compatibility==program.saveCompatibility;
    if (snapshot.at("version")!=1 || !revisionMatches)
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
    for (const auto& saved:stack) {
        const auto next=address(saved);
        if (program.instructions[next-1].kind!=Kind::Call) throw std::runtime_error("Invalid novel return address");
        session.returns_.push_back(next);
    }

    auto& frame=session.frame_;
    const auto& command=program.instructions[session.cursor_-1];
    frame.line=command.line;
    if (command.kind==Kind::Say) {
        frame.wait=NovelFrame::Wait::Line;
        frame.speakerId=command.name;
        if (!command.name.empty()) frame.speaker=program.characters.at(command.name);
        frame.text=command.text;
        frame.seconds=command.seconds;
    } else if (command.kind==Kind::Menu) {
        frame.wait=NovelFrame::Wait::Choice;
        session.choices_=command.options;
        for (const auto& option:command.options) frame.choices.push_back(option.text);
    } else throw std::runtime_error("The saved novel position is not a line or choice");
    frame.background=snapshot.at("background");
    frame.portrait=snapshot.at("portrait");
    frame.voice=snapshot.at("voice");
    if (snapshot.at("sprites").size()!=frame.sprites.size() || snapshot.at("actors").size()!=frame.actors.size())
        throw std::runtime_error("Invalid saved novel stage");
    frame.sprites=snapshot.at("sprites");
    frame.actors=snapshot.at("actors");
    return session;
}

void NovelSession::advance(const NovelProgram& program,Json& game,Json& scene) {
    bool reached=false;
    run(program,game,scene,program.instructions.size(),reached);
}

void NovelSession::seek(const NovelProgram& program,Json& game,Json& scene,int sourceLine) {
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

    struct Route { NovelSession session; Json game,scene; bool reached=false; };
    std::deque<Route> pending{{*this,game,scene}};
    constexpr int limit=4096;
    for (int steps=0;!pending.empty() && steps<limit;++steps) {
        auto route=std::move(pending.front());
        pending.pop_front();
        route.session.run(program,route.game,route.scene,target,route.reached);
        const auto& frame=route.session.frame();
        if (frame.wait!=NovelFrame::Wait::Line && frame.wait!=NovelFrame::Wait::Choice) continue;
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
                branch.session.choose(i);
                pending.push_back(std::move(branch));
            }
        }
    }
    error(program.file,sourceLine,"Could not reach an interactive frame from the entry label");
}

void NovelSession::run(const NovelProgram& program,Json& game,Json& scene,std::size_t target,bool& reached) {
    if (!choices_.empty()) return;
    frame_.wait=NovelFrame::Wait::End;
    frame_.speaker.clear();
    frame_.speakerId.clear();
    frame_.text.clear();
    frame_.voice.clear();
    frame_.choices.clear();
    frame_.canvases.clear();
    frame_.hops={};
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
    for (int steps=0; cursor_<program.instructions.size(); ++steps) {
        reached|=cursor_==target;
        const auto& command=program.instructions[cursor_++];
        if (steps==10000 || returns_.size()>128) error(program.file,command.line,"Execution reached a loop without dialogue");
        frame_.line=command.line;
        switch (command.kind) {
            case Kind::Say:
                frame_.wait=NovelFrame::Wait::Line;
                frame_.speakerId=command.name;
                if (!command.name.empty()) frame_.speaker=program.characters.at(command.name);
                frame_.text=command.text;
                frame_.seconds=command.seconds;
                return;
            case Kind::Scene:
                frame_.background=command.text;
                frame_.sprites={};
                frame_.actors={};
                frame_.hops={};
                break;
            case Kind::Show: {
                if (!command.name.empty()) {
                    const auto from=std::ranges::find(frame_.actors,command.name);
                    if (from!=frame_.actors.end() && std::size_t(from-frame_.actors.begin())!=command.target)
                        clearSlot(std::size_t(from-frame_.actors.begin()));
                }
                if (frame_.actors[command.target]!=command.name) clearSlot(command.target);
                frame_.actors[command.target]=command.name;
                frame_.sprites[command.target]=command.text;
                break;
            }
            case Kind::Pose: frame_.sprites[actorSlot(command)]=command.text; break;
            case Kind::Hop: frame_.hops[actorSlot(command)]=true; break;
            case Kind::Hide: clearSlot(command.target); break;
            case Kind::Portrait: frame_.portrait=command.text; break;
            case Kind::Voice: frame_.voice=command.text; break;
            case Kind::Set:
                setVariable(command.variable,game,scene,command.value);
                changedVariables_=true;
                break;
            case Kind::ModuleAction:
                error(program.file,command.line,"Compile this novel with the project module settings");
            case Kind::CanvasAction:
                frame_.canvases.emplace_back(*canvasAction(command.name),command.text);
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
