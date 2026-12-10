#pragma once

#include "Core/Gameplay.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <stdexcept>

namespace cn {

inline constexpr auto novelPreviewScene="__novel_preview";

struct NovelSourceError : std::runtime_error {
    NovelSourceError(const fs::path& file,int line,const std::string& message);

    fs::path file;
    int line;
    std::string detail;
};

enum class NovelMode { Fullscreen, Modal, Overlay };
NovelMode novelMode(std::string_view mode);
bool isTextNovel(std::string_view source);
Json readLegacyNovel(std::string_view source);

struct NovelInstruction {
    enum class Kind { Say, Scene, Show, Pose, Hop, Hide, Portrait, Voice, Set, ModuleAction, If, Menu, Jump, Call, Return,
                      LoadScene, CanvasAction };
    struct Option { std::string text; std::size_t target; };

    Kind kind;
    int line;
    std::string name, text;
    VariableRef variable{VariableRef::Scope::Game,{}};
    Json value;
    std::vector<Option> options;
    std::size_t target=0;
    float seconds=0.f;
};

struct NovelProgram {
    fs::path file;
    std::uint64_t revision=0, saveCompatibility=0;
    std::array<std::uint64_t,2> lineEndingRevisions{};
    std::vector<std::string> labels;
    std::map<std::string,std::size_t,std::less<>> entries;
    std::map<std::string,std::string,std::less<>> characters;
    std::vector<NovelInstruction> instructions;

    std::size_t entry(std::string_view label) const;
};

NovelProgram compileNovel(std::string_view source, const fs::path& file);
NovelProgram compileProjectNovel(std::string_view source,const fs::path& file,const Json& manifest);
void validateNovel(const NovelProgram& program,const Project& project,NovelMode mode,
                   const Json& game,const Json& scene,std::string_view entry);

struct NovelFrame {
    enum class Wait { Line, Choice, End, LoadScene };
    Wait wait=Wait::End;
    int line=0;
    float seconds=0.f;
    std::string speaker, speakerId, text, voice, background, portrait, scene;
    std::array<std::string,3> sprites, actors;
    std::array<bool,3> hops{};
    std::vector<std::string> choices;
    std::vector<std::pair<InteractionAction::Kind,std::string>> canvases;
};

class NovelSession {
public:
    NovelSession(const NovelProgram& program,std::string_view entry);
    void advance(const NovelProgram& program,Json& game,Json& scene);
    void seek(const NovelProgram& program,Json& game,Json& scene,int sourceLine);
    Json snapshot(const NovelProgram& program) const;
    static NovelSession restore(const NovelProgram& program,const Json& snapshot);
    bool choose(std::size_t option);
    const NovelFrame& frame() const { return frame_; }
    bool changedVariables() const { return changedVariables_; }

private:
    void run(const NovelProgram& program,Json& game,Json& scene,std::size_t target,bool& reached);
    std::size_t cursor_;
    std::vector<std::size_t> returns_;
    std::vector<NovelInstruction::Option> choices_;
    NovelFrame frame_;
    bool changedVariables_=false;
};

}
