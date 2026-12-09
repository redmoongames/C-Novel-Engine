#pragma once

#include "Core/Gameplay.hpp"

#include <array>
#include <map>

namespace cn {

inline constexpr auto novelPreviewScene="__novel_preview";

enum class NovelMode { Fullscreen, Modal, Overlay };
NovelMode novelMode(std::string_view mode);
bool isTextNovel(std::string_view source);
Json readLegacyNovel(std::string_view source);

struct NovelInstruction {
    enum class Kind { Say, Scene, Show, Hide, Portrait, Voice, Set, If, Menu, Jump, Call, Return, LoadScene };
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
    std::vector<std::string> labels;
    std::map<std::string,std::size_t,std::less<>> entries;
    std::vector<NovelInstruction> instructions;

    std::size_t entry(std::string_view label) const;
};

NovelProgram compileNovel(std::string_view source, const fs::path& file);
void validateNovel(const NovelProgram& program,const Project& project,NovelMode mode,
                   const Json& game,const Json& scene,std::string_view entry);

struct NovelFrame {
    enum class Wait { Line, Choice, End, LoadScene };
    Wait wait=Wait::End;
    int line=0;
    float seconds=0.f;
    std::string speaker, text, voice, background, portrait, scene;
    std::array<std::string,3> sprites;
    std::vector<std::string> choices;
};

class NovelSession {
public:
    NovelSession(const NovelProgram& program,std::string_view entry);
    void advance(const NovelProgram& program,Json& game,Json& scene);
    bool choose(std::size_t option);
    const NovelFrame& frame() const { return frame_; }
    bool changedVariables() const { return changedVariables_; }

private:
    std::size_t cursor_;
    std::vector<std::size_t> returns_;
    std::vector<NovelInstruction::Option> choices_;
    NovelFrame frame_;
    bool changedVariables_=false;
};

}
