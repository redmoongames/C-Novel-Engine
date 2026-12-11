#include "Runtime/PreviewHost.hpp"
#include "Runtime/Runtime.hpp"
#include "Runtime/AudioSystem.hpp"
#include "Runtime/CombatWorld.hpp"
#include "Runtime/LuaGameplay.hpp"
#include "Runtime/MapPropEdit.hpp"
#include "Runtime/SteamAchievements.hpp"
#include "Runtime/StartupSplash.hpp"
#include "Runtime/World2D.hpp"
#include "World/Navigation.hpp"
#include "AI/LuaVm.hpp"
#include "Core/AssetPackage.hpp"
#include "Runtime/Construction.hpp"
#include "World/WorldItems.hpp"
#include "Core/FrameProfile.hpp"
#include "Core/GameScreen.hpp"
#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"
#include "Core/Production.hpp"
#include "Core/Project.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Core/SpriteAnimation.hpp"
#include "World/Map2D.hpp"
#include "UI/LegacyUi.hpp"
#include "UI/NovelTextLayout.hpp"
#include "UI/ResponsiveUi.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <fstream>
#include <limits>
#include <variant>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace CNovels {
namespace {
using cn::Json;
using cn::LuaGameplay;
using cn::Project;
namespace fs = std::filesystem;

std::string novelRunId() {
    const auto now=std::chrono::system_clock::now().time_since_epoch().count();
    return std::to_string(now)+"-"+std::to_string(std::random_device{}());
}

struct InputArgs {
    fs::path project, font;
    std::string action, expectedScene, scene, language, spawn, novel, novelEntry, map, canvas;
    Json novelRoute;
    fs::path screenshot, stateFile, saveFile, preview, profileOutput, playtestProfile, diagnosticsOutput;
    std::vector<std::string> interactions, input;
    std::vector<SDL_FPoint> movement;
    std::optional<unsigned> ticks;
    std::optional<std::uint32_t> seed;
    bool embeddedPreview=false,debugConsole=false;
    int frames = 0, advance = 0, width = 960, height = 540, novelLine = 0;
};

SDL_FPoint movementOffset(const std::string& input) {
    const auto comma=input.find(',');
    if (comma==std::string::npos) throw std::runtime_error("Movement expects dx,dy in world pixels");
    const auto x=std::stof(input.substr(0,comma));
    const auto y=std::stof(input.substr(comma+1));
    if (!std::isfinite(x) || !std::isfinite(y) || std::hypot(x,y)>4096)
        throw std::runtime_error("Movement exceeds 4096 world pixels");
    return {x,y};
}

InputArgs options(int argc, char** argv) {
    InputArgs result;
    const auto pathArgument=[](std::string_view input) {
        return fs::path(std::u8string(input.begin(),input.end()));
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg=="--debug-console") { result.debugConsole=true; continue; }
        if (++i == argc) throw std::runtime_error(std::string(arg) + " requires a value");
        if (arg == "--project") result.project = pathArgument(argv[i]);
        else if (arg == "--font") result.font = pathArgument(argv[i]);
        else if (arg == "--frames") result.frames = std::stoi(argv[i]);
        else if (arg=="--ticks" || arg=="--seed") {
            const std::string_view input(argv[i]);
            const auto end=input.data()+input.size();
            std::uint32_t value=0;
            const auto parsed=std::from_chars(input.data(),end,value);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end)
                throw std::runtime_error(std::string(arg)+" requires a nonnegative integer");
            if (arg=="--ticks") {
                if (value>100000) throw std::runtime_error("--ticks exceeds 100000");
                result.ticks=value;
            } else result.seed=value;
        }
        else if (arg == "--window-size") {
            const std::string size=argv[i];
            const auto separator=size.find('x');
            if (separator==std::string::npos) throw std::runtime_error("--window-size expects WIDTHxHEIGHT");
            const auto parse=[](std::string_view input) {
                int value=0;
                const auto end=input.data()+input.size();
                const auto result=std::from_chars(input.data(),end,value);
                if (result.ec!=std::errc{} || result.ptr!=end || value<160 || value>8192)
                    throw std::runtime_error("Window dimensions must be in 160–8192 px");
                return value;
            };
            result.width=parse(std::string_view(size).substr(0,separator));
            result.height=parse(std::string_view(size).substr(separator+1));
        }
        else if (arg == "--activate") result.action = argv[i];
        else if (arg == "--interact") result.interactions.emplace_back(argv[i]);
        else if (arg == "--input") result.input.emplace_back(argv[i]);
        else if (arg == "--expect-scene") result.expectedScene = argv[i];
        else if (arg == "--scene") result.scene = argv[i];
        else if (arg == "--map") result.map = argv[i];
        else if (arg == "--canvas") result.canvas = argv[i];
        else if (arg == "--novel") result.novel = argv[i];
        else if (arg == "--novel-route") {
            result.novelRoute=cn::readJson(pathArgument(argv[i]));
        }
        else if (arg == "--novel-entry") result.novelEntry = argv[i];
        else if (arg == "--novel-line") {
            const std::string_view line=argv[i];
            const auto end=line.data()+line.size();
            const auto parsed=std::from_chars(line.data(),end,result.novelLine);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end || result.novelLine<=0)
                throw std::runtime_error("--novel-line requires a positive source line");
        }
        else if (arg == "--spawn") result.spawn = argv[i];
        else if (arg == "--advance") result.advance = std::stoi(argv[i]);
        else if (arg == "--move") result.movement.push_back(movementOffset(argv[i]));
        else if (arg == "--state") result.stateFile = pathArgument(argv[i]);
        else if (arg == "--shot") result.screenshot = pathArgument(argv[i]);
        else if (arg == "--profile-output") result.profileOutput = pathArgument(argv[i]);
        else if (arg == "--diagnostics-output") result.diagnosticsOutput = pathArgument(argv[i]);
        else if (arg == "--playtest-profile") result.playtestProfile = pathArgument(argv[i]);
        else if (arg == "--save") result.saveFile = pathArgument(argv[i]);
        else if (arg == "--preview") result.preview = pathArgument(argv[i]);
        else if (arg == "--embedded-preview") result.embeddedPreview=std::string_view(argv[i])=="1";
        else if (arg == "--lang") result.language = argv[i];
        else throw std::runtime_error("Unknown option " + std::string(arg));
    }
    if (result.diagnosticsOutput.empty()) {
        if (const auto* value=SDL_getenv("CNOVELS_DIAGNOSTICS_OUTPUT");value && *value) {
            result.diagnosticsOutput=pathArgument(value);
        }
    }
    if (result.ticks && result.frames<=0) result.frames=1;
    if (!result.novelRoute.is_null()) {
        const auto& route=result.novelRoute;
        if (!route.is_object() || route.value("schema",0)!=1)
            throw std::runtime_error("Novel route requires schema 1");
        result.scene=route.at("scene").get<std::string>();
        result.novel=route.at("novel").get<std::string>();
        result.novelEntry=route.value("entry",std::string{});
        if (result.scene.empty() || result.novel.empty()) throw std::runtime_error("Novel route requires a scene and controller");
        const auto steps=route.at("steps").get<std::vector<std::string>>();
        if (steps.size()>100000) throw std::runtime_error("Novel route has too many steps");
        for (const auto& step:steps) {
            if (step!="advance-line" && step!="cancel-answer" && !step.starts_with("choose-id:") && !step.starts_with("answer:"))
                throw std::runtime_error("Unsupported novel route step: "+step);
        }
        result.input.insert(result.input.begin(),steps.begin(),steps.end());
    }
    if (!result.playtestProfile.empty() && result.preview.empty())
        throw std::runtime_error("--playtest-profile requires a Studio preview session");
    if (result.project.empty()) {
        const char* path = SDL_GetBasePath();
        const auto base=pathArgument(path?path:".");
        for (const auto& path : {base, base / "../Resources", fs::current_path()}) {
            if (fs::exists(path / "project.cnproj")) { result.project = path; break; }
        }
        if (result.project.empty()) throw std::runtime_error("Specify --project PATH");
    }
    return result;
}

struct SDLSession {
    explicit SDLSession(bool nativeWindow) {
        const auto flags=SDL_INIT_EVENTS | (nativeWindow?SDL_INIT_VIDEO:0);
        if (!SDL_Init(flags)) throw std::runtime_error(SDL_GetError());
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Gamepad support unavailable: %s",SDL_GetError());
        if (!TTF_Init()) {
            const std::string error = SDL_GetError();
            SDL_Quit();
            throw std::runtime_error(error);
        }
    }
    ~SDLSession() { TTF_Quit(); SDL_Quit(); }
};

struct PlayerInput {
    struct Binding { const char* name; SDL_Scancode key; SDL_GamepadButton button; };
    static constexpr Binding buttons[]{
        {"interact",SDL_SCANCODE_E,SDL_GAMEPAD_BUTTON_WEST},
        {"attack",SDL_SCANCODE_SPACE,SDL_GAMEPAD_BUTTON_NORTH},
        {"inventory",SDL_SCANCODE_TAB,SDL_GAMEPAD_BUTTON_BACK},
        {"light",SDL_SCANCODE_F,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {"confirm",SDL_SCANCODE_RETURN,SDL_GAMEPAD_BUTTON_SOUTH},
        {"cancel",SDL_SCANCODE_ESCAPE,SDL_GAMEPAD_BUTTON_EAST},
        {"pause",SDL_SCANCODE_ESCAPE,SDL_GAMEPAD_BUTTON_START},
        {"grab",SDL_SCANCODE_G,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}
    };
    std::map<SDL_Scancode,SDL_Scancode> keymap;
    std::map<SDL_GamepadButton,SDL_Scancode> padmap;
    std::array<std::vector<SDL_Scancode>,4> movement{{
        {SDL_SCANCODE_A,SDL_SCANCODE_LEFT},{SDL_SCANCODE_D,SDL_SCANCODE_RIGHT},
        {SDL_SCANCODE_W,SDL_SCANCODE_UP},{SDL_SCANCODE_S,SDL_SCANCODE_DOWN}
    }};
    std::map<SDL_JoystickID,std::unique_ptr<SDL_Gamepad,decltype(&SDL_CloseGamepad)>> devices;
    float deadzone=.22f;

    using Source=std::pair<SDL_JoystickID,int>;
    struct Action {
        SDL_Scancode key;
        SDL_GamepadButton button;
        std::set<Source> held;
        cn::ActionState pending,step;
    };
    std::array<Action,std::size(buttons)> actions{};

    void press(Source source) {
        for (auto& action:actions) {
            if (source.second!=(source.first?int(action.button):int(action.key))) continue;
            const auto first=action.held.empty();
            if (action.held.insert(source).second && first) action.pending.pressed=true;
        }
    }

    void updateHeld(Source source,bool disconnected=false) {
        for (auto& action:actions) if (action.held.erase(source) && action.held.empty()) {
            if (disconnected) action.pending={.cancelled=true};
            else action.pending.released=true;
        }
    }

    void disconnect(SDL_JoystickID device) {
        for (const auto& action:actions) updateHeld({device,int(action.button)},true);
        devices.erase(device);
    }

    void reset() {
        for (auto& action:actions) {
            const auto cancelled=!action.held.empty() || action.step.held || action.pending.cancelled;
            action.held.clear();
            action.pending={.cancelled=cancelled};
            action.step={};
        }
    }

    void beginStep() {
        for (auto& action:actions) {
            action.step=std::exchange(action.pending,{});
            action.step.held=!action.held.empty();
        }
    }

    void endStep() {
        for (auto& action:actions) action.step={.held=!action.held.empty()};
    }

    std::optional<cn::ActionState> state(std::string_view name) const {
        for (std::size_t index=0;index<actions.size();++index) {
            if (buttons[index].name!=name) continue;
            const auto& action=actions[index];
            auto state=action.step;
            state.held=!action.held.empty();
            state.cancelled|=action.pending.cancelled;
            return state;
        }
        return std::nullopt;
    }

    void configure(const Json& manifest) {
        const auto config=manifest.value("input",Json::object());
        const auto keyboard=config.value("keyboard",Json::object());
        const auto gamepad=config.value("gamepad",Json::object());
        const auto key=[](std::string value) {
            const auto code=SDL_GetScancodeFromName(value.c_str());
            if (code==SDL_SCANCODE_UNKNOWN) throw std::runtime_error("Unknown keyboard binding "+value);
            return code;
        };
        const auto button=[](std::string value) {
            const auto code=SDL_GetGamepadButtonFromString(value.c_str());
            if (code==SDL_GAMEPAD_BUTTON_INVALID) throw std::runtime_error("Unknown gamepad button "+value);
            return code;
        };
        for (const auto& binding:buttons)
            if (keyboard.contains(binding.name)) keymap.emplace(binding.key,SDL_SCANCODE_UNKNOWN);
        std::set<SDL_Scancode> assigned;
        std::set<SDL_GamepadButton> assignedPad;
        for (std::size_t index=0;index<actions.size();++index) {
            const auto& binding=buttons[index];
            auto& action=actions[index];
            action.key=binding.key;
            action.button=binding.button;
            if (keyboard.contains(binding.name)) {
                const auto physical=key(keyboard.at(binding.name));
                if (!assigned.insert(physical).second) throw std::runtime_error("Duplicate keyboard action binding");
                keymap[physical]=binding.key;
                action.key=physical;
            }
            if (gamepad.contains(binding.name)) {
                const auto physical=button(gamepad.at(binding.name));
                if (!assignedPad.insert(physical).second) throw std::runtime_error("Duplicate gamepad action binding");
                padmap.emplace(physical,binding.key);
                action.button=physical;
            }
        }
        for (const auto& binding:buttons)
            if (!gamepad.contains(binding.name)) padmap.try_emplace(binding.button,binding.key);
        constexpr const char* directions[]{"left","right","up","down"};
        for (std::size_t i=0;i<movement.size();++i)
            if (keyboard.contains(directions[i])) movement[i]={key(keyboard.at(directions[i]))};
        deadzone=config.value("gamepadDeadzone",deadzone);
        if (!(deadzone>=0.f && deadzone<.9f)) throw std::runtime_error("Gamepad deadzone must be in [0,.9)");
    }

    void add(SDL_JoystickID id) {
        if (devices.contains(id)) return;
        if (auto* device=SDL_OpenGamepad(id))
            devices.emplace(id,std::unique_ptr<SDL_Gamepad,decltype(&SDL_CloseGamepad)>{device,SDL_CloseGamepad});
    }

    SDL_FPoint analog() const {
        SDL_FPoint direction{};
        for (const auto& [id,device]:devices) {
            auto* pad=device.get();
            const auto down=[&](auto button){ return int(SDL_GetGamepadButton(pad,button)); };
            const auto x=down(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)-down(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
            const auto y=down(SDL_GAMEPAD_BUTTON_DPAD_DOWN)-down(SDL_GAMEPAD_BUTTON_DPAD_UP);
            if (x || y) return {float(x),float(y)};
            const SDL_FPoint axis{SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX)/32768.f,
                                  SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY)/32768.f};
            if (std::hypot(axis.x,axis.y)>std::max(deadzone,std::hypot(direction.x,direction.y))) direction=axis;
        }
        return direction;
    }
};

struct Element {
    std::string id, tag, text, click, hover, down, up;
    SDL_FRect bounds{};
    std::optional<SDL_Color> background;
    std::string localizationKey;
    cn::TextAlignment alignment=cn::TextAlignment::Automatic;
    bool requiresSave=false;
};

struct Novel {
    std::string id, entry;
    cn::NovelMode mode;
    Json script;
    std::optional<cn::NovelProgram> program;
    SDL_FRect box{14,168,452,89};
    std::optional<cn::UiDocument> ui;
    std::optional<cn::NovelCast> cast;
};

std::vector<Element> rml(std::vector<cn::InterfaceElement> elements) {
    std::vector<Element> result;
    for (auto& item : elements) {
        const auto& b=item.bounds;
        std::optional<SDL_Color> color;
        if (item.background) {
            const auto& rgb=*item.background;
            color=SDL_Color{rgb[0],rgb[1],rgb[2],rgb[3]};
        }
        const bool requiresSave=item.id=="continue-game" || (item.parent && result.at(*item.parent).requiresSave);
        if (item.localizationKey.empty() && item.id=="new-game") item.localizationKey="new_game";
        result.push_back({std::move(item.id),std::move(item.tag),std::move(item.text),std::move(item.click),
                          std::move(item.hover),std::move(item.down),std::move(item.up),{b[0],b[1],b[2],b[3]},color,
                          std::move(item.localizationKey),item.alignment,requiresSave});
    }
    return result;
}

SDL_FRect rectangle(const Json& item, float defaultWidth, float defaultHeight) {
    return {item.value("x",0.f),item.value("y",0.f),item.value("width",defaultWidth),item.value("height",defaultHeight)};
}

double scanlineIntegral(double y,const cn::CrtScanlines& settings) {
    const auto position=y-settings.offset;
    const auto periods=std::floor(position/settings.pitch);
    const auto band=std::clamp(position-periods*settings.pitch,0.,settings.thickness);
    const auto previous=periods*(settings.thickness-settings.softness);
    if (settings.softness==0.) return previous+band;
    const auto leading=std::min(band,settings.softness);
    const auto trailing=std::max(0.,band-(settings.thickness-settings.softness));
    return previous+band-leading+(leading*leading-trailing*trailing)/(2.*settings.softness);
}

struct CameraView {
    int width = 480, height = 270;
    SDL_FPoint camera{240,135};
    bool follow = true;
    std::string cameraTarget;
    SDL_FPoint cameraTargetPosition{};
    cn::LayerMask visibleLayers=cn::allLayers;
    std::optional<cn::CrtScanlines> scanlines;
};

struct ScanlineCache {
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture{nullptr,SDL_DestroyTexture};
    std::optional<std::pair<cn::CrtScanlines,int>> mask;
};

struct ScreenCamera {
    std::string id;
    cn::ScreenViewport viewport;
    int order;
    CameraView view;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture{nullptr,SDL_DestroyTexture};
    ScanlineCache scanlines;
};

struct SceneInstance : CameraView {
    std::string id,name,mapId;
    std::array<int,4> hudSafeArea{};
    SDL_Rect worldViewport(const CameraView& view) const {
        const auto box=cn::insetViewport(view.width,view.height,hudSafeArea);
        return {box[0],box[1],box[2],box[3]};
    }
    SDL_Rect worldViewport() const { return worldViewport(*this); }
    SDL_FPoint player{64,64};
    SDL_Point facing{0,1};
    float walkTime = 0;
    std::optional<cn::GameScreen> gameScreen;
    std::vector<ScreenCamera> screenCameras;
    bool usesViewports() const { return gameScreen && gameScreen->usesViewports(); }
    bool drawWorld=true;
    std::unique_ptr<cn::World2D> world;
    cn::Map2D* map() { return world?&world->map:nullptr; }
    const cn::Map2D* map() const { return world?&world->map:nullptr; }
    cn::CombatWorld* combat() const { return world?world->combat.get():nullptr; }
    std::string playerContainer;
    cn::WorldItems::Items authoredItems;
    std::vector<cn::WorldMagnet> magnets;
    std::optional<cn::CarryDefinition> carry;
    struct Spill { std::string object,container; int layer; };
    std::vector<Spill> spillContainers;
    std::map<std::string,cn::BuildZone,std::less<>> buildZones;
    std::map<std::string,cn::Blueprint,std::less<>> blueprints;
    struct Trigger {
        std::string id, label;
        SDL_FRect bounds;
        std::string legacy;
        std::vector<cn::InteractionAction> actions;
        bool onEnter = false;
        float reach = 20.f;
        std::optional<cn::VariableRef> require;
        Json conditions;
        std::string container;
        bool acceptCarry=false;
        std::variant<std::monostate,cn::ResourceNode,cn::CraftStationPoint,cn::BuildDesk> production;
        int layer=0;
    };
    std::map<std::string,Json,std::less<>> visibility;
    std::map<std::string,std::set<std::string,std::less<>>,std::less<>> stateChoices;
    std::map<std::string,cn::VariableRef,std::less<>> stateVariables;
    Json objectStates=Json::object();
    struct Entity { std::string tag; std::optional<SDL_FPoint> position; float rotation=0.f; };
    std::map<std::string,Entity,std::less<>> entities;
    struct Npc {
        cn::NpcRoutine routine;
        SDL_FPoint position;
        std::vector<SDL_FPoint> route;
        std::size_t next=0;
        const cn::NpcDestination* destination=nullptr;
        float retry=0.f;
    };
    std::map<std::string,Npc,std::less<>> npcs;
    std::map<std::string,cn::PortableProp,std::less<>> portable;
    struct Animation {
        cn::SpriteAnimation data;
        SDL_FPoint anchor;
        int layer;
        std::string clip;
        std::size_t frame=0;
        unsigned ticks=0;
    };
    std::map<std::string,Animation,std::less<>> animations;
    Json variables = Json::object();
    Json combatNodes = Json::array();
    std::set<std::string,std::less<>> objectIds;
    std::vector<std::pair<std::string,std::string>> gameplayScripts;
    std::map<std::string,Json,std::less<>> scriptSettings;
    std::vector<Trigger> triggers;
    struct Pickup { std::string id; SDL_FRect bounds; cn::ItemPickup item; };
    std::vector<Pickup> pickups;
    std::vector<Element> elements;
    std::vector<std::pair<std::string,cn::UiDocument>> ui;
    std::set<std::string,std::less<>> closedCanvases;
    std::vector<Novel> novels;
    struct Emitter {
        cn::AudioSource source;
        SDL_FPoint position;
        bool active = false;
    };
    std::map<std::string, Emitter> audioSources;
    cn::SceneMusic music;
    cn::Weather weather{};
    std::string autoplay, backgroundScene, backgroundSpawn, backgroundMap, combatClearedFlag;
    int clearStars=0;
    bool saveNovel=false;
};

bool hasAnimation(const SceneInstance& level,std::string_view id,std::string_view clip) {
    const auto found=level.animations.find(id);
    return found!=level.animations.end() && found->second.data.clips.contains(clip);
}

bool playAnimation(SceneInstance& level,std::string_view id,std::string_view clip) {
    if (!hasAnimation(level,id,clip)) return false;
    auto& animation=level.animations.find(id)->second;
    animation.clip=clip;
    animation.frame=0;
    animation.ticks=0;
    return true;
}

void moveNpc(SceneInstance& level,const std::string& id,SceneInstance::Npc& npc,SDL_FPoint point) {
    const SDL_FPoint delta{point.x-npc.position.x,point.y-npc.position.y};
    const auto translate=[&](SDL_FRect& bounds) { bounds.x+=delta.x; bounds.y+=delta.y; };
    for (auto& sprite:level.map()->sprites) if (sprite.objectId==id) {
        translate(sprite.bounds);
        sprite.depth+=delta.y;
        if (sprite.cover) translate(*sprite.cover);
    }
    if (const auto shape=level.map()->furniture.find(id);shape!=level.map()->furniture.end())
        shape->second.translate(delta);
    for (auto& trigger:level.triggers) if (trigger.id==id) translate(trigger.bounds);
    for (auto& light:level.map()->lights) if (light.id==id) light.translate(delta);
    if (const auto emitter=level.audioSources.find(id);emitter!=level.audioSources.end()) {
        emitter->second.position.x+=delta.x;
        emitter->second.position.y+=delta.y;
    }
    level.entities.at(id).position=npc.position=point;
}

Json npcPositions(const SceneInstance& level) {
    auto result=Json::object();
    for (const auto& [id,npc]:level.npcs) result[id]={npc.position.x,npc.position.y};
    return result;
}

void restoreNpcPositions(SceneInstance& level,const Json& positions) {
    for (auto& [id,npc]:level.npcs) {
        const auto saved=positions.find(id);
        if (saved==positions.end()) continue;
        const SDL_FPoint point{saved->at(0),saved->at(1)};
        if (std::isfinite(point.x) && std::isfinite(point.y) &&
            cn::canStand(*level.map(),point,npc.routine.footprint)) moveNpc(level,id,npc,point);
    }
}

using MapAddress=std::pair<std::string,std::string>;
using DoorStates=std::map<std::string,bool,std::less<>>;
struct ResourceProgress {
    int hits=0;
    bool depleted=false;
};
using ResourceLedger=std::map<std::string,ResourceProgress,std::less<>>;

Json saveResources(const ResourceLedger& resources) {
    auto data=Json::object();
    for (const auto& [id,resource]:resources)
        data[id]={{"hits",resource.hits},{"depleted",resource.depleted}};
    return data;
}

ResourceLedger readResources(const Json& data) {
    if (!data.is_object()) throw std::runtime_error("Invalid saved Resource Node progress");
    ResourceLedger resources;
    for (const auto& [id,resource]:data.items()) {
        const auto& hits=resource.at("hits");
        if (id.empty() || !hits.is_number_integer() || hits<1 || hits>100000 || !resource.at("depleted").is_boolean())
            throw std::runtime_error("Invalid saved Resource Node: "+id);
        resources.emplace(id,ResourceProgress{hits.get<int>(),resource.at("depleted").get<bool>()});
    }
    return resources;
}

struct MapProgress {
    DoorStates doors;
    Json combat;
    cn::WorldItems worldItems;
    ResourceLedger resources;
    cn::Construction construction;
};
using MapProgressTable=std::map<MapAddress,MapProgress>;

std::string legacyMapOwner(const Project& project,const std::string& sceneId,std::string_view activeMap={}) {
    if (!project.data.at("scenes").contains(sceneId)) return {};
    const auto scene=project.readScene(sceneId);
    if (scene.contains("legacyMapStateOwner")) return scene.at("legacyMapStateOwner").get<std::string>();
    const auto& objects=scene.at("objects");
    if (!activeMap.empty() && cn::findSceneMap(objects,activeMap)) return std::string(activeMap);
    if (const auto* first=cn::findSceneMap(objects)) return first->at("id");
    return {};
}

std::optional<MapAddress> legacyQualifiedMap(std::string_view key) {
    if (!key.starts_with("map:")) return {};
    key.remove_prefix(4);
    const auto separator=key.find(':');
    if (separator==key.npos) return {};
    std::size_t length=0;
    const auto end=key.data()+separator;
    const auto count=std::from_chars(key.data(),end,length);
    key.remove_prefix(separator+1);
    if (count.ec!=std::errc{} || count.ptr!=end || length==0 || length>=key.size()) return {};
    return MapAddress{key.substr(0,length),key.substr(length)};
}

Json combatProgress(const Json& value) {
    if (value.is_null()) return {};
    if (!value.is_object()) throw std::runtime_error("Invalid saved combat progress");
    if (const auto version=value.find("version");version!=value.end() && version->is_number_integer()) {
        if (*version!=1 || !value.at("actors").is_object() || !value.at("spawners").is_object())
            throw std::runtime_error("Invalid saved combat progress");
    }
    return value;
}

bool hasCombatProgress(const Json& combat) {
    if (combat.empty()) return false;
    return combat.value("version",Json{})!=1 || !combat.at("actors").empty() || !combat.at("spawners").empty();
}

Json saveMapProgress(const MapProgressTable& maps) {
    auto scenes=Json::object();
    for (const auto& [address,progress]:maps) {
        const auto& [scene,map]=address;
        if (!progress.doors.empty()) scenes[scene][map]["doors"]=progress.doors;
        if (hasCombatProgress(progress.combat)) scenes[scene][map]["combat"]=progress.combat;
        if (auto items=progress.worldItems.save();!items.is_null()) scenes[scene][map]["worldItems"]=std::move(items);
        if (!progress.resources.empty()) scenes[scene][map]["resources"]=saveResources(progress.resources);
        if (auto sites=progress.construction.save();!sites.is_null()) scenes[scene][map]["construction"]=std::move(sites);
    }
    return {{"version",1},{"scenes",std::move(scenes)}};
}

MapProgressTable readMapProgress(const Project& project,const Json& save,const cn::ContainerCatalog& catalog) {
    MapProgressTable maps;
    if (const auto state=save.find("mapState");state!=save.end()) {
        const auto& version=state->at("version");
        if (!version.is_number_integer() || version!=1) throw std::runtime_error("Unsupported map state version");
        const auto& scenes=state->at("scenes");
        if (!scenes.is_object()) throw std::runtime_error("Invalid saved map state");
        for (const auto& [scene,entries]:scenes.items()) {
            if (scene.empty() || !entries.is_object()) throw std::runtime_error("Invalid saved map state");
            for (const auto& [map,entry]:entries.items()) {
                if (map.empty() || !entry.is_object()) throw std::runtime_error("Invalid saved map state");
                maps.emplace(MapAddress{scene,map},MapProgress{entry.value("doors",DoorStates{}),
                    combatProgress(entry.value("combat",Json{})),
                    cn::WorldItems::restore(entry.value("worldItems",Json{}),catalog),
                    readResources(entry.value("resources",Json::object())),
                    cn::Construction::restore(entry.value("construction",Json{}),catalog)});
            }
        }
        return maps;
    }

    const auto doors=save.value("doors",Json::object());
    const auto combat=save.value("combat",Json::object());
    if (!doors.is_object() || !combat.is_object()) throw std::runtime_error("Invalid legacy map state");
    const auto savedScene=save.at("scene").get<std::string>();
    const auto savedMap=save.value("map",std::string{});
    const auto qualifiedActive="map:"+std::to_string(savedScene.size())+":"+savedScene+savedMap;
    // The old Player wrote a combat entry even on a visited map with no actors.
    const bool activeOwnedBareKey=!savedMap.empty() && combat.contains(savedScene) && !combat.contains(qualifiedActive);
    std::map<std::string,std::string,std::less<>> owners;
    const auto legacyAddress=[&](const std::string& key) {
        const auto qualified=legacyQualifiedMap(key);
        const auto& scenes=project.data.at("scenes");
        if (!scenes.contains(key) && qualified) return *qualified;
        if (qualified && scenes.contains(qualified->first))
            throw std::runtime_error("Ambiguous legacy map state key: "+key);
        auto [owner,inserted]=owners.try_emplace(key);
        if (inserted) owner->second=legacyMapOwner(project,key,activeOwnedBareKey && key==savedScene?
            std::string_view(savedMap):std::string_view{});
        if (owner->second.empty()) throw std::runtime_error("No map owns legacy state for scene: "+key);
        return MapAddress{key,owner->second};
    };
    for (const auto& [key,entry]:doors.items()) {
        auto saved=entry.get<DoorStates>();
        if (saved.empty()) continue;
        auto& current=maps[legacyAddress(key)].doors;
        if (!current.empty() && current!=saved) throw std::runtime_error("Conflicting legacy door state: "+key);
        current=std::move(saved);
    }
    for (const auto& [key,entry]:combat.items()) {
        auto saved=combatProgress(entry);
        if (!hasCombatProgress(saved)) continue;
        auto& current=maps[legacyAddress(key)].combat;
        if (!current.empty() && current!=saved) throw std::runtime_error("Conflicting legacy combat state: "+key);
        current=std::move(saved);
    }
    return maps;
}

