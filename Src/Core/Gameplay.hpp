#pragma once

#include "Core/AudioSettings.hpp"

#include <optional>

namespace cn {

enum class ScriptMode { Behavior, Gameplay };
ScriptMode scriptMode(const Json& component);

struct VariableRef {
    enum class Scope { Game, Scene };
    Scope scope;
    std::string name;
};

struct InteractionAction {
    enum class Kind { SetVariable, ToggleVariable, StartNovel, LoadScene, ToggleLight, PlayAudio, StopAudio, SetAudioEnabled };
    Kind kind;
    VariableRef variable{VariableRef::Scope::Game, {}};
    Json value;
    std::string target, spawn, map;
};

Json variableDefaults(const Json& document);
VariableRef readVariableRef(const Json& item);
const Json& variable(const VariableRef& ref, const Json& game, const Json& scene);
void setVariable(const VariableRef& ref, Json& game, Json& scene, const Json& value);
void rewriteObjectLinks(Json& node,const std::function<std::string(const std::string&,const char*)>& rewrite);
struct AudioSource {
    std::string asset;
    AudioBus bus = AudioBus::Sfx;
    bool enabled = true, playOnAwake = false, loop = false;
    float volume = 1.f, range = 0.f;
    std::optional<VariableRef> enabledWhen;
    bool enabledWhenValue = true;
};

std::optional<AudioSource> readAudioSource(const Json& node);
std::vector<InteractionAction> readInteraction(const Json& node, const Json& game, const Json& scene,
                                               const char* field = "on_interaction");
std::vector<InteractionAction> readInteraction(const Project& project, const Json& node, const Json& game,
                                               const Json& scene, const char* field = "on_interaction");

}
