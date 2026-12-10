#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"

#include <algorithm>
#include <cmath>
#include <set>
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
           action=="stop_audio" || action=="set_audio_enabled" || action=="script_event" ||
           action=="set_state" || action=="play_animation" || canvasAction(action);
}

}

std::optional<InteractionAction::Kind> canvasAction(std::string_view kind) {
    using Kind=InteractionAction::Kind;
    if (kind=="open_ui") return Kind::OpenUi;
    if (kind=="close_ui") return Kind::CloseUi;
    if (kind=="toggle_ui") return Kind::ToggleUi;
    return std::nullopt;
}

NpcRoutine readNpcRoutine(const Json& node) {
    if (sceneObjectType(node)!="Object" || node.value("collider",false) || node.contains("states") ||
        node.contains("itemPickup") || node.contains("tile") || node.contains("tileLayer") ||
        node.contains("health") || node.contains("spawner") ||
        !node.value("children",Json::array()).empty() || !node.contains("x") || !node.contains("y"))
        throw std::runtime_error("NPC routine needs a regular Object with x and y, without children or a collider");
    const auto& sprite=componentSettings(node,"sprite");
    if (sprite.value("castsShadows",false) || sprite.contains("placement"))
        throw std::runtime_error("NPC routine needs movable sprite artwork");
    const auto& routine=node.at("routine");
    if (!routine.is_object()) throw std::runtime_error("NPC routine must be an object");
    NpcRoutine result{{},routine.value("speed",75.f),routine.value("footprint",8.f),
                      routine.value("followDistance",24.f)};
    if (!(result.speed>=1.f && result.speed<=500.f && result.footprint>=1.f && result.footprint<=128.f &&
          result.followDistance>=result.footprint && result.followDistance<=4096.f))
        throw std::runtime_error("Invalid NPC speed, footprint or follow distance");
    const auto& schedule=routine.at("schedule");
    if (!schedule.is_array() || schedule.empty() || schedule.size()>64)
        throw std::runtime_error("NPC schedule needs 1 to 64 destinations");
    std::set<std::string,std::less<>> phases;
    for (const auto& entry:schedule) {
        NpcDestination destination{entry.value("phase",std::string{}),entry.value("spawn",std::string{}),
                                   {},entry.value("followPlayer",false)};
        if (!phases.insert(destination.phase).second)
            throw std::runtime_error("Duplicate NPC schedule phase: "+destination.phase);
        if (const auto point=entry.find("position");point!=entry.end()) {
            if (!point->is_array() || point->size()!=2 || !point->at(0).is_number() || !point->at(1).is_number() ||
                !std::isfinite(point->at(0).get<float>()) || !std::isfinite(point->at(1).get<float>()))
                throw std::runtime_error("NPC destination requires a finite [x,y] position");
            destination.position=std::array<float,2>{point->at(0),point->at(1)};
        }
        if (int(destination.followPlayer)+int(!destination.spawn.empty())+int(destination.position.has_value())!=1)
            throw std::runtime_error("NPC destination needs one of position, spawn or followPlayer");
        result.schedule.push_back(std::move(destination));
    }
    return result;
}

bool plainMapProp(const Json& node) {
    if (sceneObjectType(node)!="Object" || isTileLayerObject(node) || isTileObject(node) ||
        !node.value("children",Json::array()).empty()) return false;
    for (const auto* key:{"wall","lightSource","audioSource","health","spawner","itemPickup","on_interaction",
                         "on_enter","action","state","routine"})
        if (node.contains(key)) return false;
    return true;
}

PortableProp readPortableProp(const Json& node) {
    if (!plainMapProp(node) || !node.value("collider",false))
        throw std::runtime_error("Portable prop needs a plain Object with a collider");
    const auto& portable=node.at("portable");
    PortableProp result{portable.value("reach",24.f),portable.value("speedFactor",.65f)};
    if (!(result.reach>=1.f && result.reach<=128.f && result.speedFactor>=.05f && result.speedFactor<=1.f))
        throw std::runtime_error("Portable reach or speedFactor is outside the supported range");
    return result;
}

void validateInteractionConditions(const Json& conditions) {
    if (!conditions.is_object()) throw std::runtime_error("Interaction when must be an object");
    for (const auto* key:{"all","none"})
        if (conditions.contains(key)) conditions.at(key).get<std::vector<std::string>>();
    if (conditions.contains("phase") && conditions.at("phase").get<std::string>().empty())
        throw std::runtime_error("Interaction phase needs an ID");
    if (const auto quest=conditions.find("quest");quest!=conditions.end()) {
        if (quest->at("id").get<std::string>().empty() ||
            (quest->contains("stage") && quest->at("stage").get<std::string>().empty()))
            throw std::runtime_error("Interaction quest condition needs an ID and a valid stage");
        if (quest->contains("completed")) quest->at("completed").get<bool>();
    }
    if (const auto items=conditions.find("items");items!=conditions.end()) {
        if (!items->is_array()) throw std::runtime_error("Interaction items condition must be an array");
        for (const auto& item:*items) {
            const auto count=item.value("count",Json(1));
            const auto quality=item.value("quality",Json(0));
            if (item.at("container").get<std::string>().empty() || item.at("item").get<std::string>().empty() ||
                !count.is_number_integer() || count<1 || count>100000 ||
                !quality.is_number_integer() || quality<0 || quality>5)
                throw std::runtime_error("Invalid interaction item condition");
        }
    }
}

