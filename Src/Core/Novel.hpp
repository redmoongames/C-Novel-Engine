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

using NovelTextStyles = std::map<std::string,std::string,std::less<>>;

struct NovelText {
    struct Tag {
        std::size_t offset;
        std::string opening, closing;
        std::string color;
    };
    std::string plain, rml;
    std::vector<Tag> tags;
    std::vector<std::size_t> pageBreaks;
    std::vector<std::pair<std::size_t,std::size_t>> rubyRanges;

    NovelText slice(std::size_t begin,std::size_t end,float accentFlash=0.f) const;
};

struct NovelDelivery {
    enum class Effect { Type, Fade, Bounce };
    float cps=0.f, soundGain=.4f;
    float duration=.22f, height=8.f, accentFlash=0.f, pitchVariation=0.f;
    int soundEvery=2;
    std::string sound;
    bool waitVoice=false, configured=false;
    Effect effect=Effect::Type;
};

struct NovelTransition {
    enum class Mode { Cut, Fade, Crossfade };
    Mode mode=Mode::Cut;
    float seconds=0.f;
};

struct NovelPosition {
    float x=50.f, y=100.f;
    int layer=0;
};

struct NovelPlacedActor {
    std::string id, image;
    NovelPosition position;
};

struct NovelActorFade {
    NovelPlacedActor actor;
    float seconds;
    bool entering;
};

struct NovelCondition {
    enum class Test { Equal, NotEqual, In, NameMatches };
    VariableRef variable;
    Json value;
    Test test=Test::Equal;
};

NovelTextStyles novelTextStyles(const Json& manifest);
std::map<std::string,std::string,std::less<>> novelEndings(const Json& manifest);
NovelDelivery novelDelivery(const Json& manifest,std::string_view novel,std::string_view character,std::string_view line);
std::vector<std::string> novelDeliveryAssets(const Json& manifest);
std::string novelAutoVoice(const Json& manifest,std::string_view id,std::string_view language,std::string_view fallback);
std::vector<std::string> novelAutoVoiceAssets(const Json& manifest);
NovelText formatNovelMarkup(std::string_view text, const Json& arguments, const NovelTextStyles& styles);
NovelText formatNovelLiteral(std::string_view text);

struct NovelInstruction {
    enum class Kind { Say, Title, Scene, Background, Show, Pose, Hop, Hide, Portrait, Voice, Set, ModuleAction, If, Menu, Jump, Call, Return,
                      LoadScene, CanvasAction, Input, Music, Sound, Ending };
    struct Option {
        std::string text;
        std::size_t target;
        std::string textKey, id;
        int line;
        std::optional<NovelCondition> condition;
        std::optional<std::string> lockedReason;
        std::string image, alt;
    };

    Kind kind;
    int line;
    std::string name, text, textKey;
    VariableRef variable{VariableRef::Scope::Game,{}};
    Json value;
    std::vector<Option> options;
    std::size_t target=0;
    float seconds=0.f;
    std::optional<NovelTransition> transition;
    std::optional<NovelPosition> position;
    std::optional<NovelCondition> condition;
    std::string resumeKey;
    std::optional<std::size_t> timeoutTarget;
};

struct NovelProgram {
    fs::path file;
    std::uint64_t revision=0;
    std::uint64_t saveStructure=0;
    std::optional<std::uint64_t> legacySaveCompatibility;
    std::array<std::uint64_t,2> lineEndingRevisions{};
    std::vector<std::string> labels;
    std::map<std::string,std::size_t,std::less<>> entries;
    std::map<std::string,int,std::less<>> labelLines;
    std::map<std::string,std::string,std::less<>> characters;
    std::vector<NovelInstruction> instructions;
    NovelTransition backgroundTransition;

    std::size_t entry(std::string_view label) const;
};

NovelProgram compileNovel(std::string_view source, const fs::path& file);
NovelProgram compileProjectNovel(std::string_view source,const fs::path& file,const Json& manifest);
Json novelProfileDefaults(const Json& manifest);
Json novelTextArguments(std::string_view text, const Json& game, const Json& scene);
std::string formatNovelText(std::string_view text, const Json& arguments);
void validateNovelTranslations(const NovelProgram& program,const Project& project,std::string_view controller);
void validateNovel(const NovelProgram& program,const Project& project,NovelMode mode,
                   const Json& game,const Json& scene,std::string_view entry);

struct NovelFrame {
    enum class Wait { Line, Choice, Input, End, LoadScene };
    Wait wait=Wait::End;
    int line=0;
    float seconds=0.f;
    std::string speaker, speakerId, text, textKey, voice, background, portrait, scene, inputDraft;
    std::string menuKey;
    std::array<std::string,3> sprites, actors;
    std::array<bool,3> hops{};
    std::vector<NovelPlacedActor> placedActors;
    std::vector<NovelActorFade> actorFades;
    std::vector<std::string> placedHops;
    bool stageCleared=false;
    bool titleCard=false;
    std::vector<std::string> choices, choiceKeys, sounds;
    std::vector<std::string> endings;
    std::vector<std::string> choiceIds, choiceReasons;
    std::vector<std::string> choiceImages, choiceAlts;
    std::vector<bool> choiceEnabled;
    std::optional<std::string> music;
    std::optional<NovelTransition> backgroundTransition;
    std::vector<std::pair<InteractionAction::Kind,std::string>> canvases;
};

class NovelSession {
public:
    NovelSession(const NovelProgram& program,std::string_view entry);
    void advance(const NovelProgram& program,Json& game,Json& scene,Json* profile=nullptr);
    void seek(const NovelProgram& program,Json& game,Json& scene,int sourceLine,const Json& profile=Json::object());
    Json snapshot(const NovelProgram& program) const;
    static NovelSession restore(const NovelProgram& program,const Json& snapshot);
    bool choose(std::size_t option);
    bool timeoutChoice();
    void editInput(std::string value);
    bool submitInput(const NovelProgram& program,Json& game,Json& scene,bool accept);
    const NovelFrame& frame() const { return frame_; }
    const std::map<std::string,int,std::less<>>& variableWrites() const { return variableWrites_; }
    bool changedVariables() const { return changedVariables_; }

private:
    void addChoice(const NovelInstruction::Option& option,bool enabled);
    void run(const NovelProgram& program,Json& game,Json& scene,Json& profile,std::size_t target,bool& reached);
    std::size_t cursor_;
    std::vector<std::size_t> returns_;
    std::vector<NovelInstruction::Option> choices_;
    std::optional<std::size_t> timeoutChoice_;
    NovelFrame frame_;
    std::map<std::string,int,std::less<>> variableWrites_;
    bool changedVariables_=false;
};

}