SceneInstance load(const Project& project,const std::string& id,const cn::UiSources& overrides,
           const cn::UiSources& novelSources,const cn::ItemCatalog& items,const cn::ContainerCatalog& containers,
           const cn::CraftingCatalog& crafting,
           std::string_view requestedMap={},const Json& objectStates=Json::object(),
           const Json* currentGame=nullptr,const Json* currentLocal=nullptr) {
    const auto layoutFor=[&](const fs::path& file,std::optional<cn::UiRole> role) {
        const auto source=overrides.find(fs::weakly_canonical(file));
        return source==overrides.end()?cn::uiDocument(file,role):cn::uiDocument(file,source->second,role);
    };
    const auto legacyFor=[&](const fs::path& file) {
        const auto source=overrides.find(fs::weakly_canonical(file));
        return source==overrides.end()?cn::interfaceElements(file):cn::interfaceElements(source->second,file);
    };
    SceneInstance level;
    level.id = id;
    auto source = project.readScene(id);
    level.name=source.value("name",id);
    if (source.contains("hudSafeArea")) level.hudSafeArea=cn::hudInsets(source.at("hudSafeArea"));
    level.music = cn::readSceneMusic(source);
    level.weather=cn::readWeather(source);
    level.gameScreen=cn::readGameScreen(source);
    if (level.gameScreen) {
        cn::validateGameScreen(project,source,*level.gameScreen);
        level.drawWorld=false;
    }
    const auto game = cn::variableDefaults(project.data);
    level.variables = cn::variableDefaults(source);
    auto stateLocal=level.variables;
    if (currentLocal) for (const auto& [key,value]:currentLocal->items())
        if (stateLocal.contains(key)) cn::setVariable({cn::VariableRef::Scope::Scene,key},stateLocal,stateLocal,value);
    if (!source.value("enabled",true)) return level;
    level.backgroundScene = source.value("backgroundScene", std::string{});
    level.backgroundSpawn = source.value("backgroundSpawn", std::string{});
    level.backgroundMap=source.value("backgroundMap",std::string{});
    level.saveNovel=source.value("saveNovel",false);
    level.combatClearedFlag=source.value("combatClearedFlag",std::string{});
    level.clearStars=source.value("clearStars",0);
    if (!level.combatClearedFlag.empty() && !game.at(level.combatClearedFlag).is_boolean())
        throw std::runtime_error("Combat clear flag must reference a boolean variable");
    auto& sceneObjects=source.at("objects");
    const auto projectStates=[&](auto& self,Json& nodes)->void {
        for (auto& node:nodes) {
            if (node.contains("states")) {
                const auto object=node.at("id").get<std::string>();
                const auto binding=cn::objectStateVariable(node);
                const auto initial=cn::readInitialObjectState(node,currentGame?currentGame:&game,&stateLocal);
                auto& choices=level.stateChoices[object];
                for (const auto& entry:node.at("states")) choices.insert(entry.at("id").get<std::string>());
                if (binding) level.stateVariables.emplace(object,*binding);
                const auto active=binding?initial:objectStates.value(object,initial);
                node=cn::applyObjectState(node,active);
                level.objectStates[object]=active;
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    projectStates(projectStates,sceneObjects);
    const auto* activeMap=cn::sceneMap(source,requestedMap);
    const auto* activeMechanic=activeMap?cn::topDownMechanic(sceneObjects,activeMap->at("id").get_ref<const std::string&>()):nullptr;
    if (const auto* map=activeMap) {
        level.mapId=map->at("id");
        level.world=std::make_unique<cn::World2D>(cn::loadSceneMap2D(project,sceneObjects,*map));
        if (level.map()->room && !level.map()->room->conflicts.empty()) {
            const auto cell=level.map()->room->conflicts.front().lower;
            throw std::runtime_error("Room wall clearance conflict at "+cn::roomKey(cell)+
                " (requires "+std::to_string(level.map()->room->plan.wallHeight+1)+" empty cells)");
        }
        level.player = level.map()->spawn;
        level.facing = level.map()->playerFacing;
        level.combatNodes = cn::sceneMapChildren(sceneObjects,*map);
    }
    bool hasCamera=false;
    const auto readCamera=[&](const Json& node){
        CameraView view;
        const auto& camera=cn::componentSettings(node,"camera");
        view.width=camera.value("width",480);
        view.height=camera.value("height",270);
        if (view.width<64 || view.height<64 || view.width>4096 || view.height>4096)
            throw std::runtime_error("Camera size is outside 64–4096 px");
        view.follow=cn::cameraFollowsLegacyPlayer(node);
        if (level.map())
            if (const auto* target=cn::cameraFollowTarget(sceneObjects,node)) {
                view.cameraTarget=target->at("id");
                view.cameraTargetPosition=cn::cameraTargetPosition(*level.map(),*target);
            }
        view.visibleLayers=cn::readLayerMask(camera,"cullingMask");
        view.scanlines=cn::readCrtScanlines(node);
        view.camera={node.value("x",view.width/2.f),node.value("y",view.height/2.f)};
        return view;
    };
    const auto setCamera=[&](const Json& node) {
        static_cast<CameraView&>(level)=readCamera(node);
        hasCamera=true;
    };
    const Json* roleCamera=nullptr;
    if (level.gameScreen) {
        for (const auto& layer:level.gameScreen->layers) {
            if (layer.kind!=cn::ScreenLayerKind::Camera) continue;
            const auto* camera=cn::activeScreenCamera(sceneObjects,activeMap,layer.object);
            if (!camera) continue;
            if (!roleCamera) roleCamera=camera;
            if (level.usesViewports()) level.screenCameras.push_back({layer.object,
                layer.viewport.value_or(cn::fullScreenViewport),static_cast<int>(&layer-level.gameScreen->layers.data()),readCamera(*camera)});
        }
        level.drawWorld=roleCamera!=nullptr;
    }
    else if (activeMechanic) roleCamera=cn::mechanicMainCamera(sceneObjects,*activeMechanic,true);
    else if (!activeMap) roleCamera=cn::maplessMechanicCamera(sceneObjects,true);
    if (roleCamera) setCamera(*roleCamera);
    const auto gatherScripts=[&](const auto& self,const Json& nodes,bool active) -> void {
        for (const auto& node : nodes) {
            const auto& id=node.at("id").get_ref<const std::string&>();
            level.objectIds.insert(id);
            const auto type=cn::sceneObjectType(node);
            const bool enabled=active && node.value("enabled",true) && (type!="Map2D" || id==level.mapId) &&
                (type!="TopDownMechanic" || !activeMap || &node==activeMechanic);
            if (const auto script=node.find("script");enabled && script!=node.end() &&
                cn::scriptMode(*script)==cn::ScriptMode::Gameplay && script->value("enabled",true)) {
                const auto asset=script->value("asset",std::string{});
                if (!asset.empty()) {
                    level.gameplayScripts.emplace_back(id,asset);
                    if (const auto settings=script->find("settings");settings!=script->end())
                        level.scriptSettings.emplace(id,*settings);
                }
            }
            if (node.contains("children")) self(self,node.at("children"),enabled);
        }
    };
    gatherScripts(gatherScripts,sceneObjects,true);
    std::set<std::string> novelCanvases;
    const auto findNovelCanvases=[&](auto& self,const Json& nodes)->void {
        for (const auto& node:nodes) {
            if (cn::sceneObjectType(node)=="VisualNovel" && node.contains("viewCanvas"))
                novelCanvases.insert(node.at("viewCanvas").get<std::string>());
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    findNovelCanvases(findNovelCanvases,sceneObjects);
    const auto gather = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes) {
            if (!node.value("enabled",true)) continue;
            const auto type = cn::sceneObjectType(node);
            if (type=="TopDownMechanic" && &node!=activeMechanic) continue;
            if (type=="Map2D" && node.at("id")!=level.mapId) continue;
            const auto position=node.contains("x") && node.contains("y")?
                std::optional{SDL_FPoint{node.at("x"),node.at("y")}}:std::nullopt;
            const auto& id=node.at("id").get_ref<const std::string&>();
            const auto sprite=node.find("sprite");
            const auto rotation=sprite!=node.end() && sprite->is_object()?sprite->value("rotation",0.f):0.f;
            level.entities.emplace(id,SceneInstance::Entity{cn::objectTag(node),position,rotation});
            if (level.map() && node.contains("routine")) {
                auto routine=cn::readNpcRoutine(node);
                for (const auto& entry:routine.schedule)
                    if (!entry.spawn.empty() && !level.map()->spawns.contains(entry.spawn))
                        throw std::runtime_error(id+" references unknown NPC spawn "+entry.spawn);
                const auto bounds=rectangle(node,16,16);
                SDL_FPoint feet{bounds.x+bounds.w*.5f,bounds.y+bounds.h};
                if (const auto geometry=level.map()->furniture.find(id);geometry!=level.map()->furniture.end())
                    feet=geometry->second.feet();
                level.npcs.emplace(id,SceneInstance::Npc{std::move(routine),feet});
                level.entities.at(id).position=feet;
            }
            if (level.map() && node.contains("animation")) {
                auto definition=cn::readSpriteAnimation(project,node);
                const auto bounds=rectangle(node,16,16);
                const auto initial=definition.initial;
                level.animations.emplace(id,SceneInstance::Animation{std::move(definition),
                    {bounds.x+bounds.w*.5f,bounds.y+bounds.h},cn::objectLayer(node),initial});
            }
            if (level.map() && node.contains("portable")) {
                if (!level.map()->props.contains(id)) throw std::runtime_error("Missing floor footprint for "+id);
                level.portable.emplace(id,cn::readPortableProp(node));
            }
            if (node.contains("visibility")) level.visibility.emplace(node.at("id"),node.at("visibility"));
            const auto asset = node.value("asset",std::string{});
            if (!level.gameScreen && !activeMechanic && !roleCamera && cn::hasCameraComponent(node)) setCamera(node);
            const auto* screenLayer=level.gameScreen?level.gameScreen->canvas(id):nullptr;
            if (type == "Interface" && !asset.empty() && (!level.gameScreen || screenLayer)) {
                const auto file=project.asset(asset);
                auto layout=file.extension()==".ui"?std::optional{layoutFor(file,std::nullopt)}:std::nullopt;
                if (layout && layout->version==2) {
                    if (layout->role==cn::UiRole::Rpg && !node.contains("novelView") &&
                        !novelCanvases.contains(node.at("id").get<std::string>())) {
                        cn::applyCanvasSettings(*layout,node.value("canvas",Json::object()));
                        if (screenLayer) layout->order=static_cast<int>(screenLayer-level.gameScreen->layers.data());
                        level.ui.emplace_back(node.at("id"),std::move(*layout));
                        if (!node.value("canvas",Json::object()).value("openOnStart",true))
                            level.closedCanvases.insert(node.at("id").get<std::string>());
                    }
                }
                else {
                    auto elements=rml(layout?cn::interfaceElements(layout->source,file):legacyFor(file));
                    for (auto& element : elements) {
                        if (element.id == "game-title") element.text = project.name();
                        level.elements.push_back(std::move(element));
                    }
                }
            } else if (type == "VisualNovel" && !asset.empty()) {
                if (node.value("packageComponent",std::string{})==cn::visualNovelPackage.component)
                    cn::requireAssetComponent(project,cn::visualNovelPackage);
                const auto* canvas=cn::novelViewCanvas(sceneObjects,node);
                if (canvas && !canvas->value("enabled",true)) continue;
                const auto mode=node.value("mode",std::string{"modal"});
                Novel novel{node.at("id"),node.value("entry",std::string{}),cn::novelMode(mode)};
                const auto path=project.asset(asset);
                const auto draft=novelSources.find(fs::weakly_canonical(path));
                const auto script=draft==novelSources.end()?cn::readText(path):draft->second;
                const auto layout = canvas?canvas->at("asset").get<std::string>():node.value("layout",std::string{});
                if (cn::isTextNovel(script)) {
                    novel.program=cn::compileProjectNovel(script,path,project.data);
                    if (layout.empty()) novel.ui=cn::defaultNovelView(path);
                    else {
                        const auto file=project.asset(layout);
                        const auto draft=overrides.find(fs::weakly_canonical(file));
                        novel.ui=cn::textNovelView(file,draft==overrides.end()?nullptr:&draft->second);
                    }
                    if (canvas) {
                        cn::applyCanvasSettings(*novel.ui,canvas->value("canvas",Json::object()));
                        if (canvas->contains("novelView")) novel.cast=cn::readNovelView(project,*canvas);
                    }
                    if (!novel.cast && project.data.contains("novelCharacters"))
                        novel.cast=cn::readProjectNovelCast(project);
                    novel.ui->modal=novel.mode!=cn::NovelMode::Overlay;
                } else {
                    if (canvas) throw std::runtime_error("A scene Canvas requires a text novel");
                    novel.script=Json::parse(script);
                }
                if (!novel.program && !layout.empty()) {
                    const auto file=project.asset(layout);
                    const auto role=cn::novelUiRole(mode);
                    auto document=file.extension()==".ui"?std::optional{layoutFor(file,role)}:std::nullopt;
                    if (document && document->version==2) novel.ui=std::move(*document);
                    else {
                        auto elements=rml(document?cn::interfaceElements(document->source,file):legacyFor(file));
                        if (!elements.empty()) novel.box=elements.front().bounds;
                    }
                }
                if (node.value("autoplay",false)) level.autoplay = novel.id;
                level.novels.push_back(std::move(novel));
            }
            if (const auto audio = cn::readAudioSource(node)) {
                const auto objectId = node.at("id").get<std::string>();
                if (!audio->asset.empty() && !fs::is_regular_file(project.asset(audio->asset)))
                    throw std::runtime_error("Missing Audio Source asset: " + audio->asset);
                if (audio->enabledWhen && !cn::variable(*audio->enabledWhen, game, level.variables).is_boolean())
                    throw std::runtime_error("Audio Source condition requires a boolean variable: " + objectId);
                level.audioSources.emplace(objectId, SceneInstance::Emitter{*audio,{node.value("x",0.f),node.value("y",0.f)}});
            }
            if (level.map() && node.contains("itemPickup")) {
                auto item=cn::readItemPickup(node,items);
                const auto id=node.at("id").get<std::string>();
                auto bounds=rectangle(node,16,16);
                if (const auto shape=level.map()->furniture.find(id);shape!=level.map()->furniture.end())
                    bounds=shape->second.artwork;
                if (item.enabled && !item.item.empty()) level.pickups.push_back({id,bounds,std::move(item)});
            }
            if (level.map() && position) {
                if (node.contains("itemWorld"))
                    level.authoredItems.emplace(id,cn::WorldItem{cn::readWorldItem(node,containers),*position,{},cn::objectLayer(node)});
                if (node.contains("inventoryMagnet"))
                    level.magnets.push_back({id,cn::readInventoryMagnet(level.id,node),*position});
                if (node.contains("container") && node.at("container").value("dropOnDefeat",false))
                    level.spillContainers.push_back({id,cn::objectContainerId(level.id,node),cn::objectLayer(node)});
            }
            if (level.map() && level.map()->playerObjectId==id && node.contains("carry")) level.carry=cn::readCarry(node);
            if (level.map() && level.map()->playerObjectId==id && node.contains("container")) {
                cn::requireContainerWorldPackage(project);
                level.playerContainer=cn::objectContainerId(level.id,node);
            }
            if (level.map() && (node.contains("buildZone") || node.contains("buildDesk")))
                cn::requireConstructionPackage(project);
            if (level.map() && node.contains("buildZone")) {
                auto zone=cn::readBuildZone(node,containers);
                for (const auto& file:zone.blueprints) {
                    if (!level.blueprints.contains(file))
                        level.blueprints.emplace(file,cn::readBlueprint(project,file,containers,crafting));
                    cn::validateZoneBlueprint(zone,level.blueprints.at(file));
                }
                level.buildZones.emplace(id,std::move(zone));
            }
            if (level.map() && (node.contains("containerWorld") || node.contains("resourceNode") || node.contains("craftStation") || node.contains("buildDesk"))) {
                SceneInstance::Trigger point{id,node.value("label",node.value("editorName",node.value("name",id))),
                    cn::mapInteractionBounds(*level.map(),node),{}, {},false,20.f,{},
                    node.value("when",Json::object())};
                if (node.contains("require")) {
                    point.require=cn::readVariableRef(node.at("require"));
                    if (!cn::variable(*point.require,game,level.variables).is_boolean())
                        throw std::runtime_error("Production or storage condition requires a boolean variable");
                }
                if (node.contains("resourceNode")) {
                    auto resource=cn::readResourceNode(node,containers,game);
                    point.reach=resource.reach;
                    point.layer=cn::objectLayer(node);
                    point.production=std::move(resource);
                } else if (node.contains("craftStation")) {
                    auto station=cn::readCraftStationPoint(node,crafting);
                    point.reach=station.reach;
                    point.production=std::move(station);
                } else if (node.contains("buildDesk")) {
                    auto desk=cn::readBuildDesk(node);
                    point.reach=desk.reach;
                    point.production=std::move(desk);
                } else {
                    cn::requireContainerWorldPackage(project);
                    point.container=cn::worldContainerTarget(level.id,node);
                    point.reach=cn::worldContainerReach(node);
                    point.acceptCarry=node.at("containerWorld").value("acceptCarry",false);
                }
                level.triggers.push_back(std::move(point));
            }
            if (type == "Trigger" || node.contains("on_interaction") || node.contains("on_enter")) {
                auto legacy = node.value("action", std::string{});
                const auto novel = node.value("novel", std::string{});
                if (legacy.empty() && !novel.empty()) legacy = "start_novel " + novel;
                const bool onEnter = node.contains("on_enter");
                const auto actions = cn::readInteraction(project, node, game, level.variables,
                                                         onEnter ? "on_enter" : "on_interaction");
                if (!actions.empty() || !legacy.empty()) {
                    const auto region=level.map()?cn::mapInteractionBounds(*level.map(),node):rectangle(node,16,16);
                    std::optional<cn::VariableRef> require;
                    if (node.contains("require")) {
                        require = cn::readVariableRef(node.at("require"));
                        if (!cn::variable(*require, game, level.variables).is_boolean())
                            throw std::runtime_error("Trigger condition must reference a boolean variable");
                    }
                    level.triggers.push_back({node.at("id"), node.value("label", node.value("name", std::string{})), region, std::move(legacy), actions, onEnter,
                                              std::max(0.f, node.value("reach", 20.f)), std::move(require),
                                              node.value("when",Json::object())});
                }
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    gather(gather,source.at("objects"));
    std::ranges::sort(level.magnets,{},&cn::WorldMagnet::id);
    if (!level.gameScreen && !activeMap && !hasCamera)
        if (const auto* camera=cn::maplessMechanicCamera(sceneObjects)) setCamera(*camera);
    if (level.map()) for (const auto& light : level.map()->lights) {
        if (light.enabledWhen && !cn::variable(*light.enabledWhen, game, level.variables).is_boolean())
            throw std::runtime_error("Light condition requires a boolean variable: " + light.id);
    }
    if (level.map()) for (const auto& door : level.map()->doors) {
        if (door.openWhen && !cn::variable(*door.openWhen, game, level.variables).is_boolean())
            throw std::runtime_error("Door condition requires a boolean variable: " + door.id);
    }
    for (const auto& trigger : level.triggers) for (const auto& action : trigger.actions) {
        using Kind = cn::InteractionAction::Kind;
        const auto missing = action.kind == Kind::StartNovel ? std::none_of(level.novels.begin(), level.novels.end(),
                               [&](const auto& novel) { return novel.id == action.target; })
                           : action.kind == Kind::ToggleLight ? !level.map() || std::none_of(level.map()->lights.begin(), level.map()->lights.end(),
                               [&](const auto& light) { return light.id == action.target; })
                           : action.kind == Kind::ScriptEvent ? std::ranges::none_of(level.gameplayScripts,
                               [&](const auto& entry) { return entry.first==action.target; })
                           : action.kind == Kind::OpenUi || action.kind == Kind::CloseUi || action.kind == Kind::ToggleUi ?
                               std::ranges::none_of(level.ui,[&](const auto& layer){ return layer.first==action.target; })
                           : action.kind == Kind::SetState ? !level.stateChoices.contains(action.target) ||
                               !level.stateChoices.at(action.target).contains(action.value.get_ref<const std::string&>())
                           : false;
        if (missing) throw std::runtime_error("Unknown interaction target " + action.target + " on " + trigger.id);
        if (action.kind == Kind::PlayAudio || action.kind == Kind::StopAudio || action.kind == Kind::SetAudioEnabled) {
            const auto emitter = level.audioSources.find(action.target);
            if (emitter == level.audioSources.end() || (action.kind == Kind::PlayAudio && emitter->second.source.asset.empty()))
                throw std::runtime_error("Missing Audio Source for " + action.target + " on " + trigger.id);
        }
    }
    return level;
}

bool usesBundledManifest(const fs::path& manifest) {
    const auto* path=SDL_GetBasePath();
    if (!path) return false;
    const fs::path base(path);
    std::error_code error;
    return fs::equivalent(manifest,base/"project.cnproj",error) ||
        fs::equivalent(manifest,base/"../Resources/project.cnproj",error);
}

std::string buildProfileId(const Project& project) {
    const auto profile=project.data.find("buildProfile");
    if (profile==project.data.end() || !profile->is_object()) return {};
    const auto id=profile->find("id");
    if (id==profile->end() || !id->is_string()) return {};
    const auto& text=id->get_ref<const std::string&>();
    if (text.size()!=36) return {};
    for (std::size_t i=0;i<text.size();++i) {
        const char c=text[i];
        if (i==8 || i==13 || i==18 || i==23) {
            if (c!='-') return {};
        } else if (!(c>='a' && c<='f') && !(c>='0' && c<='9')) return {};
    }
    return text;
}

fs::path defaultPlayerProfile(const Project& project,const std::string& gameId) {
    const auto profile=buildProfileId(project);
    const auto scoped=[&](fs::path base) { return profile.empty()?base:base/"BuildProfiles"/profile; };
    const char* organization="C-Novels";
    std::string application=gameId;
    if (application.empty()) {
        if (!usesBundledManifest(project.manifest))
            return scoped(project.root()/".cnovels/PlayerProfile"/project.manifest.filename());

        // Distinguish installed copies without writing into the package or changing save IDs.
        std::uint64_t hash=14695981039346656037ull;
        for (const auto byte:project.manifest.generic_u8string())
            hash=(hash^static_cast<unsigned char>(byte))*1099511628211ull;
        organization="C-Novels Legacy";
        application=std::to_string(hash);
    }

    const std::unique_ptr<char, decltype(&SDL_free)> directory(SDL_GetPrefPath(organization,application.c_str()), SDL_free);
    if (directory) return scoped(directory.get());
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot open game profile storage: %s",SDL_GetError());
    return {};
}


struct GameSession {
    GameSession(const Project& project,const cn::ContainerCatalog& containerCatalog,
                const cn::CraftingCatalog& craftingCatalog,const cn::QuestCatalog& questCatalog)
        :containers(containerCatalog),clock(project.data),crafting(craftingCatalog),quests(questCatalog) {}

    Json gameVariables=Json::object();
    std::map<std::string,Json> sceneVariables;
    MapProgressTable mapProgress;
    Json mapProps=Json::object();
    Json scriptState=Json::object();
    Json objectStates=Json::object();
    Json npcProgress=Json::object();
    int health=5;
    cn::ItemContainers containers;
    cn::GameClock clock;
    cn::Crafting crafting;
    cn::QuestBook quests;
    cn::Inventory inventory;
};

class Game {
public:
    Game(Project project, const InputArgs& options, Commands commands,UiSetup setupUi)
        : project_(std::move(project)), commands_(std::move(commands)), setupUi_(std::move(setupUi)),
          diagnosticsOutput_(options.diagnosticsOutput), window_(nullptr,SDL_DestroyWindow), renderer_(nullptr,SDL_DestroyRenderer),
          font_(nullptr,TTF_CloseFont), heading_(nullptr,TTF_CloseFont) {
        if (!diagnosticsOutput_.empty()) cn::writeJson(diagnosticsOutput_,diagnostics_);
        simulationSeed_=options.seed;
        debugEnabled_=options.debugConsole;
        const bool normalLaunch=!options.frames && options.screenshot.empty();
        if (options.embeddedPreview && options.preview.empty())
            throw std::runtime_error("--embedded-preview requires a Studio preview session");
        if (options.embeddedPreview) {
            previewHost_.emplace(options.preview);
            previewSurface_.reset(SDL_CreateSurface(options.width,options.height,SDL_PIXELFORMAT_XRGB8888));
            if (!previewSurface_) throw std::runtime_error(SDL_GetError());
            renderer_.reset(SDL_CreateSoftwareRenderer(previewSurface_.get()));
        } else {
            const auto flags=SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                (options.frames || !options.screenshot.empty()?SDL_WINDOW_HIDDEN:0);
            const auto application=project_.applicationSettings();
            const auto title=application.displayName.empty()?project_.name():application.displayName;
            window_.reset(SDL_CreateWindow(title.c_str(),options.width,options.height,flags));
            if (!window_) throw std::runtime_error(SDL_GetError());
            if (normalLaunch && !application.icon.empty()) {
                try {
                    auto icon=cn::readApplicationIcon(project_.applicationIconPath(application.icon));
                    const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
                        SDL_CreateSurfaceFrom(icon.size,icon.size,SDL_PIXELFORMAT_RGBA32,icon.rgba.data(),icon.size*4),
                        SDL_DestroySurface);
                    if (surface) SDL_SetWindowIcon(window_.get(),surface.get());
                } catch (const std::exception& error) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot set the application icon: %s",error.what());
                }
            }
            renderer_.reset(SDL_CreateRenderer(window_.get(),nullptr));
        }
        if (!renderer_) throw std::runtime_error(SDL_GetError());
        SDL_SetRenderDrawBlendMode(renderer_.get(),SDL_BLENDMODE_BLEND);
        auto fontPath=options.font.empty() ? project_.asset("Assets/Fonts/Montserrat-Regular.ttf") : options.font;
        if (options.font.empty() && !fs::is_regular_file(fontPath)) fontPath=cn::bundledUiFonts()/"NotoSans.ttf";
        font_.reset(TTF_OpenFont(fontPath.string().c_str(),13));
        heading_.reset(TTF_OpenFont(fontPath.string().c_str(),28));
        if (!font_ || !heading_) throw std::runtime_error(SDL_GetError());
        if (normalLaunch && options.preview.empty() && project_.showEngineLogo() &&
            !cn::playStartupSplash(renderer_.get(),heading_.get())) {
            startupAborted_=true;
            return;
        }
        if (normalLaunch && options.preview.empty() && options.saveFile.empty() && !debugEnabled_)
            steam_.start(project_.data);
        playerInput_.configure(project_.data);
        int controllers=0;
        const std::unique_ptr<SDL_JoystickID,decltype(&SDL_free)> detected(SDL_GetGamepads(&controllers),SDL_free);
        if (detected) for (int i=0;i<controllers;++i) playerInput_.add(detected.get()[i]);
        defaultLanguage_=project_.language();
        language_ = options.language.empty() ? defaultLanguage_ : options.language;
        strings_=cn::uiTranslations(project_.root(),language_,defaultLanguage_);
        novelStyles_=cn::novelTextStyles(project_.data);
        audio_.setBusGains(cn::readAudioBusGains(project_.data));
        audio_.setMusicDucking(cn::readMusicDucking(project_.data));
        saveFile_ = options.saveFile;
        gameId_=project_.data.value("packageName",std::string{});
        const bool automaticSave=saveFile_.empty() && normalLaunch && project_.data.value("saveGame",false);
        session_.gameVariables = cn::variableDefaults(project_.data);
        novelProfile_=cn::novelProfileDefaults(project_.data);
        items_=cn::readItemCatalog(project_);
        const auto pauseMenu=project_.data.value("pauseMenu",std::string{});
        if (!pauseMenu.empty()) pauseLayout_=project_.asset(pauseMenu);
        const auto saveMenu=project_.data.value("saveMenu",std::string{});
        if (!saveMenu.empty()) saveLayout_=project_.asset(saveMenu);
        const auto settingsMenu=project_.data.value("settingsMenu",std::string{});
        if (!settingsMenu.empty()) settingsLayout_=project_.asset(settingsMenu);
        const auto historyMenu=project_.data.value("historyMenu",std::string{});
        if (!historyMenu.empty()) historyLayout_=project_.asset(historyMenu);
        const auto endingsMenu=project_.data.value("endingsMenu",std::string{});
        if (!endingsMenu.empty()) endingsLayout_=project_.asset(endingsMenu);
        endingTitles_=cn::novelEndings(project_.data);
        const bool usesProfile=!saveLayout_.empty() || !settingsLayout_.empty() || !historyLayout_.empty() ||
                               !novelProfile_.empty() || !endingTitles_.empty() || project_.data.value("trackNovelRoutes",false);
        fs::path playerProfile;
        if (normalLaunch && options.saveFile.empty() && options.preview.empty() && (automaticSave || usesProfile))
            playerProfile=defaultPlayerProfile(project_,gameId_);
        if (automaticSave) {
            if (!options.preview.empty()) saveFile_=options.preview/"save.json";
            else if (!playerProfile.empty()) saveFile_=playerProfile/"save.json";
        }
        if (usesProfile && options.novelRoute.is_null()) {
            if (!options.saveFile.empty()) {
                profile_=options.saveFile;
                profile_+=".profile";
            } else if (!options.preview.empty()) profile_=options.playtestProfile.empty()?
                project_.root()/".cnovels/PlaytestProfile":options.playtestProfile;
            else profile_=std::move(playerProfile);
            readSettings();
            readNovelProgress();
            readNovelProfile();
            readNovelEndings();
            readNovelRoutes();
        }
        persistNovelProgress_=options.screenshot.empty() && !options.novelLine && options.novelEntry.empty();
        persistNovelProfile_=options.preview.empty() && persistNovelProgress_;
        if (!options.novelRoute.is_null()) {
            const auto variables=options.novelRoute.value("variables",Json::object());
            const auto merge=[&](Json defaults,const char* scope) {
                const auto overrides=variables.value(scope,Json::object());
                if (!overrides.is_object()) throw std::runtime_error("Invalid novel route variables: "+std::string(scope));
                for (const auto& [key,value]:overrides.items()) {
                    if (!defaults.contains(key)) throw std::runtime_error("Unknown novel route variable: "+std::string(scope)+"."+key);
                    cn::setVariable({cn::VariableRef::Scope::Game,key},defaults,defaults,value);
                }
                return defaults;
            };
            session_.gameVariables=merge(cn::variableDefaults(project_.data),"game");
            session_.sceneVariables[options.scene]=merge(cn::variableDefaults(project_.readScene(options.scene)),"scene");
            novelProfile_=merge(novelProfile_,"profile");
            saveFile_.clear();
            persistNovelProgress_=persistNovelProfile_=false;
        }
        if (!options.preview.empty() && fs::is_regular_file(options.preview/"ui-sources.json")) {
            const auto snapshots=cn::readJson(options.preview/"ui-sources.json");
            for (const auto& [id,source] : snapshots.items()) {
                const auto file=project_.asset(id);
                if (file.extension()==".ui" || file.extension()==".rml" || file.extension()==".rcss")
                    uiOverrides_.emplace(fs::weakly_canonical(file),source.get<std::string>());
            }
        }
        if (!options.preview.empty() && fs::is_regular_file(options.preview/"scripts.json")) {
            const auto snapshots=cn::readJson(options.preview/"scripts.json");
            for (const auto& [id,source] : snapshots.items()) {
                const auto file=project_.asset(id);
                if (file.extension()==".lua") scriptSources_.emplace(fs::weakly_canonical(file),source.get<std::string>());
            }
        }
        if (!options.preview.empty() && fs::is_regular_file(options.preview/"novel-sources.json")) {
            const auto snapshots=cn::readJson(options.preview/"novel-sources.json");
            for (const auto& [id,source] : snapshots.items()) {
                const auto file=project_.asset(id);
                if (file.extension()==".novel") novelSources_.emplace(fs::weakly_canonical(file),source.get<std::string>());
            }
        }
        if (!options.novelEntry.empty() && options.novel.empty()) throw std::runtime_error("--novel-entry requires --novel");
        if (options.novelLine && (options.novel.empty() || options.preview.empty()))
            throw std::runtime_error("--novel-line requires --novel and --preview");
        open(options.scene.empty() ? project_.startupScene() : options.scene,options.spawn,true,options.map,options.novel.empty());
        if (!options.action.empty()) {
            const auto button = std::find_if(level_.elements.begin(),level_.elements.end(),
                                              [&](const auto& item){ return item.id == options.action; });
            if (options.canvas.empty() && button!=level_.elements.end() && !hasModalInterface()) action(button->click);
            else {
                if (!drawUi()) throw std::runtime_error("Button not found: " + options.action);
                restoreWorldPresentation();
                if (!ui_->activate(options.action,options.canvas.empty()?std::string{}:"hud:"+options.canvas))
                    throw std::runtime_error("Button not found or blocked by a modal Canvas: " + options.action);
                runUiActions();
            }
        }
        if (!options.novel.empty()) {
            if (!showNovel(options.novel,options.novelEntry,options.novelLine,!options.screenshot.empty()))
                throw std::runtime_error("Novel not found in the selected scene: " + options.novel);
        }
        for (int i = 0; i < options.advance; ++i) nextLine();
        for (const auto& direction : options.movement) replayMovement(direction);
        for (const auto& id : options.interactions) {
            if (!interact(id)) throw std::runtime_error("Object unavailable or out of reach: " + id);
        }
        for (const auto& input : options.input) {
            if (input=="advance") nextLine();
            else if (input=="advance-line") {
                if (!textNovel_ || textNovel_->frame().wait!=cn::NovelFrame::Wait::Line)
                    throw std::runtime_error("Novel route expected a line before advancing");
                nextLine(true);
            } else if (input.starts_with("choose-id:")) {
                if (!textNovel_) throw std::runtime_error("Novel route expected a choice");
                const auto& ids=textNovel_->frame().choiceIds;
                const auto choice=std::ranges::find(ids,input.substr(10));
                if (choice==ids.end() || !choose(static_cast<std::size_t>(choice-ids.begin())))
                    throw std::runtime_error("Unavailable novel choice ID: "+input.substr(10));
            } else if (input.starts_with("answer:") || input=="cancel-answer") {
                if (!textNovel_ || textNovel_->frame().wait!=cn::NovelFrame::Wait::Input)
                    throw std::runtime_error("Novel route expected a text answer");
                if (input.starts_with("answer:") && input.size()>4103) throw std::runtime_error("Novel route answer is too long");
                submitNovelInput(input=="cancel-answer"?std::nullopt:std::optional{input.substr(7)});
            }
            else if (input.starts_with("interact:")) {
                if (!interact(input.substr(9))) throw std::runtime_error("Object unavailable or out of reach: " + input.substr(9));
            } else if (input.starts_with("move:")) replayMovement(movementOffset(input.substr(5)));
            else if (input.starts_with("choose:")) {
                const auto option=std::stoi(input.substr(7));
                if (option<1 || !choose(static_cast<std::size_t>(option-1)))
                    throw std::runtime_error("Unavailable dialogue choice: " + input);
            } else if (input.starts_with("text:")) {
                if (!textNovel_ || textNovel_->frame().wait!=cn::NovelFrame::Wait::Input || !drawUi())
                    throw std::runtime_error("No active text input");
                restoreWorldPresentation();
                SDL_Event event{};
                event.type=SDL_EVENT_TEXT_INPUT;
                event.text.text=input.c_str()+5;
                handle(event);
            } else if (input.starts_with("key:")) {
                const auto scancode=SDL_GetScancodeFromName(input.c_str()+4);
                if (scancode==SDL_SCANCODE_UNKNOWN) throw std::runtime_error("Unknown key: "+input.substr(4));
                if (drawUi()) restoreWorldPresentation();
                SDL_Event event{};
                event.type=SDL_EVENT_KEY_DOWN;
                event.key.scancode=scancode;
                handle(event);
                event.type=SDL_EVENT_KEY_UP;
                handle(event);
            } else if (input.starts_with("activate:")) {
                if (drawUi()) restoreWorldPresentation();
                if (!ui_ || !ui_->activate(input.substr(9)))
                    throw std::runtime_error("Canvas button not found or blocked: "+input.substr(9));
                runUiActions();
            } else if (input=="strike") strikeRequested_=true;
            else if (input.starts_with("pad:")) {
                const auto button=SDL_GetGamepadButtonFromString(input.c_str()+4);
                if (button==SDL_GAMEPAD_BUTTON_INVALID) throw std::runtime_error("Unknown gamepad input: "+input);
                gamepadButton(button,true);
                gamepadButton(button,false);
            }
            else if (input.starts_with("debug:") && debugEnabled_) debugCommand(input.substr(6));
            else throw std::runtime_error("Unknown input: " + input);
        }
        if (!options.novelRoute.is_null()) {
            const auto& route=options.novelRoute;
            if (route.contains("expectScene") && route.at("expectScene")!=level_.id)
                throw std::runtime_error("Novel route reached unexpected scene: "+level_.id);
            if (route.contains("expectLine")) {
                const auto expected=route.at("expectLine").get<std::string>();
                if (!textNovel_ || textNovel_->frame().textKey!=expected)
                    throw std::runtime_error("Novel route did not reach line ID: "+expected);
            }
        }
    }

    int run(const InputArgs& opts) {
        if (startupAborted_) return 0;
        auto last = SDL_GetTicks();
        std::error_code manifestError;
        auto audioSettingsFile=project_.manifest;
        auto audioSettingsStamp=fs::last_write_time(audioSettingsFile,manifestError);
        std::uint64_t nextControlCheck = 0;
        std::uint64_t frameSerial=0;
        fs::path profilePath;
        cn::ProfileTimer::Clock::time_point profileEnd;
        Json profileInfo;
        std::vector<cn::FrameProfile> profileFrames;
        const auto startProfile=[&](fs::path path) {
            profilePath=std::move(path);
            profileFrames.clear();
            profileFrames.reserve(cn::frameCaptureSeconds*90);
            int width=opts.width,height=opts.height;
            SDL_GetRenderOutputSize(renderer_.get(),&width,&height);
            const auto* rendererName=SDL_GetRendererName(renderer_.get());
            profileInfo={{"schema",1},{"source",previewHost_?"game-view":"player"},
                         {"scene",level_.id},{"renderer",rendererName?rendererName:""},
                         {"width",width},{"height",height}};
            profileEnd=cn::ProfileTimer::Clock::now()+std::chrono::seconds(cn::frameCaptureSeconds);
        };
        const auto saveProfile=[&] {
            if (previewHost_) previewHost_->mergeFrameProfile(profileFrames);
            auto frames=Json::array();
            for (const auto& item:profileFrames) {
                frames.push_back({{"frame",item.frame},{"totalMs",item.totalMs},{"updateMs",item.updateMs},
                    {"worldMs",item.worldMs},{"lightingMs",item.lightingMs},{"lightSetupMs",item.lightSetupMs},
                    {"lightDrawMs",item.lightDrawMs},{"lightCompositeMs",item.lightCompositeMs},
                    {"lights",item.lights},{"occluders",item.occluders},{"legacyUiMs",item.legacyUiMs},
                    {"rmlUiMs",item.rmlUiMs},{"rmlLayoutMs",item.rmlLayoutMs},{"rmlRenderMs",item.rmlRenderMs},
                    {"presentMs",item.presentMs},{"delayMs",item.delayMs},
                    {"readbackMs",item.readbackMs},{"encodeMs",item.encodeMs},{"writeMs",item.writeMs},
                    {"previewBytes",item.previewBytes}});
            }
            profileInfo["frames"]=std::move(frames);
            cn::writeJson(profilePath,profileInfo);
            profilePath.clear();
        };
        if (!opts.profileOutput.empty()) startProfile(opts.profileOutput);
        int frame = 0;
        while (!quit_) {
            const auto frameStarted=SDL_GetTicksNS();
            const auto now = SDL_GetTicks();
            const auto wasPaused = paused_;
            if (!opts.preview.empty() && now >= nextControlCheck) {
                nextControlCheck = now + 30;
                std::ifstream input(opts.preview / "control");
                std::string command;
                input >> command;
                if (command == "stop") break;
                if (command == "pause" || command == "resume") setPaused(command == "pause");
                if (previewHost_ && profilePath.empty()) {
                    const auto requestPath=opts.preview/"profile-request";
                    std::uint64_t request=0;
                    if (std::ifstream requestFile{requestPath};requestFile>>request) {
                        requestFile.close();
                        std::error_code error;
                        if (fs::remove(requestPath,error))
                            startProfile(opts.preview/("profile-"+std::to_string(request)+".json"));
                    }
                }
                auto file=opts.preview/"audio-buses.json";
                if (!fs::is_regular_file(file,manifestError)) file=project_.manifest;
                const auto stamp=fs::last_write_time(file,manifestError);
                if (!manifestError && (file!=audioSettingsFile || stamp!=audioSettingsStamp)) {
                    audioSettingsFile=std::move(file);
                    audioSettingsStamp=stamp;
                    try {
                        const auto settings=cn::readJson(audioSettingsFile);
                        const auto gains=cn::readAudioBusGains(settings);
                        const auto ducking=cn::readMusicDucking(settings);
                        audio_.setBusGains(gains);
                        audio_.setMusicDucking(ducking);
                    } catch (const std::exception& error) {
                        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot update preview audio buses: %s", error.what());
                    }
                }
            }
            cn::FrameProfile sample;
            sample.frame=++frameSerial;
            if (previewHost_ && frameSerial%6==0) reloadPreviewStyles(opts.preview);
            auto* profile=profilePath.empty()?nullptr:&sample;
            cn::ProfileTimer frameTimer(profile?&sample.totalMs:nullptr);
            cn::ProfileTimer updateTimer(profile?&sample.updateMs:nullptr);
            if (previewHost_) previewHost_->read(paused_,[this](const SDL_Event& event){ handle(event); });
            SDL_Event event;
            while (SDL_PollEvent(&event))
                if (!paused_ || event.type == SDL_EVENT_QUIT) handle(event);
            if (!paused_ && !wasPaused) {
                std::optional<unsigned> ticks;
                if (opts.ticks) {
                    const auto total=std::int64_t(*opts.ticks);
                    ticks=static_cast<unsigned>((total*(frame+1))/opts.frames-(total*frame)/opts.frames);
                }
                update(std::clamp(static_cast<float>(now-last) / 1000.f,0.f,.04f),ticks);
            }
            last = now;
            steam_.update(session_.gameVariables);
            updateTimer.stop();
            draw(profile);
            cn::ProfileTimer uiTimer(profile?&sample.rmlUiMs:nullptr);
            const auto drewUi=drawUi(profile);
            uiTimer.stop();
            if (!level_.gameScreen) drawScanlines(level_,scanlines_,drewUi);
            if (debugOpen_) drawDebugConsole();
            if (previewHost_ && frameSerial%3==0) inspectPreviewUi(opts.preview,frameSerial);
            if (!opts.screenshot.empty() && (!opts.frames || frame+1>=opts.frames)) {
                std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
                    SDL_RenderReadPixels(renderer_.get(),nullptr),SDL_DestroySurface);
                if (!image || !SDL_SaveBMP(image.get(),opts.screenshot.string().c_str()))
                    throw std::runtime_error(SDL_GetError());
            }
            if (previewHost_ && opts.screenshot.empty()) {
                if (!paused_) previewHost_->draw(renderer_.get(),now,profile);
                previewHost_->flushFrames();
            }
            cn::ProfileTimer presentTimer(profile?&sample.presentMs:nullptr);
            SDL_RenderPresent(renderer_.get());
            presentTimer.stop();
            if (drewUi) restoreWorldPresentation();
            const auto statePeriod=previewHost_ && level_.combat()?5:15;
            if (!opts.stateFile.empty() && (paused_ != wasPaused || (!paused_ && frame%statePeriod==0) ||
                                            opts.frames || !opts.screenshot.empty())) {
                auto doors = Json::object();
                if (level_.map()) for (const auto& door : level_.map()->doors) doors[door.id] = door.open;
                auto lights=Json::object();
                if (level_.map()) for (const auto& light:level_.map()->lights) lights[light.id]=light.active();
                auto audio = Json::object();
                for (const auto& [id, emitter] : level_.audioSources) {
                    const auto playback = audio_.sourceStatus(id);
                    audio[id] = {{"enabled", emitter.active}, {"loop", emitter.source.loop},
                                 {"volume",emitter.source.volume},{"bus",emitter.source.bus==cn::AudioBus::Ui?"ui":"sfx"},
                                 {"playing", playback.state == AudioSystem::State::Playing}, {"loops", playback.loops}};
                }
                const auto* story=textNovel_?&textNovel_->frame():nullptr;
                auto hiddenChoices=Json::array();
                if (story && story->wait==cn::NovelFrame::Wait::Choice) {
                    const auto& code=activeNovel()->program->instructions;
                    const auto menu=std::ranges::find_if(code,[story](const auto& instruction) {
                        return instruction.kind==cn::NovelInstruction::Kind::Menu && instruction.line==story->line;
                    });
                    if (menu!=code.end()) for (const auto& option:menu->options)
                        if (std::ranges::find(story->choiceIds,option.id)==story->choiceIds.end())
                            hiddenChoices.push_back({{"id",option.id},{"line",option.line}});
                }
                auto canvases=Json::array();
                for (const auto& entry:openCanvases_) canvases.push_back(entry.id);
                const auto viewport=level_.worldViewport();
                const auto dialogue=ui_?ui_->bounds("dialogue","novel"):std::nullopt;
                auto placedActors=Json::array();
                if (story)
                    for (const auto& actor:story->placedActors)
                        placedActors.push_back({{"id",actor.id},{"image",actor.image},{"x",actor.position.x},{"y",actor.position.y},{"layer",actor.position.layer}});
                cn::writeJson(opts.stateFile,{{"audioSources",audio},{"scene",level_.id},{"novel",novel_},{"frame",frame},
                    {"paused",paused_},{"map",level_.mapId},{"pauseMenuOpen",pauseMenuOpen_},{"player",{level_.player.x,level_.player.y}},
                    {"playerFacing",{level_.facing.x,level_.facing.y}},{"camera",{level_.width,level_.height}},
                    {"worldViewport",{viewport.x,viewport.y,viewport.w,viewport.h}},
                    {"novelBlock",block_},{"novelLine",line_},
                    {"novelText",story?novelText(story->text,story->textKey):std::string{}},
                    {"novelPageOffset",novelPageOffset_},
                    {"novelRevealing",novelReveal_.active()},
                    {"novelRevealOffset",novelReveal_.graphemes.empty()?0:novelReveal_.start+novelReveal_.graphemes[novelReveal_.shown]},
                    {"novelPageCount",novelReading_.pages.size()>1?novelReading_.pages.size()-1:std::size_t{1}},
                    {"novelDialogueHeight",dialogue?dialogue->h:0.f},
                    {"novelChoices",story?translatedChoices(*story):std::vector<std::string>{}},
                    {"novelChoiceIds",story?story->choiceIds:std::vector<std::string>{}},
                    {"novelChoiceEnabled",story?story->choiceEnabled:std::vector<bool>{}},
                    {"novelChoiceReasons",story?story->choiceReasons:std::vector<std::string>{}},
                    {"novelHiddenChoices",std::move(hiddenChoices)},
                    {"novelChoiceTime",novelChoiceTime_},
                    {"novelVariableWrites",textNovel_?Json(textNovel_->variableWrites()):Json::object()},
                    {"novelSource",story?activeNovel()->program->file.lexically_relative(project_.root()).generic_string():std::string{}},
                    {"novelInput",story && story->wait==cn::NovelFrame::Wait::Input},
                    {"novelInputDraft",story?story->inputDraft:std::string{}},
                    {"novelMusic",story && story->music?Json(*story->music):Json(nullptr)},
                    {"novelProfile",novelProfile_},
                    {"novelBackground",story?story->background:std::string{}},{"novelSprites",story?Json(story->sprites):Json::array()},
                    {"novelPreviousBackground",novelBackgroundMix_.previous},
                    {"novelPlacedActors",std::move(placedActors)},
                    {"novelSpriteLift",{spriteLift(0),spriteLift(1),spriteLift(2)}},
                    {"menu",menu_==Menu::Save?"save":menu_==Menu::Load?"load":menu_==Menu::Settings?"settings":
                            menu_==Menu::History?"history":menu_==Menu::Endings?"endings":menu_==Menu::Routes?"routes":""},
                    {"novelEndingsSeen",seenEndings_},{"novelCompletedRuns",endingRuns_.size()},
                    {"novelRoutes",novelRoutes_},
                    {"novelPlayback",playback_==Playback::Auto?"auto":playback_==Playback::Skip?"skip":""},
                    {"novelCanSkip",canSkipLine_},{"novelCanRollback",!novelRollback_.empty()},{"novelHistory",historyData()},
                    {"menuNotice",menuNotice_},{"textSize",textSize_},{"masterVolume",masterVolume_},
                    {"novelVoicePlaying",audio_.dialogueState() == AudioSystem::State::Playing},
                    {"gameVariables",session_.gameVariables},{"sceneVariables",session_.sceneVariables.at(level_.id)},{"doors",doors},{"openCanvases",canvases},
                    {"objectStates",level_.objectStates},
                    {"itemContainers",session_.containers.save()},
                    {"worldStorage",worldStorage_?Json{{"object",worldStorage_->object},{"bag",worldStorage_->bag},
                        {"storage",worldStorage_->storage}}:Json{}},{"clock",session_.clock.snapshot()},{"lights",lights},{"crafting",session_.crafting.save()},
                    {"questProgress",session_.quests.save()},
                    {"npcPositions",npcPositions(level_)},
                    {"animations",animationState()},
                    {"particles",level_.world?level_.world->effects.count():0},
                    {"world2d",level_.world?Json{{"ticks",level_.world->ticks},{"combat",level_.combat()!=nullptr}}:Json{}},
                    {"cameraPasses",level_.usesViewports()?level_.screenCameras.size():std::size_t(level_.drawWorld && level_.map())},
                    {"debugResult",debugResult_},
                    {"mapObjects",mapObjectPositions()},
                    {"grabbedProp",grabbedProp_},
                    {"worldItems",level_.map()?worldItems().save():Json{}},
                    {"resourceWork",level_.map()?saveResources(session_.mapProgress.at({level_.id,level_.mapId}).resources):Json{}},
                    {"construction",level_.map()?construction().save():Json{}},
                    {"buildPreview",buildPreview_?Json{{"zone",buildPreview_->zone},{"selected",buildPreview_->selected},
                        {"blueprint",level_.buildZones.at(buildPreview_->zone).blueprints.at(buildPreview_->selected)},
                        {"quarterTurns",buildPreview_->quarterTurns},{"position",{buildPreview_->point.x,buildPreview_->point.y}}}:Json{}},
                    {"combat",level_.combat()?level_.combat()->state():Json{}},{"inventory",session_.inventory.save()},{"health",session_.health},
                    {"inventoryOpen",inventoryOpen_},{"inventoryFocus",inventoryFocus_},
                    {"inventorySelected",inventorySelected_},{"inventoryNotice",inventoryNotice_},{"speedBoost",speedBoost_}});
            }
            const bool lastFrame=opts.frames?frame+1>=opts.frames:!opts.screenshot.empty();
            if (!lastFrame) {
                if (!paused_) ++frame;
                cn::ProfileTimer delayTimer(profile?&sample.delayMs:nullptr);
                if (paused_) SDL_Delay(30);
                else {
                    constexpr auto frameInterval=SDL_NS_PER_SECOND/cn::simulationTicksPerSecond;
                    const auto work=SDL_GetTicksNS()-frameStarted;
                    if (work<frameInterval) SDL_DelayPrecise(frameInterval-work);
                }
            }
            frameTimer.stop();
            if (profile) {
                profileFrames.push_back(sample);
                if (cn::ProfileTimer::Clock::now()>=profileEnd) {
                    saveProfile();
                    if (!opts.profileOutput.empty() && !opts.frames) break;
                }
            }
            if (lastFrame) break;
        }
        if (!profilePath.empty()) saveProfile();
        if (quit_ || !opts.saveFile.empty()) checkpoint();
        steam_.update(session_.gameVariables,true);
        if (!opts.expectedScene.empty() && level_.id != opts.expectedScene)
            throw std::runtime_error("Expected " + opts.expectedScene + ", reached " + level_.id);
        return 0;
    }

private:
    Project project_;
    Commands commands_;
    UiSetup setupUi_;
    fs::path diagnosticsOutput_;
    Json diagnostics_=Json::array();
    cn::SteamAchievements steam_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> previewSurface_{nullptr,SDL_DestroySurface};
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_;
    ScanlineCache scanlines_;
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> font_, heading_;
    std::string language_,defaultLanguage_;
    cn::NovelTextStyles novelStyles_;
    cn::UiSources uiOverrides_,novelSources_;
    cn::ScriptSources scriptSources_;
    std::unique_ptr<cn::ResponsiveUi> ui_;
    std::string uiNovel_;
    struct OpenCanvas { std::string id; bool dismissOnEscape; };
    std::vector<OpenCanvas> openCanvases_;
    AudioSystem audio_;
    SceneInstance level_;
    std::optional<SceneInstance> background_;
    fs::path saveFile_,pauseLayout_,saveLayout_,settingsLayout_,historyLayout_,endingsLayout_,profile_;
    const fs::path emptyMenuPath_;
    std::string gameId_;
    enum class Menu { None, Save, Load, Settings, History, Endings, Routes };
    Menu menu_=Menu::None;
    int overwriteSlot_=0,textSize_=100,masterVolume_=100;
    std::string menuNotice_;
    std::vector<cn::UiListRow> saveSlots_;
    cn::MapRenderer pictures_;
    Json strings_=Json::object();
    Json novelProfile_=Json::object();
    Json novelLines_=Json::array();
    std::optional<cn::NovelSession> textNovel_;
    std::map<std::string,std::string,std::less<>> endingTitles_;
    std::map<std::string,std::set<std::string,std::less<>>,std::less<>> endingRuns_;
    std::set<std::string,std::less<>> seenEndings_;
    std::string novelRunId_=novelRunId();
    struct NovelRouteStart {
        std::string file, menu, choice, caption;
        int line;
    };
    std::optional<NovelRouteStart> novelRouteStart_;
    Json novelRoutes_=Json::object();
    bool focusNovelInput_=false,novelMusicActive_=false;
    fs::path sceneMusic_;
    cn::AudioLoop sceneMusicLoop_;
    struct NovelRollbackPoint {
        cn::NovelSession session;
        Json game, scene;
        std::size_t historySize;
        std::array<float,3> hops;
        std::size_t pageOffset;
        float choiceTime;
        std::optional<NovelRouteStart> route;
    };
    std::deque<NovelRollbackPoint> novelRollback_;
    struct NovelReadingLayout {
        int width=0, height=0, textSize=0;
        float density=0.f;
        cn::NovelText text;
        std::vector<std::size_t> pages;
    } novelReading_;
    std::size_t novelPageOffset_=0;
    struct NovelReveal {
        cn::NovelDelivery delivery;
        std::vector<std::size_t> graphemes;
        std::size_t start=0, finish=0, shown=0, voiced=0;
        float progress=0.f;
        bool complete=true;

        bool typing() const { return !complete && graphemes.size()>1 && shown+1<graphemes.size(); }
        bool animating() const {
            return !complete && delivery.effect!=cn::NovelDelivery::Effect::Type && graphemes.size()>1;
        }
        bool active() const { return typing() || animating(); }
    } novelReveal_;
    bool novelInstantText_=false;
    std::string novelVoiceFile_;
    float novelTitleTime_=0.f;
    float novelChoiceTime_=0.f;
    struct NovelBackgroundMix {
        std::string previous;
        cn::NovelTransition transition;
        float elapsed=0.f;
    } novelBackgroundMix_;
    struct NovelActorAnimation {
        cn::NovelActorFade fade;
        float remaining;
    };
    std::map<std::string,NovelActorAnimation,std::less<>> novelActorFades_;
    std::map<std::string,float,std::less<>> novelPlacedHops_;
    enum class NovelPresentation { Advance, Still, Restore };
    enum class Playback { Manual, Auto, Skip };
    Playback playback_=Playback::Manual;
    float playbackDelay_=0.f;
    std::vector<cn::UiNovelHistoryEntry> history_,historyView_;
    std::set<std::string> readNovelLines_;
    std::string readLineKey_;
    bool canSkipLine_=false,persistNovelProgress_=true,persistNovelProfile_=true;
    static constexpr float hopDuration=0.46f;
    std::array<float,3> novelHops_{};
    struct GameplayInstance {
        std::string object,asset;
        std::unique_ptr<LuaGameplay> script;
        cn::ScriptTimers timers;
        cn::ScriptSubscriptions subscriptions;
    };
    std::vector<GameplayInstance> gameplay_;
    std::vector<cn::MapSprite> actorSprites_;
    double worldTime_=0.;
    std::optional<std::uint32_t> simulationSeed_;
    PlayerInput playerInput_;
    struct PlayerApproach {
        std::string owner;
        std::vector<SDL_FPoint> points;
        std::size_t next=0;
    };
    std::optional<PlayerApproach> approach_;
    std::map<std::string,std::string_view,std::less<>> approachResults_;
    std::string grabbedProp_;
    bool debugEnabled_=false,debugOpen_=false,debugMapGeometry_=false;
    std::string debugInput_,debugResult_;
    cn::ItemCatalog items_;
    cn::ContainerCatalog containerCatalog_=cn::readWorldContainerCatalog(project_);
    cn::CraftingCatalog craftingCatalog_=cn::readCraftingCatalog(project_.data,containerCatalog_);
    cn::QuestCatalog questCatalog_=cn::readQuestCatalog(project_.data,containerCatalog_);
    GameSession session_{project_,containerCatalog_,craftingCatalog_,questCatalog_};
    using GameplayNotice=std::pair<std::string,Json>;
    std::deque<GameplayNotice> notices_;
    std::deque<cn::ScriptEvent> scriptEvents_;
    struct DeferredInteraction {
        std::vector<cn::InteractionAction> actions;
        std::string source;
        bool onEnter;
        unsigned ticks;
    };
    std::vector<DeferredInteraction> deferredInteractions_;
    std::optional<std::pair<std::string,int>> itemMenu_;
    bool inventoryOpen_=false;
    struct WorldStorage {
        std::string object, bag, storage, label;
        std::optional<std::pair<std::string,int>> selected;
    };
    std::optional<WorldStorage> worldStorage_;
    struct BuildPreview {
        std::string desk,zone;
        std::size_t selected=0;
        SDL_FPoint point;
        int quarterTurns=0;
    };
    std::optional<BuildPreview> buildPreview_;
    int inventoryFocus_=0,inventorySelected_=-1;
    std::string inventoryNotice_;
    float inventoryNoticeTime_=0.f,speedBoost_=0.f;
    bool strikeRequested_=false;
    std::optional<SDL_FPoint> worldPress_;
    std::string novel_, block_, hover_, press_;
    float toastTimeout_ = 0;
    int line_ = 0, focus_ = -1;
    int sceneOpenDepth_=0;
    std::uint64_t sceneGeneration_=0;
    bool quit_ = false;
    bool startupAborted_ = false;

    bool paused_ = false,pauseMenuOpen_=false;
    std::optional<PreviewHost> previewHost_;
    std::uint64_t uiInspectionRequest_=0;
    std::uint64_t styleReloadRequest_=0;

    void reloadPreviewStyles(const fs::path& session) {
        const auto requestPath=session/"ui-style-request.json";
        if (!fs::is_regular_file(requestPath)) return;
        try {
            const auto request=cn::readJson(requestPath);
            const auto id=request.at("id").get<std::uint64_t>();
            if (id<=styleReloadRequest_) return;
            auto candidate=uiOverrides_;
            for (const auto& [name,source]:request.at("styles").items()) {
                const auto path=project_.asset(name);
                if (path.extension()!=".rcss" || !cn::containsPath(project_.root()/"Assets",path))
                    throw std::runtime_error("Expected a style sheet in preview Assets");
                candidate[fs::weakly_canonical(path)]=source.get<std::string>();
            }
            auto issues=ui().reloadStyleOverrides(candidate);
            if (issues.empty()) uiOverrides_=std::move(candidate);
            cn::writeJson(session/"ui-style-result.json",{{"id",id},{"ok",issues.empty()},{"issues",issues}});
            styleReloadRequest_=id;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot reload preview styles: %s",error.what());
        }
    }

    void inspectPreviewUi(const fs::path& session,std::uint64_t frame) {
        const auto requestPath=session/"ui-inspect-request.json";
        if (!fs::is_regular_file(requestPath)) return;
        try {
            const auto request=cn::readJson(requestPath);
            const auto id=request.at("id").get<std::uint64_t>();
            if (id<=uiInspectionRequest_) return;
            std::optional<SDL_FPoint> point;
            if (request.contains("point")) {
                const auto coordinates=request.at("point").get<std::array<float,2>>();
                point=SDL_FPoint{coordinates[0],coordinates[1]};
            }
            auto result=ui_?ui_->inspect(point):cn::Json{{"documents",cn::Json::array()}};
            result.update({{"id",id},{"frame",frame},{"scene",level_.id},{"locale",language_}});
            const auto reload=session/"ui-style-result.json";
            if (fs::is_regular_file(reload)) result["styleReload"]=cn::readJson(reload);
            std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> image(
                SDL_RenderReadPixels(renderer_.get(),nullptr),SDL_DestroySurface);
            const auto bitmap=session/("ui-inspect-"+std::to_string(id)+".bmp");
            if (!image || !SDL_SaveBMP(image.get(),bitmap.string().c_str()))
                throw std::runtime_error(SDL_GetError());
            cn::writeJson(session/"ui-inspect.json",result);
            std::error_code cleanup;
            if (uiInspectionRequest_) fs::remove(session/("ui-inspect-"+std::to_string(uiInspectionRequest_)+".bmp"),cleanup);
            uiInspectionRequest_=id;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot inspect preview UI: %s",error.what());
        }
    }

    void setPaused(bool paused) {
        if (paused_ == paused) return;
        paused_ = paused;
        if (paused) resetGameplayInput();
        audio_.setPaused(AudioSystem::PauseReason::Studio, paused);
        if (paused) {
            if (previewHost_) previewHost_->clearKeys();
            press_.clear();
            worldPress_.reset();
        }
    }

    void closePauseMenu() {
        if (!pauseMenuOpen_) return;
        closeMenu();
        ui_->close("pause");
        pauseMenuOpen_=false;
        audio_.setPaused(AudioSystem::PauseReason::GameMenu, false);
    }

    void showPauseMenu() {
        if (pauseLayout_.empty() || pauseMenuOpen_ || inventoryOpen_ || (novelBlocksGameplay() && !textNovel_)) return;
        auto layout=menuLayout(pauseLayout_);
        layout.order=std::numeric_limits<int>::max()-1;
        ui().open("pause",layout);
        pauseMenuOpen_=true;
        resetGameplayInput();
        audio_.setPaused(AudioSystem::PauseReason::GameMenu, true);
        if (previewHost_) previewHost_->clearKeys();
        hover_.clear();
        press_.clear();
        worldPress_.reset();
        level_.walkTime=0.f;
        strikeRequested_=false;
    }

    cn::UiDocument menuLayout(const fs::path& path) const {
        const auto source=uiOverrides_.find(fs::weakly_canonical(path));
        auto layout=source==uiOverrides_.end()?cn::uiDocument(path,cn::UiRole::Rpg):
            cn::uiDocument(path,source->second,cn::UiRole::Rpg);
        if (layout.version!=2 || !layout.modal) throw std::runtime_error("Menu requires a modal version 2 UI document");
        return layout;
    }

    bool canSaveGame() const {
        return level_.map() || (level_.saveNovel && textNovel_ &&
            (textNovel_->frame().wait==cn::NovelFrame::Wait::Line || textNovel_->frame().wait==cn::NovelFrame::Wait::Choice ||
             textNovel_->frame().wait==cn::NovelFrame::Wait::Input));
    }

    fs::path slotFile(int slot) const {
        return profile_/"Saves"/("slot-"+std::to_string(slot)+".json");
    }

    void refreshSlots() {
        saveSlots_.clear();
        for (int slot=1;slot<=cn::manualSaveSlotCount;++slot) {
            const auto number=std::to_string(slot);
            cn::UiListRow row;
            row.id="slot-"+number;
            row.title=translate("Slot")+" "+number;
            row.action="saves.slot "+number;
            std::error_code error;
            const auto occupied=!profile_.empty() && fs::exists(slotFile(slot),error);
            row.disabled=profile_.empty() || (menu_==Menu::Load && !occupied);
            row.selected=slot==overwriteSlot_;
            row.text=translate("Empty");
            if (occupied) {
                row.deleteAction="saves.delete "+number;
                try {
                    const auto saved=cn::readJson(slotFile(slot));
                    row.text=saved.at("caption");
                    if (const auto metadata=saved.find("metadata");metadata!=saved.end() && metadata->is_object()) {
                        if (const auto stamp=metadata->find("savedAtUnix");stamp!=metadata->end() &&
                            stamp->is_number_integer() && *stamp>=0 && *stamp<=SDL_MAX_SINT64/SDL_NS_PER_SECOND) {
                            SDL_DateTime date{};
                            if (SDL_TimeToDateTime(stamp->get<Sint64>()*SDL_NS_PER_SECOND,&date,true)) {
                                char formatted[32];
                                std::snprintf(formatted,sizeof(formatted),"%04d-%02d-%02d %02d:%02d",
                                    date.year,date.month,date.day,date.hour,date.minute);
                                row.text+=" · "+std::string(formatted);
                            }
                        }
                        if (const auto day=metadata->find("day");day!=metadata->end() && day->is_number_integer())
                            row.text+=" · "+translate("Day")+" "+day->dump();
                        if (const auto quality=metadata->find("quality");quality!=metadata->end() && quality->is_number_integer())
                            row.text+=" · "+translate("Quality")+" "+quality->dump();
                    }
                } catch (const std::exception&) {
                    row.text=translate("Unreadable save");
                }
            }
            saveSlots_.push_back(std::move(row));
        }
    }

    void closeMenu() {
        if (menu_==Menu::None) return;
        ui_->close("game-menu");
        menu_=Menu::None;
        overwriteSlot_=0;
        menuNotice_.clear();
        saveSlots_.clear();
        historyView_.clear();
        audio_.setPaused(AudioSystem::PauseReason::GameMenu,pauseMenuOpen_);
    }

    void showMenu(Menu menu) {
        const auto& path=menu==Menu::Routes?emptyMenuPath_:menu==Menu::Endings?endingsLayout_:menu==Menu::History?historyLayout_:
            menu==Menu::Settings?settingsLayout_:saveLayout_;
        if ((menu==Menu::Endings && endingTitles_.empty()) ||
            (menu==Menu::Routes && !project_.data.value("trackNovelRoutes",false)) ||
            (path.empty() && menu!=Menu::Endings && menu!=Menu::Routes) || (menu==Menu::Save && !canSaveGame())) return;
        auto layout=path.empty()?cn::uiDocument(project_.root()/"novel-endings.ui",R"Rml(
<rml version="2" role="rpg" input="modal" focus="endings-back">
<head><title>Endings</title><style>
body { width: 100%; height: 100%; margin: 0; display: flex; align-items: center; justify-content: center;
       background-color: #121b25dd; color: #fff4e8; font-size: 16dp; }
.panel { display: block; width: 82%; max-width: 580dp; padding: 16dp 20dp; box-sizing: border-box;
         border: 1dp #526879; background-color: #172331; }
h1 { display: block; font-size: 24dp; margin: 0 0 8dp; }
.panel p { display: block; margin: 4dp 0; white-space: normal; word-break: break-word; }
.endings { display: block; max-height: 46vh; overflow-y: auto; margin: 8dp 0; border: 1dp transparent; tab-index: auto; }
.endings:focus { border-color: #a9ddd8; }
.endings scrollbarvertical { width: 10dp; }
.endings scrollbarvertical slidertrack { background-color: #121b25; }
.endings scrollbarvertical sliderbar { width: 10dp; min-height: 16dp; background-color: #526879; }
.endings scrollbarvertical sliderbar:hover, .endings scrollbarvertical sliderbar:active { background-color: #a9ddd8; }
.entry { display: block; padding: 4dp 8dp; margin-bottom: 4dp; background-color: #223b55; }
.locked { color: #acb6bd; }
button { display: block; padding: 5dp 10dp; color: #fff4e8; background-color: #304d5b; tab-index: auto; }
button:hover, button:focus { background-color: #487483; }
@media (max-height: 340dp) {
  .panel { padding: 9dp 12dp; }
  h1 { font-size: 20dp; margin-bottom: 4dp; }
}
</style></head>
<body data-model="ui"><div class="panel">
  <h1 data-if="!novel_route_map" data-loc="Endings">Endings</h1>
  <h1 data-if="novel_route_map" data-loc="Routes">Routes</h1>
  <p data-if="!novel_route_map">{{ novel_endings_seen }} / {{ novel_endings_total }} · <span data-loc="Completed playthroughs">Completed playthroughs</span> {{ novel_completed_runs }}</p>
  <p data-if="novel_route_map &amp;&amp; rows.size == 0" data-loc="No explored routes yet">No explored routes yet</p>
  <div class="endings" data-keyboard-scroll="true" data-if="rows.size > 0">
    <div class="entry" data-for="row : rows" data-class-locked="row.disabled">
      <p>{{ row.title }}</p>
      <p data-if="novel_route_map">{{ row.text }} → {{ row.action }}</p>
    </div>
  </div>
  <button id="endings-back" data-action="menu.back" data-loc="Back">Back</button>
</div></body></rml>)Rml",cn::UiRole::Rpg):menuLayout(path);
        layout.order=std::numeric_limits<int>::max();
        closeMenu();
        ui().open("game-menu",layout);
        menu_=menu;
        audio_.setPaused(AudioSystem::PauseReason::GameMenu,true);
        if (menu==Menu::Save || menu==Menu::Load) refreshSlots();
        if (menu==Menu::History) {
            for (auto line=history_.rbegin();line!=history_.rend();++line) {
                auto text=historyText(*line);
                cn::UiNovelHistoryEntry reply{translate(line->choice?"Choice":line->speaker),std::move(text.plain),line->choice};
                reply.rml=std::move(text.rml);
                historyView_.push_back(std::move(reply));
            }
        } else if (profile_.empty()) menuNotice_=translate("Profile storage is unavailable");
    }

    void readSettings() {
        if (profile_.empty()) return;
        try {
            if (!fs::is_regular_file(profile_/"settings.json")) return;
            const auto settings=cn::readJson(profile_/"settings.json");
            const auto size=std::clamp(settings.value("textSize",100),100,150);
            const auto volume=std::clamp(settings.value("masterVolume",100),0,100);
            novelInstantText_=settings.value("instantNovelText",false);
            textSize_=size;
            masterVolume_=volume;
            audio_.setMasterGain(float(volume)/100.f);
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot read game settings: %s",error.what());
        }
    }

    void useSlot(int slot) {
        if (profile_.empty() || (menu_!=Menu::Save && menu_!=Menu::Load)) return;
        const auto file=slotFile(slot);
        if (menu_==Menu::Load) {
            if (!resume(file)) menuNotice_=translate("Could not load this save");
            return;
        }
        if (!canSaveGame()) return;
        try {
            if (fs::exists(file) && overwriteSlot_!=slot) {
                overwriteSlot_=slot;
                menuNotice_=translate("Select the same slot again to overwrite it");
            } else {
                writeGameSave(file,saveCaption());
                overwriteSlot_=0;
                menuNotice_=translate("Game saved");
            }
            refreshSlots();
        } catch (const std::exception& error) {
            menuNotice_=translate("Could not write this save");
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Could not write save slot: %s",error.what());
        }
    }

    std::string saveCaption() const {
        if (level_.saveNovel && textNovel_) {
            const auto& frame=textNovel_->frame();
            if (frame.wait==cn::NovelFrame::Wait::Choice) return translate("Open choice");
            if (novelPageOffset_>0) {
                const auto end=std::ranges::upper_bound(novelReading_.pages,novelPageOffset_);
                if (end!=novelReading_.pages.end())
                    return novelReading_.text.plain.substr(novelPageOffset_,*end-novelPageOffset_);
            }
            return novelText(frame.text,frame.textKey);
        }
        return translateKey("scene."+level_.id+".name",level_.name);
    }

    bool runSlotRequest(const cn::SaveSlotRequest& request) {
        using Kind=cn::SaveSlotRequest::Kind;
        if (profile_.empty()) return false;
        const auto generation=sceneGeneration_;
        try {
            const auto file=slotFile(request.slot);
            if (request.kind==Kind::Load) {
                if (!resume(file)) menuNotice_=translate("Could not load this save");
            } else if (request.kind==Kind::Delete) {
                const auto removed=fs::remove(file);
                if (menu_==Menu::Save || menu_==Menu::Load) {
                    if (overwriteSlot_==request.slot) overwriteSlot_=0;
                    menuNotice_=translate(removed?"Save deleted":"Empty");
                    refreshSlots();
                }
            } else if (canSaveGame()) writeGameSave(file,saveCaption());
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Save slot operation failed: %s",error.what());
            if (menu_!=Menu::None) menuNotice_=translate("Could not change this save");
        }
        return sceneGeneration_!=generation;
    }

    bool runMenuAction(std::string_view command) {
        if (command=="settings.open") showMenu(Menu::Settings);
        else if (command=="novel.history") showMenu(Menu::History);
        else if (command=="novel.endings") showMenu(Menu::Endings);
        else if (command=="novel.routes") showMenu(Menu::Routes);
        else if (command=="saves.open save") showMenu(Menu::Save);
        else if (command=="saves.open load") showMenu(Menu::Load);
        else if (command=="menu.back") closeMenu();
        else if (command.starts_with("saves.slot ") || command.starts_with("saves.delete ")) {
            const bool remove=command.starts_with("saves.delete ");
            const auto value=command.substr(remove?13:11);
            int slot=0;
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),slot);
            if (parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && slot>=1 && slot<=cn::manualSaveSlotCount) {
                if (!remove) useSlot(slot);
                else if (menu_==Menu::Save || menu_==Menu::Load) runSlotRequest({cn::SaveSlotRequest::Kind::Delete,slot});
            }
        } else if (command.starts_with("settings.")) {
            if (menu_!=Menu::Settings || profile_.empty()) return true;
            int size=textSize_,volume=masterVolume_;
            bool instant=novelInstantText_;
            if (command=="settings.text_smaller") size=std::max(100,size-25);
            else if (command=="settings.text_larger") size=std::min(150,size+25);
            else if (command=="settings.volume_lower") volume=std::max(0,volume-10);
            else if (command=="settings.volume_raise") volume=std::min(100,volume+10);
            else if (command=="settings.toggle_novel_text") instant=!instant;
            else return false;
            try {
                cn::writeJson(profile_/"settings.json",{{"textSize",size},{"masterVolume",volume},{"instantNovelText",instant}});
                textSize_=size;
                masterVolume_=volume;
                novelInstantText_=instant;
                if (instant) finishNovelReveal();
                audio_.setMasterGain(float(volume)/100.f);
                menuNotice_.clear();
            } catch (const std::exception& error) {
                menuNotice_=translate("Could not save settings");
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Could not save game settings: %s",error.what());
            }
        } else return false;
        return true;
    }

    void reportScriptIssue(std::string_view code,std::string_view scene,std::string_view object,
                           std::string_view asset,std::string_view message,std::string_view event={}) {
        if (diagnosticsOutput_.empty() || diagnostics_.size()>=128) return;
        Json issue={{"code",code},{"severity","error"},{"scene",scene},{"object",object},
                    {"path",asset},{"message",message}};
        if (const auto line=cn::LuaVm::sourceLine(message);line>0) issue["line"]=line;
        if (!event.empty()) issue["event"]=event;
        diagnostics_.push_back(std::move(issue));
        try {
            cn::writeText(diagnosticsOutput_,diagnostics_.dump(2,' ',false,Json::error_handler_t::replace)+'\n');
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot write Player diagnostics: %s",error.what());
        }
    }

    std::vector<GameplayInstance> loadGameplay(const SceneInstance& level) {
        std::vector<GameplayInstance> gameplay;
        for (const auto& [object,asset] : level.gameplayScripts) {
            try {
                const auto path=project_.asset(asset);
                const auto draft=scriptSources_.find(fs::weakly_canonical(path));
                gameplay.push_back({object,asset,std::make_unique<LuaGameplay>(
                    path,draft==scriptSources_.end()?nullptr:&draft->second)});
            } catch (const std::exception& error) {
                reportScriptIssue("script.invalid",level.id,object,asset,error.what());
                throw std::runtime_error(object+" ("+asset+"): "+error.what());
            }
        }
        return gameplay;
    }

    struct SceneState {
        Json game=Json::object();
        std::map<std::string,Json> variables;
        Json props=Json::object();
        MapProgressTable maps;
        int health=5;
        Json scripts=Json::object();
        Json objectStates=Json::object();
        std::optional<cn::ItemContainers> containers;
        std::optional<cn::GameClock> clock;
        std::optional<cn::Crafting> crafting;
        std::optional<cn::QuestBook> quests;
        std::deque<cn::ScriptEvent> globalEvents;
        Json npcs=Json::object();
    };

    struct PreparedScene {
        SceneState state;
        SceneInstance level;
        std::optional<SceneInstance> background;
        std::optional<fs::path> music;
        float musicFade=0.f;
        cn::AudioLoop musicLoop;
        std::vector<GameplayInstance> gameplay;
        std::vector<std::pair<cn::InteractionAction::Kind,std::string>> canvasActions;
        std::vector<GameplayNotice> notices;
        std::deque<cn::ScriptEvent> scriptEvents;
    };

    SceneState sceneState() const {
        SceneState state{session_.gameVariables,session_.sceneVariables,session_.mapProps,session_.mapProgress,session_.health,session_.scriptState,
            session_.objectStates,session_.containers,session_.clock,session_.crafting,session_.quests};
        state.npcs=currentNpcProgress();
        for (const auto& event:scriptEvents_)
            if (event.scope==cn::ScriptEventScope::Global) state.globalEvents.push_back(event);
        return state;
    }

    Json currentNpcProgress() const {
        auto result=session_.npcProgress;
        if (!level_.npcs.empty()) result[level_.id][level_.mapId]=npcPositions(level_);
        return result;
    }

    static Json restoreVariables(Json variables,const Json& saved) {
        if (!saved.is_object()) throw std::runtime_error("Invalid saved variables");
        for (const auto& [name,value]:saved.items())
            if (variables.contains(name)) cn::setVariable({cn::VariableRef::Scope::Game,name},variables,variables,value);
        return variables;
    }

    static const Json& scriptData(const Json& scripts,std::string_view scene,std::string_view object) {
        static const auto empty=Json::object();
        const auto entries=scripts.find(scene);
        if (entries!=scripts.end()) {
            const auto entry=entries->find(object);
            if (entry!=entries->end()) return *entry;
        }
        return empty;
    }

    static Json restoreScriptData(const Json& save) {
        const auto envelope=save.find("scriptState");
        if (envelope==save.end()) return Json::object();
        if (!envelope->at("version").is_number_integer() || envelope->at("version")!=1)
            throw std::runtime_error("Unsupported saved script state version");
        const auto& scenes=envelope->at("scenes");
        if (!scenes.is_object()) throw std::runtime_error("Invalid saved script state");
        const auto validate=[](auto& self,const Json& value,int depth)->void {
            if (depth>17) throw std::runtime_error("Saved script value is nested too deeply");
            if (value.is_structured()) for (const auto& entry:value) self(self,entry,depth+1);
        };
        for (const auto& scene:scenes) {
            if (!scene.is_object()) throw std::runtime_error("Invalid saved script scene");
            for (const auto& state:scene) {
                if (!state.is_object() || state.dump().size()>65536) throw std::runtime_error("Invalid saved script data");
                validate(validate,state,0);
            }
        }
        return scenes;
    }

    void applyScriptVariables(const cn::ScriptChanges& changes,Json& game,Json& local) const {
        for (const auto& [name,value]:changes.game.items())
            cn::setVariable({cn::VariableRef::Scope::Game,name},game,local,value);
        for (const auto& [name,value]:changes.scene.items())
            cn::setVariable({cn::VariableRef::Scope::Scene,name},game,local,value);
        for (const auto& [type,target]:changes.actions) {
            const auto action=cn::resolveModuleAction(project_.data,type,target);
            if (!action) throw std::runtime_error("Unknown Lua action: "+type);
            cn::setVariable(action->variable,game,local,action->value);
        }
    }

    Json mapObjectPositions() const {
        auto positions=Json::object();
        if (level_.map())
            for (const auto& [id,prop] : level_.map()->props)
                positions[id]={prop.position.x,prop.position.y};
        return positions;
    }

    void restoreProps(SceneInstance& level,const Json& saved) const {
        if (!level.map()) return;
        const auto scene=saved.find(level.id);
        if (scene==saved.end()) return;
        if (!scene->is_object()) throw std::runtime_error("Invalid saved map objects in "+level.id);
        const auto map=scene->find(level.mapId);
        if (map!=scene->end()) cn::restoreMapProps(project_,*level.map(),level.objectIds,*map);
    }

    const Json* buildFlags() const {
        const auto profile=project_.data.find("buildProfile");
        if (profile==project_.data.end() || !profile->is_object()) return nullptr;
        const auto flags=profile->find("flags");
        return flags!=profile->end() && flags->is_object()?&*flags:nullptr;
    }

    bool runGameplay(GameplayInstance& instance,LuaGameplay::Callback callback,
                     std::string_view event={},float dt=0.f,const Json& payload=nullptr,
                     std::string_view source={},bool* handled=nullptr) {
        if (!instance.script || !instance.script->has(callback)) return false;
        std::optional<PreparedScene> next;
        try {
            std::vector<cn::PlayerCommand> commands;
            auto& local=session_.sceneVariables.at(level_.id);
            cn::MapPropEdit world(project_,level_.map()?&*level_.map():nullptr,level_.objectIds,level_.player,level_.combat());
            const auto changes=instance.script->run(callback,session_.gameVariables,local,{
                .event=event,.source=source,.payload=&payload,.world=&world,.dt=dt,
                .canvases=[this](std::string_view id)->std::optional<bool> {
                    if (!canvas(id)) return std::nullopt;
                    return canvasOpen(id);
                },
                .entities=[this](std::string_view id,std::string_view desired) { return objectState(level_,id,desired); },
                .savedState=&scriptData(session_.scriptState,level_.id,instance.object),.slotsAvailable=!profile_.empty(),
                .inventory=&session_.containers,.clock=&session_.clock,.timers=&instance.timers,.crafting=&session_.crafting,.quests=&session_.quests,
                .eventsAvailable=true,.audioSource=[this](std::string_view id) { return level_.audioSources.contains(std::string(id)); },
                .entityQuery=[this,&world](std::string_view selector,bool tag) { return queryEntities(level_,selector,tag,&world,level_.combat()); },
                .animation=[this](std::string_view id,std::string_view clip) { return hasAnimation(level_,id,clip); },
                .input=[this](std::string_view name) { return playerInput_.state(name); },
                .route=[this](SDL_FPoint point) { return playerRouteLength(point); },
                .movement=[this,&instance]() -> std::string_view {
                    if (approach_ && approach_->owner==instance.object) return "moving";
                    const auto result=approachResults_.find(instance.object);
                    return result==approachResults_.end()?"idle":result->second;
                },
                .playerCommand=[this,&commands](cn::PlayerCommand command) {
                    if (!level_.map() || commands.size()>=4) return false;
                    if (command.kind==cn::PlayerCommand::Kind::Move && (approach_ ||
                        std::ranges::any_of(commands,[](const auto& queued) {
                            return queued.kind==cn::PlayerCommand::Kind::Move;
                        }))) return false;
                    commands.push_back(command);
                    return true;
                },
                .settings=scriptSettings(level_,instance.object),.buildFlags=buildFlags()
            });
            const bool worldChanged=world.changed();
            const bool variablesChanged=!changes.game.empty() || !changes.scene.empty() || !changes.actions.empty();
            if (!changes.loadScene.empty()) {
                if (changes.slot || changes.entityState || !changes.animations.empty() || !commands.empty())
                    throw std::runtime_error("A Lua callback cannot combine a scene transition with a slot, state or animation change");
                auto state=sceneState();
                applyScriptVariables(changes,state.game,state.variables.at(level_.id));
                if (changes.scriptState) state.scripts[level_.id][instance.object]=*changes.scriptState;
                if (changes.inventory) state.containers=*changes.inventory;
                if (changes.clock) state.clock=*changes.clock;
                if (changes.crafting) state.crafting=*changes.crafting;
                if (changes.quests) state.quests=*changes.quests;
                queueScriptEvents(state.globalEvents,changes.events,true);
                if (worldChanged) world.remember(state.props[level_.id][level_.mapId]);
                next=prepareScene(changes.loadScene,std::move(state));
            } else {
                if (changes.entityState && worldChanged)
                    throw std::runtime_error("A Lua callback cannot combine object state and map prop edits");
                if (variablesChanged || changes.entityState) {
                    auto game=session_.gameVariables,scene=local;
                    applyScriptVariables(changes,game,scene);
                    if (changes.entityState && !setObjectState(changes.entityState->first,changes.entityState->second,game,scene))
                        return false;
                    session_.gameVariables=std::move(game);
                    local=std::move(scene);
                }
                if (worldChanged) {
                    world.remember(session_.mapProps[level_.id][level_.mapId]);
                    world.apply();
                }
                for (const auto& [operation,id]:changes.canvases) setCanvas(operation,id);
                if (changes.scriptState) session_.scriptState[level_.id][instance.object]=*changes.scriptState;
                if (changes.inventory) session_.containers=*changes.inventory;
                if (changes.crafting) session_.crafting=*changes.crafting;
                if (changes.quests) session_.quests=*changes.quests;
                queueNotices(changes.inventoryEvents);
                queueNotices(changes.questEvents);
                for (const auto& name:changes.subscriptions) if (instance.subscriptions.size()<64) instance.subscriptions.insert(name);
                queueScriptEvents(scriptEvents_,changes.events);
                if (changes.clock) {
                    const auto previousDay=session_.clock.day();
                    const auto previousPhase=std::string(session_.clock.phase());
                    session_.clock=*changes.clock;
                    clockChanged(previousDay,previousPhase);
                }
                if (changes.timers) instance.timers=*changes.timers;
                if (variablesChanged || worldChanged || changes.entityState) syncWorld();
                for (const auto& [id,clip]:changes.animations) playAnimation(level_,id,clip);
                for (const auto& edit:changes.audio) applyAudioEdit(edit);
                for (const auto command:commands) applyPlayerCommand(instance.object,command);
                if (changes.slot && runSlotRequest(*changes.slot)) return true;
                if ((variablesChanged || worldChanged || changes.scriptState || changes.entityState || changes.inventory || changes.clock) &&
                    callback!=LuaGameplay::Callback::FixedUpdate && source.empty()) checkpoint();
            }
            if (handled) *handled=changes.handled;
        } catch (const std::exception& error) {
            reportScriptIssue("script.runtime",level_.id,instance.object,instance.asset,error.what(),event);
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"%s (%s): %s",instance.object.c_str(),instance.asset.c_str(),error.what());
            instance.script.reset();
            return false;
        }
        if (!next) return false;
        enterScene(std::move(*next),true,true);
        return true;
    }

    bool scriptEvent(std::string_view object,std::string_view event,const Json& payload,
                     LuaGameplay::Callback callback,std::string_view source) {
        const auto target=std::ranges::find(gameplay_,object,&GameplayInstance::object);
        if (target!=gameplay_.end() && target->script) {
            if (!target->script->has(callback)) callback=LuaGameplay::Callback::Event;
            return runGameplay(*target,callback,event,0.f,payload,source);
        }
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"No active gameplay script on %.*s",int(object.size()),object.data());
        return false;
    }

    bool scriptEvent(std::string_view argument) {
        const auto separator=argument.find(' ');
        if (separator==std::string_view::npos || separator==0 || separator+1==argument.size()) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Expected script_event <object ID> <event>");
            return false;
        }
        const auto object=argument.substr(0,separator);
        auto event=argument.substr(separator+1);
        Json payload;
        if (const auto end=event.find(' ');end!=std::string_view::npos && end!=0) {
            const auto remainder=event.substr(end+1);
            auto parsed=Json::parse(remainder,nullptr,false);
            if (!parsed.is_discarded()) {
                payload=std::move(parsed);
                event=event.substr(0,end);
            }
        }
        return scriptEvent(object,event,payload,LuaGameplay::Callback::Event,{});
    }

    bool stepGameplay(float dt) {
        for (auto& entry:gameplay_) {
            if (entry.script && !entry.timers.empty()) {
                for (const auto id:entry.timers.step())
                    if (const auto event=entry.timers.take(id);event &&
                        runGameplay(entry,LuaGameplay::Callback::Event,event->name,0.f,event->payload))
                        return true;
            }
            if (runGameplay(entry,LuaGameplay::Callback::FixedUpdate,{},dt)) return true;
        }
        return false;
    }

    bool hasInputHandler() const {
        return std::ranges::any_of(gameplay_,[](const auto& entry) {
            return entry.script && entry.script->has(LuaGameplay::Callback::Input);
        });
    }

    bool dispatchInteractionInput() {
        if (!playerInput_.state("interact")->pressed || novelBlocksGameplay() || !hasInputHandler()) return false;
        const auto generation=sceneGeneration_;
        for (auto& entry:gameplay_) {
            bool handled=false;
            if (runGameplay(entry,LuaGameplay::Callback::Input,"interact",0.f,nullptr,{},&handled)) return true;
            if (handled || !worldRunning()) return false;
        }
        interact();
        return sceneGeneration_!=generation;
    }

    void queueNotices(const std::vector<GameplayNotice>& events) {
        for (const auto& event:events) {
            if (notices_.size()>=256) break;
            notices_.push_back(event);
        }
    }

    bool dispatchNotices() {
        using Callback=LuaGameplay::Callback;
        const auto count=std::min<std::size_t>(notices_.size(),64);
        for (std::size_t index=0;index<count;++index) {
            const auto [name,payload]=std::move(notices_.front());
            notices_.pop_front();
            const auto callback=name=="on_item_added"?Callback::ItemAdded:
                                name=="on_item_removed"?Callback::ItemRemoved:
                                name=="on_day_changed"?Callback::DayChanged:
                                name=="on_phase_changed"?Callback::PhaseChanged:
                                name=="quest.stage_changed"?Callback::QuestStageChanged:
                                name=="quest.completed"?Callback::QuestCompleted:Callback::InventoryFull;
            for (auto& instance:gameplay_)
                if (runGameplay(instance,callback,name,0.f,payload)) return true;
        }
        return false;
    }

    static void queueScriptEvents(std::deque<cn::ScriptEvent>& destination,const auto& events,bool globalOnly=false) {
        for (const auto& event:events) {
            if (destination.size()>=256) break;
            if (!globalOnly || event.scope==cn::ScriptEventScope::Global) destination.push_back(event);
        }
    }

    bool dispatchScriptEvents(bool sameStep=false) {
        const auto count=sameStep?64:std::min<std::size_t>(scriptEvents_.size(),64);
        for (std::size_t i=0;i<count && !scriptEvents_.empty();++i) {
            const auto [name,payload,scope]=std::move(scriptEvents_.front());
            scriptEvents_.pop_front();
            if (questAction(name,false)) { syncWorld(); checkpoint(); }
            for (auto& instance:gameplay_)
                if (instance.subscriptions.contains({scope,name}) &&
                    runGameplay(instance,LuaGameplay::Callback::Event,name,0.f,payload)) return true;
        }
        return false;
    }

    void clockChanged(int previousDay,std::string_view previousPhase) {
        if (session_.clock.day()!=previousDay) queueNotices({{"on_day_changed",session_.clock.snapshot()}});
        if (session_.clock.phase()!=previousPhase) {
            queueNotices({{"on_phase_changed",session_.clock.snapshot()}});
            syncWorld();
        }
    }

    std::string startGameplay(PreparedScene& prepared,bool restoring) {
        auto& next=prepared.level;
        auto& game=prepared.state.game;
        auto& local=prepared.state.variables.at(next.id);
        prepared.canvasActions.clear();
        prepared.notices.clear();
        prepared.scriptEvents.clear();
        const auto canvasLookup=[&](std::string_view id)->std::optional<bool> {
            using Kind=cn::InteractionAction::Kind;
            if (std::ranges::none_of(next.ui,[&](const auto& entry){ return entry.first==id; })) return std::nullopt;
            auto open=!next.closedCanvases.contains(id);
            for (const auto& [operation,target]:prepared.canvasActions)
                if (target==id) open=operation==Kind::ToggleUi?!open:operation==Kind::OpenUi;
            return open;
        };
        using Callback=LuaGameplay::Callback;
        for (const auto callback:{Callback::Start,Callback::Load}) {
            if (callback==Callback::Load && !restoring) break;
            for (auto& entry:prepared.gameplay) {
                if (!entry.script->has(callback)) continue;
                try {
                    cn::MapPropEdit world(project_,next.map(),next.objectIds,next.player,next.combat());
                    const auto changes=entry.script->run(callback,game,local,{
                        .world=&world,.canvases=canvasLookup,
                        .entities=[&](std::string_view id,std::string_view desired)->std::optional<std::string> {
                            return desired.empty()?objectState(next,id,desired):std::nullopt;
                        },
                        .savedState=&scriptData(prepared.state.scripts,next.id,entry.object),
                        .inventory=&*prepared.state.containers,.clock=&*prepared.state.clock,.timers=&entry.timers,
                        .crafting=&*prepared.state.crafting,.quests=&*prepared.state.quests,.eventsAvailable=true,
                        .entityQuery=[&](std::string_view selector,bool tag) {
                            return queryEntities(next,selector,tag,&world,next.combat());
                        },
                        .animation=[&](std::string_view id,std::string_view clip) { return hasAnimation(next,id,clip); },
                        .settings=scriptSettings(next,entry.object),.buildFlags=buildFlags()
                    });
                    if (restoring && !changes.loadScene.empty())
                        throw std::runtime_error("A Lua hook cannot change the scene while restoring a save");
                    if (changes.timers) entry.timers=*changes.timers;
                    entry.subscriptions.insert(changes.subscriptions.begin(),changes.subscriptions.end());
                    if (restoring && callback==Callback::Start) {
                        // Prepare the VM's private state while keeping the checkpoint authoritative.
                        auto checkedGame=game,checkedLocal=local;
                        applyScriptVariables(changes,checkedGame,checkedLocal);
                        continue;
                    }
                    applyScriptVariables(changes,game,local);
                    if (changes.scriptState) prepared.state.scripts[next.id][entry.object]=*changes.scriptState;
                    if (changes.inventory) prepared.state.containers=*changes.inventory;
                    if (changes.clock) prepared.state.clock=*changes.clock;
                    if (changes.crafting) prepared.state.crafting=*changes.crafting;
                    if (changes.quests) prepared.state.quests=*changes.quests;
                    prepared.notices.insert(prepared.notices.end(),changes.questEvents.begin(),changes.questEvents.end());
                    queueScriptEvents(prepared.scriptEvents,changes.events);
                    prepared.notices.insert(prepared.notices.end(),changes.inventoryEvents.begin(),changes.inventoryEvents.end());
                    if (world.changed()) {
                        world.remember(prepared.state.props[next.id][next.mapId]);
                        world.apply();
                    }
                    projectVariableStates(next,game,local,prepared.state.objectStates.value(next.id,Json::object()),
                        prepared.state.props,prepared.state.clock->phase(),next.combat(),false,prepared.state.maps);
                    for (const auto& [id,clip]:changes.animations) playAnimation(next,id,clip);
                    prepared.canvasActions.insert(prepared.canvasActions.end(),changes.canvases.begin(),changes.canvases.end());
                    if (projectConditions(next,game,local,false,prepared.state.clock->phase()) && next.combat())
                        next.combat()->obstaclesChanged();
                    if (!changes.loadScene.empty()) return changes.loadScene;
                } catch (const std::exception& error) {
                    reportScriptIssue("script.runtime",next.id,entry.object,entry.asset,error.what(),
                                      callback==Callback::Start?"on_start":"on_load");
                    throw std::runtime_error(entry.object+" ("+entry.asset+"): "+error.what());
                }
            }
        }
        return {};
    }

    PreparedScene prepareScene(std::string id,SceneState state,std::string_view spawn={},std::string_view map={},
                               std::optional<SDL_FPoint> savedPlayer={}) {
        PreparedScene prepared;
        prepared.state=std::move(state);
        if (!prepared.state.containers) prepared.state.containers.emplace(containerCatalog_);
        if (!prepared.state.clock) prepared.state.clock.emplace(project_.data);
        if (!prepared.state.crafting) prepared.state.crafting.emplace(craftingCatalog_);
        if (!prepared.state.quests) prepared.state.quests.emplace(questCatalog_);
        for (int hop=sceneOpenDepth_;hop<32;++hop) {
            const auto variables=prepared.state.variables.find(id);
            prepared.level=load(project_,id,uiOverrides_,novelSources_,items_,containerCatalog_,craftingCatalog_,map,
                prepared.state.objectStates.value(id,Json::object()),&prepared.state.game,
                variables==prepared.state.variables.end()?nullptr:&variables->second);
            auto& next=prepared.level;
            auto& game=prepared.state.game;
            auto [entry,inserted]=prepared.state.variables.try_emplace(id,next.variables);
            auto& local=entry->second;
            if (!inserted) local=restoreVariables(next.variables,local);
            restoreProps(next,prepared.state.props);
            if (!spawn.empty()) {
                if (!next.map() || !next.map()->spawns.contains(std::string(spawn)))
                    throw std::runtime_error("Unknown spawn "+std::string(spawn)+" in "+id);
                next.player=next.map()->spawns.at(std::string(spawn));
            }
            if (next.music.mode==cn::MusicMode::Stop) {
                prepared.music=fs::path{};
                prepared.musicFade=next.music.fadeSeconds;
                prepared.musicLoop={};
            } else if (!next.music.asset.empty() && (next.music.mode==cn::MusicMode::Replace ||
                       (level_.id.empty() && hop==sceneOpenDepth_))) {
                prepared.music=project_.asset(next.music.asset);
                prepared.musicFade=next.music.fadeSeconds;
                prepared.musicLoop=next.music.loop;
            }
            prepared.background.reset();
            if (!next.backgroundScene.empty()) {
                const auto variables=prepared.state.variables.find(next.backgroundScene);
                prepared.background=load(project_,next.backgroundScene,uiOverrides_,novelSources_,items_,containerCatalog_,craftingCatalog_,next.backgroundMap,
                    prepared.state.objectStates.value(next.backgroundScene,Json::object()),&prepared.state.game,
                    variables==prepared.state.variables.end()?nullptr:&variables->second);
                auto& background=*prepared.background;
                restoreProps(background,prepared.state.props);
                restoreConstruction(background,prepared.state.maps);
                if (background.map() && !next.backgroundSpawn.empty())
                    background.player=background.map()->spawns.at(next.backgroundSpawn);
            }
            if (next.map()) {
                auto& progress=prepared.state.maps[{id,next.mapId}];
                progress.worldItems.seed(next.authoredItems);
                cn::applyLightConditions(*next.map(),game,local,prepared.state.clock->phase());
                next.world->combat=std::make_unique<cn::CombatWorld>(project_,*next.map(),next.combatNodes,progress.combat,
                    scriptSources_,prepared.state.health,maxHealth(game),simulationSeed_);
                if (!next.combat()->active()) next.world->combat.reset();
                for (auto& door:next.map()->doors) {
                    const auto found=progress.doors.find(door.id);
                    if (!door.openWhen && found!=progress.doors.end()) door.open=found->second;
                }
                projectConditions(next,game,local,true,prepared.state.clock->phase());
                restoreConstruction(next,prepared.state.maps);
                if (next.combat() && !progress.construction.sites.empty()) next.combat()->obstaclesChanged();
            }
            next.combatNodes.clear();
            if (savedPlayer && next.map() && cn::canWalk(*next.map(),cn::playerBody(*next.map(),*savedPlayer)) &&
                (!next.combat() || next.combat()->playerCanMove(*savedPlayer,*savedPlayer))) {
                next.player=*savedPlayer;
                projectConditions(next,game,local,true,prepared.state.clock->phase());
            }
            if (!next.npcs.empty())
                restoreNpcPositions(next,prepared.state.npcs.value(id,Json::object()).value(next.mapId,Json::object()));
            prepared.gameplay=loadGameplay(next);
            const auto redirect=startGameplay(prepared,savedPlayer.has_value());
            if (redirect.empty()) {
                for (const auto& [source,emitter]:next.audioSources) audioSourceActive(emitter,game,local);
                for (const auto& novel:next.novels)
                    if (novel.program) cn::validateNovel(*novel.program,project_,novel.mode,game,local,novel.entry);
                return prepared;
            }
            queueScriptEvents(prepared.state.globalEvents,prepared.scriptEvents,true);
            id=redirect;
            spawn={};
            map={};
        }
        throw std::runtime_error("Scene transitions form a loop");
    }

    void open(const std::string& id,const std::string& spawn={},bool save=true,std::string_view map={},bool startAutoplay=true) {
        std::optional<PreparedScene> prepared;
        try {
            prepared=prepareScene(id,sceneState(),spawn,map);
        } catch (const std::exception& error) {
            if (level_.id.empty()) throw;
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Could not open scene %s: %s",id.c_str(),error.what());
            return;
        }
        enterScene(std::move(*prepared),save,startAutoplay);
    }

    void enterScene(PreparedScene prepared,bool save,bool startAutoplay) {
        struct Opening { int& depth; ~Opening() { --depth; } };
        const Opening opening{++sceneOpenDepth_};
        ++sceneGeneration_;
        resetGameplayInput();
        approachResults_.clear();
        audio_.unloadScene();
        closeMenu();
        closePauseMenu();
        session_.gameVariables=std::move(prepared.state.game);
        session_.sceneVariables=std::move(prepared.state.variables);
        session_.mapProps=std::move(prepared.state.props);
        session_.mapProgress.swap(prepared.state.maps);
        session_.health=prepared.state.health;
        level_ = std::move(prepared.level);
        gameplay_=std::move(prepared.gameplay);
        session_.scriptState=std::move(prepared.state.scripts);
        session_.objectStates=std::move(prepared.state.objectStates);
        session_.npcProgress=std::move(prepared.state.npcs);
        session_.containers=std::move(*prepared.state.containers);
        session_.clock=std::move(*prepared.state.clock);
        session_.crafting=std::move(*prepared.state.crafting);
        session_.quests=std::move(*prepared.state.quests);
        notices_.clear();
        scriptEvents_=std::move(prepared.state.globalEvents);
        deferredInteractions_.clear();
        grabbedProp_.clear();
        if (level_.world) level_.world->effects.reset(simulationSeed_.value_or(0));
        itemMenu_.reset();
        worldStorage_.reset();
        buildPreview_.reset();
        queueNotices(prepared.notices);
        queueScriptEvents(scriptEvents_,prepared.scriptEvents);
        closeNovel();
        if (prepared.music) {
            sceneMusic_=*prepared.music;
            sceneMusicLoop_=prepared.musicLoop;
            audio_.transitionMusic(sceneMusic_,prepared.musicFade,sceneMusicLoop_);
        }
        worldTime_=0.;
        strikeRequested_=false;
        inventoryOpen_=false;
        inventorySelected_=-1;
        background_=std::move(prepared.background);
        worldPress_.reset();
        syncAudio();
        hover_.clear();
        press_.clear();
        block_.clear();
        focus_ = -1;
        openCanvases_.clear();
        std::ranges::stable_sort(level_.ui,{},[](const auto& layer){ return layer.second.order; });
        for (const auto& [id,document]:level_.ui)
            if (!level_.closedCanvases.contains(id)) openCanvases_.push_back({id,false});
        reloadUi();
        for (const auto& [operation,id]:prepared.canvasActions) setCanvas(operation,id);
        restoreWorldPresentation();
        if (startAutoplay && !level_.autoplay.empty()) showNovel(level_.autoplay);
        if (save) checkpoint();
    }

    bool hasModalInterface() const {
        return worldStorage_ || pauseMenuOpen_ || menu_!=Menu::None ||
            std::ranges::any_of(openCanvases_,[&](const auto& entry) {
                return presentsCanvas(entry.id) && canvas(entry.id)->modal;
            });
    }

    const cn::UiDocument* canvas(std::string_view id) const {
        const auto layer=std::ranges::find_if(level_.ui,[&](const auto& item){ return item.first==id; });
        return layer==level_.ui.end()?nullptr:&layer->second;
    }

    bool presentsCanvas(std::string_view id) const {
        if (level_.usesViewports()) {
            const auto* layer=level_.gameScreen->canvas(id);
            return layer && (layer->targetCamera.empty() ||
                std::ranges::find(level_.screenCameras,layer->targetCamera,&ScreenCamera::id)!=level_.screenCameras.end());
        }
        if (!level_.gameScreen || !level_.drawWorld) return true;
        const auto* layer=level_.gameScreen->canvas(id);
        // The Preview camera fills the output, including the letterbox bars.
        return layer && layer>level_.gameScreen->camera();
    }

    void showCanvas(const OpenCanvas& entry,bool modalBelow) {
        auto document=*canvas(entry.id);
        if (entry.dismissOnEscape && !level_.gameScreen) {
            // Documents opened by gameplay sit above the authored HUD and below the system menus.
            constexpr int top=std::numeric_limits<int>::max()-2;
            if (!document.hasPriority || document.modal || modalBelow) document.order=top;
            document.modal=document.modal || modalBelow;
        }
        ui().open("hud:"+entry.id,document,entry.dismissOnEscape);
        if (level_.usesViewports()) {
            const auto* layer=level_.gameScreen->canvas(entry.id);
            if (!layer->targetCamera.empty()) {
                const auto camera=std::ranges::find(level_.screenCameras,layer->targetCamera,&ScreenCamera::id);
                ui_->setViewport("hud:"+entry.id,camera->viewport);
            }
        }
    }

    bool canvasOpen(std::string_view id) const {
        return std::ranges::find(openCanvases_,id,&OpenCanvas::id)!=openCanvases_.end();
    }

    const OpenCanvas* escapeCanvas() const {
        if (openCanvases_.empty()) return nullptr;
        if (!level_.gameScreen) return openCanvases_.back().dismissOnEscape?&openCanvases_.back():nullptr;
        const auto first=openCanvases_.rbegin(),last=openCanvases_.rend();
        const auto modal=std::find_if(first,last,[&](const auto& entry){
            return presentsCanvas(entry.id) && canvas(entry.id)->modal;
        });
        if (modal!=last) return modal->dismissOnEscape?&*modal:nullptr;
        const auto dismissible=std::find_if(first,last,[&](const auto& entry){
            return entry.dismissOnEscape && presentsCanvas(entry.id);
        });
        return dismissible==last?nullptr:&*dismissible;
    }

    void refreshCanvasModality() {
        if (level_.gameScreen) {
            ui_->focusHighestModal();
            return;
        }
        bool modalBelow=false;
        for (const auto& entry:openCanvases_) {
            const auto modal=canvas(entry.id)->modal;
            if (entry.dismissOnEscape) ui_->setModal("hud:"+entry.id,modal || modalBelow);
            modalBelow=modalBelow || modal;
        }
    }

    void setCanvas(cn::InteractionAction::Kind operation,const std::string& id) {
        using Kind=cn::InteractionAction::Kind;
        const auto* target=canvas(id);
        if (!target) {
            if (level_.gameScreen && !level_.gameScreen->containsCanvas(id))
                throw std::runtime_error("Canvas is missing from Game Screen: "+id);
            throw std::runtime_error("Unknown scene Canvas "+id);
        }
        const auto found=std::ranges::find(openCanvases_,id,&OpenCanvas::id);
        const auto presented=presentsCanvas(id);
        const auto opening=operation==Kind::OpenUi || (operation==Kind::ToggleUi && found==openCanvases_.end());
        if (opening) {
            if (found!=openCanvases_.end()) return;
            const OpenCanvas entry{id,true};
            if (presented) {
                ui().setVariables(session_.gameVariables,session_.sceneVariables.at(level_.id));
                const auto modalBelow=std::ranges::any_of(openCanvases_,[&](const auto& open){ return canvas(open.id)->modal; });
                showCanvas(entry,modalBelow);
            }
            if (level_.gameScreen) {
                const auto position=std::ranges::lower_bound(openCanvases_,target->order,{},
                    [&](const OpenCanvas& open){ return canvas(open.id)->order; });
                openCanvases_.insert(position,entry);
            } else openCanvases_.push_back(entry);
        } else {
            if (found==openCanvases_.end()) return;
            if (presented) ui_->close("hud:"+id);
            openCanvases_.erase(found);
        }
        if (!presented) return;
        if (!opening || level_.gameScreen) refreshCanvasModality();
        if (previewHost_) previewHost_->clearKeys();
        worldPress_.reset();
        press_.clear();
        strikeRequested_=false;
        itemMenu_.reset();
    }

    void reloadUi() {
        uiNovel_.clear();
        novelReading_={};
        if (ui_) { ui_->clear(); ui_->setLanguage(language_); }
        if (ui_ || !openCanvases_.empty()) ui().setVariables(session_.gameVariables,session_.sceneVariables.at(level_.id));
        bool modalBelow=false;
        for (const auto& entry:openCanvases_) {
            if (!presentsCanvas(entry.id)) continue;
            showCanvas(entry,modalBelow);
            modalBelow=modalBelow || canvas(entry.id)->modal;
        }
        if (worldStorage_) showWorldStorage();
        if (setupUi_) setupUi_(level_.id,ui());
    }

    cn::ResponsiveUi& ui() {
        if (!ui_) {
            ui_=std::make_unique<cn::ResponsiveUi>(renderer_.get(),project_.root());
            ui_->setLanguage(language_);
            ui_->setSourceOverrides(uiOverrides_);
            ui_->setTranslations([this](const std::string& text){ return translate(text); });
        }
        return *ui_;
    }

    void restoreWorldPresentation() {
        if (level_.usesViewports()) {
            SDL_SetRenderLogicalPresentation(renderer_.get(),0,0,SDL_LOGICAL_PRESENTATION_DISABLED);
            return;
        }
        int width=0,height=0;
        SDL_GetRenderOutputSize(renderer_.get(),&width,&height);
        const auto mode=width>0 && height>0 && (width<level_.width || height<level_.height)?
            SDL_LOGICAL_PRESENTATION_LETTERBOX:SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
        if (!SDL_SetRenderLogicalPresentation(renderer_.get(),level_.width,level_.height,mode))
            throw std::runtime_error(SDL_GetError());
    }

    bool worldStorageAvailable() const {
        return worldStorage_ && session_.health>0 && level_.playerContainer==worldStorage_->bag &&
            std::ranges::any_of(level_.triggers,[&](const auto& trigger) {
                return trigger.id==worldStorage_->object && trigger.container==worldStorage_->storage &&
                    available(trigger) && distanceTo(trigger.bounds)<trigger.reach;
            });
    }

    void showWorldStorage() {
        const auto file=project_.asset(cn::containerWorldCanvas);
        const auto draft=uiOverrides_.find(file);
        auto layout=draft==uiOverrides_.end()?cn::uiDocument(file,cn::UiRole::Rpg)
            :cn::uiDocument(file,draft->second,cn::UiRole::Rpg);
        layout.order=std::numeric_limits<int>::max()-2;
        ui().open("world-storage",layout,true);
    }

    void closeWorldStorage() {
        if (!worldStorage_) return;
        worldStorage_.reset();
        itemMenu_.reset();
        ui_->close("world-storage");
        ui_->focusHighestModal();
        if (previewHost_) previewHost_->clearKeys();
    }

    bool openWorldStorage(const SceneInstance::Trigger& trigger) {
        const auto& bag=level_.playerContainer;
        const auto& storage=trigger.container;
        if (bag==storage || !containerCatalog_.containers.contains(bag) || !containerCatalog_.containers.contains(storage))
            return false;
        showWorldStorage();
        worldStorage_.emplace(WorldStorage{trigger.id,bag,storage,trigger.label});
        itemMenu_.reset();
        worldPress_.reset();
        press_.clear();
        strikeRequested_=false;
        if (previewHost_) previewHost_->clearKeys();
        return true;
    }

    bool accessContainer(std::string& id) const {
        if (!worldStorage_) return !id.starts_with('@');
        if (!worldStorageAvailable()) return false;
        if (id=="@bag") id=worldStorage_->bag;
        else if (id=="@storage") id=worldStorage_->storage;
        else return false;
        return true;
    }

    bool drawUi(cn::FrameProfile* profile=nullptr) {
        if (worldStorage_ && !worldStorageAvailable()) closeWorldStorage();
        const auto* novel=activeNovel();
        const auto* document=novel && novel->ui?&*novel->ui:nullptr;
        if (ui_ || document) ui().setVariables(session_.gameVariables,session_.sceneVariables.at(level_.id));
        if (document && uiNovel_!=novel->id) {
            auto view=*document;
            if (level_.gameScreen) view.order=std::numeric_limits<int>::max()-3;
            ui().open("novel",view);
            uiNovel_=novel->id;
        } else if (!document && !uiNovel_.empty()) {
            ui_->close("novel");
            uiNovel_.clear();
        }
        if (!ui_ || ui_->empty()) return false;
        cn::UiState state;
        state.title=project_.name();
        state.gameDay=session_.clock.day();
        state.dayPhase=session_.clock.phase();
        state.daySeconds=session_.clock.seconds();
        for (const auto& [id,definition]:questCatalog_) {
            const auto progress=session_.quests.status(id);
            if (!progress.at("unlocked").get<bool>()) continue;
            for (const auto& goal:progress.at("objectives")) {
                const auto title=translateKey("quest."+id+".title",definition.title)+" · "+
                    translateKey("quest."+id+"."+progress.at("stage").get<std::string>()+"."+goal.at("id").get<std::string>(),
                                 goal.at("title"));
                const auto count=goal.at("count").dump()+"/"+goal.at("target").dump();
                state.questObjectives.push_back({id+"/"+goal.at("id").get<std::string>(),title,count,{},
                    progress.at("ready").get<bool>()?"quest.claim "+id:std::string{}});
            }
        }
        for (const auto& [id,recipe]:craftingCatalog_.recipes) {
            cn::UiListRow row{id,translateKey("recipe."+id+".name",recipe.name),recipe.station,{},"craft.start "+id};
            row.disabled=!session_.crafting.canCraft(id,session_.containers,session_.gameVariables);
            state.recipes.push_back(std::move(row));
        }
        for (const auto& [id,station]:craftingCatalog_.stations) {
            const auto orders=session_.crafting.queue(id);
            for (std::size_t i=0;i<orders.size();++i) {
                const auto recipe=orders[i].at("recipe").get<std::string>();
                const auto number=std::to_string(i+1);
                const auto seconds=static_cast<int>(std::ceil(orders[i].at("seconds").get<double>()));
                state.craftQueue.push_back({id+"-"+number,translateKey("recipe."+recipe+".name",craftingCatalog_.recipes.at(recipe).name),
                    id+" · "+std::to_string(seconds)+" s",{},"craft.cancel "+id+" "+number});
            }
        }
        const auto appendContainer=[&](const std::string& container,const std::string& key,std::string title) {
            const auto& definition=containerCatalog_.containers.at(container);
            state.itemContainers.push_back({key,std::move(title),{},{},"items.sort "+key});
            for (int index=1;index<=definition.capacity;++index) {
                cn::UiItemSlot slot;
                slot.index=index;
                slot.container=key;
                slot.dropKey=key+" "+std::to_string(index);
                slot.action=(worldStorage_?"items.pick ":"items.select ")+slot.dropKey;
                slot.selected=worldStorage_?worldStorage_->selected==std::pair{container,index}:
                    session_.containers.selected(container)==index;
                if (const auto* stack=session_.containers.stack(container,index)) {
                    slot.id=stack->item;
                    slot.count=stack->count;
                    slot.quality=stack->quality;
                    const auto& item=containerCatalog_.items.at(slot.id);
                    slot.name=translateKey("item."+stack->item+".name",item.name);
                    slot.description=translateKey("item."+stack->item+".description",item.description);
                    slot.icon=item.icon;
                    slot.category=item.category;
                    slot.weight=item.weight;
                    if (itemMenu_ && itemMenu_->first==container && itemMenu_->second==index) {
                        slot.contextMenu=true;
                        if (!worldStorage_ && !item.useEvent.empty())
                            state.itemMenu.push_back({"item-menu-use",translate("Use"),{},{},"items.use "+slot.dropKey});
                        bool split=false,merge=false;
                        const auto limit=std::min(item.stackLimit,definition.stackLimit);
                        for (int other=1;other<=definition.capacity;++other) {
                            if (other==index) continue;
                            const auto* destination=session_.containers.stack(container,other);
                            if (!destination) split=split || slot.count>1;
                            else if (destination->item==slot.id && destination->quality==slot.quality && destination->count<limit)
                                merge=true;
                        }
                        if (split) state.itemMenu.push_back({"item-menu-split",translate("Split in half"),{},{},"items.half "+slot.dropKey});
                        if (merge) state.itemMenu.push_back({"item-menu-merge",translate("Merge stacks"),{},{},"items.collect "+slot.dropKey});
                        const auto addMove=[&](const std::string& target,const std::string& targetKey,const std::string& title) {
                            if (target==container || !session_.containers.canAdd(target,slot.id,slot.count,slot.quality)) return;
                            state.itemMenu.push_back({"item-menu-move-"+targetKey,translate("Move to")+" "+title,{}, {},
                                                      "items.relocate "+slot.dropKey+" "+targetKey});
                        };
                        if (worldStorage_) {
                            addMove(worldStorage_->bag,"@bag",translate("Bag"));
                            addMove(worldStorage_->storage,"@storage",translate(worldStorage_->label));
                        } else for (const auto& [target,rules]:containerCatalog_.containers)
                            if (!target.starts_with('@')) addMove(target,target,target);
                    }
                } else slot.name=translate("Empty");
                state.itemSlots.push_back(std::move(slot));
            }
        };
        if (worldStorage_) {
            appendContainer(worldStorage_->bag,"@bag",translate("Bag"));
            appendContainer(worldStorage_->storage,"@storage",translate(worldStorage_->label));
        } else for (const auto& [container,definition]:containerCatalog_.containers)
            if (!container.starts_with('@')) appendContainer(container,container,container);
        cn::applyRpgUiVariables(state,session_.gameVariables,session_.sceneVariables.at(level_.id),translate("Encounter"));
        if (level_.combat() && level_.combat()->engaged() && !cn::combatSafeAt(*level_.map(),level_.player)) {
            state.hasLives=true;
            state.lives=level_.combat()->lives();
            state.lifeSlots.assign(maxHealth(),0);
            std::fill_n(state.lifeSlots.begin(),state.lives,1);
            if (state.lives==0) state.encounter=translate("Press R to return");
        }
        state.inNovel=novel!=nullptr;
        state.inventoryAvailable=level_.map() && !items_.layout.empty() && !novelBlocksGameplay() && session_.health>0;
        state.inventoryOpen=inventoryOpen_;
        state.inventoryNotice=inventoryOpen_ || inventoryNoticeTime_>0.f?inventoryNotice_:std::string{};
        if (inventoryOpen_) cn::applyInventoryUi(state,items_,session_.inventory,inventoryFocus_,inventorySelected_,
                                                [this](const auto& text){return translate(text);});
        state.canResume=!saveFile_.empty() && fs::is_regular_file(saveFile_);
        state.saveSlots=saveSlots_;
        state.novelHistory=historyView_;
        state.novelPlaybackAvailable=novelPlaybackAvailable();
        state.novelAuto=playback_==Playback::Auto;
        state.novelSkip=playback_==Playback::Skip;
        state.novelCanSkip=canSkipLine_;
        state.novelCanRollback=!novelRollback_.empty();
        state.menuNotice=menuNotice_;
        state.savingSlots=menu_==Menu::Save;
        state.canSaveNovel=canSaveGame();
        state.hasSaveMenu=!saveLayout_.empty();
        state.hasSettingsMenu=!settingsLayout_.empty();
        state.hasHistoryMenu=!historyLayout_.empty();
        state.hasNovelEndings=!endingTitles_.empty();
        state.hasNovelRoutes=project_.data.value("trackNovelRoutes",false);
        state.novelRouteMap=menu_==Menu::Routes;
        if (state.novelRouteMap) {
            for (const auto& [key,edge]:novelRoutes_.items())
                state.rows.push_back({key,edge.value("menu",std::string{}),edge.value("caption",std::string{}),{},
                                      edge.value("target",std::string{})});
        }
        if (menu_==Menu::Endings) {
            state.novelEndingsTotal=static_cast<int>(endingTitles_.size());
            state.novelCompletedRuns=static_cast<int>(endingRuns_.size());
            for (const auto& [id,title]:endingTitles_) {
                const bool unlocked=seenEndings_.contains(id);
                if (unlocked) ++state.novelEndingsSeen;
                state.rows.push_back({id,unlocked?translateKey("ending."+id,title):translate("Locked ending"),{},{},{},{},!unlocked,{}});
            }
        }
        state.textSize=textSize_;
        state.masterVolume=masterVolume_;
        state.novelInstantText=novelInstantText_;
        state.novelChoiceCountdown=static_cast<int>(std::ceil(novelChoiceTime_));
        if (textNovel_) {
            const auto& frame=textNovel_->frame();
            const cn::NovelCast emptyCast;
            const auto& cast=novel->cast?*novel->cast:emptyCast;
            const auto translate=[this](const std::string& text){ return translateNovel(text); };
            cn::applyNovelFrame(state,project_,frame,novel->mode,translate,cast,
                [this](const auto& source,const auto& id){ return novelMarkup(source,id,novelArguments(source)); });
            applyNovelBackgroundMix(state);
            applyNovelActorAnimations(state,cast);
            state.novelLeftLift=spriteLift(0);
            state.novelCenterLift=spriteLift(1);
            state.novelRightLift=spriteLift(2);
            constexpr std::size_t recentMessages=4;
            const auto count=std::min(history_.size(),recentMessages);
            for (auto line=history_.end()-count;line!=history_.end();++line)
                state.novelMessages.push_back(cn::novelMessage(project_,cast,*novel->program,*line,translate,
                    [this](const auto& entry){ return historyText(entry); }));
            if (state.novelMessages.empty() && frame.wait==cn::NovelFrame::Wait::Line)
                state.novelMessages.push_back(cn::novelMessage(project_,cast,*novel->program,
                    {frame.speaker,frame.text,false,frame.speakerId},translate,
                    [this,&frame](const auto& entry){ return novelMarkup(entry.text,frame.textKey,novelArguments(entry.text)); }));
        } else if (document) {
            const auto& lines=novelLines_;
            if (line_<int(lines.size())) {
                const auto& line=lines.at(line_);
                state.speaker=translateNovel(line.value("speaker",std::string{}));
                state.text=translateNovel(line.at("text"));
                state.novelTextRml=cn::formatNovelLiteral(state.text).rml;
                const auto portrait=line.value("portrait",std::string{});
                if (!portrait.empty()) state.portrait=project_.asset(portrait).generic_string();
                state.canContinue=true;
            } else {
                const auto options=choices(*novel);
                for (std::size_t i=0;i<options.size();++i) {
                    auto text=cn::formatNovelLiteral(translateNovel(options[i]->at("text")));
                    state.choices.push_back({int(i),std::move(text.plain),std::move(text.rml)});
                }
                state.canContinue=options.empty();
            }
        }
        int width=0,height=0;
        SDL_GetRenderOutputSize(renderer_.get(),&width,&height);
        if (width<=0 || height<=0) return false;
        SDL_SetRenderLogicalPresentation(renderer_.get(),0,0,SDL_LOGICAL_PRESENTATION_DISABLED);
        const auto density=window_?SDL_GetWindowDisplayScale(window_.get()):1.f;
        if (textNovel_ && textNovel_->frame().wait==cn::NovelFrame::Wait::Line && !state.novelRadio && !state.novelTitleCard)
            applyNovelPage(state,width,height,density);
        ui_->setState(state);
        ui_->render(width,height,density,profile);
        for (const auto& issue:ui_->takeDiagnostics()) SDL_LogWarn(SDL_LOG_CATEGORY_RENDER,"%s",issue.c_str());
        if (focusNovelInput_ && menu_==Menu::None && !pauseMenuOpen_) {
            ui_->focusNovelInput();
            focusNovelInput_=false;
        }
        return true;
    }

    void applyNovelPage(cn::UiState& state,int width,int height,float density) {
        auto& reading=novelReading_;
        if (reading.width!=width || reading.height!=height || reading.density!=density || reading.textSize!=textSize_ ||
            reading.text.plain!=state.text || reading.text.rml!=state.novelTextRml) {
            const auto& frame=textNovel_->frame();
            auto text=novelMarkup(frame.text,frame.textKey,novelArguments(frame.text));
            ui_->setState(state);
            auto pages=ui_->novelPageBoundaries(text,width,height,density);
            reading={width,height,textSize_,density,std::move(text),std::move(pages)};
        }
        std::size_t start=0,finish=reading.text.plain.size();
        if (reading.pages.size()>2) {
            const auto first=std::ranges::upper_bound(reading.pages,novelPageOffset_);
            const auto end=std::min(first,reading.pages.end()-1);
            start=*(end-1);
            finish=*end;
            auto page=reading.text.slice(start,finish);
            state.text=std::move(page.plain);
            state.novelTextRml=std::move(page.rml);
        }
        auto& reveal=novelReveal_;
        if (!reveal.complete && (reveal.graphemes.empty() || start!=reveal.start || finish!=reveal.finish)) {
            const auto prior=reveal.graphemes.empty()?start:reveal.start+reveal.graphemes[reveal.shown];
            const auto fraction=reveal.progress-std::floor(reveal.progress);
            reveal.start=start;
            reveal.finish=finish;
            reveal.graphemes=cn::novelTextBoundaries(reading.text,start,finish);
            const auto pageOffset=std::clamp(prior,start,finish)-start;
            reveal.shown=static_cast<std::size_t>(std::ranges::upper_bound(reveal.graphemes,pageOffset)-reveal.graphemes.begin()-1);
            reveal.progress=float(reveal.shown)+fraction;
        }
        if (reveal.active()) {
            const auto visible=start+reveal.graphemes[reveal.shown];
            auto settled=reveal.shown;
            if (reveal.animating()) {
                const auto settledProgress=std::max(0.f,reveal.progress-reveal.delivery.duration*reveal.delivery.cps);
                settled=std::min(settled,static_cast<std::size_t>(settledProgress));
            }
            auto output=reading.text.slice(start,start+reveal.graphemes[settled]).rml;
            for (auto index=settled;index<reveal.shown;++index) {
                const auto age=(reveal.progress-float(index+1))/(reveal.delivery.duration*reveal.delivery.cps);
                const auto phase=std::clamp(age,0.f,1.f);
                const bool bounce=reveal.delivery.effect==cn::NovelDelivery::Effect::Bounce;
                const auto offset=phase<.66f?
                    -reveal.delivery.height*(1.f-std::pow(phase/.66f,2.f)):
                    -reveal.delivery.height*.22f*std::sin((phase-.66f)*3.14159265f/.34f);
                const auto style=bounce?"display:inline-block;transform:translateY("+std::to_string(offset)+"dp)":
                    "opacity:"+std::to_string(phase);
                output+="<span style=\""+style+"\">"+
                    reading.text.slice(start+reveal.graphemes[index],start+reveal.graphemes[index+1],
                                       (1.f-phase)*reveal.delivery.accentFlash).rml+"</span>";
            }
            state.novelTextRml=std::move(output);
            if (visible<finish) state.novelTextRml+="<span style=\"visibility:hidden\">"+
                reading.text.slice(visible,finish).rml+"</span>";
            if (!state.novelMessages.empty()) state.novelMessages.back().rml=state.novelTextRml;
        }
    }

    void finishNovelReveal() {
        novelReveal_.complete=true;
        audio_.stopNovelTyping();
    }

    void updateNovelReveal(float elapsed) {
        auto& reveal=novelReveal_;
        if (!reveal.active()) return;
        reveal.progress+=elapsed*reveal.delivery.cps;
        const auto next=static_cast<std::size_t>(std::min(reveal.progress,float(reveal.graphemes.size()-1)));
        bool sound=false;
        if (!reveal.delivery.sound.empty() && novelVoiceFile_.empty()) {
            const std::string_view text(novelReading_.text.plain);
            for (auto index=reveal.shown;index<next;++index) {
                if (!cn::novelGraphemeHasSpeechSound(text.substr(reveal.start+reveal.graphemes[index],
                    reveal.graphemes[index+1]-reveal.graphemes[index]))) continue;
                sound=(++reveal.voiced%static_cast<std::size_t>(reveal.delivery.soundEvery)==0) || sound;
            }
        }
        reveal.shown=next;
        const auto settling=reveal.delivery.effect==cn::NovelDelivery::Effect::Type?0.f:reveal.delivery.duration*reveal.delivery.cps;
        if (reveal.progress>=float(reveal.graphemes.size()-1)+settling) reveal.complete=true;
        if (sound) {
            const auto variation=static_cast<std::uint32_t>(reveal.voiced)*2654435761u;
            const auto signedRatio=2.f*float(variation>>16)/65535.f-1.f;
            audio_.playNovelTyping(project_.asset(reveal.delivery.sound),reveal.delivery.soundGain,
                                   1.f+signedRatio*reveal.delivery.pitchVariation);
        }
    }

    bool lastNovelPage() const {
        const auto& pages=novelReading_.pages;
        return pages.size()<3 || novelPageOffset_>=pages[pages.size()-2];
    }

    void applyNovelBackgroundMix(cn::UiState& state) const {
        const auto& mix=novelBackgroundMix_;
        if (mix.transition.mode==cn::NovelTransition::Mode::Cut) return;
        const auto progress=std::clamp(mix.elapsed/mix.transition.seconds,0.f,1.f);
        state.novelPreviousBackground=cn::novelImage(project_,mix.previous);
        if (mix.transition.mode==cn::NovelTransition::Mode::Crossfade) {
            state.novelPreviousBackgroundOpacity=1.f-progress;
        } else {
            state.novelPreviousBackgroundOpacity=progress<.5f?1.f:0.f;
            state.novelBackgroundShade=1.f-std::abs(2.f*progress-1.f);
        }
    }

    void applyNovelActorAnimations(cn::UiState& state,const cn::NovelCast& cast) const {
        for (auto& actor:state.novelActors) {
            if (const auto fade=novelActorFades_.find(actor.id);fade!=novelActorFades_.end() && fade->second.fade.entering)
                actor.opacity=1.f-fade->second.remaining/fade->second.fade.seconds;
            if (const auto hop=novelPlacedHops_.find(actor.id);hop!=novelPlacedHops_.end()) {
                const auto phase=hop->second/hopDuration;
                actor.lift=132.f*phase*(1.f-phase);
            }
        }
        for (const auto& [id,fade]:novelActorFades_) {
            if (fade.fade.entering) continue;
            auto actor=cn::novelActor(project_,fade.fade.actor,cast);
            actor.opacity=fade.remaining/fade.fade.seconds;
            state.novelActors.push_back(std::move(actor));
        }
        if (!novelActorFades_.empty()) std::ranges::stable_sort(state.novelActors,{},&cn::UiNovelActor::layer);
    }

    bool runUiActions() {
        const auto actions=ui_->takeActions();
        for (const auto& command : actions) {
            if (command.starts_with("ui.language ")) {
                const auto language=command.substr(12);
                try {
                    if (language=="en" || !cn::uiTranslations(project_.root(),language).empty()) {
                        const auto strings=cn::uiTranslations(project_.root(),language,defaultLanguage_);
                        language_=language;
                        if (!novelRevealEnabled()) finishNovelReveal();
                        strings_=strings;
                        const bool restorePause=pauseMenuOpen_;
                        const auto restoreMenu=menu_;
                        closeMenu();
                        closePauseMenu();
                        reloadUi();
                        if (restorePause) showPauseMenu();
                        if (restoreMenu!=Menu::None) showMenu(restoreMenu);
                    }
                } catch (const std::exception& error) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot change language: %s",error.what());
                }
            } else if (runMenuAction(command)) continue;
            else if (command=="pause.open") showPauseMenu();
            else if (command=="pause.resume") closePauseMenu();
            else if (command=="pause.main_menu") {
                if (pauseMenuOpen_) { checkpoint(); open(project_.startupScene()); }
            } else if (command=="inventory.toggle") toggleInventory();
            else if (command=="inventory.use") {
                if (inventoryOpen_) useInventoryItem(inventorySelected_>=0?inventorySelected_:inventoryFocus_);
            } else if (command.starts_with("inventory.slot ")) {
                const std::string_view value(command.data()+15,command.size()-15);
                int slot=-1;
                const auto end=value.data()+value.size();
                const auto read=std::from_chars(value.data(),end,slot);
                if (inventoryOpen_ && read.ec==std::errc{} && read.ptr==end && slot>=0 && slot<cn::Inventory::slotCount)
                    chooseInventorySlot(slot);
            } else if (command=="novel.auto") toggleNovelPlayback(Playback::Auto);
            else if (command=="novel.skip") toggleNovelPlayback(Playback::Skip);
            else if (command=="novel.rollback") rollbackNovel();
            else if (command.starts_with("novel.edit ")) {
                if (textNovel_ && menu_==Menu::None && !pauseMenuOpen_) textNovel_->editInput(command.substr(11));
            } else if (command.starts_with("novel.submit ")) submitNovelInput(command.substr(13));
            else if (command=="novel.cancel_input") submitNovelInput(std::nullopt);
            else if (command=="ui.continue") nextLine();
            else if (command.starts_with("ui.choose ")) {
                const auto index=std::string_view(command).substr(10);
                unsigned value=0;
                const auto end=index.data()+index.size();
                const auto parsed=std::from_chars(index.data(),end,value);
                if (parsed.ec==std::errc{} && parsed.ptr==end) choose(value);
            } else if (command.starts_with("script_event ")) {
                if (scriptEvent(std::string_view(command).substr(13))) break;
            } else action(command);
        }
        return !actions.empty();
    }

    bool handleUi(const SDL_Event& event) {
        if (!ui_ || ui_->empty()) return false;
        bool consumed=false;
        if (event.type==SDL_EVENT_MOUSE_MOTION || event.type==SDL_EVENT_MOUSE_BUTTON_DOWN ||
            event.type==SDL_EVENT_MOUSE_BUTTON_UP || event.type==SDL_EVENT_MOUSE_WHEEL || event.type==SDL_EVENT_WINDOW_MOUSE_LEAVE) {
            SDL_FPoint point{};
            if (event.type==SDL_EVENT_MOUSE_MOTION) point={event.motion.x,event.motion.y};
            else if (event.type==SDL_EVENT_MOUSE_WHEEL) point={event.wheel.mouse_x,event.wheel.mouse_y};
            else if (event.type!=SDL_EVENT_WINDOW_MOUSE_LEAVE) point={event.button.x,event.button.y};
            if (window_) {
                int width=0,height=0,pixelWidth=0,pixelHeight=0;
                SDL_GetWindowSize(window_.get(),&width,&height);
                SDL_GetWindowSizeInPixels(window_.get(),&pixelWidth,&pixelHeight);
                if (width>0 && height>0) point={point.x*pixelWidth/width,point.y*pixelHeight/height};
            }
            consumed=ui_->pointer(event,point,SDL_GetModState());
        } else if (event.type==SDL_EVENT_KEY_DOWN || event.type==SDL_EVENT_KEY_UP || event.type==SDL_EVENT_TEXT_INPUT)
            consumed=ui_->key(event);
        return runUiActions() || consumed;
    }

    Json saveData(const Json& scripts) const {
        Json save={{"saveVersion",1},{"scene",level_.id},{"map",level_.mapId},{"player",{level_.player.x,level_.player.y}},
            {"game",session_.gameVariables},{"scenes",session_.sceneVariables},{"mapState",saveMapProgress(session_.mapProgress)},{"health",session_.health},
            {"inventory",session_.inventory.save()},{"speedBoost",speedBoost_}};
        if (!gameId_.empty()) save["gameId"]=gameId_;
        if (!endingTitles_.empty()) save["novelRunId"]=novelRunId_;
        if (const auto* novel=activeNovel(); level_.saveNovel && novel) {
            save["novel"]={{"id",novel_},{"block",block_},{"line",line_}};
            if (textNovel_) save["novel"]["session"]=textNovel_->snapshot(*novel->program);
            if (novelPageOffset_) save["novel"]["pageOffset"]=novelPageOffset_;
            if (novelChoiceTime_>0.f) save["novel"]["choiceTime"]=novelChoiceTime_;
            if (novelRouteStart_)
                save["novel"]["routeStart"]={{"file",novelRouteStart_->file},{"menu",novelRouteStart_->menu},
                    {"choice",novelRouteStart_->choice},{"caption",novelRouteStart_->caption},{"line",novelRouteStart_->line}};
        }
        if (!historyLayout_.empty() || !history_.empty()) save["novelHistory"]=historyData();
        if (!session_.mapProps.empty()) save["mapObjects"]=session_.mapProps;
        if (!scripts.empty()) save["scriptState"]={{"version",1},{"scenes",scripts}};
        if (!session_.objectStates.empty()) save["objectStates"]=session_.objectStates;
        if (auto npcs=currentNpcProgress();!npcs.empty()) save["npcPositions"]=std::move(npcs);
        if (!containerCatalog_.containers.empty()) save["itemContainers"]=session_.containers.save();
        if (session_.clock.enabled()) save["clock"]=session_.clock.save();
        if (!craftingCatalog_.stations.empty()) save["crafting"]=session_.crafting.save();
        if (!questCatalog_.empty()) save["questProgress"]=session_.quests.save();
        return save;
    }

    Json historyData() const {
        auto result=Json::array();
        for (const auto& entry:history_) {
            Json item={{"speaker",entry.speaker},{"text",entry.text},{"choice",entry.choice}};
            if (!entry.speakerId.empty()) item["speakerId"]=entry.speakerId;
            if (!entry.textKey.empty()) item["textKey"]=entry.textKey;
            if (!entry.arguments.empty()) item["arguments"]=entry.arguments;
            result.push_back(std::move(item));
        }
        return result;
    }

    void writeGameSave(const fs::path& file,const std::optional<std::string>& caption={}) {
        auto scripts=session_.scriptState;
        for (auto& entry:gameplay_) {
            if (!entry.script || !entry.script->has(LuaGameplay::Callback::Save)) continue;
            try {
                const auto changes=entry.script->run(LuaGameplay::Callback::Save,session_.gameVariables,session_.sceneVariables.at(level_.id),
                    {.savedState=&scriptData(scripts,level_.id,entry.object),.clock=&session_.clock,
                     .settings=scriptSettings(level_,entry.object),.buildFlags=buildFlags()});
                if (!changes.game.empty() || !changes.scene.empty() || !changes.actions.empty() || !changes.loadScene.empty())
                    throw std::runtime_error("on_save may only change script save data: "+entry.object);
                if (changes.scriptState) scripts[level_.id][entry.object]=*changes.scriptState;
            } catch (const std::exception& error) {
                reportScriptIssue("script.runtime",level_.id,entry.object,entry.asset,error.what(),"on_save");
                throw;
            }
        }
        auto data=saveData(scripts);
        if (caption) {
            data["caption"]=*caption;
            data["metadata"]={{"savedAtUnix",std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()},{"scene",level_.id}};
            if (session_.clock.enabled()) data["metadata"]["day"]=session_.clock.day();
            else if (const auto value=session_.gameVariables.find("day");value!=session_.gameVariables.end() && value->is_number_integer())
                data["metadata"]["day"]=*value;
            if (const auto value=session_.gameVariables.find("quality");value!=session_.gameVariables.end() && value->is_number_integer())
                data["metadata"]["quality"]=*value;
            cn::writeDurableText(file,data.dump(2)+'\n');
        } else cn::writeJson(file,data);
        session_.scriptState=std::move(scripts);
    }

    bool checkpoint() {
        if (saveFile_.empty() || (!level_.map() && !level_.saveNovel)) return true;
        try {
            writeGameSave(saveFile_);
            return true;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not save: %s", error.what());
            return false;
        }
    }

    bool resume(const fs::path& file) {
        if (file.empty()) return false;
        try {
            if (!fs::is_regular_file(file)) return false;
            const auto save = cn::readJson(file);
            if (const auto version=save.find("saveVersion");version!=save.end() &&
                (!version->is_number_integer() || *version!=1)) throw std::runtime_error("Unsupported game save version");
            if (save.contains("gameId") && save.at("gameId")!=gameId_)
                throw std::runtime_error("The save belongs to another game");
            std::vector<cn::UiNovelHistoryEntry> history;
            if (save.contains("novelHistory")) {
                const auto& entries=save.at("novelHistory");
                if (!entries.is_array()) throw std::runtime_error("Invalid novel history");
                for (const auto& entry:entries)
                    history.push_back({entry.at("speaker"),entry.at("text"),entry.at("choice"),
                                       entry.value("speakerId",std::string{}),entry.value("textKey",std::string{}),
                                       entry.value("arguments",Json::object())});
            }
            const auto scene = save.at("scene").get<std::string>();
            SceneState state;
            state.game=restoreVariables(cn::variableDefaults(project_.data),save.at("game"));
            state.variables=save.at("scenes").get<decltype(session_.sceneVariables)>();
            state.maps=readMapProgress(project_,save,containerCatalog_);
            state.scripts=restoreScriptData(save);
            if (save.contains("itemContainers"))
                state.containers=cn::ItemContainers::restore(containerCatalog_,save.at("itemContainers"));
            if (save.contains("clock")) {
                state.clock.emplace(project_.data);
                state.clock->restore(save.at("clock"));
            }
            if (save.contains("crafting")) state.crafting=cn::Crafting::restore(craftingCatalog_,save.at("crafting"));
            if (save.contains("questProgress")) state.quests=cn::QuestBook::restore(questCatalog_,save.at("questProgress"));
            state.objectStates=save.value("objectStates",Json::object());
            if (!state.objectStates.is_object()) throw std::runtime_error("Invalid saved object states");
            for (const auto& states:state.objectStates) {
                if (!states.is_object() || std::ranges::any_of(states,[](const auto& state){return !state.is_string();}))
                    throw std::runtime_error("Invalid saved object state");
            }
            state.npcs=save.value("npcPositions",Json::object());
            if (!state.npcs.is_object()) throw std::runtime_error("Invalid saved NPCs");
            for (const auto& scene:state.npcs) {
                if (!scene.is_object()) throw std::runtime_error("Invalid saved NPC scene");
                for (const auto& map:scene) {
                    if (!map.is_object()) throw std::runtime_error("Invalid saved NPC map");
                    for (const auto& position:map)
                        if (!position.is_array() || position.size()!=2 || !position.at(0).is_number() ||
                            !position.at(1).is_number() || !std::isfinite(position.at(0).get<float>()) ||
                            !std::isfinite(position.at(1).get<float>()))
                            throw std::runtime_error("Invalid saved NPC position");
                }
            }
            const auto& player = save.at("player");
            if (!player.is_array() || player.size()!=2) throw std::runtime_error("Invalid saved player position");
            const SDL_FPoint point{player.at(0),player.at(1)};
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) throw std::runtime_error("Invalid saved player position");
            auto inventory=save.contains("inventory") && !items_.layout.empty()
                ?cn::Inventory::restore(items_,save.at("inventory")):cn::Inventory{};
            const auto boost=std::clamp(save.value("speedBoost",0.f),0.f,300.f);
            const auto map=save.contains("map") || save.contains("mapState")?
                save.at("map").get<std::string>():legacyMapOwner(project_,scene);
            state.props=save.value("mapObjects",Json::object());
            if (!state.props.is_object()) throw std::runtime_error("Invalid saved map objects");
            state.health=std::clamp(save.value("health",5),0,maxHealth(state.game));
            auto prepared=prepareScene(scene,std::move(state),{},map,point);
            const auto& candidate=prepared.level;
            if (!candidate.map() && !candidate.saveNovel) return false;
            if (save.contains("mapState") && candidate.mapId!=map)
                throw std::runtime_error("The saved map no longer matches scene: "+scene);
            std::optional<cn::NovelSession> restored;
            std::string novelId,entry;
            int legacyLine=0;
            std::size_t pageOffset=0;
            std::optional<float> choiceTime;
            std::optional<NovelRouteStart> routeStart;
            if (candidate.saveNovel && save.contains("novel")) {
                const auto& novel=save.at("novel");
                novelId=novel.at("id");
                entry=novel.at("block");
                legacyLine=novel.at("line").get<int>();
                const auto binding=std::ranges::find(candidate.novels,novelId,&Novel::id);
                if (novel.contains("session")) {
                    if (binding==candidate.novels.end() || !binding->program) return false;
                    cn::validateNovel(*binding->program,project_,binding->mode,prepared.state.game,
                                      prepared.state.variables.at(scene),entry);
                    restored=cn::NovelSession::restore(*binding->program,novel.at("session"));
                    if (const auto offset=novel.find("pageOffset");offset!=novel.end()) {
                        if (!offset->is_number_unsigned()) throw std::runtime_error("Invalid novel page offset");
                        pageOffset=offset->get<std::size_t>();
                    }
                    if (const auto time=novel.find("choiceTime");time!=novel.end()) {
                        choiceTime=time->get<float>();
                        if (!std::isfinite(*choiceTime) || *choiceTime<=0.f || *choiceTime>restored->frame().seconds)
                            throw std::runtime_error("Invalid novel choice timer");
                    }
                    if (const auto route=novel.find("routeStart");route!=novel.end())
                        routeStart=NovelRouteStart{route->at("file"),route->at("menu"),route->at("choice"),route->at("caption"),route->at("line")};
                    const auto validateAsset=[this](const std::string& path) {
                        if (!path.empty() && !fs::is_regular_file(project_.asset(path)))
                            throw std::runtime_error("Missing saved novel asset: "+path);
                    };
                    const auto& frame=restored->frame();
                    validateAsset(frame.background);
                    validateAsset(frame.portrait);
                    validateAsset(frame.voice);
                    if (frame.music) validateAsset(*frame.music);
                    for (const auto& sprite:frame.sprites) validateAsset(sprite);
                    for (const auto& actor:frame.placedActors) validateAsset(actor.image);
                } else if (binding!=candidate.novels.end() && !binding->program && candidate.autoplay==novelId) {
                    const auto& block=binding->script.contains("blocks")?binding->script.at("blocks").at(entry):binding->script;
                    if (!block.at("lines").is_array()) throw std::runtime_error("Invalid saved novel block");
                    for (const auto& line:block.at("lines")) meets(line,prepared.state.game);
                }
            }
            session_.inventory=std::move(inventory);
            speedBoost_=boost;
            history_=std::move(history);
            novelRunId_=save.value("novelRunId",novelRunId());
            enterScene(std::move(prepared),false,!restored);
            if (restored) {
                novel_=std::move(novelId);
                block_=std::move(entry);
                textNovel_=std::move(restored);
                novelRouteStart_=std::move(routeStart);
                presentTextNovel(*activeNovel(),save.contains("novelHistory")?NovelPresentation::Restore:NovelPresentation::Advance,pageOffset,choiceTime);
            } else if (activeNovel() && novelId==novel_ && !textNovel_) {
                block_=std::move(entry);
                filterNovelLines(story(*activeNovel()));
                line_=std::clamp(legacyLine,0,int(novelLines_.size()));
            }
            syncAudio();
            if (file==saveFile_) checkpoint();
            return true;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not continue: %s", error.what());
            return false;
        }
    }

    const Novel* activeNovel() const {
        const auto iter = std::find_if(level_.novels.begin(),level_.novels.end(),[&](const auto& item){ return item.id == novel_; });
        return iter == level_.novels.end() ? nullptr : &*iter;
    }

    bool novelPausesWorld() const {
        const auto* novel=activeNovel();
        return novel && novel->mode!=cn::NovelMode::Overlay;
    }

    bool novelBlocksGameplay() const {
        return activeNovel() && (!textNovel_ || novelPausesWorld());
    }

    bool novelPlaybackAvailable() const {
        return textNovel_ && novelPausesWorld();
    }

    void readNovelProfile() {
        if (profile_.empty() || novelProfile_.empty()) return;
        try {
            const auto file=profile_/"novel-flags.json";
            if (fs::is_regular_file(file)) novelProfile_=restoreVariables(novelProfile_,cn::readJson(file));
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot read novel profile: %s",error.what());
        }
    }

    void writeNovelProfile() {
        if (profile_.empty() || !persistNovelProfile_) return;
        try {
            fs::create_directories(profile_);
            cn::writeJson(profile_/"novel-flags.json",novelProfile_);
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot write novel profile: %s",error.what());
        }
    }

    void readNovelEndings() {
        if (profile_.empty() || endingTitles_.empty()) return;
        const auto file=profile_/"novel-endings.json";
        try {
            if (!fs::is_regular_file(file)) return;
            using Runs=decltype(endingRuns_);
            const auto saved=cn::readJson(file).at("runs").get<Runs>();
            for (const auto& [run,endings]:saved) {
                if (endings.empty()) continue;
                endingRuns_[run].insert(endings.begin(),endings.end());
                seenEndings_.insert(endings.begin(),endings.end());
            }
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot read novel endings: %s",error.what());
        }
    }

    void readNovelRoutes() {
        if (profile_.empty() || !project_.data.value("trackNovelRoutes",false)) return;
        const auto file=profile_/"novel-routes.json";
        try {
            if (!fs::is_regular_file(file)) return;
            const auto links=cn::readJson(file).at("links");
            if (!links.is_object()) throw std::runtime_error("Invalid novel route map");
            for (const auto& [key,edge]:links.items())
                if (edge.is_object()) novelRoutes_[key]=edge;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot read novel routes: %s",error.what());
        }
    }

    void recordNovelRoute(std::string target) {
        if (!novelRouteStart_ || !project_.data.value("trackNovelRoutes",false)) return;
        auto start=std::exchange(novelRouteStart_,std::nullopt);
        const auto key=Json::array({start->file,start->menu,start->choice,target}).dump();
        if (novelRoutes_.contains(key)) return;
        if (persistNovelProfile_) readNovelRoutes();
        novelRoutes_[key]={{"file",start->file},{"line",start->line},{"menu",start->menu},{"choice",start->choice},
                           {"caption",std::move(start->caption)},{"target",std::move(target)}};
        if (profile_.empty() || !persistNovelProfile_) return;
        try {
            fs::create_directories(profile_);
            cn::writeJson(profile_/"novel-routes.json",{{"version",1},{"links",novelRoutes_}});
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot save novel routes: %s",error.what());
        }
    }

    void recordNovelEndings(const std::vector<std::string>& endings) {
        if (endings.empty()) return;
        if (persistNovelProfile_) readNovelEndings();
        auto& current=endingRuns_[novelRunId_];
        const auto previous=current.size();
        current.insert(endings.begin(),endings.end());
        seenEndings_.insert(endings.begin(),endings.end());
        if (current.size()==previous || profile_.empty() || !persistNovelProfile_) return;
        try {
            fs::create_directories(profile_);
            cn::writeJson(profile_/"novel-endings.json",{{"version",1},{"runs",endingRuns_}});
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot save novel endings: %s",error.what());
        }
    }

    void readNovelProgress() {
        if (profile_.empty()) return;
        try {
            const auto file=profile_/"read-novel-lines.json";
            if (!fs::is_regular_file(file)) return;
            const auto lines=cn::readJson(file).get<decltype(readNovelLines_)>();
            readNovelLines_.insert(lines.begin(),lines.end());
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot read novel progress: %s",error.what());
        }
    }

    void markNovelLineRead() {
        if (readLineKey_.empty() || !readNovelLines_.insert(readLineKey_).second || profile_.empty() ||
            !persistNovelProgress_) return;
        try {
            readNovelProgress();
            cn::writeJson(profile_/"read-novel-lines.json",readNovelLines_);
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot save novel progress: %s",error.what());
        }
    }

    void stopNovelPlayback() {
        playback_=Playback::Manual;
        playbackDelay_=0.f;
    }

    void closeNovel() {
        novelRouteStart_.reset();
        novelReading_={};
        novelPageOffset_=0;
        novelTitleTime_=0.f;
        novelChoiceTime_=0.f;
        novelVoiceFile_.clear();
        novelBackgroundMix_={};
        finishNovelReveal();
        novelActorFades_.clear();
        novelPlacedHops_.clear();
        if (textNovel_ && textNovel_->frame().wait==cn::NovelFrame::Wait::Input && window_ && !debugOpen_)
            SDL_StopTextInput(window_.get());
        if (novelMusicActive_) audio_.transitionMusic(sceneMusic_,0.f,sceneMusicLoop_);
        novelMusicActive_=false;
        focusNovelInput_=false;
        novel_.clear();
        textNovel_.reset();
        novelRollback_.clear();
        stopNovelPlayback();
        canSkipLine_=false;
        readLineKey_.clear();
        novelHops_={};
        audio_.stopDialogue();
        toastTimeout_=0.f;
        if (!uiNovel_.empty()) {
            ui_->close("novel");
            uiNovel_.clear();
        }
    }

    const Json& story(const Novel& novel) const {
        return novel.script.contains("blocks") ? novel.script.at("blocks").at(block_) : novel.script;
    }

    bool flag(const std::string& name) const {
        return session_.gameVariables.value(name, false);
    }

    static bool meets(const Json& conditions,const Json& game) {
        const auto all=conditions.value("all",std::vector<std::string>{});
        const auto none=conditions.value("none",std::vector<std::string>{});
        const auto set=[&game](const auto& name) { return game.value(name,false); };
        return std::ranges::all_of(all,set) && std::ranges::none_of(none,set);
    }

    bool meets(const Json& conditions) const {
        if (!meets(conditions,session_.gameVariables)) return false;
        if (const auto phase=conditions.find("phase");phase!=conditions.end() && !cn::jsonStringEquals(*phase,session_.clock.phase())) return false;
        if (const auto quest=conditions.find("quest");quest!=conditions.end()) {
            const auto status=session_.quests.status(quest->at("id").get_ref<const std::string&>());
            if (status.is_null() || !status.at("unlocked")) return false;
            for (const auto* key:{"stage","completed"})
                if (quest->contains(key) && quest->at(key)!=status.at(key)) return false;
        }
        for (const auto& item:conditions.value("items",Json::array())) {
            const auto quality=item.find("quality");
            if (session_.containers.count(item.at("container").get_ref<const std::string&>(),
                                  item.at("item").get_ref<const std::string&>(),
                                  quality==item.end()?std::nullopt:std::optional{quality->get<int>()})
                <item.value("count",1)) return false;
        }
        return true;
    }

    bool playerUpgrade(std::string_view stat,const Json& variables) const {
        const auto config=project_.data.find("playerUpgrades");
        if (config==project_.data.end()) return false;
        const auto item=config->find(stat);
        return item!=config->end() && variables.value(item->get<std::string>(),false);
    }

    bool playerUpgrade(std::string_view stat) const { return playerUpgrade(stat,session_.gameVariables); }
    int maxHealth(const Json& variables) const { return 5+int(playerUpgrade("extraHeart",variables)); }
    int maxHealth() const { return maxHealth(session_.gameVariables); }

    std::vector<const Json*> choices(const Novel& novel) const {
        const auto& current = story(novel);
        const auto optionsFrom = current.value("optionsFrom", std::string{});
        const auto& source = optionsFrom.empty() ? current : novel.script.at("blocks").at(optionsFrom);
        std::vector<const Json*> available;
        const auto options = source.find("options");
        if (options == source.end()) return available;
        for (const auto& option : *options) if (meets(option)) available.push_back(&option);
        return available;
    }

    float sourceGain(const SceneInstance::Emitter& emitter) const {
        if (!level_.map() || emitter.source.range == 0.f) return emitter.source.volume;
        const auto distance = std::hypot(level_.player.x - emitter.position.x, level_.player.y - emitter.position.y);
        return emitter.source.volume * std::clamp(1.f - distance / emitter.source.range, 0.f, 1.f);
    }

    void playSource(const std::string& id, const SceneInstance::Emitter& emitter) {
        if (!emitter.active || emitter.source.asset.empty()) return;
        audio_.playSource(id,project_.asset(emitter.source.asset),emitter.source.loop,sourceGain(emitter),
                          emitter.source.bus,emitter.source.loopPoints);
    }

    void applyAudioEdit(const cn::AudioEdit& edit) {
        using Kind=cn::AudioEdit::Kind;
        const auto found=level_.audioSources.find(edit.source);
        if (found==level_.audioSources.end()) return;
        auto& emitter=found->second;
        switch (edit.kind) {
        case Kind::Play: playSource(edit.source,emitter); break;
        case Kind::Stop: audio_.stopSource(edit.source); break;
        case Kind::Volume:
            emitter.source.volume=edit.volume;
            audio_.setSourceGain(edit.source,sourceGain(emitter));
            break;
        case Kind::Bus:
            emitter.source.bus=edit.bus;
            audio_.setSourceBus(edit.source,edit.bus);
            break;
        }
    }

    static bool audioSourceActive(const SceneInstance::Emitter& emitter,const Json& game,const Json& local) {
        const auto& source=emitter.source;
        return source.enabled && (!source.enabledWhen ||
            cn::variable(*source.enabledWhen,game,local).get<bool>()==source.enabledWhenValue);
    }

    void syncAudio() {
        const auto& local = session_.sceneVariables.at(level_.id);
        for (auto& [id, emitter] : level_.audioSources) {
            const bool active=audioSourceActive(emitter,session_.gameVariables,local);
            if (active != emitter.active) {
                emitter.active = active;
                if (!active) audio_.stopSource(id);
                else if (emitter.source.playOnAwake) playSource(id, emitter);
            }
            if (active) audio_.setSourceGain(id, sourceGain(emitter));
        }
    }

    std::string applyNovelEffects(const Json& current) {
        const int cost=current.value("memoryCost",0);
        const int stars=current.value("starCost",0);
        const auto item=current.value("grantItem",std::string{});
        const auto set=current.value("setFlags",std::vector<std::string>{});
        const auto clear=current.value("clearFlags",std::vector<std::string>{});
        if (cost==0 && stars==0 && item.empty() && set.empty() && clear.empty()) return {};
        if (cost<0 || stars<0) throw std::runtime_error("Dialogue costs must be nonnegative");
        if (cost>session_.gameVariables.value("orbs",0)) return "insufficient";
        if (stars>session_.gameVariables.value("stars",0)) return "notEnoughStars";
        auto inventory=session_.inventory;
        if (!item.empty() && !inventory.grant(items_,item)) return "inventoryFull";
        auto variables=session_.gameVariables;
        if (cost>0) variables.at("orbs")=variables.at("orbs").get<int>()-cost;
        if (stars>0) variables.at("stars")=variables.at("stars").get<int>()-stars;
        for (const auto& name : set) variables.at(name)=true;
        for (const auto& name : clear) variables.at(name)=false;
        const auto oldMax=maxHealth();
        const auto oldHealth=session_.health;
        std::swap(variables,session_.gameVariables);
        std::swap(inventory,session_.inventory);
        session_.health+=maxHealth()-oldMax;
        if (!checkpoint()) {
            std::swap(variables,session_.gameVariables);
            std::swap(inventory,session_.inventory);
            session_.health=oldHealth;
            return "saveFailed";
        }
        if (level_.combat() && session_.health!=oldHealth) level_.combat()->setMaxHealth(maxHealth());
        syncWorld();
        return {};
    }

    void novelFailure(const Novel& novel,const Json& current,const std::string& error) {
        const auto target=current.value("onFailure",Json::object()).value(error,std::string{});
        if (!target.empty()) openBlock(novel,target);
        else {
            closeNovel();
            inventoryNotice(translate("Couldn’t save courtyard progress."));
        }
    }

    void filterNovelLines(const Json& block) {
        novelLines_=Json::array();
        for (const auto& line : block.at("lines")) if (meets(line)) novelLines_.push_back(line);
    }

    void openBlock(const Novel& novel, const std::string& block) {
        block_=block;
        line_=0;
        std::set<std::string> visited;
        while (story(novel).contains("branches")) {
            if (!visited.insert(block_).second) throw std::runtime_error("Dialogue branches form a cycle");
            const auto& branches=story(novel).at("branches");
            const auto next=std::ranges::find_if(branches,[this](const auto& branch) { return meets(branch); });
            if (next==branches.end()) throw std::runtime_error("Dialogue branches need a matching destination");
            block_=next->at("next");
        }
        const auto& current=story(novel);
        filterNovelLines(current);
        if (!current.value("commitOnComplete",false) || novelLines_.empty()) {
            const auto error=applyNovelEffects(current);
            if (!error.empty()) { novelFailure(novel,current,error); return; }
        }
        if (const auto sound = current.value("sound", std::string{}); !sound.empty())
            audio_.playSceneSound(project_.asset(sound));
        if (novelLines_.empty() && choices(novel).empty()) nextLine();
    }

    bool showNovel(const std::string& id,std::string_view entry={},int sourceLine=0,bool still=false) {
        const auto target=std::ranges::find(level_.novels,id,&Novel::id);
        if (target==level_.novels.end()) return false;
        if (textNovel_ && target->mode==cn::NovelMode::Overlay && novel_==id && entry.empty()) return true;
        closeNovel();
        novel_=id;
        if (target->program) {
            if (entry.empty()) entry=target->entry;
            cn::validateNovel(*target->program,project_,target->mode,session_.gameVariables,session_.sceneVariables.at(level_.id),entry);
            textNovel_.emplace(*target->program,entry);
            block_=entry.empty()?(target->program->entries.contains("start")?"start":target->program->labels.front()):std::string(entry);
            if (novelPausesWorld()) {
                worldPress_.reset();
                press_.clear();
                strikeRequested_=false;
            }
            if (sourceLine) {
                textNovel_->seek(*target->program,session_.gameVariables,session_.sceneVariables.at(level_.id),sourceLine,novelProfile_);
                syncWorld();
                presentTextNovel(*target,still?NovelPresentation::Still:NovelPresentation::Advance);
            } else advanceTextNovel(*target);
        } else {
            if (!entry.empty() || sourceLine) throw std::runtime_error("Starting from a label or line requires a text .novel");
            toastTimeout_=target->mode==cn::NovelMode::Overlay?target->script.value("seconds",4.5f):0.f;
            openBlock(*target,target->script.value("entry",std::string{}));
        }
        return true;
    }

    float spriteLift(std::size_t slot) const {
        const auto phase=novelHops_[slot]/hopDuration;
        return 132.f*phase*(1.f-phase);
    }

    void advanceTextNovel(const Novel& novel) {
        const auto actors=textNovel_->frame().actors;
        const auto previousBackground=textNovel_->frame().background;
        const auto previousProfile=novelProfile_;
        textNovel_->advance(*novel.program,session_.gameVariables,session_.sceneVariables.at(level_.id),&novelProfile_);
        if (novelProfile_!=previousProfile) writeNovelProfile();
        const auto& frame=textNovel_->frame();
        recordNovelEndings(frame.endings);
        if (!frame.endings.empty()) recordNovelRoute("ending:"+frame.endings.front());
        else if (!frame.menuKey.empty()) recordNovelRoute(frame.menuKey);
        else if (frame.wait==cn::NovelFrame::Wait::LoadScene) recordNovelRoute("scene:"+frame.scene);
        else if (frame.wait==cn::NovelFrame::Wait::End) recordNovelRoute("end");
        if (frame.backgroundTransition && previousBackground!=frame.background) {
            novelBackgroundMix_=playback_==Playback::Skip || frame.backgroundTransition->mode==cn::NovelTransition::Mode::Cut?
                NovelBackgroundMix{}:NovelBackgroundMix{previousBackground,*frame.backgroundTransition};
        }
        for (std::size_t i=0;i<novelHops_.size();++i)
            if (actors[i]!=frame.actors[i] || frame.sprites[i].empty()) novelHops_[i]=0.f;
        for (const auto& [operation,id]:frame.canvases) {
            if (canvas(id)) setCanvas(operation,id);
            else if (level_.id!=cn::novelPreviewScene)
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Unavailable scene Canvas %s",id.c_str());
        }
        presentTextNovel(novel);
    }

    float autoLineDelay(const cn::NovelFrame& frame) const {
        const auto length=std::ranges::count_if(novelText(frame.text,frame.textKey),[](unsigned char ch){ return (ch&0xc0)!=0x80; });
        return frame.seconds>0.f?frame.seconds:std::clamp(.85f+float(length)*.021f,1.3f,6.f);
    }

    bool novelRevealEnabled() const {
        // Per-grapheme spans interrupt joins and change the order of right-to-left text.
        return novelReveal_.delivery.cps>0.f && !novelInstantText_ && !cn::novelUsesRightToLeftLayout(language_);
    }

    void prepareNovelPlayback(const Novel& novel,bool recordHistory) {
        const auto& frame=textNovel_->frame();
        canSkipLine_=false;
        readLineKey_.clear();
        if (recordHistory && frame.wait==cn::NovelFrame::Wait::Line && !frame.titleCard && (novelPlaybackAvailable() || novel.cast))
            history_.push_back({frame.speaker,frame.text,false,frame.speakerId,frame.textKey,novelArguments(frame.text)});
        if (frame.wait!=cn::NovelFrame::Wait::Line || !novelPlaybackAvailable()) {
            stopNovelPlayback();
            return;
        }
        readLineKey_=novel.program->file.lexically_relative(project_.root()).generic_string()+":"+
            std::to_string(novel.program->revision)+":"+std::to_string(frame.line);
        canSkipLine_=readNovelLines_.contains(readLineKey_);
        if (playback_==Playback::Skip && !canSkipLine_) stopNovelPlayback();
        if (playback_==Playback::Skip) playbackDelay_=.10f;
        else if (playback_==Playback::Auto) playbackDelay_=autoLineDelay(frame);
    }

    void toggleNovelPlayback(Playback mode) {
        if (!novelPlaybackAvailable() || textNovel_->frame().wait!=cn::NovelFrame::Wait::Line ||
            (mode==Playback::Skip && !canSkipLine_)) return;
        if (playback_==mode) {
            stopNovelPlayback();
            return;
        }
        playback_=mode;
        playbackDelay_=mode==Playback::Auto?autoLineDelay(textNovel_->frame()):.10f;
        if (mode==Playback::Skip) {
            audio_.stopDialogue();
            finishNovelReveal();
            novelBackgroundMix_={};
            novelActorFades_.clear();
            novelPlacedHops_.clear();
        }
    }

    void rememberNovelPosition() {
        if (!novelPlaybackAvailable() || level_.map()) return;
        constexpr std::size_t limit=128;
        novelRollback_.push_back({*textNovel_,session_.gameVariables,session_.sceneVariables.at(level_.id),history_.size(),
                                  novelHops_,novelPageOffset_,novelChoiceTime_,novelRouteStart_});
        if (novelRollback_.size()>limit) novelRollback_.pop_front();
    }

    void rollbackNovel() {
        if (novelRollback_.empty() || pauseMenuOpen_ || menu_!=Menu::None) return;
        auto point=std::move(novelRollback_.back());
        novelRollback_.pop_back();
        textNovel_=std::move(point.session);
        session_.gameVariables=std::move(point.game);
        session_.sceneVariables.at(level_.id)=std::move(point.scene);
        history_.resize(point.historySize);
        novelHops_=point.hops;
        novelRouteStart_=std::move(point.route);
        stopNovelPlayback();
        syncWorld();
        presentTextNovel(*activeNovel(),NovelPresentation::Restore,point.pageOffset,point.choiceTime);
        checkpoint();
    }

    void presentTextNovel(const Novel& novel,NovelPresentation presentation=NovelPresentation::Advance,std::size_t pageOffset=0,
                         std::optional<float> choiceTime={}) {
        using Wait=cn::NovelFrame::Wait;
        const auto& frame=textNovel_->frame();
        novelReading_={};
        novelPageOffset_=frame.wait==Wait::Line?pageOffset:0;
        novelTitleTime_=frame.titleCard?frame.seconds:0.f;
        novelChoiceTime_=frame.wait==Wait::Choice?choiceTime.value_or(frame.seconds):0.f;
        novelVoiceFile_=frame.voice.empty() && frame.wait==Wait::Line && !frame.titleCard?
            cn::novelAutoVoice(project_.data,frame.textKey,language_,defaultLanguage_):frame.voice;
        const bool still=presentation==NovelPresentation::Still;
        const bool restoring=presentation==NovelPresentation::Restore;
        audio_.stopNovelTyping();
        novelReveal_={};
        const auto source=novel.program->file.lexically_relative(project_.root()).generic_string();
        novelReveal_.delivery=cn::novelDelivery(project_.data,source,frame.speakerId,frame.textKey);
        novelReveal_.complete=still || restoring || !novelRevealEnabled() || playback_==Playback::Skip ||
            novel.mode==cn::NovelMode::Overlay || frame.wait!=Wait::Line || frame.titleCard;
        if (still || restoring) novelBackgroundMix_={};
        if (still || restoring || frame.stageCleared) {
            novelActorFades_.clear();
            novelPlacedHops_.clear();
        }
        if (!still && !restoring && playback_!=Playback::Skip) {
            const auto onStage=[&](std::string_view id) { return std::ranges::find(frame.placedActors,id,&cn::NovelPlacedActor::id)!=frame.placedActors.end(); };
            std::erase_if(novelActorFades_,[&](const auto& item) { return item.second.fade.entering!=onStage(item.first); });
            std::erase_if(novelPlacedHops_,[&](const auto& item) { return !onStage(item.first); });
            for (const auto& fade:frame.actorFades)
                novelActorFades_.insert_or_assign(fade.actor.id,NovelActorAnimation{fade,fade.seconds});
            for (const auto& id:frame.placedHops) novelPlacedHops_[id]=hopDuration;
        }
        line_=frame.line;
        focusNovelInput_=frame.wait==Wait::Input && !still;
        if (window_ && !debugOpen_) {
            if (focusNovelInput_ && !SDL_TextInputActive(window_.get())) SDL_StartTextInput(window_.get());
            else if (!focusNovelInput_ && SDL_TextInputActive(window_.get())) SDL_StopTextInput(window_.get());
        }
        if (!still && frame.music) {
            audio_.transitionMusic(frame.music->empty()?fs::path{}:project_.asset(*frame.music),0.f);
            novelMusicActive_=true;
        } else if (novelMusicActive_ && !frame.music) {
            audio_.transitionMusic(sceneMusic_,0.f,sceneMusicLoop_);
            novelMusicActive_=false;
        }
        if (!still && !restoring && playback_!=Playback::Skip)
            for (const auto& sound:frame.sounds) audio_.playSceneSound(project_.asset(sound));
        if (frame.wait != Wait::LoadScene) audio_.stopDialogue();
        toastTimeout_=0.f;
        if (!restoring)
            for (std::size_t i=0;i<novelHops_.size();++i)
                if (frame.hops[i]) novelHops_[i]=still?hopDuration*.5f:hopDuration;
        prepareNovelPlayback(novel,!restoring);
        if (!restoring && textNovel_->changedVariables()) {
            syncWorld();
            checkpoint();
        }
        if (frame.wait==Wait::LoadScene) {
            const auto target=frame.scene;
            open(target);
        } else if (frame.wait==Wait::End) {
            closeNovel();
        } else if (frame.wait==Wait::Line) {
            const bool replayLegacyVoice=!frame.voice.empty() && !novelReveal_.delivery.configured;
            if (!still && (!restoring || replayLegacyVoice) && playback_!=Playback::Skip && !novelVoiceFile_.empty())
                audio_.playDialogue(project_.asset(novelVoiceFile_));
            if (novel.mode==cn::NovelMode::Overlay) {
                const auto length=std::ranges::count_if(novelText(frame.text,frame.textKey),[](unsigned char ch){ return (ch&0xc0)!=0x80; });
                toastTimeout_=frame.seconds>0.f?frame.seconds:std::clamp(1.3f+float(length)*.045f,2.f,8.f);
            }
        }
    }

    bool choose(std::size_t index) {
        const auto* novel = activeNovel();
        if (!novel) return false;
        if (textNovel_) {
            const auto& options=textNovel_->frame().choices;
            if (textNovel_->frame().wait!=cn::NovelFrame::Wait::Choice || index>=options.size() ||
                !textNovel_->frame().choiceEnabled[index]) return false;
            rememberNovelPosition();
            if (!textNovel_->choose(index)) return false;
            const auto& frame=textNovel_->frame();
            if (!frame.menuKey.empty() && project_.data.value("trackNovelRoutes",false))
                novelRouteStart_=NovelRouteStart{novel->program->file.lexically_relative(project_.root()).generic_string(),
                    frame.menuKey,frame.choiceIds[index],options[index].empty()?frame.choiceAlts[index]:novelText(options[index],frame.choiceKeys[index]),
                    frame.line};
            if (novelPlaybackAvailable() || novel->cast)
                history_.push_back({{},options[index],true,{},textNovel_->frame().choiceKeys.at(index),novelArguments(options[index])});
            advanceTextNovel(*novel);
            return true;
        }
        if (line_ < int(novelLines_.size())) return false;
        const auto options = choices(*novel);
        if (index >= options.size()) return false;
        const auto target = options[index]->at("next").get<std::string>();
        openBlock(*novel, target);
        return true;
    }

    void submitNovelInput(std::optional<std::string> value) {
        const auto* novel=activeNovel();
        if (!novel || !textNovel_ || textNovel_->frame().wait!=cn::NovelFrame::Wait::Input ||
            menu_!=Menu::None || pauseMenuOpen_ || (value && value->size()>4096)) return;
        if (value) textNovel_->editInput(std::move(*value));
        rememberNovelPosition();
        textNovel_->submitInput(*novel->program,session_.gameVariables,session_.sceneVariables.at(level_.id),value.has_value());
        if (window_ && !debugOpen_) SDL_StopTextInput(window_.get());
        syncWorld();
        advanceTextNovel(*novel);
        checkpoint();
    }

    void nextLine(bool bypassPages=false) {
        const auto* novel = activeNovel();
        if (!novel) return;
        if (textNovel_) {
            if (textNovel_->frame().wait==cn::NovelFrame::Wait::Line) {
                if (!bypassPages && playback_!=Playback::Skip && novel->mode!=cn::NovelMode::Overlay && !textNovel_->frame().titleCard) {
                    if (novelReading_.width==0 && drawUi()) restoreWorldPresentation();
                    if (novelReveal_.active()) {
                        finishNovelReveal();
                        return;
                    }
                    const auto& pages=novelReading_.pages;
                    const auto next=std::ranges::upper_bound(pages,novelPageOffset_);
                    if (next!=pages.end() && next+1!=pages.end()) {
                        rememberNovelPosition();
                        novelPageOffset_=*next;
                        audio_.stopNovelTyping();
                        novelReveal_.graphemes.clear();
                        novelReveal_.progress=0.f;
                        novelReveal_.complete=!novelRevealEnabled();
                        if (playback_==Playback::Auto) playbackDelay_=autoLineDelay(textNovel_->frame());
                        checkpoint();
                        return;
                    }
                    if (novelReveal_.delivery.waitVoice && audio_.dialogueState()==AudioSystem::State::Playing) return;
                }
                rememberNovelPosition();
                markNovelLineRead();
                advanceTextNovel(*novel);
            }
            return;
        }
        const auto& current = story(*novel);
        const bool finishing=line_<int(novelLines_.size());
        if (finishing) ++line_;
        if (line_<int(novelLines_.size())) { if (level_.saveNovel) checkpoint(); return; }
        if (finishing && current.value("commitOnComplete",false)) {
            const auto error=applyNovelEffects(current);
            if (!error.empty()) { novelFailure(*novel,current,error); return; }
        }
        if (!choices(*novel).empty()) return;
        const auto nextBlock=current.value("nextBlock",std::string{});
        if (!nextBlock.empty()) { openBlock(*novel,nextBlock); return; }
        const auto next = current.value("next", std::string{});
        const auto spawn = current.value("spawn", std::string{});
        if (!next.empty()) open(next, spawn);
        else closeNovel();
    }

    void action(std::string command) {
        if (command.empty()) return;
        const auto space = command.find(' ');
        const auto kind = command.substr(0,space);
        const auto param = space == std::string::npos ? std::string{} : command.substr(space+1);
        if (kind == "quit") quit_ = true;
        else if (kind == "continue") { if (!resume(saveFile_) && !param.empty()) action("new_game " + param); }
        else if (kind == "new_game") {
            std::optional<PreparedScene> prepared;
            try {
                SceneState initial;
                initial.game=cn::variableDefaults(project_.data);
                prepared=prepareScene(param,std::move(initial));
            } catch (const std::exception& error) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Could not start new game: %s",error.what());
                return;
            }
            history_.clear();
            novelRunId_=novelRunId();
            session_.inventory={};
            speedBoost_=0.f;
            enterScene(std::move(*prepared),true,true);
        } else if (kind == "load_scene") open(param);
        else if (kind == "main_menu") open(project_.startupScene());
        else if (const auto operation=cn::canvasAction(kind)) setCanvas(*operation,param);
        else if (kind=="quest.signal" || kind=="quest.claim") {
            if (questAction(param,kind=="quest.claim")) { syncWorld(); checkpoint(); }
        }
        else if (kind=="set_time" || kind=="teleport") {
            std::istringstream input(param);
            std::string extra;
            bool applied=false;
            if (kind=="set_time") {
                int day;
                double seconds;
                if ((input>>day>>seconds) && !(input>>extra)) applied=setGameTime(day,seconds);
            } else {
                SDL_FPoint point{};
                if ((input>>point.x>>point.y) && !(input>>extra)) applied=teleportPlayer(point);
            }
            if (applied) { syncWorld(); checkpoint(); }
        }
        else if (kind=="craft.start") {
            if (session_.crafting.start(param,session_.containers,session_.gameVariables)) { syncWorld(); checkpoint(); }
        } else if (kind=="craft.cancel") {
            const auto separator=param.rfind(' ');
            if (separator!=std::string::npos) {
                const auto first=param.data()+separator+1,end=param.data()+param.size();
                int index=0;
                const auto parsed=std::from_chars(first,end,index);
                if (parsed.ec==std::errc{} && parsed.ptr==end &&
                    session_.crafting.cancel(std::string_view(param).substr(0,separator),index,session_.containers,session_.gameVariables)) {
                    syncWorld();
                    checkpoint();
                }
            }
        }
        else if (kind=="close_world_storage") closeWorldStorage();
        else if (kind.starts_with("items.")) {
            std::istringstream input(param);
            std::string container,target,extra;
            int slot=0,to=0,count=0;
            bool changed=false;
            if (kind=="items.pick") {
                if (!worldStorage_ || !(input>>container>>slot) || (input>>extra) || !accessContainer(container) ||
                    slot<1 || slot>containerCatalog_.containers.at(container).capacity) return;
                auto& selection=worldStorage_->selected;
                const auto clicked=std::pair{container,slot};
                if (selection==clicked) selection.reset();
                else if (selection && session_.containers.transfer(selection->first,selection->second,container,slot)) changed=true;
                else if (session_.containers.stack(container,slot)) selection=clicked;
                itemMenu_.reset();
            } else if (kind=="items.context.close") {
                itemMenu_.reset();
            } else if (kind=="items.context") {
                if ((input>>container>>slot) && !(input>>extra) && accessContainer(container) && session_.containers.stack(container,slot)) itemMenu_.emplace(container,slot);
                else itemMenu_.reset();
            } else if (kind=="items.half" || kind=="items.collect" || kind=="items.use") {
                if (worldStorage_ && kind=="items.use") return;
                if ((input>>container>>slot) && !(input>>extra) && accessContainer(container)) {
                    if (kind=="items.half") changed=session_.containers.splitHalf(container,slot);
                    else if (kind=="items.collect") changed=session_.containers.mergeStack(container,slot);
                    else if (const auto* stack=session_.containers.stack(container,slot)) {
                        const auto& use=containerCatalog_.items.at(stack->item).useEvent;
                        if (!use.empty()) queueScriptEvents(scriptEvents_,std::array{cn::ScriptEvent{use,
                            {{"container",container},{"slot",slot},{"item",stack->item},{"quality",stack->quality}}}});
                    }
                }
                itemMenu_.reset();
            } else if (kind=="items.relocate") {
                if ((input>>container>>slot>>target) && !(input>>extra) && accessContainer(container) && accessContainer(target)) changed=session_.containers.relocate(container,slot,target);
                itemMenu_.reset();
            } else if (kind=="items.sort") {
                if ((input>>container) && !(input>>extra) && accessContainer(container)) changed=session_.containers.sort(container);
            } else if (kind=="items.select") {
                if ((input>>container>>slot) && !(input>>extra) && accessContainer(container)) changed=session_.containers.select(container,slot);
            }
            else if (kind=="items.move" || kind=="items.split" || kind=="items.merge") {
                if ((input>>container>>slot>>target>>to) && accessContainer(container) && accessContainer(target)) {
                    input>>std::ws;
                    if (input.eof() || ((input>>count) && !(input>>extra))) {
                        using Transfer=cn::ItemContainers::Transfer;
                        const auto mode=kind=="items.move"?Transfer::Move:kind=="items.split"?Transfer::Split:Transfer::Merge;
                        changed=session_.containers.transfer(container,slot,target,to,count,mode);
                    }
                }
            }
            if (changed) {
                if (worldStorage_) worldStorage_->selected.reset();
                itemMenu_.reset();
                checkpoint();
            }
        }
        else if (kind == "dismiss_ui") { if (canvas(param)) setCanvas(cn::InteractionAction::Kind::CloseUi,param); }
        else if (kind == "start_novel") showNovel(param);
        else if (kind == "script_event") scriptEvent(param);
        else if (kind == "set_state") {
            const auto separator=param.find(' ');
            if (separator==std::string::npos) throw std::runtime_error("Expected set_state <object ID> <state ID>");
            if (setObjectState(param.substr(0,separator),param.substr(separator+1),session_.gameVariables,session_.sceneVariables.at(level_.id))) {
                syncWorld();
                checkpoint();
            }
        }
        else if (kind == "toggle_light") {
            if (!level_.map()) return;
            auto& lights = level_.map()->lights;
            const auto light = std::find_if(lights.begin(), lights.end(), [&](const auto& item) { return item.id == param; });
            if (light == lights.end()) throw std::runtime_error("Unknown light " + param);
            if (!light->enabledWhen) light->enabled = !light->enabled;
        } else if (kind == "command") {
            const auto arg = param.find(' ');
            const auto name = param.substr(0,arg);
            const auto found = commands_.find(name);
            if (found == commands_.end()) throw std::runtime_error("Unregistered C++ action " + name);
            const auto target = found->second(arg==std::string::npos?std::string_view{}:std::string_view(param).substr(arg+1));
            if (!target.empty()) open(target);
        } else if (const auto effect=cn::resolveModuleAction(project_.data,kind,param)) {
            cn::setVariable(effect->variable,session_.gameVariables,session_.sceneVariables.at(level_.id),effect->value);
            syncWorld();
            checkpoint();
        } else throw std::runtime_error("Unknown UI action " + kind);
    }

    SDL_FRect playerBody(float x, float y) const {
        return cn::playerBody(*level_.map(),{x,y});
    }

    bool available(const SceneInstance::Trigger& trigger) const {
        if ((!trigger.container.empty() || !std::holds_alternative<std::monostate>(trigger.production)) &&
            !worldObjectVisible(trigger.id)) return false;
        if (const auto* resource=std::get_if<cn::ResourceNode>(&trigger.production)) {
            if (resourceProgress(trigger.id).depleted) return false;
            if (!resource->depletedState.empty() &&
                level_.objectStates.value(trigger.id,std::string{})==resource->depletedState) return false;
        }
        return meets(trigger.conditions) && (trigger.actions.empty() ||
            std::ranges::any_of(trigger.actions,[&](const auto& entry){ return meets(entry.conditions); })) && (!trigger.require ||
            cn::variable(*trigger.require, session_.gameVariables, session_.sceneVariables.at(level_.id)).get<bool>());
    }

    static bool projectConditions(SceneInstance& level,const Json& game,const Json& local,bool entering,std::string_view phase) {
        if (!level.map()) return false;
        const auto player=cn::playerBody(*level.map(),level.player);
        bool collisionChanged=false;
        for (auto& entry:level.map()->conditionalObstacles) {
            const bool active=cn::variable(entry.activeWhen,game,local).get<bool>()==entry.activeWhenValue;
            collisionChanged|=std::exchange(entry.active,active)!=active;
        }
        cn::applyLightConditions(*level.map(),game,local,phase);
        for (auto& light:level.map()->lights) {
            const auto condition=level.visibility.find(light.id);
            if (condition!=level.visibility.end()) light.conditionMet=light.conditionMet && meets(condition->second,game);
        }
        for (auto& door:level.map()->doors) {
            if (!door.openWhen) continue;
            const bool desired=cn::variable(*door.openWhen,game,local).get<bool>()==door.openWhenValue;
            if (!entering && !desired && door.open && SDL_HasRectIntersectionFloat(&player, &door.bounds)) continue;
            collisionChanged|=std::exchange(door.open,desired)!=desired;
        }
        return collisionChanged;
    }

    void syncWorld() {
        auto& local=session_.sceneVariables.at(level_.id);
        syncStateVariables(local);
        const bool changed=projectConditions(level_,session_.gameVariables,local,false,session_.clock.phase());
        if (changed && level_.combat()) level_.combat()->obstaclesChanged();
        syncAudio();
    }

    static std::optional<std::string> objectState(const SceneInstance& level,std::string_view id,std::string_view desired) {
        const auto choice=level.stateChoices.find(id);
        if (choice==level.stateChoices.end() || (!desired.empty() && !choice->second.contains(desired))) return std::nullopt;
        return level.objectStates.at(std::string(id)).get<std::string>();
    }

    static Json queryEntities(const SceneInstance& level,std::string_view selector,bool byTag,const cn::MapPropEdit* world,
                              const cn::CombatWorld* combat) {
        const auto find=[&](std::string_view id,const SceneInstance::Entity* entity) {
            auto position=world?world->position(id):std::nullopt;
            if (!position && level.map() && level.map()->playerObjectId==id) position=level.player;
            if (!position && combat) position=combat->actorPosition(id);
            if (!position && entity) position=entity->position;
            if (!position && !entity) return Json(nullptr);
            Json item={{"id",id},{"tag",entity?entity->tag:"Untagged"},{"rotation",entity?entity->rotation:0.f}};
            if (position) {
                item["x"]=position->x;
                item["y"]=position->y;
            }
            if (const auto state=objectState(level,id,{})) item["state"]=*state;
            return item;
        };
        if (!byTag) {
            const auto entity=level.entities.find(selector);
            return find(selector,entity==level.entities.end()?nullptr:&entity->second);
        }
        auto entities=Json::array();
        for (const auto& [id,entity]:level.entities)
            if (selector.empty() || entity.tag==selector) entities.push_back(find(id,&entity));
        if (level.map() && (selector.empty() || selector=="Untagged"))
            for (const auto& [id,prop]:level.map()->props)
                if (!level.entities.contains(id)) entities.push_back(find(id,nullptr));
        return entities;
    }

    static const Json* scriptSettings(const SceneInstance& level,std::string_view object) {
        const auto settings=level.scriptSettings.find(object);
        return settings==level.scriptSettings.end()?nullptr:&settings->second;
    }

    void rebuildObjectStates(SceneInstance& level,const Json& game,const Json& local,const Json& requested,const Json& props,
                             std::string_view phase,cn::CombatWorld* combat,bool active,const MapProgressTable& maps) {
        auto next=load(project_,level.id,uiOverrides_,novelSources_,items_,containerCatalog_,craftingCatalog_,level.mapId,requested,&game,&local);
        restoreProps(next,props);
        next.player=level.player;
        if (level.map() && next.map()) {
            next.map()->lamp=level.map()->lamp;
            for (auto& door:next.map()->doors) {
                const auto previous=std::ranges::find(level.map()->doors,door.id,&cn::MapDoor::id);
                if (previous!=level.map()->doors.end()) door.open=previous->open;
            }
            for (auto& light:next.map()->lights) {
                const auto previous=std::ranges::find(level.map()->lights,light.id,&cn::MapLight::id);
                if (previous!=level.map()->lights.end()) light.enabled=previous->enabled;
            }
            projectConditions(next,game,local,false,phase);
            restoreConstruction(next,maps);
            restoreNpcPositions(next,npcPositions(level));
            if (cn::canWalk(*level.map(),cn::playerBody(*level.map(),level.player)) &&
                !cn::canWalk(*next.map(),cn::playerBody(*next.map(),level.player)))
                throw std::runtime_error("New collider overlaps the player");
            *level.map()=std::move(*next.map());
            if (combat) combat->obstaclesChanged();
        }
        level.visibility=std::move(next.visibility);
        level.playerContainer=std::move(next.playerContainer);
        level.authoredItems=std::move(next.authoredItems);
        level.magnets=std::move(next.magnets);
        level.carry=std::move(next.carry);
        level.spillContainers=std::move(next.spillContainers);
        level.buildZones=std::move(next.buildZones);
        level.blueprints=std::move(next.blueprints);
        if (active && level.map()) worldItems().seed(level.authoredItems);
        level.triggers=std::move(next.triggers);
        level.npcs=std::move(next.npcs);
        level.entities=std::move(next.entities);
        for (auto& [id,animation]:next.animations) {
            const auto prior=level.animations.find(id);
            if (prior!=level.animations.end() && level.objectStates.value(id,std::string{})==
                next.objectStates.value(id,std::string{})) {
                animation.clip=prior->second.clip;
                animation.frame=prior->second.frame;
                animation.ticks=prior->second.ticks;
            }
        }
        level.animations=std::move(next.animations);
        level.cameraTarget=std::move(next.cameraTarget);
        level.cameraTargetPosition=next.cameraTargetPosition;
        for (const auto& [id,state]:next.objectStates.items()) {
            if (state==level.objectStates.at(id)) continue;
            if (level.audioSources.erase(id) && active) audio_.stopSource(id);
            if (const auto emitter=next.audioSources.find(id);emitter!=next.audioSources.end())
                level.audioSources.emplace(id,std::move(emitter->second));
        }
        level.objectStates=std::move(next.objectStates);
    }

    void projectVariableStates(SceneInstance& level,const Json& game,const Json& local,const Json& requested,
                               const Json& props,std::string_view phase,cn::CombatWorld* combat,bool active,const MapProgressTable& maps) {
        if (std::ranges::any_of(level.stateVariables,[&](const auto& binding) {
                return cn::variable(binding.second,game,local)!=level.objectStates.at(binding.first);
            })) rebuildObjectStates(level,game,local,requested,props,phase,combat,active,maps);
    }

    void syncStateVariables(Json& local) {
        if (level_.stateVariables.empty()) return;
        try {
            projectVariableStates(level_,session_.gameVariables,local,session_.objectStates.value(level_.id,Json::object()),
                session_.mapProps,session_.clock.phase(),level_.combat(),true,session_.mapProgress);
        } catch (const std::exception& error) {
            for (const auto& [id,ref]:level_.stateVariables)
                cn::setVariable(ref,session_.gameVariables,local,level_.objectStates.at(id));
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot apply state variables: %s",error.what());
        }
    }

    bool setObjectState(const std::string& object,const std::string& state,Json& game,Json& local) {
        const auto choice=level_.stateChoices.find(object);
        if (choice==level_.stateChoices.end() || !choice->second.contains(state)) return false;
        const auto binding=level_.stateVariables.find(object);
        const bool bound=binding!=level_.stateVariables.end();
        const auto previous=bound?cn::variable(binding->second,game,local):level_.objectStates.at(object);
        if (previous==state && level_.objectStates.at(object)==state) return true;
        try {
            auto requested=session_.objectStates.value(level_.id,Json::object());
            if (bound) cn::setVariable(binding->second,game,local,state);
            else requested[object]=state;
            rebuildObjectStates(level_,game,local,requested,session_.mapProps,session_.clock.phase(),level_.combat(),true,session_.mapProgress);
            if (!bound) session_.objectStates[level_.id]=std::move(requested);
            return true;
        } catch (const std::exception& error) {
            if (bound) cn::setVariable(binding->second,game,local,previous);
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot set state of %s: %s",object.c_str(),error.what());
            return false;
        }
    }

    bool questAction(std::string_view target,bool claim,int amount=1) {
        cn::QuestBook::Events events;
        const auto changed=claim?session_.quests.claim(target,session_.containers,session_.gameVariables,events):
            session_.quests.signal(target,amount,session_.containers,session_.gameVariables,events);
        queueNotices(events);
        return changed;
    }

    bool setGameTime(int day,double seconds) {
        const auto previousDay=session_.clock.day();
        const auto previousPhase=session_.clock.phase();
        if (!session_.clock.setTime(day,seconds)) return false;
        clockChanged(previousDay,previousPhase);
        return true;
    }

    bool teleportPlayer(SDL_FPoint point) {
        if (!level_.map() || !std::isfinite(point.x) || !std::isfinite(point.y) ||
            !cn::canWalk(*level_.map(),playerBody(point.x,point.y)) ||
            (level_.combat() && !level_.combat()->playerCanMove(point,point))) return false;
        grabbedProp_.clear();
        finishApproach("cancelled");
        level_.player=point;
        level_.walkTime=0.f;
        return true;
    }

    void perform(const SceneInstance::Trigger& trigger) {
        if (trigger.actions.empty()) { action(trigger.legacy); return; }
        using Kind=cn::InteractionAction::Kind;
        const auto conditionalDialogue=std::ranges::any_of(trigger.actions,[](const auto& entry) {
            return entry.kind==Kind::StartNovel && !entry.conditions.empty();
        });
        std::vector<cn::InteractionAction> actions;
        bool selectedDialogue=false;
        for (const auto& entry:trigger.actions) if (meets(entry.conditions)) {
            if (entry.kind==Kind::StartNovel && conditionalDialogue) {
                if (selectedDialogue) continue;
                selectedDialogue=true;
            }
            actions.push_back(entry);
        }
        if (actions.empty()) return;
        performActions(actions,trigger.id,trigger.onEnter);
    }

    void performActions(const std::vector<cn::InteractionAction>& actions,std::string source,bool onEnter) {
        using Kind=cn::InteractionAction::Kind;
        const auto variableAction=[](const cn::InteractionAction& entry,Json& game,Json& local) {
            if (entry.kind==Kind::SetVariable) cn::setVariable(entry.variable,game,local,entry.value);
            else if (entry.kind==Kind::ToggleVariable)
                cn::setVariable(entry.variable,game,local,!cn::variable(entry.variable,game,local).get<bool>());
        };
        std::optional<PreparedScene> destination;
        // Novels and scripts can apply their own changes or transition before the final action.
        if (const auto& last=actions.back();last.kind==Kind::LoadScene && std::ranges::none_of(actions,
                [](const auto& entry){ return entry.kind==Kind::StartNovel || entry.kind==Kind::ScriptEvent ||
                    entry.kind==Kind::SetState || entry.kind==Kind::QuestSignal ||
                    entry.kind==Kind::SetTime || entry.kind==Kind::Teleport || entry.kind==Kind::Wait; })) {
            try {
                auto state=sceneState();
                auto& local=state.variables.at(level_.id);
                for (const auto& entry:actions) variableAction(entry,state.game,local);
                destination=prepareScene(last.target,std::move(state),last.spawn,last.map);
            } catch (const std::exception& error) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Could not transition from %s: %s",source.c_str(),error.what());
                return;
            }
        }
        const auto generation=sceneGeneration_;
        for (auto current=actions.begin();current!=actions.end();++current) {
            const auto& entry=*current;
            auto& local = session_.sceneVariables.at(level_.id);
            switch (entry.kind) {
            case Kind::SetVariable:
            case Kind::ToggleVariable:
                variableAction(entry,session_.gameVariables,local);
                syncStateVariables(local);
                break;
            case Kind::StartNovel: showNovel(entry.target); break;
            case Kind::LoadScene:
                if (destination) enterScene(std::move(*destination),true,true);
                else open(entry.target,entry.spawn,true,entry.map);
                return;
            case Kind::ToggleLight: action("toggle_light " + entry.target); break;
            case Kind::PlayAudio:
                syncAudio();
                playSource(entry.target, level_.audioSources.at(entry.target));
                break;
            case Kind::StopAudio:
                syncAudio();
                audio_.stopSource(entry.target);
                break;
            case Kind::SetAudioEnabled:
                level_.audioSources.at(entry.target).source.enabled = entry.value.get<bool>();
                syncAudio();
                break;
            case Kind::ScriptEvent:
                scriptEvent(entry.target,entry.event,entry.value,onEnter?
                    LuaGameplay::Callback::EnterTrigger:LuaGameplay::Callback::Interact,source);
                break;
            case Kind::OpenUi: case Kind::CloseUi: case Kind::ToggleUi:
                setCanvas(entry.kind,entry.target);
                break;
            case Kind::SetState:
                if (!setObjectState(entry.target,entry.value.get_ref<const std::string&>(),session_.gameVariables,local)) return;
                break;
            case Kind::QuestSignal:
                questAction(entry.target,false,entry.value.get<int>());
                break;
            case Kind::SetTime:
                if (!setGameTime(entry.value.at(0),entry.value.at(1))) return;
                break;
            case Kind::Teleport:
                if (!teleportPlayer({entry.value.at(0),entry.value.at(1)})) return;
                break;
            case Kind::PlayAnimation:
                playAnimation(level_,entry.target,entry.value.get_ref<const std::string&>());
                break;
            case Kind::SpawnParticles: {
                auto point=level_.player;
                if (const auto trigger=std::ranges::find(level_.triggers,source,&SceneInstance::Trigger::id);
                    trigger!=level_.triggers.end())
                    point={trigger->bounds.x+trigger->bounds.w*.5f,trigger->bounds.y+trigger->bounds.h*.5f};
                if (level_.world) level_.world->effects.burst(point,*entry.particles);
                break;
            }
            case Kind::Wait:
                if (std::next(current)!=actions.end() && deferredInteractions_.size()<64)
                    deferredInteractions_.push_back({
                        {std::next(current),actions.end()},source,onEnter,
                        static_cast<unsigned>(std::ceil(entry.value.get<double>()*cn::simulationTicksPerSecond))
                    });
                syncWorld();
                checkpoint();
                return;
            }
            if (sceneGeneration_!=generation) return;
        }
        syncWorld();
        checkpoint();
    }

    SDL_FPoint cameraOrigin(const SceneInstance& area,const CameraView& view,int width,int height) const {
        const auto& map = *area.map();
        auto center=view.camera;
        if (view.follow || (!view.cameraTarget.empty() && view.cameraTarget==map.playerObjectId)) center=area.player;
        else if (!view.cameraTarget.empty()) {
            center=view.cameraTargetPosition;
            if (const auto npc=area.npcs.find(view.cameraTarget);npc!=area.npcs.end()) center=npc->second.position;
            if (&area==&level_ && level_.combat())
                if (const auto live=level_.combat()->actorPosition(view.cameraTarget)) center=*live;
        }
        return {
            cn::cameraOffset(center.x,width,map.columns * map.tileWidth),
            cn::cameraOffset(center.y,height,map.rows * map.tileHeight)};
    }

    SDL_FPoint cameraOrigin(const SceneInstance& area,int width,int height) const {
        return cameraOrigin(area,area,width,height);
    }

    std::optional<SDL_FPoint> worldAt(SDL_FPoint screen) const {
        if (!level_.map() || !level_.drawWorld) return {};
        if (level_.usesViewports()) {
            int width=0,height=0;
            if (!SDL_GetRenderOutputSize(renderer_.get(),&width,&height)) return {};
            for (auto iter=level_.screenCameras.rbegin();iter!=level_.screenCameras.rend();++iter) {
                const auto [x,y,w,h]=iter->viewport;
                const auto left=std::lround(x*width),top=std::lround(y*height);
                SDL_FRect bounds{float(left),float(top),float(std::lround((x+w)*width)-left),float(std::lround((y+h)*height)-top)};
                if (!SDL_PointInRectFloat(&screen,&bounds)) continue;
                const auto& view=iter->view;
                const auto scale=std::min(bounds.w/view.width,bounds.h/view.height);
                bounds.x+=(bounds.w-view.width*scale)/2.f;
                bounds.y+=(bounds.h-view.height*scale)/2.f;
                bounds.w=view.width*scale;
                bounds.h=view.height*scale;
                if (!SDL_PointInRectFloat(&screen,&bounds)) return {};
                const auto region=level_.worldViewport(view);
                const SDL_FPoint point{(screen.x-bounds.x)/scale,(screen.y-bounds.y)/scale};
                const SDL_FRect worldBounds{float(region.x),float(region.y),float(region.w),float(region.h)};
                if (!SDL_PointInRectFloat(&point,&worldBounds)) return {};
                const auto origin=cameraOrigin(level_,view,region.w,region.h);
                return SDL_FPoint{point.x-region.x+origin.x,point.y-region.y+origin.y};
            }
            return {};
        }
        const auto region=level_.worldViewport();
        if (screen.x<region.x || screen.y<region.y || screen.x>=region.x+region.w || screen.y>=region.y+region.h) return {};
        const auto origin=cameraOrigin(level_,region.w,region.h);
        return SDL_FPoint{screen.x-region.x+origin.x,screen.y-region.y+origin.y};
    }

    float distanceTo(const SDL_FRect& bounds) const {
        const auto x=std::clamp(level_.player.x,bounds.x,bounds.x+bounds.w);
        const auto y=std::clamp(level_.player.y,bounds.y,bounds.y+bounds.h);
        return std::hypot(level_.player.x-x,level_.player.y-y);
    }

    cn::WorldItems& worldItems() {
        return session_.mapProgress.at({level_.id,level_.mapId}).worldItems;
    }

    const cn::WorldItems& worldItems() const {
        return session_.mapProgress.at({level_.id,level_.mapId}).worldItems;
    }

    bool worldObjectVisible(std::string_view id) const {
        const auto condition=level_.visibility.find(id);
        return (condition==level_.visibility.end() || meets(condition->second)) &&
            (!level_.combat() || !level_.combat()->defeatedPosition(id));
    }

    bool worldItemVisible(std::string_view id) const {
        return cn::WorldItems::dynamic(id) || (level_.authoredItems.contains(id) && worldObjectVisible(id));
    }

    const cn::ContainerStack* carriedStack() const {
        return level_.carry?session_.containers.stack(level_.carry->target,1):nullptr;
    }

    bool takeWorldItem(const std::string& id) {
        const auto& item=worldItems().items().at(id);
        const auto& spec=item.definition;
        const auto name=containerCatalog_.items.at(spec.stack.item).name;
        const auto* target=&level_.playerContainer;
        if (spec.carry) {
            if (!level_.carry) return false;
            if (carriedStack()) {
                inventoryNotice(translate("Hands are full"));
                return false;
            }
            target=&level_.carry->target;
        }
        if (!worldItems().collect(id,*target,session_.containers)) {
            inventoryNotice(translate("No space for this item"));
            return false;
        }
        inventoryNotice(translate("Picked up")+" · "+translate(name));
        checkpoint();
        return true;
    }

    std::optional<SDL_FPoint> dropPosition(SDL_FPoint center) const {
        if (cn::canStand(*level_.map(),center,4.f)) return center;
        constexpr SDL_FPoint directions[]={{0,1},{1,0},{0,-1},{-1,0},{1,1},{1,-1},{-1,-1},{-1,1}};
        for (float radius=4.f;radius<=2.f*std::max(level_.map()->tileWidth,level_.map()->tileHeight);radius+=4.f)
            for (const auto& direction:directions) {
                const SDL_FPoint position{center.x+radius*direction.x,center.y+radius*direction.y};
                if (cn::canStand(*level_.map(),position,4.f)) return position;
            }
        return {};
    }

    bool dropCarried() {
        if (!carriedStack()) return false;
        const auto position=dropPosition({level_.player.x+level_.facing.x*12.f,level_.player.y+level_.facing.y*12.f});
        if (!position) return true;
        const auto stack=session_.containers.takeSlot(level_.carry->target,1);
        worldItems().drop({*stack,20.f,24.f,0.f,true},*position,level_.map()->playerLayer);
        checkpoint();
        return true;
    }

    cn::Construction& construction() {
        return session_.mapProgress.at({level_.id,level_.mapId}).construction;
    }

    const cn::Construction& construction() const {
        return session_.mapProgress.at({level_.id,level_.mapId}).construction;
    }

    void restoreConstruction(SceneInstance& level,const MapProgressTable& maps) const {
        const auto progress=maps.find({level.id,level.mapId});
        if (!level.map() || progress==maps.end()) return;
        auto& map=*level.map();
        for (const auto& [id,site]:progress->second.construction.sites) {
            const auto zone=level.buildZones.find(site.zone);
            const auto blueprint=level.blueprints.find(site.blueprint);
            if (zone==level.buildZones.end() || blueprint==level.blueprints.end() || level.objectIds.contains(id) ||
                map.props.contains(id) || std::ranges::find(zone->second.blueprints,site.blueprint)==zone->second.blueprints.end())
                throw std::runtime_error("Saved construction site has lost its zone or blueprint: "+id);
            auto artwork=cn::constructionArtwork(project_,map,blueprint->second,id,site.position,site.quarterTurns,site.remaining==0);
            if (const auto* reason=cn::checkBuildZonePlacement(zone->second,artwork.furniture.footprint))
                throw std::runtime_error("Saved construction site "+id+": "+reason);
            if (const auto* reason=cn::checkMapPropPlacement(map,artwork.furniture.footprint,level.player))
                throw std::runtime_error("Saved construction site "+id+": "+reason);
            cn::addMapProp(map,id,site.position,std::move(artwork));
        }
    }

    bool beginConstruction(const SceneInstance::Trigger& trigger,const cn::BuildDesk& desk) {
        const auto zone=level_.buildZones.find(desk.zone);
        if (zone==level_.buildZones.end() || !worldObjectVisible(desk.zone) || session_.health<=0) return false;
        buildPreview_.emplace(BuildPreview{trigger.id,desk.zone,0,cn::snapToBuildZone(zone->second,
            {zone->second.x,zone->second.y})});
        worldPress_.reset();
        strikeRequested_=false;
        level_.walkTime=0.f;
        if (previewHost_) previewHost_->clearKeys();
        return true;
    }

    bool canBuildHere() const {
        if (!buildPreview_ || session_.health<=0 || !level_.buildZones.contains(buildPreview_->zone) ||
            !worldObjectVisible(buildPreview_->zone)) return false;
        const auto desk=std::ranges::find(level_.triggers,buildPreview_->desk,&SceneInstance::Trigger::id);
        return desk!=level_.triggers.end() && available(*desk) && distanceTo(desk->bounds)<desk->reach;
    }

    struct BuildCandidate {
        cn::MapPropArtwork artwork;
        const char* refused;
    };

    BuildCandidate constructionCandidate(const cn::BuildZone& zone,const cn::Blueprint& blueprint) const {
        auto artwork=cn::constructionArtwork(project_,*level_.map(),blueprint,"@build.preview",buildPreview_->point,buildPreview_->quarterTurns,true);
        const auto footprint=artwork.furniture.footprint;
        if (const auto* reason=cn::checkBuildZonePlacement(zone,footprint)) return {std::move(artwork),reason};
        if (cn::checkMapPropPlacement(*level_.map(),footprint,level_.player,level_.combat())) return {std::move(artwork),"Placement is occupied"};
        if (std::ranges::any_of(blueprint.materials,[&](const auto& stack) {
                return session_.containers.count(zone.materials,stack.item,stack.quality)<stack.count;
            })) return {std::move(artwork),"Not enough building materials"};
        return {std::move(artwork),nullptr};
    }

    void confirmConstruction() {
        if (!canBuildHere()) { buildPreview_.reset(); return; }
        const auto& zone=level_.buildZones.at(buildPreview_->zone);
        const auto& path=zone.blueprints.at(buildPreview_->selected);
        const auto& blueprint=level_.blueprints.at(path);
        if (constructionCandidate(zone,blueprint).refused) return;
        auto inventory=session_.containers;
        for (const auto& stack:blueprint.materials)
            if (!inventory.remove(zone.materials,stack.item,stack.count,stack.quality)) return;
        auto& progress=construction();
        const auto id="@build."+std::to_string(progress.nextId);
        if (progress.sites.contains(id) || level_.objectIds.contains(id) || level_.map()->props.contains(id)) return;
        const auto point=buildPreview_->point;
        const auto turns=buildPreview_->quarterTurns;
        auto artwork=cn::constructionArtwork(project_,*level_.map(),blueprint,id,point,turns,false);
        progress.sites.emplace(id,cn::ConstructionSite{buildPreview_->zone,path,zone.materials,point,
            blueprint.steps,turns,blueprint.materials,blueprint.refund});
        ++progress.nextId;
        cn::addMapProp(*level_.map(),id,point,std::move(artwork));
        if (level_.combat()) level_.combat()->obstaclesChanged();
        session_.containers=std::move(inventory);
        buildPreview_.reset();
        checkpoint();
    }

    bool workConstruction(const std::string& id) {
        if (session_.health<=0) return false;
        auto& site=construction().sites.at(id);
        const auto& blueprint=level_.blueprints.at(site.blueprint);
        if (!site.remaining) return blueprint.station && useCraftStation(*blueprint.station);
        if (site.remaining==1) {
            auto artwork=cn::constructionArtwork(project_,*level_.map(),blueprint,id,site.position,site.quarterTurns,true);
            cn::removeMapProp(*level_.map(),id);
            cn::addMapProp(*level_.map(),id,site.position,std::move(artwork));
            if (level_.combat()) level_.combat()->obstaclesChanged();
        }
        --site.remaining;
        checkpoint();
        return true;
    }

    void demolishConstruction() {
        auto& sites=construction().sites;
        auto found=sites.end();
        auto nearest=24.f;
        for (auto it=sites.begin();it!=sites.end();++it) {
            const auto distance=distanceTo(level_.map()->furniture.at(it->first).footprint);
            if (distance<nearest) {
                found=it;
                nearest=distance;
            }
        }
        if (found==sites.end()) return;
        const auto& site=found->second;
        const auto& blueprint=level_.blueprints.at(site.blueprint);
        if (!site.remaining && blueprint.station) {
            const auto& recipe=craftingCatalog_.recipes.at(blueprint.station->recipe);
            if (!session_.crafting.queue(recipe.station).empty()) {
                inventoryNotice(translate("Finish the station orders before demolition"));
                return;
            }
        }
        auto inventory=session_.containers;
        for (const auto& stack:site.remaining?site.paid:site.refund)
            if (!inventory.add(site.container,stack.item,stack.count,stack.quality)) {
                inventoryNotice(translate("No space for refunded materials"));
                return;
            }
        cn::removeMapProp(*level_.map(),found->first);
        sites.erase(found);
        if (level_.combat()) level_.combat()->obstaclesChanged();
        session_.containers=std::move(inventory);
        checkpoint();
    }

    void handleBuildPreview(const SDL_Event& event) {
        if (!canBuildHere()) { buildPreview_.reset(); return; }
        const auto& zone=level_.buildZones.at(buildPreview_->zone);
        if (event.type==SDL_EVENT_KEY_DOWN) {
            auto& point=buildPreview_->point;
            const auto key=event.key.scancode;
            if (key==SDL_SCANCODE_LEFT || key==SDL_SCANCODE_A) point.x-=zone.grid;
            else if (key==SDL_SCANCODE_RIGHT || key==SDL_SCANCODE_D) point.x+=zone.grid;
            else if (key==SDL_SCANCODE_UP || key==SDL_SCANCODE_W) point.y-=zone.grid;
            else if (key==SDL_SCANCODE_DOWN || key==SDL_SCANCODE_S) point.y+=zone.grid;
            else if (!event.key.repeat) {
                if (key==SDL_SCANCODE_ESCAPE) buildPreview_.reset();
                else if (key==SDL_SCANCODE_TAB) {
                    buildPreview_->selected=(buildPreview_->selected+1)%zone.blueprints.size();
                    buildPreview_->quarterTurns=0;
                } else if (key==SDL_SCANCODE_R && level_.blueprints.at(zone.blueprints.at(buildPreview_->selected)).rotatable)
                    buildPreview_->quarterTurns=(buildPreview_->quarterTurns+1)%4;
                else if (key==SDL_SCANCODE_RETURN || key==SDL_SCANCODE_SPACE || key==SDL_SCANCODE_E) confirmConstruction();
            }
        } else if (event.type==SDL_EVENT_MOUSE_MOTION || event.type==SDL_EVENT_MOUSE_BUTTON_UP) {
            const auto motion=event.type==SDL_EVENT_MOUSE_MOTION;
            SDL_FPoint screen{motion?event.motion.x:event.button.x,motion?event.motion.y:event.button.y};
            if (window_) SDL_RenderCoordinatesFromWindow(renderer_.get(),screen.x,screen.y,&screen.x,&screen.y);
            else if (!level_.usesViewports()) {
                SDL_FRect logical{};
                if (SDL_GetRenderLogicalPresentationRect(renderer_.get(),&logical) && logical.w>0 && logical.h>0)
                    screen={(screen.x-logical.x)*level_.width/logical.w,(screen.y-logical.y)*level_.height/logical.h};
            }
            if (const auto world=worldAt(screen)) {
                buildPreview_->point=cn::snapToBuildZone(zone,*world);
                if (!motion && event.button.button==SDL_BUTTON_LEFT) confirmConstruction();
            }
        }
    }

    ResourceProgress resourceProgress(std::string_view id) const {
        const auto& resources=session_.mapProgress.at({level_.id,level_.mapId}).resources;
        const auto found=resources.find(id);
        return found==resources.end()?ResourceProgress{}:found->second;
    }

    bool gatherResource(const SceneInstance::Trigger& trigger,const cn::ResourceNode& resource) {
        const auto object=trigger.id;
        const auto title=translate(trigger.label);
        const auto toolContainer=resource.toolContainer.empty()?level_.playerContainer:resource.toolContainer;
        if (session_.health<=0) return false;
        if (!resource.tool.empty() && !session_.containers.count(toolContainer,resource.tool)) {
            inventoryNotice(translate("Required tool")+" · "+translate(containerCatalog_.items.at(resource.tool).name));
            return false;
        }
        auto& game=session_.gameVariables;
        if (resource.energy && game.at(resource.energyVariable)<resource.energy) {
            inventoryNotice(translate("Not enough energy"));
            return false;
        }
        const auto previous=resourceProgress(object);
        const int hits=std::min(100000,previous.hits+1);
        const bool finished=hits>=resource.hits;
        if (finished) {
            const auto center=level_.entities.at(object).position.value_or(SDL_FPoint{
                trigger.bounds.x+trigger.bounds.w/2.f,trigger.bounds.y+trigger.bounds.h/2.f});
            std::vector<std::pair<cn::WorldItemDefinition,SDL_FPoint>> drops;
            for (const auto& drop:resource.drops) {
                const auto position=dropPosition({center.x+drop.x,center.y+drop.y});
                if (!position) {
                    inventoryNotice(translate("No room to drop the resources"));
                    return false;
                }
                drops.emplace_back(drop.item,*position);
            }
            const auto layer=trigger.layer;
            if (!resource.depletedState.empty() &&
                !setObjectState(object,resource.depletedState,game,session_.sceneVariables.at(level_.id))) return false;
            for (auto& [item,position]:drops) worldItems().drop(std::move(item),position,layer);
        }
        if (resource.energy) {
            auto& energy=game.at(resource.energyVariable);
            energy=energy.get<std::int64_t>()-resource.energy;
        }
        session_.mapProgress.at({level_.id,level_.mapId}).resources[object]={hits,finished};
        inventoryNotice(finished?translate("Resources gathered"):
            title+" · "+std::to_string(hits)+"/"+std::to_string(resource.hits));
        syncWorld();
        checkpoint();
        return true;
    }

    bool deliverCarried(const std::string& target) {
        const auto* stack=carriedStack();
        if (!stack || target==level_.carry->target) return false;
        if (!session_.containers.add(target,stack->item,stack->count,stack->quality)) {
            inventoryNotice(translate("No space for this item"));
            return false;
        }
        session_.containers.takeSlot(level_.carry->target,1);
        checkpoint();
        return true;
    }

    bool useCraftStation(const cn::CraftStationPoint& point) {
        if (session_.health<=0) return false;
        const auto& recipe=craftingCatalog_.recipes.at(point.recipe);
        const auto& station=craftingCatalog_.stations.at(recipe.station);
        if (point.acceptCarry && carriedStack()) return deliverCarried(station.input);
        auto& crafting=session_.crafting;
        const auto queue=crafting.queue(recipe.station);
        bool applied;
        if (station.manual && !queue.empty()) {
            applied=crafting.work(recipe.station,point.workTicks,session_.containers);
            if (!applied) inventoryNotice(translate("Waiting for output space"));
        } else {
            applied=crafting.start(point.recipe,session_.containers,session_.gameVariables);
            if (!applied) inventoryNotice(translate("Cannot start this recipe"));
        }
        if (!applied) return false;
        syncWorld();
        checkpoint();
        return true;
    }

    bool spillDefeatedContainers() {
        auto& world=worldItems();
        bool changed=false;
        for (const auto& spill:level_.spillContainers) {
            if (world.spilled(spill.object)) continue;
            const auto defeated=level_.combat()->defeatedPosition(spill.object);
            if (!defeated) continue;
            const auto position=dropPosition(*defeated);
            if (!position) continue;
            const auto capacity=containerCatalog_.containers.at(spill.container).capacity;
            for (int slot=1;slot<=capacity;++slot)
                if (const auto* stack=session_.containers.stack(spill.container,slot))
                    world.drop({*stack},*position,spill.layer);
            for (int slot=1;slot<=capacity;++slot) session_.containers.takeSlot(spill.container,slot);
            world.markSpilled(spill.object);
            changed=true;
        }
        return changed;
    }

    bool stepWorldItems(float dt) {
        auto& world=worldItems();
        if (world.items().empty()) return false;
        std::vector<cn::WorldMagnet> active;
        for (auto magnet:level_.magnets) {
            if (!worldObjectVisible(magnet.id)) continue;
            if (magnet.id==level_.map()->playerObjectId) magnet.position=level_.player;
            else if (const auto prop=level_.map()->props.find(magnet.id);prop!=level_.map()->props.end())
                magnet.position=prop->second.position;
            else if (const auto position=level_.entities.at(magnet.id).position) magnet.position=*position;
            active.push_back(std::move(magnet));
        }
        return world.step(dt,containerCatalog_,session_.containers,active,
            [this](std::string_view id){ return worldItemVisible(id); });
    }

    bool interact(std::string_view target = {}, const SDL_FPoint* pressed = nullptr, const SDL_FPoint* released = nullptr) {
        if (!level_.map() || worldStorage_ || buildPreview_ || (textNovel_ && novelPausesWorld())) return false;
        float reach = std::numeric_limits<float>::max();
        const SceneInstance::Trigger* picked = nullptr;
        const SceneInstance::Pickup* item = nullptr;
        cn::MapDoor* door = nullptr;
        const auto distance = [&](const SDL_FRect& bounds) {
            if (pressed && (!SDL_PointInRectFloat(pressed, &bounds) || !SDL_PointInRectFloat(released, &bounds))) return std::numeric_limits<float>::max();
            return distanceTo(bounds);
        };
        for (const auto& trigger : level_.triggers) {
            if ((!target.empty() && trigger.id != target) || trigger.onEnter || !available(trigger)) continue;
            if (const auto current = distance(trigger.bounds); current < std::min(reach, trigger.reach)) { reach = current; picked = &trigger; }
        }
        for (const auto& candidate : level_.pickups) {
            if ((!target.empty() && target!=candidate.id) || session_.inventory.picked(level_.id,candidate.id)) continue;
            if (const auto current=distance(candidate.bounds);current<std::min(reach,candidate.item.reach)) {
                reach=current;
                item=&candidate;
            }
        }
        const std::string* worldItem=nullptr;
        if (session_.health>0) for (const auto& [id,candidate]:worldItems().items()) {
            if ((!target.empty() && target!=id) || candidate.definition.stack.count==0 || !worldItemVisible(id)) continue;
            const auto current=distance(candidate.bounds());
            if (current<std::min(reach,candidate.definition.reach)) {
                reach=current;
                worldItem=&id;
            }
        }
        const std::string* site=nullptr;
        if (session_.health>0) for (const auto& [id,building]:construction().sites) {
            if (!target.empty() && target!=id) continue;
            const auto& blueprint=level_.blueprints.at(building.blueprint);
            const auto limit=building.remaining || !blueprint.station?24.f:blueprint.station->reach;
            if (const auto current=distance(level_.map()->furniture.at(id).footprint);current<std::min(reach,limit)) {
                reach=current;
                site=&id;
            }
        }
        for (auto& candidate : level_.map()->doors) {
            if (candidate.openWhen || (!target.empty() && target != candidate.id)) continue;
            if (const auto current = distance(candidate.bounds); current < std::min(reach, 20.f)) {
                reach = current;
                door = &candidate;
            }
        }
        if (door) {
            const auto body = playerBody(level_.player.x, level_.player.y);
            if (door->open && SDL_HasRectIntersectionFloat(&body, &door->bounds)) return false;
            door->open = !door->open;
            session_.mapProgress[{level_.id,level_.mapId}].doors[door->id]=door->open;
            checkpoint();
            return true;
        }
        if (site) return workConstruction(*site);
        if (worldItem) return takeWorldItem(*worldItem);
        if (item) {
            if (session_.inventory.collect(items_,item->item,level_.id,item->id)) {
                inventoryNotice(translate("Picked up")+" · "+translate(items_.item(item->item.item).name));
                checkpoint();
                return true;
            }
            inventoryNotice(translate("No space for this item"));
            return false;
        }
        if (picked) {
            if (const auto* resource=std::get_if<cn::ResourceNode>(&picked->production)) {
                const auto definition=*resource;
                return gatherResource(*picked,definition);
            }
            if (const auto* station=std::get_if<cn::CraftStationPoint>(&picked->production))
                return useCraftStation(*station);
            if (const auto* desk=std::get_if<cn::BuildDesk>(&picked->production)) return beginConstruction(*picked,*desk);
            if (!picked->container.empty()) {
                if (picked->acceptCarry && carriedStack()) return deliverCarried(picked->container);
                return openWorldStorage(*picked);
            }
            perform(*picked);
            return true;
        }
        return false;
    }

    bool visible(const Element& item) const {
        return !item.requiresSave || (!saveFile_.empty() && fs::is_regular_file(saveFile_));
    }

    const Element* hit(SDL_FPoint location) const {
        for (auto iter = level_.elements.rbegin(); iter != level_.elements.rend(); ++iter)
            if (iter->tag == "button" && visible(*iter) && SDL_PointInRectFloat(&location,&iter->bounds)) return &*iter;
        return nullptr;
    }

    void inventoryNotice(std::string text) {
        inventoryNotice_=std::move(text);
        inventoryNoticeTime_=2.5f;
    }

    void toggleInventory() {
        if (inventoryOpen_) {
            ui_->close("inventory");
            inventoryOpen_=false;
            inventorySelected_=-1;
            if (previewHost_) previewHost_->clearKeys();
            return;
        }
        if (!level_.map() || items_.layout.empty() || novelBlocksGameplay() || session_.health<=0) return;
        if (ui_ && ui_->bounds("language-picker")) return;
        const auto draft=uiOverrides_.find(items_.layout);
        auto layout=draft==uiOverrides_.end()?cn::uiDocument(items_.layout,cn::UiRole::Rpg)
            :cn::uiDocument(items_.layout,draft->second,cn::UiRole::Rpg);
        if (level_.gameScreen) layout.order=std::numeric_limits<int>::max()-2;
        ui().open("inventory",layout);
        inventoryOpen_=true;
        inventoryFocus_=0;
        worldPress_.reset();
        press_.clear();
        strikeRequested_=false;
        level_.walkTime=0.f;
        inventoryNotice_.clear();
    }

    void chooseInventorySlot(int slot) {
        inventoryFocus_=slot;
        inventoryNotice_.clear();
        if (inventorySelected_<0) {
            if (session_.inventory.slot(slot).count>0) inventorySelected_=slot;
        } else if (inventorySelected_==slot) inventorySelected_=-1;
        else if (session_.inventory.move(items_,inventorySelected_,slot)) {
            inventorySelected_=-1;
            checkpoint();
        } else inventoryNotice(translate("Item does not fit in this slot"));
    }

    void useInventoryItem(int slot) {
        const auto& stack=session_.inventory.slot(slot);
        if (stack.count==0 || session_.health<=0) return;
        const auto& item=items_.item(stack.item);
        if (item.effect==cn::ItemEffect::Heal) {
            if (session_.health>=maxHealth()) { inventoryNotice(translate("Max is at full health.")); return; }
            session_.health=std::min(maxHealth(),session_.health+item.hearts);
            if (level_.combat()) level_.combat()->heal(item.hearts);
        } else if (item.effect==cn::ItemEffect::Speed) {
            if (speedBoost_>0.f) { inventoryNotice(translate("Speed boost is already active")); return; }
            speedBoost_=item.seconds;
        } else return;
        inventoryNotice(translate("Used")+" · "+translate(item.name));
        session_.inventory.consume(slot);
        inventorySelected_=-1;
        checkpoint();
    }

    void inventoryKey(SDL_Scancode key,bool repeat) {
        using cn::Inventory;
        const auto focus=inventoryFocus_;
        if (key==SDL_SCANCODE_LEFT || key==SDL_SCANCODE_RIGHT) {
            const int start=focus<Inventory::carried?0:Inventory::head;
            const int size=focus<Inventory::carried?Inventory::carried:2;
            inventoryFocus_=start+(focus-start+(key==SDL_SCANCODE_LEFT?size-1:1))%size;
        } else if (key==SDL_SCANCODE_DOWN && focus<Inventory::carried) inventoryFocus_=Inventory::head+focus/2;
        else if (key==SDL_SCANCODE_UP && focus>=Inventory::head) inventoryFocus_=(focus-Inventory::head)*2;
        else if (!repeat) {
            if (key==SDL_SCANCODE_TAB || key==SDL_SCANCODE_ESCAPE) toggleInventory();
            else if (key==SDL_SCANCODE_RETURN || key==SDL_SCANCODE_KP_ENTER) chooseInventorySlot(focus);
            else if (key==SDL_SCANCODE_U) useInventoryItem(inventorySelected_>=0?inventorySelected_:focus);
        }
    }

    std::vector<cn::SceneLight> playerLights() const {
        using namespace cn;
        std::vector<SceneLight> lights;
        if (items_.layout.empty()) return lights;
        const auto& map=*level_.map();
        const auto player=level_.player;
        const auto facing=level_.facing;
        const auto add=[&](LightShape shape,SDL_FPoint center) {
            const auto radius=player_light_zones(shape).farRadius*map.tileWidth;
            lights.push_back({center,{player.x,player.y-map.playerFootprint.y/2.f},{radius,radius},
                              {1.f,.84f,.68f,.9f},1.5f,shape,facing});
        };
        if (session_.inventory.lightsOn()) for (auto index : {Inventory::head,Inventory::hand}) {
            const auto& slot=session_.inventory.slot(index);
            if (slot.count==0) continue;
            const auto shape=items_.item(slot.item).effect==ItemEffect::Lamp?LightShape::Lamp:LightShape::Flashlight;
            const auto unit=map.tileWidth/16.f;
            const auto side=facing.y<0 || facing.x<0?-1.f:1.f;
            const SDL_FPoint anchor=index==Inventory::head?SDL_FPoint{player.x,player.y-27.f*unit}
                :SDL_FPoint{player.x+6.f*side*unit,player.y-13.f*unit};
            add(shape,anchor);
        }
        if (lights.empty()) add(LightShape::Ordinary,{player.x,player.y-.8f*map.tileHeight});
        return lights;
    }

    void gamepadButton(SDL_GamepadButton button,bool pressed,SDL_JoystickID device=std::numeric_limits<SDL_JoystickID>::max()) {
        const auto binding=playerInput_.padmap.find(button);
        auto key=binding==playerInput_.padmap.end()?SDL_SCANCODE_UNKNOWN:binding->second;
        SDL_Keymod modifier=SDL_KMOD_NONE;
        if (buildPreview_ && key==SDL_SCANCODE_UNKNOWN) switch (button) {
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: key=SDL_SCANCODE_LEFT; break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key=SDL_SCANCODE_RIGHT; break;
            case SDL_GAMEPAD_BUTTON_DPAD_UP: key=SDL_SCANCODE_UP; break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: key=SDL_SCANCODE_DOWN; break;
            case SDL_GAMEPAD_BUTTON_SOUTH: key=SDL_SCANCODE_RETURN; break;
            case SDL_GAMEPAD_BUTTON_EAST: key=SDL_SCANCODE_ESCAPE; break;
            case SDL_GAMEPAD_BUTTON_WEST: key=SDL_SCANCODE_R; break;
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: key=SDL_SCANCODE_TAB; break;
            default: break;
        }
        if (key==SDL_SCANCODE_UNKNOWN && (!level_.map() || !worldRunning() || pauseMenuOpen_ || menu_!=Menu::None)) {
            if (button==SDL_GAMEPAD_BUTTON_DPAD_DOWN || button==SDL_GAMEPAD_BUTTON_DPAD_RIGHT)
                key=inventoryOpen_?(button==SDL_GAMEPAD_BUTTON_DPAD_DOWN?SDL_SCANCODE_DOWN:SDL_SCANCODE_RIGHT):SDL_SCANCODE_TAB;
            if (button==SDL_GAMEPAD_BUTTON_DPAD_UP || button==SDL_GAMEPAD_BUTTON_DPAD_LEFT) {
                key=inventoryOpen_?(button==SDL_GAMEPAD_BUTTON_DPAD_UP?SDL_SCANCODE_UP:SDL_SCANCODE_LEFT):SDL_SCANCODE_TAB;
                if (!inventoryOpen_) modifier=SDL_KMOD_SHIFT;
            }
        }
        if (key==SDL_SCANCODE_UNKNOWN) return;
        SDL_Event virtualKey{};
        virtualKey.type=pressed?SDL_EVENT_KEY_DOWN:SDL_EVENT_KEY_UP;
        virtualKey.key.scancode=key;
        virtualKey.key.mod=modifier;
        if ((!ui_ || ui_->empty()) && !inventoryOpen_ && key==SDL_SCANCODE_TAB && modifier==SDL_KMOD_SHIFT) {
            if (pressed && !level_.elements.empty()) {
                for (std::size_t i=0;i<level_.elements.size();++i) {
                    focus_=(std::max(focus_,0)+static_cast<int>(level_.elements.size())-1)%static_cast<int>(level_.elements.size());
                    if (level_.elements[focus_].tag=="button" && visible(level_.elements[focus_])) break;
                }
            }
        } else handle(virtualKey,PlayerInput::Source{device,int(button)});
    }

    void handle(const SDL_Event& original,std::optional<PlayerInput::Source> gamepad={}) {
        if (original.type==SDL_EVENT_GAMEPAD_ADDED) { playerInput_.add(original.gdevice.which); return; }
        if (original.type==SDL_EVENT_GAMEPAD_REMOVED) { playerInput_.disconnect(original.gdevice.which); return; }
        if (original.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN || original.type==SDL_EVENT_GAMEPAD_BUTTON_UP) {
            gamepadButton(static_cast<SDL_GamepadButton>(original.gbutton.button),original.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN,
                          original.gbutton.which);
            return;
        }
        auto event=original;
        if (event.type==SDL_EVENT_WINDOW_FOCUS_LOST) resetGameplayInput();
        if (event.type==SDL_EVENT_KEY_UP)
            playerInput_.updateHeld(gamepad.value_or(PlayerInput::Source{0,int(original.key.scancode)}));
        if (!gamepad && !debugOpen_ && (event.type==SDL_EVENT_KEY_DOWN || event.type==SDL_EVENT_KEY_UP) &&
            !(event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)))
            if (const auto binding=playerInput_.keymap.find(event.key.scancode);binding!=playerInput_.keymap.end())
                event.key.scancode=binding->second;
        if (event.type == SDL_EVENT_QUIT) { quit_ = true; return; }
        if (debugEnabled_ && handleDebugConsole(event)) return;
        if (event.type==SDL_EVENT_WINDOW_FOCUS_LOST && previewHost_) {
            worldPress_.reset();
            press_.clear();
            if (ui_) {
                SDL_Event leave{};
                leave.type=SDL_EVENT_WINDOW_MOUSE_LEAVE;
                handleUi(leave);
            }
            return;
        }
        if (event.type==SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) restoreWorldPresentation();
        if (menu_!=Menu::None) {
            if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE)
                closeMenu();
            else handleUi(event);
            return;
        }
        if (pauseMenuOpen_) {
            if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE)
                closePauseMenu();
            else handleUi(event);
            return;
        }
        if (buildPreview_) {
            handleBuildPreview(event);
            return;
        }
        if (inventoryOpen_) {
            if (event.type==SDL_EVENT_KEY_DOWN) inventoryKey(event.key.scancode,event.key.repeat);
            else handleUi(event);
            return;
        }
        if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE && itemMenu_) {
            itemMenu_.reset();
            return;
        }
        if (worldStorage_) {
            if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE)
                closeWorldStorage();
            else handleUi(event);
            return;
        }
        if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE)
            if (const auto* entry=escapeCanvas()) {
                const auto id=entry->id;
                setCanvas(cn::InteractionAction::Kind::CloseUi,id);
                return;
            }
        if (!pauseLayout_.empty() && (!novelBlocksGameplay() || textNovel_) &&
            event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE) {
            showPauseMenu();
            return;
        }
        if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_TAB &&
            level_.map() && !items_.layout.empty() && !novelBlocksGameplay() && !hasModalInterface() &&
            !(event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
            toggleInventory();
            return;
        }
        if (handleUi(event)) {
            if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN || event.type==SDL_EVENT_MOUSE_BUTTON_UP) {
                worldPress_.reset();
                press_.clear();
            }
            return;
        }
        if (textNovel_ && novelPausesWorld()) {
            if (event.type!=SDL_EVENT_KEY_DOWN || event.key.repeat) return;
            const auto key=event.key.scancode;
            if (key==SDL_SCANCODE_ESCAPE) {
                if (activeNovel()->mode==cn::NovelMode::Fullscreen) {
                    if (level_.id==project_.startupScene()) quit_=true;
                    else open(project_.startupScene());
                } else closeNovel();
            } else if (key>=SDL_SCANCODE_1 && key<=SDL_SCANCODE_9) choose(key-SDL_SCANCODE_1);
            else if (key==SDL_SCANCODE_RETURN || key==SDL_SCANCODE_SPACE) nextLine();
            return;
        }
        if (hasModalInterface() &&
            !(event.type==SDL_EVENT_KEY_DOWN && event.key.scancode==SDL_SCANCODE_ESCAPE)) return;
        if (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            const bool motion=event.type==SDL_EVENT_MOUSE_MOTION;
            SDL_FPoint position{motion?event.motion.x:event.button.x,motion?event.motion.y:event.button.y};
            if (window_) SDL_RenderCoordinatesFromWindow(renderer_.get(),position.x,position.y,&position.x,&position.y);
            else if (!level_.usesViewports()) {
                SDL_FRect logical{};
                if (SDL_GetRenderLogicalPresentationRect(renderer_.get(),&logical) && logical.w>0 && logical.h>0)
                    position={(position.x-logical.x)*level_.width/logical.w,(position.y-logical.y)*level_.height/logical.h};
            }
            if (const auto* novel = activeNovel(); novel && novel->mode != cn::NovelMode::Overlay) {
                if (novel->ui) return;
                if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                    const auto options = choices(*novel);
                    if (line_ >= int(novelLines_.size()) && !options.empty()) {
                        for (std::size_t i = 0; i < options.size(); ++i) {
                            const auto choice = choiceBounds(*novel, i, options.size());
                            if (SDL_PointInRectFloat(&position, &choice)) { choose(i); break; }
                        }
                    } else nextLine();
                }
                return;
            }
            const auto* element = hit(position);
            const auto id = element ? element->id : std::string{};
            if (motion && id != hover_) { hover_ = id; if (element) action(element->hover); }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
                press_ = id;
                worldPress_.reset();
                if (element) action(element->down);
                else worldPress_=worldAt(position);
            }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                const auto clicked = id == press_;
                const auto scene = level_.id;
                const auto click = element ? element->click : std::string{};
                press_.clear();
                const auto worldPress = worldPress_;
                worldPress_.reset();
                if (element) action(element->up);
                if (clicked && scene == level_.id) action(click);
                const auto* novel = activeNovel();
                if (!element && worldPress && level_.map() && (!novel || novel->mode==cn::NovelMode::Overlay)) {
                    if (const auto released=worldAt(position)) interact({},&*worldPress,&*released);
                }
            }
            return;
        }
        if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) return;
        playerInput_.press(gamepad.value_or(PlayerInput::Source{0,int(original.key.scancode)}));
        const auto key = event.key.scancode;
        if (key == SDL_SCANCODE_ESCAPE) {
            if (const auto* novel=activeNovel(); novel && !textNovel_ && novel->script.value("closeOnEscape",false)) closeNovel();
            else if (level_.id == project_.startupScene()) quit_ = true;
            else { checkpoint(); open(project_.startupScene()); }
            return;
        }
        if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9 && choose(key - SDL_SCANCODE_1)) return;
        if (key == SDL_SCANCODE_TAB) {
            for (std::size_t n=0; n<level_.elements.size(); ++n) {
                focus_ = (focus_+1) % static_cast<int>(level_.elements.size());
                if (level_.elements[focus_].tag == "button" && visible(level_.elements[focus_])) break;
            }
        }
        if (level_.combat() && !novelBlocksGameplay() && key==SDL_SCANCODE_SPACE) {
            strikeRequested_=true;
            return;
        }
        if (level_.combat() && level_.combat()->lives()==0 && !novelBlocksGameplay() && key==SDL_SCANCODE_R) {
            session_.health=maxHealth();
            speedBoost_=0.f;
            const auto destinations=project_.data.value("combatRespawn",Json::array());
            for (const auto& destination : destinations) {
                if (!meets(destination)) continue;
                if (!level_.combatClearedFlag.empty()) session_.gameVariables.at("orbs")=0;
                open(destination.at("scene"),destination.value("spawn",std::string{}));
                return;
            }
            open(level_.id,{},true,level_.mapId);
            return;
        }
        if (level_.map() && !items_.layout.empty() && !novelBlocksGameplay() && session_.health>0) {
            using cn::ItemEffect;
            if (key>=SDL_SCANCODE_1 && key<=SDL_SCANCODE_3) {
                std::optional<ItemEffect> light;
                if (key==SDL_SCANCODE_2) light=ItemEffect::Lamp;
                if (key==SDL_SCANCODE_3) light=ItemEffect::Flashlight;
                if (session_.inventory.selectLight(items_,light)) checkpoint();
                else inventoryNotice(translate("Could not change equipment."));
                return;
            }
            const std::string_view shortcut=SDL_GetScancodeName(key);
            if (!shortcut.empty()) for (int i=0;i<cn::Inventory::carried;++i) {
                const auto& item=session_.inventory.slot(i);
                if (item.count>0 && shortcut==items_.item(item.item).shortcut) {
                    useInventoryItem(i);
                    return;
                }
            }
        }
        if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_SPACE) {
            if (const auto* novel = activeNovel(); novel && novel->mode != cn::NovelMode::Overlay) { if (!choose(0)) nextLine(); }
            else if (focus_ >= 0) action(level_.elements[focus_].click);
            else if (level_.id == project_.startupScene()) {
                const auto button = std::find_if(level_.elements.begin(),level_.elements.end(),[](auto& item){ return item.tag == "button"; });
                if (button != level_.elements.end()) action(button->click);
            }
        }
        if (key == SDL_SCANCODE_R && !activeNovel()) {
            for (const auto& novel : level_.novels)
                if (!novel.program && novel.mode==cn::NovelMode::Overlay) { showNovel(novel.id); break; }
        }
        if (key == SDL_SCANCODE_E) {
            if (novelBlocksGameplay()) { nextLine(); return; }
            if (!hasInputHandler()) interact();
        }
        if (key==SDL_SCANCODE_DELETE && level_.map() && session_.health>0 && !novelBlocksGameplay())
            demolishConstruction();
        if (key==SDL_SCANCODE_G && level_.map() && !novelBlocksGameplay() && !dropCarried()) grabProp();
        if (key == SDL_SCANCODE_F && level_.map()) {
            if (items_.layout.empty()) level_.map()->lamp = !level_.map()->lamp;
            else if (!novelBlocksGameplay()) {
                session_.inventory.toggleLights();
                checkpoint();
            }
        }
    }

    bool walk(float x, float y) const {
        return cn::canWalk(*level_.map(), playerBody(x,y)) &&
            (!level_.combat() || level_.combat()->playerCanMove(level_.player,{x,y}));
    }

    bool playerRouteSegment(SDL_FPoint from,SDL_FPoint to) const {
        return cn::clearPlayerRoute(*level_.map(),from,to) &&
            (!level_.combat() || level_.combat()->playerCanMove(from,to));
    }

    std::vector<SDL_FPoint> playerRoute(SDL_FPoint goal) const {
        const auto* map=level_.map();
        if (!map || map->playerSpeed<=0.f || !grabbedProp_.empty() || session_.health<=0) return {};
        return cn::findRoute(*map,level_.player,goal,[this](SDL_FPoint from,SDL_FPoint to) {
            return playerRouteSegment(from,to);
        });
    }

    std::optional<float> playerRouteLength(SDL_FPoint goal) const {
        const auto route=playerRoute(goal);
        if (route.empty()) return std::nullopt;
        auto point=level_.player;
        float distance=0.f;
        for (const auto next:route) {
            distance+=std::hypot(next.x-point.x,next.y-point.y);
            point=next;
        }
        return distance;
    }

    void finishApproach(std::string_view outcome) {
        if (!approach_) return;
        approachResults_[approach_->owner]=outcome;
        approach_.reset();
        level_.walkTime=0.f;
    }

    void resetGameplayInput() {
        playerInput_.reset();
        finishApproach("cancelled");
    }

    void applyPlayerCommand(const std::string& owner,cn::PlayerCommand command) {
        using Kind=cn::PlayerCommand::Kind;
        if (command.kind==Kind::Cancel) {
            if (approach_ && approach_->owner==owner) finishApproach("cancelled");
        } else if (command.kind==Kind::Face) {
            if (!approach_) {
                const auto [x,y]=command.point;
                const auto threshold=std::max(std::abs(x),std::abs(y))*.41421356f;
                level_.facing={(x>threshold)-(x<-threshold),(y>threshold)-(y<-threshold)};
            }
        } else if (approach_) {
            if (approach_->owner!=owner) approachResults_[owner]="blocked";
        } else {
            auto route=playerRoute(command.point);
            if (route.empty()) approachResults_[owner]="blocked";
            else approach_=PlayerApproach{owner,std::move(route)};
        }
    }

    void stepApproach(float distance,float dt) {
        const auto generation=sceneGeneration_;
        auto remaining=distance;
        while (approach_ && remaining>0.f) {
            if (approach_->next==approach_->points.size()) {
                finishApproach("arrived");
                return;
            }
            const auto goal=approach_->points[approach_->next];
            const auto point=level_.player;
            const auto gap=std::hypot(goal.x-point.x,goal.y-point.y);
            if (gap<=.001f) {
                ++approach_->next;
                continue;
            }
            const auto step=std::min({gap,remaining,2.f});
            const SDL_FPoint next{std::lerp(point.x,goal.x,step/gap),std::lerp(point.y,goal.y,step/gap)};
            if (!playerRouteSegment(point,next)) { finishApproach("blocked"); return; }
            if (move(next.x-point.x,next.y-point.y,dt*step/distance)) {
                if (generation==sceneGeneration_) finishApproach("cancelled");
                return;
            }
            if (std::hypot(level_.player.x-next.x,level_.player.y-next.y)>.001f) {
                finishApproach("blocked");
                return;
            }
            remaining-=step;
        }
    }

    void grabProp() {
        if (!grabbedProp_.empty()) {
            grabbedProp_.clear();
            checkpoint();
            return;
        }
        auto nearest=std::numeric_limits<float>::max();
        for (const auto& [id,data]:level_.portable) {
            const auto& bounds=level_.map()->furniture.at(id).footprint;
            const auto gap=distanceTo(bounds);
            if (gap<=data.reach && gap<nearest) {
                nearest=gap;
                grabbedProp_=id;
            }
        }
    }

    bool movePlayerAxis(SDL_FPoint point) {
        if (point.x==level_.player.x && point.y==level_.player.y) return false;
        if (!walk(point.x,point.y)) return false;
        if (!grabbedProp_.empty()) {
            cn::MapPropEdit edit(project_,level_.map(),level_.objectIds,point,level_.combat());
            const auto position=level_.map()->props.at(grabbedProp_).position;
            if (edit.move(grabbedProp_,{position.x+point.x-level_.player.x,position.y+point.y-level_.player.y})) return false;
            if (edit.changed()) {
                edit.remember(session_.mapProps[level_.id][level_.mapId]);
                edit.apply();
            }
        }
        level_.player=point;
        return true;
    }

    bool worldRunning() const {
        // A mapless scene can run its own script-driven UI under a modal Canvas.
        return !debugOpen_ && !buildPreview_ && !inventoryOpen_ && !novelPausesWorld() && (!level_.map() || !hasModalInterface());
    }

    void debugCommand(std::string_view line) {
        std::istringstream input{std::string(line)};
        std::string command;
        input>>command;
        const auto done=[&] { return (input>>std::ws).eof(); };
        try {
            std::string container,id;
            bool changed=false;
            if (command=="teleport") {
                SDL_FPoint point{};
                changed=bool(input>>point.x>>point.y) && done() && teleportPlayer(point);
            } else if (command=="give") {
                int count=1,quality=0;
                bool valid=bool(input>>container>>id);
                if (valid && !done()) valid=bool(input>>count);
                if (valid && !done()) valid=bool(input>>quality);
                changed=valid && done() && count>=1 && count<=100000 && quality>=0 && quality<=100 &&
                    session_.containers.add(container,id,count,quality);
            } else if (command=="time") {
                if (done()) { debugResult_=session_.clock.snapshot().dump(); return; }
                int day;
                double seconds;
                changed=bool(input>>day>>seconds) && done() && setGameTime(day,seconds);
            } else if (command=="quest") {
                if (input>>id && done()) { debugResult_=session_.quests.status(id).dump(); return; }
            } else if (command=="quest.signal" || command=="quest.claim") {
                int count=1;
                const auto claim=command=="quest.claim";
                bool valid=bool(input>>id);
                if (valid && !claim && !done()) valid=bool(input>>count);
                changed=valid && done() && count>=1 && count<=100000 && questAction(id,claim,count);
            } else if (command=="map_geometry" && done()) {
                debugMapGeometry_=!debugMapGeometry_;
                debugResult_=debugMapGeometry_?"Map geometry on":"Map geometry off";
                return;
            } else if (command=="help") {
                debugResult_="teleport x y | give container item [count quality] | time [day seconds] | quest id | quest.signal event | quest.claim id | map_geometry";
                return;
            }
            debugResult_=changed?"OK":"Command rejected. Enter help for syntax.";
            if (changed) { syncWorld(); checkpoint(); }
        } catch (const std::exception& error) { debugResult_=error.what(); }
    }

    bool handleDebugConsole(const SDL_Event& event) {
        const auto key=event.type==SDL_EVENT_KEY_DOWN?event.key.scancode:SDL_SCANCODE_UNKNOWN;
        if ((key==SDL_SCANCODE_F2 || (debugOpen_ && key==SDL_SCANCODE_ESCAPE)) && !event.key.repeat) {
            debugOpen_=!debugOpen_;
            if (window_) {
                if (debugOpen_) SDL_StartTextInput(window_.get());
                else SDL_StopTextInput(window_.get());
            }
            return true;
        }
        if (!debugOpen_) return false;
        if (event.type==SDL_EVENT_TEXT_INPUT && event.text.text &&
            debugInput_.size()+std::string_view(event.text.text).size()<=512)
            debugInput_+=event.text.text;
        if (key==SDL_SCANCODE_BACKSPACE && !debugInput_.empty()) {
            auto at=debugInput_.size()-1;
            while (at>0 && (static_cast<unsigned char>(debugInput_[at])&0xc0)==0x80) --at;
            debugInput_.resize(at);
        }
        if (key==SDL_SCANCODE_RETURN && !event.key.repeat) {
            debugCommand(debugInput_);
            debugInput_.clear();
        }
        return event.type==SDL_EVENT_KEY_DOWN || event.type==SDL_EVENT_KEY_UP ||
            event.type==SDL_EVENT_TEXT_INPUT || event.type==SDL_EVENT_MOUSE_BUTTON_DOWN ||
            event.type==SDL_EVENT_MOUSE_BUTTON_UP || event.type==SDL_EVENT_MOUSE_MOTION;
    }

    void drawDebugConsole() {
        restoreWorldPresentation();
        fill({0.f,0.f,float(level_.width),std::min(86.f,float(level_.height))},{24,27,34,255});
        text("F2  "+debugResult_,8.f,6.f,level_.width-16.f);
        text("> "+debugInput_,8.f,58.f,level_.width-16.f);
    }

    SDL_FPoint worldInput() const {
        const bool* keys=SDL_GetKeyboardState(nullptr);
        const auto down=[&](SDL_Scancode key){ return previewHost_?previewHost_->held(key):keys[key]; };
        const auto active=[&](std::size_t direction){ return int(std::ranges::any_of(playerInput_.movement[direction],down)); };
        const SDL_FPoint keyboard{float(active(1)-active(0)),float(active(3)-active(2))};
        return keyboard.x!=0.f || keyboard.y!=0.f?keyboard:playerInput_.analog();
    }

    void update(float elapsed,std::optional<unsigned> exactTicks) {
        audio_.update(elapsed);
        if (dispatchScriptEvents() || dispatchNotices()) return;
        if (pauseMenuOpen_ || menu_!=Menu::None) { worldTime_=0.; return; }
        const auto generation=sceneGeneration_;
        if (novelChoiceTime_>0.f) {
            if (novelChoiceTime_<=elapsed && textNovel_) {
                rememberNovelPosition();
                if (textNovel_->timeoutChoice()) {
                    if (const auto* novel=activeNovel()) advanceTextNovel(*novel);
                    return;
                }
                novelChoiceTime_=0.f;
            } else novelChoiceTime_-=elapsed;
        }
        if (novelBackgroundMix_.transition.mode!=cn::NovelTransition::Mode::Cut) {
            novelBackgroundMix_.elapsed+=elapsed;
            if (novelBackgroundMix_.elapsed>=novelBackgroundMix_.transition.seconds) novelBackgroundMix_={};
        }
        for (auto& remaining:novelHops_) remaining=std::max(0.f,remaining-elapsed);
        for (auto& [id,fade]:novelActorFades_) fade.remaining-=elapsed;
        std::erase_if(novelActorFades_,[](const auto& row){return row.second.remaining<=0.f;});
        for (auto& [id,remaining]:novelPlacedHops_) remaining-=elapsed;
        std::erase_if(novelPlacedHops_,[](const auto& row){return row.second<=0.f;});
        updateNovelReveal(elapsed);
        if (novelTitleTime_>0.f && (novelTitleTime_-=elapsed)<=0.f)
            nextLine();
        else if (playback_!=Playback::Manual && !novelReveal_.active() && (playbackDelay_-=elapsed)<=0.f &&
            (playback_==Playback::Skip || !lastNovelPage() || audio_.dialogueState()!=AudioSystem::State::Playing))
            nextLine();
        if (textNovel_ && toastTimeout_>0.f) {
            const auto voice = audio_.dialogueState();
            if (voice == AudioSystem::State::Finished ||
                (voice != AudioSystem::State::Playing && (toastTimeout_-=elapsed)<=0.f))
                nextLine();
        }
        if (!inventoryOpen_ && !hasModalInterface()) {
            inventoryNoticeTime_=std::max(0.f,inventoryNoticeTime_-elapsed);
            if (!textNovel_ && toastTimeout_>0.f && (toastTimeout_-=elapsed)<=0.f) closeNovel();
        }
        if (sceneGeneration_!=generation || !worldRunning()) { worldTime_=0.; return; }

        constexpr double step=1.0/cn::simulationTicksPerSecond;
        constexpr unsigned maximumCatchUp=4;
        unsigned ticks=exactTicks.value_or(0);
        if (!exactTicks) {
            worldTime_=std::min(worldTime_+elapsed,maximumCatchUp*step);
            ticks=static_cast<unsigned>(worldTime_/step);
            worldTime_-=ticks*step;
        }
        const auto input=worldInput();
        for (unsigned tick=0;tick<ticks;++tick) {
            playerInput_.beginStep();
            stepWorld(static_cast<float>(step),input);
            playerInput_.endStep();
            if (sceneGeneration_!=generation || !worldRunning()) { worldTime_=0.; break; }
        }
    }

    void stepWorld(float dt,SDL_FPoint input) {
        const auto generation=sceneGeneration_;
        std::vector<DeferredInteraction> ready;
        for (auto& pending:deferredInteractions_)
            if (--pending.ticks==0) ready.push_back(std::move(pending));
        std::erase_if(deferredInteractions_,[](const auto& pending){ return pending.ticks==0; });
        for (const auto& pending:ready) {
            performActions(pending.actions,pending.source,pending.onEnter);
            if (sceneGeneration_!=generation) return;
        }
        if (!worldRunning() || dispatchInteractionInput() || !worldRunning()) return;
        if (session_.clock.enabled()) {
            const auto previousDay=session_.clock.day();
            const auto previousPhase=session_.clock.phase();
            session_.clock.step();
            clockChanged(previousDay,previousPhase);
        }
        if (session_.crafting.step(session_.containers,session_.gameVariables)) { syncWorld(); checkpoint(); }
        if (stepGameplay(dt) || !level_.map()) return;
        ++level_.world->ticks;
        const auto viewport=level_.worldViewport();
        level_.world->effects.step(dt,activeWeather(),viewport.w,viewport.h);
        if (stepAnimations() && (dispatchScriptEvents(true) || !worldRunning())) return;
        stepNpcs(dt);
        speedBoost_=std::max(0.f,speedBoost_-dt);
        if (level_.combat()) {
            if (std::exchange(strikeRequested_,false)) level_.combat()->strike(level_.player,level_.facing,1+int(playerUpgrade("heavyStrike")));
            bool changed=level_.combat()->step(dt,level_.player,session_.gameVariables);
            changed=spillDefeatedContainers() || changed;
            session_.health=level_.combat()->lives();
            if (!level_.combatClearedFlag.empty() && level_.combat()->cleared() && !flag(level_.combatClearedFlag)) {
                session_.gameVariables.at(level_.combatClearedFlag)=true;
                if (level_.clearStars>0) session_.gameVariables.at("stars")=session_.gameVariables.at("stars").get<int>()+level_.clearStars;
                changed=true;
            }
            if (changed) {
                syncWorld();
                checkpoint();
            }
            if (level_.combat()->lives()==0) { finishApproach("cancelled"); level_.walkTime=0; return; }
        }
        if (stepWorldItems(dt)) checkpoint();
        const auto length=std::hypot(input.x,input.y);
        const auto drag=(grabbedProp_.empty()?1.f:level_.portable.at(grabbedProp_).speedFactor)*
            (carriedStack()?level_.carry->speedFactor:1.f);
        const auto distance=dt*level_.map()->playerSpeed*(speedBoost_>0.f?1.25f:1.f)*(playerUpgrade("lightBoots")?1.1f:1.f)*drag;
        if (length>0.f) {
            finishApproach("cancelled");
            move(input.x/length*distance,input.y/length*distance,dt);
        } else if (approach_ && distance>0.f) stepApproach(distance,dt);
        else level_.walkTime=0.f;
    }

    const cn::Weather* activeWeather() const {
        const auto& weather=level_.weather;
        return weather.phases.empty() || std::ranges::find(weather.phases,session_.clock.phase())!=weather.phases.end()?
            &weather:nullptr;
    }

    Json animationState() const {
        auto result=Json::object();
        for (const auto& [id,animation]:level_.animations)
            if (!animation.clip.empty()) result[id]={{"clip",animation.clip},{"frame",animation.frame}};
        return result;
    }

    bool stepAnimations() {
        bool immediate=false;
        for (auto& [id,animation]:level_.animations) {
            if (animation.clip.empty()) continue;
            const auto& clip=animation.data.clips.at(animation.clip);
            auto& tick=animation.ticks;
            auto& index=animation.frame;
            if (tick==clip.frames[index].ticks) {
                if (index+1<clip.frames.size()) ++index;
                else if (clip.loop) index=0;
                else continue;
                tick=0;
            }
            const auto& frame=clip.frames[index];
            if (tick++==0 && !frame.event.empty() && scriptEvents_.size()<256) {
                scriptEvents_.push_back({frame.event,{{"object",id},{"clip",animation.clip},
                    {"frame",index},{"payload",frame.payload}}});
                immediate|=frame.immediate;
            }
        }
        return immediate;
    }

    void submitAnimations(std::vector<std::string_view>& suppressed) {
        const auto& map=*level_.map();
        for (const auto& [id,animation]:level_.animations) {
            if (animation.clip.empty() || std::ranges::find(suppressed,id)!=suppressed.end()) continue;
            auto point=animation.anchor;
            if (id==map.playerObjectId) point=level_.player;
            else if (const auto geometry=map.furniture.find(id);geometry!=map.furniture.end()) point=geometry->second.feet();
            else if (const auto npc=level_.npcs.find(id);npc!=level_.npcs.end()) point=npc->second.position;
            const auto& frame=animation.data.clips.at(animation.clip).frames[animation.frame];
            for (const auto& layer:frame.layers) {
                std::optional<SDL_FRect> source;
                if (layer.source) {
                    const auto& region=*layer.source;
                    source=SDL_FRect{region[0],region[1],region[2],region[3]};
                }
                actorSprites_.push_back({{point.x+layer.offset[0],point.y+layer.offset[1],layer.size[0],layer.size[1]},
                    layer.asset,point.y,source,false,id,animation.layer});
            }
            suppressed.push_back(id);
        }
    }

    void stepNpcs(float dt) {
        const auto phase=session_.clock.phase();
        const auto& map=*level_.map();
        bool moved=false;
        for (auto& [id,npc]:level_.npcs) {
            const auto& schedule=npc.routine.schedule;
            auto selected=std::ranges::find(schedule,phase,&cn::NpcDestination::phase);
            if (selected==schedule.end()) selected=std::ranges::find(schedule,"",&cn::NpcDestination::phase);
            const auto* destination=selected==schedule.end()?nullptr:&*selected;
            if (npc.destination!=destination) {
                npc.destination=destination;
                npc.route.clear();
                npc.next=0;
                npc.retry=0.f;
            }
            if (!destination) continue;
            const auto follow=destination->followPlayer;
            SDL_FPoint goal=level_.player;
            if (destination->position) goal={destination->position->at(0),destination->position->at(1)};
            else if (!destination->spawn.empty()) goal=map.spawns.at(destination->spawn);
            const auto gap=std::hypot(goal.x-npc.position.x,goal.y-npc.position.y);
            const auto stoppingDistance=follow?npc.routine.followDistance:0.f;
            if (gap<=stoppingDistance+.01f) continue;
            npc.retry=std::max(0.f,npc.retry-dt);
            const auto pathChanged=npc.route.empty() ||
                std::hypot(goal.x-npc.route.back().x,goal.y-npc.route.back().y)>4.f;
            if (npc.retry==0.f && (npc.next>=npc.route.size() || pathChanged)) {
                npc.route=cn::findRoute(map,npc.position,goal,npc.routine.footprint);
                npc.next=0;
                npc.retry=.25f;
            }
            auto remaining=std::min(npc.routine.speed*dt,gap-stoppingDistance);
            auto point=npc.position;
            while (npc.next<npc.route.size() && remaining>0.f) {
                const auto waypoint=npc.route[npc.next];
                const auto distance=std::hypot(waypoint.x-point.x,waypoint.y-point.y);
                const auto ratio=distance<=remaining?1.f:remaining/distance;
                const SDL_FPoint next{std::lerp(point.x,waypoint.x,ratio),std::lerp(point.y,waypoint.y,ratio)};
                if (!cn::clearRoute(map,point,next,npc.routine.footprint)) {
                    npc.route.clear();
                    npc.next=0;
                    break;
                }
                point=next;
                remaining-=distance*ratio;
                if (ratio==1.f) ++npc.next;
            }
            if (point.x!=npc.position.x || point.y!=npc.position.y) {
                moveNpc(level_,id,npc,point);
                moved=true;
            }
        }
        if (moved) syncAudio();
    }

    bool move(float dx, float dy, float elapsed) {
        if (!level_.map() || level_.map()->playerSpeed<=0.f || hasModalInterface() ||
            (textNovel_ && novelPausesWorld())) return false;
        level_.facing = {(dx > 0) - (dx < 0), (dy > 0) - (dy < 0)};
        const auto before = level_.player;
        const auto x = before.x + dx;
        const auto y = before.y + dy;
        movePlayerAxis({x,level_.player.y});
        movePlayerAxis({level_.player.x,y});
        level_.walkTime = before.x != level_.player.x || before.y != level_.player.y ? level_.walkTime + elapsed : 0.f;
        syncWorld();
        for (const auto& trigger : level_.triggers) {
            if (trigger.onEnter && available(trigger) && !SDL_PointInRectFloat(&before, &trigger.bounds) &&
                SDL_PointInRectFloat(&level_.player, &trigger.bounds)) {
                perform(trigger);
                return true;
            }
        }
        return false;
    }

    void replayMovement(SDL_FPoint direction) {
        if (!level_.map()) throw std::runtime_error("Replay movement requires a map");
        const auto steps=std::max(1,int(std::ceil(std::hypot(direction.x,direction.y))));
        for (int step=0;step<steps;++step)
            if (move(direction.x/steps,direction.y/steps,.016f)) break;
    }

    void fill(SDL_FRect rect, SDL_Color color) {
        SDL_SetRenderDrawColor(renderer_.get(),color.r,color.g,color.b,color.a);
        SDL_RenderFillRect(renderer_.get(),&rect);
    }

    void text(const std::string& content, float x, float y, float width, bool centered=false, bool large=false) {
        cn::drawUiText(renderer_.get(),large?heading_.get():font_.get(),content,x,y,width,
                       centered?cn::TextAlignment::Center:cn::TextAlignment::Left);
    }

    std::string translate(const std::string& source) const { return strings_.value(source, source); }

    std::string translateKey(const std::string& key,const std::string& source) const {
        const auto found=strings_.find(key);
        return found==strings_.end()?translate(source):found->get<std::string>();
    }

    std::string translateNovel(const std::string& source) const {
        return source.empty()?source:translateKey("novel."+novel_+"."+source,source);
    }

    Json novelArguments(const std::string& source) const {
        return cn::novelTextArguments(source,session_.gameVariables,session_.sceneVariables.at(level_.id));
    }

    cn::NovelText novelMarkup(const std::string& source,const std::string& id,const Json& arguments) const {
        const auto text=id.empty()?translateNovel(source):translateKey("novel."+id,source);
        try { return cn::formatNovelMarkup(text,arguments,novelStyles_); }
        catch (const std::runtime_error&) {
            try { return cn::formatNovelMarkup(source,arguments,novelStyles_); }
            catch (const std::runtime_error&) { return cn::formatNovelLiteral(cn::formatNovelText(source,arguments)); }
        }
    }

    std::string novelText(const std::string& source,const std::string& id) const {
        return novelMarkup(source,id,novelArguments(source)).plain;
    }

    cn::NovelText historyText(const cn::UiNovelHistoryEntry& entry) const {
        return novelMarkup(entry.text,entry.textKey,entry.arguments);
    }

    std::vector<std::string> translatedChoices(const cn::NovelFrame& frame) const {
        std::vector<std::string> choices;
        for (std::size_t i=0;i<frame.choices.size();++i)
            choices.push_back(novelText(frame.choices[i],frame.choiceKeys.at(i)));
        return choices;
    }

    SDL_FRect novelBox(const Novel& novel) const {
        auto box = novel.box;
        if (novel.mode != cn::NovelMode::Overlay) box.y += level_.height - 270.f;
        box.w = std::min(box.w, level_.width - box.x - 10.f);
        return box;
    }

    SDL_FRect choiceBounds(const Novel& novel, std::size_t index, std::size_t count) const {
        const auto box = novelBox(novel);
        const float h = 22;
        const float y = std::max(0.f, box.y + box.h - float(count) * (h + 3));
        return {box.x, y + float(index) * (h + 3), box.w, h};
    }

    void picture(const std::string& asset, SDL_FRect box, bool fit = false) {
        auto* texture = pictures_.image(renderer_.get(), project_.asset(asset));
        if (fit) {
            float width, height;
            SDL_GetTextureSize(texture, &width, &height);
            const auto scale = std::min(box.w / width, box.h / height);
            box.x += (box.w - width * scale) / 2;
            box.y += (box.h - height * scale) / 2;
            box.w = width * scale;
            box.h = height * scale;
        }
        SDL_RenderTexture(renderer_.get(), texture, nullptr, &box);
    }

    void drawScanlines(const CameraView& view,ScanlineCache& cache,bool drewUi) {
        if (!view.scanlines || !view.scanlines->enabled || view.scanlines->opacity==0.) return;
        const auto& settings=*view.scanlines;
        auto* renderer=renderer_.get();
        SDL_FRect presentation{};
        if (!SDL_GetRenderLogicalPresentationRect(renderer,&presentation) || presentation.h<1.f) return;
        const auto height=static_cast<int>(std::lround(presentation.h));
        const auto mask=std::pair{settings,height};
        if (cache.mask!=mask) {
            std::vector<std::uint32_t> pixels(height);
            // Average each physical row over the pattern defined for a 1080p frame.
            const auto rowHeight=1080./height;
            auto previous=scanlineIntegral(0.,settings);
            for (int row=0;row<height;++row) {
                const auto next=scanlineIntegral((row+1)*rowHeight,settings);
                const auto coverage=std::clamp((next-previous)/rowHeight,0.,1.);
                const auto alpha=std::lround(coverage*(settings.opacity/100.)*255.);
                pixels[row]=static_cast<std::uint32_t>(alpha)<<24;
                previous=next;
            }
            std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture(
                SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,1,height),SDL_DestroyTexture);
            if (!texture || !SDL_UpdateTexture(texture.get(),nullptr,pixels.data(),sizeof(pixels.front())) ||
                !SDL_SetTextureBlendMode(texture.get(),SDL_BLENDMODE_BLEND) ||
                !SDL_SetTextureScaleMode(texture.get(),SDL_SCALEMODE_NEAREST))
                throw std::runtime_error(SDL_GetError());
            cache.texture=std::move(texture);
            cache.mask=mask;
        }
        const SDL_FRect camera{0.f,0.f,float(view.width),float(view.height)};
        SDL_RenderTexture(renderer,cache.texture.get(),nullptr,drewUi?nullptr:&camera);
    }

    std::vector<std::string_view> worldSprites() {
        actorSprites_.clear();
        if (level_.combat()) level_.combat()->submitSprites(actorSprites_);
        std::vector<std::string_view> picked;
        for (const auto& id:session_.inventory.pickups(level_.id)) picked.push_back(id);
        for (const auto& [id,condition]:level_.visibility) if (!meets(condition)) picked.push_back(id);
        for (const auto& [id,item]:level_.authoredItems) picked.push_back(id);
        const auto submitItem=[&](const cn::WorldItem& item) {
            const auto& asset=containerCatalog_.items.at(item.definition.stack.item);
            const auto& image=asset.worldSprite.empty()?asset.icon:asset.worldSprite;
            actorSprites_.push_back(cn::worldItemSprite(item,image.empty()?fs::path{}:project_.root()/image));
        };
        if (level_.map()) {
            for (const auto& [id,item]:worldItems().items())
                if (item.definition.stack.count>0 && worldItemVisible(id)) submitItem(item);
            if (const auto* stack=carriedStack()) {
                const auto point=SDL_FPoint{level_.player.x+12.f*level_.facing.x,level_.player.y-15.f};
                auto carried=cn::WorldItem{{*stack,20.f,24.f,0.f,true},point,{},level_.map()->playerLayer};
                submitItem(carried);
                actorSprites_.back().depth=level_.player.y+1.f;
            }
        }
        if (buildPreview_) {
            const auto& zone=level_.buildZones.at(buildPreview_->zone);
            const auto& blueprint=level_.blueprints.at(zone.blueprints.at(buildPreview_->selected));
            auto candidate=constructionCandidate(zone,blueprint);
            for (auto& sprite:candidate.artwork.sprites) {
                sprite.opacity*=.55f;
                actorSprites_.push_back(std::move(sprite));
            }
        }
        submitAnimations(picked);
        std::ranges::sort(picked);
        return picked;
    }

    void drawWorldView(const CameraView& view,int width,int height,std::span<const std::string_view> picked,
                       std::span<const cn::SceneLight> lights,Uint64 tileTime,cn::FrameProfile* profile) {
        const auto origin=cameraOrigin(level_,view,width,height);
        cn::MapViewport viewport{origin,width,height,1.f,view.visibleLayers,{},picked};
        viewport.tileTimeMs=tileTime;
        level_.world->renderer.draw(renderer_.get(),*level_.map(),viewport,level_.player,level_.facing,true,
                                    level_.walkTime,actorSprites_,lights,profile);
        if (level_.combat()) level_.combat()->drawEffects(renderer_.get(),origin);
        level_.world->effects.draw(renderer_.get(),activeWeather(),origin,width,height);
        if (buildPreview_) {
            const auto& zone=level_.buildZones.at(buildPreview_->zone);
            const auto& blueprint=level_.blueprints.at(zone.blueprints.at(buildPreview_->selected));
            const auto candidate=constructionCandidate(zone,blueprint);
            const SDL_FRect boundary{zone.x-origin.x,zone.y-origin.y,zone.width,zone.height};
            const auto footprint=candidate.artwork.furniture.footprint;
            const SDL_FRect outline{footprint.x-origin.x,footprint.y-origin.y,footprint.w,footprint.h};
            SDL_SetRenderDrawColor(renderer_.get(),198,176,112,255);
            SDL_RenderRect(renderer_.get(),&boundary);
            SDL_SetRenderDrawColor(renderer_.get(),222,130,96,255);
            for (const auto& reservation:zone.reserved) {
                const SDL_FRect area{reservation.x-origin.x,reservation.y-origin.y,reservation.width,reservation.height};
                SDL_RenderRect(renderer_.get(),&area);
            }
            const auto tint=candidate.refused?SDL_Color{223,104,96,255}:SDL_Color{116,217,144,255};
            SDL_SetRenderDrawColor(renderer_.get(),tint.r,tint.g,tint.b,tint.a);
            SDL_RenderRect(renderer_.get(),&outline);
        }
        if (debugMapGeometry_) {
            const auto& map=*level_.map();
            std::vector<cn::MapInteractionArea> interactions;
            interactions.reserve(level_.triggers.size()+level_.pickups.size()+map.doors.size());
            for (const auto& trigger:level_.triggers)
                if (available(trigger)) interactions.push_back({trigger.bounds,trigger.onEnter?0.f:trigger.reach});
            for (const auto& pickup:level_.pickups)
                if (!session_.inventory.picked(level_.id,pickup.id))
                    interactions.push_back({pickup.bounds,pickup.item.reach});
            for (const auto& door:map.doors)
                if (!door.openWhen) interactions.push_back({door.bounds,20.f});
            cn::drawMapGeometry(renderer_.get(),map,viewport,level_.player,interactions);
        }
    }

    std::string interactionHint() const {
        if (buildPreview_) {
            const auto& zone=level_.buildZones.at(buildPreview_->zone);
            const auto& blueprint=level_.blueprints.at(zone.blueprints.at(buildPreview_->selected));
            const auto candidate=constructionCandidate(zone,blueprint);
            return translate(blueprint.name)+" · "+(candidate.refused?translate(candidate.refused):translate("Enter to build"))+
                (blueprint.rotatable?" · "+translate("R to rotate"):std::string{})+
                (zone.blueprints.size()>1?" · "+translate("Tab to change blueprint"):std::string{});
        }
        if (!level_.map() || !level_.drawWorld || pauseMenuOpen_ || inventoryOpen_ || worldStorage_ || novelBlocksGameplay() ||
            !project_.data.value("interactionHints",false)) return {};
        std::string label;
        float best=std::numeric_limits<float>::max();
        for (const auto& candidate:level_.triggers) {
            if (candidate.onEnter || !available(candidate) || candidate.label.empty()) continue;
            const auto distance=distanceTo(candidate.bounds);
            if (distance>=std::min(best,candidate.reach)) continue;
            label=candidate.label;
            best=distance;
            if (const auto* resource=std::get_if<cn::ResourceNode>(&candidate.production))
                label+=" · "+std::to_string(resourceProgress(candidate.id).hits)+"/"+std::to_string(resource->hits);
            if (const auto* station=std::get_if<cn::CraftStationPoint>(&candidate.production)) {
                const auto queue=session_.crafting.queue(craftingCatalog_.recipes.at(station->recipe).station);
                if (!queue.empty()) {
                    const auto seconds=std::ceil(queue.front().at("seconds").get<double>());
                    label+=" · "+(seconds>0?std::to_string(static_cast<int>(seconds))+" s":translate("Waiting for output space"));
                }
            }
        }
        for (const auto& candidate:level_.pickups) {
            if (session_.inventory.picked(level_.id,candidate.id)) continue;
            const auto distance=distanceTo(candidate.bounds);
            if (distance<std::min(best,candidate.item.reach)) {
                label=items_.item(candidate.item.item).name;
                best=distance;
            }
        }
        for (const auto& [id,item]:worldItems().items()) {
            if (item.definition.stack.count==0 || !worldItemVisible(id)) continue;
            const auto range=distanceTo(item.bounds());
            if (range<std::min(best,item.definition.reach)) {
                best=range;
                label=translate(containerCatalog_.items.at(item.definition.stack.item).name);
                if (item.definition.stack.count>1) label+=" × "+std::to_string(item.definition.stack.count);
            }
        }
        for (const auto& [id,site]:construction().sites) {
            const auto distance=distanceTo(level_.map()->furniture.at(id).footprint);
            const auto& blueprint=level_.blueprints.at(site.blueprint);
            const auto reach=site.remaining || !blueprint.station?24.f:blueprint.station->reach;
            if (distance>=std::min(best,reach)) continue;
            best=distance;
            label=blueprint.name;
            if (site.remaining) label+=" · "+std::to_string(blueprint.steps-site.remaining)+"/"+std::to_string(blueprint.steps);
        }
        return label.empty()?label:"[E] "+translate(label);
    }

    void drawInteractionHint(const std::string& hint,const SDL_Rect& viewport) {
        if (hint.empty() || viewport.w<=40 || viewport.h<29) return;
        const auto y=viewport.y+viewport.h-29.f;
        fill({viewport.x+12.f,y,viewport.w-24.f,22},{35,26,38,235});
        text(hint,viewport.x+20.f,y+3,viewport.w-40.f);
    }

    void drawViewportCameras(cn::FrameProfile* profile) {
        if (level_.screenCameras.empty()) return;
        auto* renderer=renderer_.get();
        auto* output=SDL_GetRenderTarget(renderer);
        const auto picked=level_.map()?worldSprites():std::vector<std::string_view>{};
        const auto lights=level_.map()?playerLights():std::vector<cn::SceneLight>{};
        const auto hint=interactionHint();
        const auto time=SDL_GetTicks();
        for (auto& camera:level_.screenCameras) {
            const auto& view=camera.view;
            const auto viewport=level_.worldViewport(view);
            if (!camera.texture) {
                camera.texture.reset(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,view.width,view.height));
                if (!camera.texture || !SDL_SetTextureScaleMode(camera.texture.get(),SDL_SCALEMODE_NEAREST) ||
                    !SDL_SetTextureBlendMode(camera.texture.get(),SDL_BLENDMODE_NONE)) throw std::runtime_error(SDL_GetError());
            }
            if (!SDL_SetRenderTarget(renderer,camera.texture.get())) throw std::runtime_error(SDL_GetError());
            SDL_SetRenderDrawColor(renderer,32,25,32,255);
            SDL_RenderClear(renderer);
            if (level_.map()) {
                SDL_SetRenderViewport(renderer,&viewport);
                drawWorldView(view,viewport.w,viewport.h,picked,lights,time,profile);
                SDL_SetRenderViewport(renderer,nullptr);
            }
            drawScanlines(view,camera.scanlines,false);
            drawInteractionHint(hint,viewport);
            if (!SDL_SetRenderTarget(renderer,output)) throw std::runtime_error(SDL_GetError());
            ui().setCameraLayer("camera:"+camera.id,camera.order,camera.viewport,camera.texture.get());
        }
    }

    void draw(cn::FrameProfile* profile) {
        if (buildPreview_ && !canBuildHere()) buildPreview_.reset();
        cn::ProfileTimer worldTimer(profile?&profile->worldMs:nullptr);
        SDL_SetRenderDrawColor(renderer_.get(),32,25,32,255);
        SDL_RenderClear(renderer_.get());
        const auto viewport=level_.worldViewport();
        const auto inset=!level_.usesViewports() && level_.hudSafeArea!=std::array<int,4>{};
        if (inset) SDL_SetRenderViewport(renderer_.get(),&viewport);
        if (background_ && background_->map()) {
            const auto& preview = *background_;
            preview.world->renderer.draw(renderer_.get(), *preview.map(), {cameraOrigin(preview,inset?viewport.w:preview.width,inset?viewport.h:preview.height),
                        viewport.w,viewport.h,1.f,level_.visibleLayers},
                        preview.player,preview.facing,true,0.f,{},{},profile);
        }
        if (level_.usesViewports()) drawViewportCameras(profile);
        else if (level_.map() && level_.drawWorld)
            drawWorldView(level_,viewport.w,viewport.h,worldSprites(),playerLights(),SDL_GetTicks(),profile);
        if (inset) SDL_SetRenderViewport(renderer_.get(),nullptr);
        worldTimer.stop();
        if (level_.gameScreen && level_.drawWorld && !level_.usesViewports()) drawScanlines(level_,scanlines_,false);
        cn::ProfileTimer uiTimer(profile?&profile->legacyUiMs:nullptr);
        for (std::size_t i=0;i<level_.elements.size();++i) {
            const auto& item = level_.elements[i];
            if (!visible(item)) continue;
            if (item.tag == "img") {
                if (!item.text.empty()) picture(item.text, item.bounds);
                continue;
            }
            const auto label=item.localizationKey.empty() || item.text.empty()?item.text:strings_.value(item.localizationKey,item.text);
            cn::drawLegacyUiElement(renderer_.get(),item.tag,item.bounds,item.background,translate(label),font_.get(),heading_.get(),
                                    item.alignment,hover_==item.id || focus_==static_cast<int>(i),press_==item.id);
        }
        if (!level_.usesViewports()) drawInteractionHint(interactionHint(),viewport);
        if (const auto* novel = activeNovel(); novel && !textNovel_) {
            const auto& lines=novelLines_;
            const auto box = novelBox(*novel);
            if (line_ < int(lines.size())) {
                const auto& line = lines.at(line_);
                const auto artwork = line.value("artwork", std::string{});
                if (!artwork.empty()) {
                    fill({0,0,float(level_.width),float(level_.height)}, {23,17,25,255});
                    picture(artwork, {0,0,float(level_.width),std::max(1.f, box.y)}, true);
                }
                const auto pose = line.value("pose", std::string{});
                if (!pose.empty()) picture(pose, {70,0,float(level_.width)-140,box.y+13}, true);
                if (novel->ui) return;
                fill(box, {35,26,38,245});
                const auto portrait = line.value("portrait", std::string{});
                const auto left = box.x + (portrait.empty() ? 9.f : 74.f);
                if (!portrait.empty()) picture(portrait, {box.x+5,box.y+5,64,box.h-10}, true);
                text(translateNovel(line.value("speaker", std::string{})), left, box.y+6, box.w+box.x-left-9);
                text(translateNovel(line.at("text")), left, box.y+28, box.w+box.x-left-9);
            } else if (!novel->ui) {
                const auto options = choices(*novel);
                for (std::size_t i = 0; i < options.size(); ++i) {
                    const auto rect = choiceBounds(*novel, i, options.size());
                    fill(rect, {62,47,49,255});
                    text(std::to_string(i+1) + ". " + translateNovel(options[i]->at("text")), rect.x+6, rect.y+3, rect.w-12);
                }
            }
        }
    }
};
}

int Run(int argc,char** argv,Commands commands,UiSetup setupUi) {
    try {
        const auto args = options(argc,argv);
        SDLSession sdl(!args.embeddedPreview);
        auto project=Project::open(args.project);
        if (!args.preview.empty() && fs::is_regular_file(args.preview / "scenes.json")) {
            const auto snapshots=cn::readJson(args.preview / "scenes.json");
            for (const auto& [id,file] : snapshots.items()) {
                if (!project.data.at("scenes").contains(id) && !(id==cn::novelPreviewScene && id==args.scene && !args.novel.empty()))
                    throw std::runtime_error("Unknown preview scene: " + id);
                project.data["scenes"][id]=file;
            }
        }
        project.indexMapAssets();
        Game player(std::move(project),args,std::move(commands),std::move(setupUi));
        return player.run(args);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"C-Novels: %s\n",error.what());
        return 1;
    }
}
}
