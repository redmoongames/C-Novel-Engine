#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cn {
namespace {

bool validName(std::string_view name) {
    constexpr auto letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    constexpr auto characters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
    return !name.empty() && name.find_first_of(letters) == 0 && name.find_first_not_of(characters) == std::string_view::npos;
}

bool sameType(const Json& a, const Json& b) {
    return (a.is_boolean() && b.is_boolean()) || (a.is_number_integer() && b.is_number_integer()) ||
           (a.is_string() && b.is_string());
}

bool linksToObject(std::string_view action) {
    return action=="start_novel" || action=="toggle_light" || action=="play_audio" ||
           action=="stop_audio" || action=="set_audio_enabled";
}

}

ScriptMode scriptMode(const Json& component) {
    const auto mode=component.value("mode",std::string{"behavior"});
    if (mode=="behavior") return ScriptMode::Behavior;
    if (mode=="gameplay") return ScriptMode::Gameplay;
    throw std::runtime_error("Unknown Script mode: "+mode);
}

void rewriteObjectLinks(Json& node,const std::function<std::string(const std::string&,const char*)>& rewrite) {
    for (const auto* field:{"on_interaction","on_enter"}) {
        const auto actions=node.find(field);
        if (actions==node.end() || !actions->is_array()) continue;
        for (auto action=actions->begin();action!=actions->end();) {
            if (action->is_object() && linksToObject(action->value("type","")) && action->contains("target")) {
                const auto target=rewrite(action->at("target").get_ref<const std::string&>(),field);
                if (target.empty()) {
                    action=actions->erase(action);
                    continue;
                }
                (*action)["target"]=target;
            }
            ++action;
        }
    }
    for (const auto* field:{"novel","viewCanvas"}) {
        if (!node.contains(field) || !node.at(field).is_string()) continue;
        const auto target=rewrite(node.at(field).get_ref<const std::string&>(),field);
        if (target.empty()) node.erase(field);
        else node[field]=target;
    }
    if (node.contains("mainCamera") && node.at("mainCamera").is_string() && node.at("mainCamera")!="")
        node["mainCamera"]=rewrite(node.at("mainCamera").get_ref<const std::string&>(),"mainCamera");
    if (const auto follow=node.find("followObject");follow!=node.end() && follow->is_object()) {
        const auto target=follow->find("target");
        if (target!=follow->end() && target->is_string() && *target!="")
            *target=rewrite(target->get_ref<const std::string&>(),"followObject.target");
    }
    const auto legacy=node.value("action",std::string{});
    const auto space=legacy.find(' ');
    if (space==std::string::npos || !linksToObject(legacy.substr(0,space))) return;
    const auto target=rewrite(legacy.substr(space+1),"action");
    if (target.empty()) node.erase("action");
    else node["action"]=legacy.substr(0,space+1)+target;
}

Json variableDefaults(const Json& document) {
    auto values = document.value("variables", Json::object());
    if (!values.is_object()) throw std::runtime_error("Variables must be an object");
    for (const auto& [name, value] : values.items()) {
        if (!validName(name)) throw std::runtime_error("Invalid variable name: " + name);
        if (!sameType(value, value)) throw std::runtime_error("Variable must be a boolean, integer or string: " + name);
    }
    return values;
}

VariableRef readVariableRef(const Json& item) {
    const auto scope = item.at("scope").get<std::string>();
    const auto name = item.at("name").get<std::string>();
    if (scope != "game" && scope != "scene") throw std::runtime_error("Variable scope must be game or scene");
    if (!validName(name)) throw std::runtime_error("Invalid variable name: " + name);
    return {scope == "game" ? VariableRef::Scope::Game : VariableRef::Scope::Scene, name};
}

const Json& variable(const VariableRef& ref, const Json& game, const Json& scene) {
    const auto& variables = ref.scope == VariableRef::Scope::Game ? game : scene;
    const auto it = variables.find(ref.name);
    if (it == variables.end())
        throw std::runtime_error("Unknown " + std::string(ref.scope == VariableRef::Scope::Game ? "game" : "scene") + " variable: " + ref.name);
    return *it;
}

void setVariable(const VariableRef& ref, Json& game, Json& scene, const Json& value) {
    if (!sameType(variable(ref, game, scene), value)) throw std::runtime_error("Variable type mismatch: " + ref.name);
    auto& variables = ref.scope == VariableRef::Scope::Game ? game : scene;
    variables.at(ref.name) = value;
}