std::optional<VariableRef> objectStateVariable(const Json& node) {
    const auto selected=node.find("state");
    if (selected!=node.end() && selected->is_object()) return readVariableRef(*selected);
    return std::nullopt;
}

bool spriteAnchorAtPosition(const Json& sprite) {
    if (!sprite.value("anchorAtPosition",false)) return false;
    for (const auto* field:{"anchorX","anchorY","offsetX","offsetY"})
        if (sprite.contains(field) && (!sprite.at(field).is_number() || !std::isfinite(sprite.at(field).get<float>())))
            throw std::runtime_error(std::string("Sprite ")+field+" must be a finite number");
    return true;
}

std::string readInitialObjectState(const Json& node,const Json* game,const Json* scene) {
    const auto& states=node.at("states");
    if (node.at("type")!="Object" || hasCameraComponent(node) || node.contains("player") || node.contains("wall") ||
        node.contains("mapItems") || node.contains("health") || node.contains("spawner") ||
        node.contains("itemPickup") || node.contains("tileLayer") || node.contains("tile") ||
        !node.value("children",Json::array()).empty() || !states.is_array() || states.empty())
        throw std::runtime_error("States require a regular Object without children");
    std::set<std::string,std::less<>> ids;
    for (const auto& state:states) {
        const auto id=state.at("id").get<std::string>();
        if (id.empty() || !ids.insert(id).second) throw std::runtime_error("Duplicate or empty object state ID");
        for (const auto& [key,value]:state.items()) {
            if (key=="id") continue;
            if (key=="label" && value.is_string()) continue;
            if (key=="sprite" && value.is_object()) {
                if (value.contains("anchorAtPosition"))
                    throw std::runtime_error("Set anchorAtPosition on the base Sprite");
                for (const auto* field:{"anchorX","anchorY","offsetX","offsetY"})
                    if (value.contains(field) && (!value.at(field).is_number() || !std::isfinite(value.at(field).get<float>())))
                        throw std::runtime_error(id+" sprite "+field+" must be a finite number");
            }
            if ((key=="sprite" || key=="audio" || key=="animation") && (value.is_object() || value.is_null())) continue;
            if (key=="interaction" && (value.is_array() || value.is_null())) continue;
            if ((key=="collider" || key=="visibility") && value.is_boolean()) continue;
            throw std::runtime_error("Invalid object state field: "+key);
        }
    }
    auto initial=states.front().at("id").get<std::string>();
    if (const auto ref=objectStateVariable(node)) {
        static const auto empty=Json::object();
        if (ref->scope==VariableRef::Scope::Game?game!=nullptr:scene!=nullptr)
            initial=variable(*ref,game?*game:empty,scene?*scene:empty).get<std::string>();
    } else if (node.contains("state")) initial=node.at("state").get<std::string>();
    if (!ids.contains(initial)) throw std::runtime_error("Unknown initial object state: "+initial);
    return initial;
}

Json applyObjectState(const Json& node,std::string_view state) {
    const auto& states=node.at("states");
    const auto found=std::ranges::find_if(states,[&](const auto& entry){ return jsonStringEquals(entry.at("id"),state); });
    if (found==states.end()) throw std::runtime_error("Unknown state "+std::string(state)+" on "+node.at("id").get<std::string>());
    auto active=node;
    active.erase("states");
    active["state"]=state;
    if (node.contains("sprite") && node.at("sprite").is_object()) active[stateSpriteReferenceField]=node.at("sprite");
    else for (const auto& entry:states) {
        const auto sprite=entry.find("sprite");
        if (sprite==entry.end() || !sprite->is_object()) continue;
        auto reference=*sprite;
        reference.erase("anchorX");
        reference.erase("anchorY");
        active[stateSpriteReferenceField]=std::move(reference);
        break;
    }
    for (const auto& [key,value]:found->items()) {
        if (key=="id" || key=="visibility") continue;
        const auto* field=key=="interaction"?"on_interaction":key=="audio"?"audioSource":key.c_str();
        if (value.is_null()) active.erase(field);
        else active[field]=value;
        if (key=="interaction") {
            active.erase("novel");
            active.erase("action");
        }
    }
    if (!found->value("visibility",true)) {
        for (const auto* field:{"sprite","audioSource","animation","lightSource","on_interaction","on_enter","novel","action",
                              "containerWorld","itemWorld","inventoryMagnet","resourceNode","craftStation","buildZone","buildDesk"})
            active.erase(field);
        active["collider"]=false;
    }
    return active;
}

