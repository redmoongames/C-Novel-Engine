#pragma once

#include "Core/AudioSettings.hpp"
#include "Core/Weather.hpp"

#include <array>
#include <optional>

namespace cn {

enum class ScriptMode { Behavior, Gameplay };
ScriptMode scriptMode(const Json& component);

struct VariableRef {
    enum class Scope { Game, Scene, Profile };
    Scope scope;
    std::string name;
};

struct InteractionAction {
    enum class Kind { SetVariable, ToggleVariable, StartNovel, LoadScene, ToggleLight, PlayAudio, StopAudio,
                      SetAudioEnabled, ScriptEvent, OpenUi, CloseUi, ToggleUi, SetState, QuestSignal, SetTime, Teleport,
                      Wait, PlayAnimation, SpawnParticles };
    Kind kind;
    VariableRef variable{VariableRef::Scope::Game, {}};
    Json value;
    std::string target, spawn, map;
    std::string event;
    Json conditions=Json::object();
    std::optional<ParticleBurst> particles;
};

struct NpcDestination {
    std::string phase,spawn;
    std::optional<std::array<float,2>> position;
    bool followPlayer=false;
};

struct NpcRoutine {
    std::vector<NpcDestination> schedule;
    float speed,footprint,followDistance;
};

NpcRoutine readNpcRoutine(const Json& node);
bool plainMapProp(const Json& node);
struct PortableProp { float reach,speedFactor; };
PortableProp readPortableProp(const Json& node);
void validateInteractionConditions(const Json& conditions);
std::optional<InteractionAction::Kind> canvasAction(std::string_view kind);
std::optional<VariableRef> objectStateVariable(const Json& node);
bool spriteAnchorAtPosition(const Json& sprite);
inline constexpr auto stateSpriteReferenceField="stateSpriteReference";
std::string readInitialObjectState(const Json& node,const Json* game=nullptr,const Json* scene=nullptr);
Json applyObjectState(const Json& node,std::string_view state);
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
    AudioLoop loopPoints;
    std::optional<VariableRef> enabledWhen;
    bool enabledWhenValue = true;
};

std::optional<AudioSource> readAudioSource(const Json& node);
std::vector<InteractionAction> readInteraction(const Json& node, const Json& game, const Json& scene,
                                               const char* field = "on_interaction");
std::vector<InteractionAction> readInteraction(const Project& project, const Json& node, const Json& game,
                                               const Json& scene, const char* field = "on_interaction");

}