std::optional<AudioSource> readAudioSource(const Json& node) {
    if (node.value("type", std::string{}) != "Object" || !node.contains("audioSource")) return std::nullopt;
    const auto& data = node.at("audioSource");
    AudioSource result;
    result.asset = data.value("asset", std::string{});
    const auto bus = data.value("bus", std::string("sfx"));
    if (bus == "ui") result.bus = AudioBus::Ui;
    else if (bus != "sfx") throw std::runtime_error("Audio Source uses the sfx or ui bus");
    if (!result.asset.empty() && fs::path(result.asset).extension() != ".wav" && fs::path(result.asset).extension() != ".WAV")
        throw std::runtime_error("Audio Source requires a WAV asset");
    result.enabled = data.value("enabled", true);
    result.playOnAwake = data.value("playOnAwake", false);
    result.loop = data.value("loop", false);
    result.volume = data.value("volume", 1.f);
    result.range = data.value("range", 0.f);
    if (!std::isfinite(result.volume) || result.volume < 0.f || result.volume > 1.f ||
        !std::isfinite(result.range) || result.range < 0.f)
        throw std::runtime_error("Audio Source requires volume in [0,1] and a nonnegative range");
    if (data.contains("enabledWhen")) result.enabledWhen = readVariableRef(data.at("enabledWhen"));
    result.enabledWhenValue = data.value("enabledWhenValue", true);
    return result;
}

namespace {

std::vector<InteractionAction> readActions(const Json& node,const Json& game,const Json& scene,const char* field,
                                          const Json* manifest) {
    using Kind = InteractionAction::Kind;
    const auto list = node.value(field, Json::array());
    if (!list.is_array()) throw std::runtime_error(std::string(field) + " must be a list of actions");
    std::vector<InteractionAction> actions;
    for (const auto& action : list) {
        const auto kind = action.at("type").get<std::string>();
        InteractionAction result{};
        const auto target=action.find("target");
        const auto module=manifest ? resolveModuleAction(*manifest,kind,target!=action.end() && target->is_string()?
            target->get_ref<const std::string&>():std::string_view{}) : std::nullopt;
        if (module) {
            result=*module;
            if (!sameType(variable(result.variable,game,scene),result.value))
                throw std::runtime_error("Variable type mismatch: "+result.variable.name);
        } else if (kind == "set_variable" || kind == "toggle_variable") {
            result.variable = readVariableRef(action.at("variable"));
            const auto& initial = variable(result.variable, game, scene);
            if (kind == "toggle_variable") {
                if (!initial.is_boolean()) throw std::runtime_error("Toggle requires a boolean variable: " + result.variable.name);
                result.kind = Kind::ToggleVariable;
            } else {
                result.kind = Kind::SetVariable;
                result.value = action.at("value");
                if (!sameType(initial, result.value)) throw std::runtime_error("Variable type mismatch: " + result.variable.name);
            }
        } else if (kind == "play_audio" || kind == "stop_audio" || kind == "set_audio_enabled") {
            if (kind == "set_audio_enabled") {
                result.kind = Kind::SetAudioEnabled;
                result.value = action.at("value").get<bool>();
            } else {
                result.kind = kind == "play_audio" ? Kind::PlayAudio : Kind::StopAudio;
            }
            result.target = action.contains("target") ? action.at("target").get<std::string>() : node.at("id").get<std::string>();
            if (result.target.empty()) throw std::runtime_error("Audio action needs an object ID");
            if (result.target == node.value("id", std::string{})) {
                const auto source = readAudioSource(node);
                if (!source || (result.kind == Kind::PlayAudio && source->asset.empty()))
                    throw std::runtime_error("Audio action requires an Audio Source on its target");
            }
        } else {
            if (kind == "start_novel") result.kind = Kind::StartNovel;
            else if (kind == "load_scene") result.kind = Kind::LoadScene;
            else if (kind == "toggle_light") result.kind = Kind::ToggleLight;
            else throw std::runtime_error("Unknown interaction action: " + kind);
            result.target = action.at("target");
            if (result.kind == Kind::LoadScene) {
                result.spawn=action.value("spawn",std::string{});
                result.map=action.value("map",std::string{});
            }
            if (result.target.empty()) throw std::runtime_error("Interaction action needs a target: " + kind);
        }
        if (!actions.empty() && actions.back().kind == Kind::LoadScene)
            throw std::runtime_error("Scene transition must be the last action in an interaction");
        actions.push_back(std::move(result));
    }
    return actions;
}

}

std::vector<InteractionAction> readInteraction(const Json& node,const Json& game,const Json& scene,const char* field) {
    return readActions(node,game,scene,field,nullptr);
}

std::vector<InteractionAction> readInteraction(const Project& project, const Json& node, const Json& game,
                                               const Json& scene, const char* field) {
    auto actions=readActions(node,game,scene,field,&project.data);
    for (const auto& action : actions) {
        if (action.kind == InteractionAction::Kind::LoadScene && !project.data.at("scenes").contains(action.target))
            throw std::runtime_error("Unknown interaction target " + action.target + " on " +
                                     node.at("id").get<std::string>() + " (" + field + ")");
    }
    return actions;
}

}