ScriptMode scriptMode(const Json& component) {
    const auto mode=component.value("mode",std::string{"behavior"});
    if (mode=="behavior") return ScriptMode::Behavior;
    if (mode=="gameplay") return ScriptMode::Gameplay;
    throw std::runtime_error("Unknown Script mode: "+mode);
}

void rewriteObjectLinks(Json& node,const std::function<std::string(const std::string&,const char*)>& rewrite) {
    const auto rewriteActions=[&](Json& actions,const char* field) {
        if (!actions.is_array()) return;
        for (auto action=actions.begin();action!=actions.end();) {
            if (action->is_object() && linksToObject(action->value("type","")) && action->contains("target")) {
                const auto target=rewrite(action->at("target").get_ref<const std::string&>(),field);
                if (target.empty()) {
                    action=actions.erase(action);
                    continue;
                }
                (*action)["target"]=target;
            }
            ++action;
        }
    };
    for (const auto* field:{"on_interaction","on_enter"}) {
        const auto actions=node.find(field);
        if (actions!=node.end()) rewriteActions(*actions,field);
    }
    if (const auto states=node.find("states");states!=node.end() && states->is_array())
        for (auto& state:*states)
            if (state.contains("interaction")) rewriteActions(state.at("interaction"),"states.interaction");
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
    const auto end=legacy.starts_with("script_event ") || legacy.starts_with("set_state ")?
        legacy.find(' ',space+1):std::string::npos;
    const auto target=rewrite(legacy.substr(space+1,end==std::string::npos?end:end-space-1),"action");
    if (target.empty()) node.erase("action");
    else node["action"]=legacy.substr(0,space+1)+target+(end==std::string::npos?std::string{}:legacy.substr(end));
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
    if (!result.asset.empty() && !isAudioAsset(result.asset))
        throw std::runtime_error("Audio Source requires a WAV, OGG Vorbis or FLAC asset");
    result.enabled = data.value("enabled", true);
    result.playOnAwake = data.value("playOnAwake", false);
    result.loop = data.value("loop", false);
    result.loopPoints=readAudioLoop(data);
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
        } else if (kind=="spawn_particles") {
            result.kind=Kind::SpawnParticles;
            result.particles=readParticleBurst(action);
        } else if (kind=="wait") {
            result.kind=Kind::Wait;
            result.value=action.at("seconds");
            if (!result.value.is_number() || !(result.value>0. && result.value<=600.))
                throw std::runtime_error("Wait seconds must be in (0,600]");
        } else if (kind=="set_time" || kind=="teleport") {
            if (kind=="set_time") {
                result.kind=Kind::SetTime;
                const auto& day=action.at("day");
                const auto& seconds=action.at("seconds");
                if (!day.is_number_integer() || day<1 || day>1000000 || !seconds.is_number() ||
                    !std::isfinite(seconds.get<double>()) || seconds<0 || seconds>=86400)
                    throw std::runtime_error("Invalid set_time arguments");
                result.value={day,seconds};
            } else {
                result.kind=Kind::Teleport;
                const auto& x=action.at("x");
                const auto& y=action.at("y");
                if (!x.is_number() || !y.is_number() || !std::isfinite(x.get<float>()) || !std::isfinite(y.get<float>()))
                    throw std::runtime_error("Teleport needs finite x and y coordinates");
                result.value={x,y};
            }
        } else {
            if (const auto canvas=canvasAction(kind)) result.kind=*canvas;
            else if (kind == "script_event") {
                result.kind=Kind::ScriptEvent;
                result.event=action.at("event").get<std::string>();
                if (result.event.empty()) throw std::runtime_error("Script event needs a name");
                result.value=action.value("payload",Json(nullptr));
            } else if (kind == "set_state") {
                result.kind=Kind::SetState;
                result.value=action.at("state").get<std::string>();
                if (result.value=="") throw std::runtime_error("State action needs a state ID");
            } else if (kind=="play_animation") {
                result.kind=Kind::PlayAnimation;
                result.value=action.at("clip").get<std::string>();
                if (result.value=="") throw std::runtime_error("Animation action needs a clip name");
            } else if (kind=="quest.signal") {
                result.kind=Kind::QuestSignal;
                result.value=action.value("count",Json(1));
                if (!result.value.is_number_integer() || result.value<1 || result.value>100000)
                    throw std::runtime_error("Quest signal count must be between 1 and 100000");
            } else if (kind == "start_novel") result.kind = Kind::StartNovel;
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
        result.conditions=action.value("when",Json::object());
        validateInteractionConditions(result.conditions);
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
