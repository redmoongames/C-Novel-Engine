#include "Player/PreviewHost.hpp"
#include "Player/Runtime.hpp"
#include "Player/Audio.hpp"
#include "Player/CombatWorld.hpp"
#include "World/Navigation.hpp"
#include "Core/Project.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "World/Map2D.hpp"
#include "UI/LegacyUi.hpp"
#include "UI/ResponsiveUi.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace CNovels {
namespace {
using cn::Json;
using cn::Project;
namespace fs = std::filesystem;

struct InputArgs {
    fs::path project, font;
    std::string action, expectedScene, scene, language, spawn, novel, novelEntry, map, canvas;
    fs::path screenshot, stateFile, saveFile, preview;
    std::vector<std::string> interactions, input;
    std::vector<SDL_FPoint> movement;
    bool embeddedPreview=false;
    int frames = 0, advance = 0, width = 960, height = 540;
};

InputArgs options(int argc, char** argv) {
    InputArgs result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (++i == argc) throw std::runtime_error(std::string(arg) + " requires a value");
        if (arg == "--project") result.project = argv[i];
        else if (arg == "--font") result.font = argv[i];
        else if (arg == "--frames") result.frames = std::stoi(argv[i]);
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
        else if (arg == "--novel-entry") result.novelEntry = argv[i];
        else if (arg == "--spawn") result.spawn = argv[i];
        else if (arg == "--advance") result.advance = std::stoi(argv[i]);
        else if (arg == "--move") {
            const std::string input = argv[i];
            const auto comma = input.find(',');
            if (comma == std::string::npos) throw std::runtime_error("--move expects dx,dy in world pixels");
            const auto x = std::stof(input.substr(0, comma));
            const auto y = std::stof(input.substr(comma + 1));
            if (!std::isfinite(x) || !std::isfinite(y) || std::hypot(x, y) > 4096)
                throw std::runtime_error("--move exceeds 4096 world pixels");
            result.movement.push_back({x,y});
        }
        else if (arg == "--state") result.stateFile = argv[i];
        else if (arg == "--shot") result.screenshot = argv[i];
        else if (arg == "--save") result.saveFile = argv[i];
        else if (arg == "--preview") result.preview = argv[i];
        else if (arg == "--embedded-preview") result.embeddedPreview=std::string_view(argv[i])=="1";
        else if (arg == "--lang") result.language = argv[i];
        else throw std::runtime_error("Unknown option " + std::string(arg));
    }
    if (result.project.empty()) {
        const char* path = SDL_GetBasePath();
        const fs::path base = path ? path : ".";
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
        if (!TTF_Init()) {
            const std::string error = SDL_GetError();
            SDL_Quit();
            throw std::runtime_error(error);
        }
    }
    ~SDLSession() { TTF_Quit(); SDL_Quit(); }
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

struct Level {
    std::string id,mapId,mapStateKey;
    int width = 480, height = 270;
    SDL_FPoint player{64,64}, camera{240,135};
    SDL_Point facing{0,1};
    float walkTime = 0;
    bool follow = true;
    std::string cameraTarget;
    SDL_FPoint cameraTargetPosition{};
    cn::LayerMask visibleLayers=cn::allLayers;
    std::optional<cn::Map2D> map;
    struct Trigger {
        std::string id, label;
        SDL_FRect bounds;
        std::string legacy;
        std::vector<cn::InteractionAction> actions;
        bool onEnter = false;
        float reach = 20.f;
        std::optional<cn::VariableRef> require;
        Json conditions;
    };
    std::map<std::string,Json> visibility;
    Json variables = Json::object();
    Json combatNodes = Json::array();
    std::vector<Trigger> triggers;
    struct Pickup { std::string id; SDL_FRect bounds; cn::ItemPickup item; };
    std::vector<Pickup> pickups;
    std::vector<Element> elements;
    std::vector<std::pair<std::string,cn::UiDocument>> ui;
    std::vector<Novel> novels;
    struct Emitter {
        cn::AudioSource source;
        SDL_FPoint position;
        bool active = false;
    };
    std::map<std::string, Emitter> audioSources;
    std::string autoplay, backgroundScene, backgroundSpawn, backgroundMap, combatClearedFlag;
    int clearStars=0;
    bool saveNovel=false;
};

Level load(const Project& project,const std::string& id,const cn::UiSources& overrides,
           const cn::UiSources& novelSources,const cn::ItemCatalog& items,
           std::string_view requestedMap={}) {
    const auto layoutFor=[&](const fs::path& file,std::optional<cn::UiRole> role) {
        const auto source=overrides.find(fs::weakly_canonical(file));
        return source==overrides.end()?cn::uiDocument(file,role):cn::uiDocument(file,source->second,role);
    };
    const auto legacyFor=[&](const fs::path& file) {
        const auto source=overrides.find(fs::weakly_canonical(file));
        return source==overrides.end()?cn::interfaceElements(file):cn::interfaceElements(source->second,file);
    };
    Level level;
    level.id = id;
    level.mapStateKey=id;
    const auto source = project.readScene(id);
    const auto game = cn::variableDefaults(project.data);
    level.variables = cn::variableDefaults(source);
    if (!source.value("enabled",true)) return level;
    level.backgroundScene = source.value("backgroundScene", std::string{});
    level.backgroundSpawn = source.value("backgroundSpawn", std::string{});
    level.backgroundMap=source.value("backgroundMap",std::string{});
    level.saveNovel=source.value("saveNovel",false);
    level.combatClearedFlag=source.value("combatClearedFlag",std::string{});
    level.clearStars=source.value("clearStars",0);
    if (!level.combatClearedFlag.empty() && !game.at(level.combatClearedFlag).is_boolean())
        throw std::runtime_error("Combat clear flag must reference a boolean variable");
    const auto& sceneObjects=source.at("objects");
    const auto* activeMap=cn::sceneMap(source,requestedMap);
    const auto* activeMechanic=activeMap?cn::topDownMechanic(sceneObjects,activeMap->at("id").get_ref<const std::string&>()):nullptr;
    if (const auto* map=activeMap) {
        level.mapId=map->at("id");
        if (map!=cn::findMap2D(source.at("objects")))
            level.mapStateKey="map:"+std::to_string(id.size())+":"+id+level.mapId;
        level.map = cn::loadSceneMap2D(project,sceneObjects,*map);
        if (level.map->room && !level.map->room->conflicts.empty()) {
            const auto cell=level.map->room->conflicts.front().lower;
            throw std::runtime_error("Room wall clearance conflict at "+cn::roomKey(cell)+
                " (requires "+std::to_string(level.map->room->plan.wallHeight+1)+" empty cells)");
        }
        level.player = level.map->spawn;
        level.facing = level.map->playerFacing;
        level.combatNodes = cn::sceneMapChildren(sceneObjects,*map);
    }
    bool hasCamera=false;
    const auto setCamera=[&](const Json& node){
        const auto& camera=cn::componentSettings(node,"camera");
        level.width=camera.value("width",480);
        level.height=camera.value("height",270);
        if (level.width<64 || level.height<64 || level.width>4096 || level.height>4096)
            throw std::runtime_error("Camera size is outside 64–4096 px");
        level.follow=cn::cameraFollowsLegacyPlayer(node);
        level.cameraTarget.clear();
        if (level.map)
            if (const auto* target=cn::cameraFollowTarget(sceneObjects,node)) {
                level.cameraTarget=target->at("id");
                level.cameraTargetPosition=cn::cameraTargetPosition(*level.map,*target);
            }
        level.visibleLayers=cn::readLayerMask(camera,"cullingMask");
        level.camera={node.value("x",level.width/2.f),node.value("y",level.height/2.f)};
        hasCamera=true;
    };
    if (activeMechanic)
        if (const auto* camera=cn::mechanicMainCamera(*activeMechanic,true)) setCamera(*camera);
    const auto gather = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes) {
            if (!node.value("enabled",true)) continue;
            const auto type = cn::sceneObjectType(node);
            if (type=="TopDownMechanic" && &node!=activeMechanic) continue;
            if (type=="Map2D" && node.at("id")!=level.mapId) continue;
            if (node.contains("visibility")) level.visibility.emplace(node.at("id"),node.at("visibility"));
            const auto asset = node.value("asset",std::string{});
            if (!activeMechanic && cn::hasCameraComponent(node)) setCamera(node);
            if (type == "Interface" && !asset.empty()) {
                const auto file=project.asset(asset);
                auto layout=file.extension()==".ui"?std::optional{layoutFor(file,cn::UiRole::Rpg)}:std::nullopt;
                if (layout && layout->version==2) {
                    const auto settings=node.value("canvas",Json::object());
                    layout->order=settings.value("order",layout->order);
                    layout->focus=settings.value("focus",layout->focus);
                    const auto input=settings.value("input",std::string{});
                    if (input=="modal" || input=="overlay") layout->modal=input=="modal";
                    level.ui.emplace_back(node.at("id"),std::move(*layout));
                }
                else {
                    auto elements=rml(layout?cn::interfaceElements(layout->source,file):legacyFor(file));
                    for (auto& element : elements) {
                        if (element.id == "game-title") element.text = project.name();
                        level.elements.push_back(std::move(element));
                    }
                }
            } else if (type == "VisualNovel" && !asset.empty()) {
                const auto mode=node.value("mode",std::string{"modal"});
                Novel novel{node.at("id"),node.value("entry",std::string{}),cn::novelMode(mode)};
                const auto path=project.asset(asset);
                const auto draft=novelSources.find(fs::weakly_canonical(path));
                const auto script=draft==novelSources.end()?cn::readText(path):draft->second;
                const auto layout = node.value("layout",std::string{});
                if (cn::isTextNovel(script)) {
                    novel.program=cn::compileNovel(script,path);
                    if (layout.empty()) novel.ui=cn::defaultNovelView(path);
                    else {
                        const auto file=project.asset(layout);
                        const auto draft=overrides.find(fs::weakly_canonical(file));
                        novel.ui=cn::textNovelView(file,draft==overrides.end()?nullptr:&draft->second);
                    }
                    novel.ui->modal=novel.mode!=cn::NovelMode::Overlay;
                } else {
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
                level.audioSources.emplace(objectId, Level::Emitter{*audio,{node.value("x",0.f),node.value("y",0.f)}});
            }
            if (level.map && node.contains("itemPickup")) {
                auto item=cn::readItemPickup(node,items);
                const auto id=node.at("id").get<std::string>();
                auto bounds=rectangle(node,16,16);
                if (const auto shape=level.map->furniture.find(id);shape!=level.map->furniture.end())
                    bounds=shape->second.artwork;
                if (item.enabled && !item.item.empty()) level.pickups.push_back({id,bounds,std::move(item)});
            }
            if (type == "Trigger" || node.contains("on_interaction") || node.contains("on_enter")) {
                auto legacy = node.value("action", std::string{});
                const auto novel = node.value("novel", std::string{});
                if (legacy.empty() && !novel.empty()) legacy = "start_novel " + novel;
                const bool onEnter = node.contains("on_enter");
                const auto actions = cn::readInteraction(project, node, game, level.variables,
                                                         onEnter ? "on_enter" : "on_interaction");
                if (!actions.empty() || !legacy.empty()) {
                    auto region = rectangle(node, 16, 16);
                    if (type == "Door2D" && level.map) region = cn::doorBounds(node, level.map->tileWidth, level.map->tileHeight);
                    if (node.at("type") == "Object" && type != "Door2D" && level.map) {
                        const auto geometry = level.map->furniture.find(node.at("id").get<std::string>());
                        if (geometry != level.map->furniture.end()) region = geometry->second.footprint;
                    }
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
    if (!activeMap && !hasCamera)
        if (const auto* camera=cn::maplessMechanicCamera(sceneObjects)) setCamera(*camera);
    if (level.map) for (const auto& light : level.map->lights) {
        if (light.enabledWhen && !cn::variable(*light.enabledWhen, game, level.variables).is_boolean())
            throw std::runtime_error("Light condition requires a boolean variable: " + light.id);
    }
    if (level.map) for (const auto& door : level.map->doors) {
        if (door.openWhen && !cn::variable(*door.openWhen, game, level.variables).is_boolean())
            throw std::runtime_error("Door condition requires a boolean variable: " + door.id);
    }
    for (const auto& trigger : level.triggers) for (const auto& action : trigger.actions) {
        using Kind = cn::InteractionAction::Kind;
        const auto missing = action.kind == Kind::StartNovel ? std::none_of(level.novels.begin(), level.novels.end(),
                               [&](const auto& novel) { return novel.id == action.target; })
                           : action.kind == Kind::ToggleLight ? !level.map || std::none_of(level.map->lights.begin(), level.map->lights.end(),
                               [&](const auto& light) { return light.id == action.target; })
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

class Game {
public:
    Game(Project project, const InputArgs& options, Commands commands,UiSetup setupUi)
        : project_(std::move(project)), commands_(std::move(commands)), setupUi_(std::move(setupUi)), window_(nullptr,SDL_DestroyWindow), renderer_(nullptr,SDL_DestroyRenderer),
          font_(nullptr,TTF_CloseFont), heading_(nullptr,TTF_CloseFont) {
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
            window_.reset(SDL_CreateWindow(project_.name().c_str(),options.width,options.height,flags));
            if (!window_) throw std::runtime_error(SDL_GetError());
            renderer_.reset(SDL_CreateRenderer(window_.get(),nullptr));
        }
        if (!renderer_) throw std::runtime_error(SDL_GetError());
        SDL_SetRenderDrawBlendMode(renderer_.get(),SDL_BLENDMODE_BLEND);
        auto fontPath=options.font.empty() ? project_.asset("Assets/Fonts/Montserrat-Regular.ttf") : options.font;
        if (options.font.empty() && !fs::is_regular_file(fontPath)) fontPath=cn::bundledUiFonts()/"NotoSans.ttf";
        font_.reset(TTF_OpenFont(fontPath.string().c_str(),13));
        heading_.reset(TTF_OpenFont(fontPath.string().c_str(),28));
        if (!font_ || !heading_) throw std::runtime_error(SDL_GetError());
        language_ = options.language.empty() ? project_.data.value("language", std::string{}) : options.language;
        strings_=cn::uiTranslations(project_.root(),language_);
        saveFile_ = options.saveFile;
        if (saveFile_.empty() && !options.frames && options.screenshot.empty() &&
            project_.data.value("saveGame", false)) {
            if (!options.preview.empty()) saveFile_ = options.preview / "save.json";
            else {
                const auto package = project_.data.at("packageName").get<std::string>();
                const std::unique_ptr<char, decltype(&SDL_free)> directory(SDL_GetPrefPath("C-Novels", package.c_str()), SDL_free);
                if (directory) saveFile_ = fs::path(directory.get()) / "save.json";
            }
        }
        gameVariables_ = cn::variableDefaults(project_.data);
        items_=cn::readItemCatalog(project_);
        const auto pauseMenu=project_.data.value("pauseMenu",std::string{});
        if (!pauseMenu.empty()) pauseLayout_=project_.asset(pauseMenu);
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
            if (!showNovel(options.novel,options.novelEntry))
                throw std::runtime_error("Novel not found in the selected scene: " + options.novel);
        }
        for (int i = 0; i < options.advance; ++i) nextLine();
        for (const auto& direction : options.movement) {
            if (!level_.map) throw std::runtime_error("--move requires a map");
            const auto steps = std::max(1, int(std::ceil(std::hypot(direction.x, direction.y))));
            for (int step = 0; step < steps; ++step) {
                if (move(direction.x / steps, direction.y / steps, .016f)) break;
            }
        }
        for (const auto& id : options.interactions) {
            if (!interact(id)) throw std::runtime_error("Object unavailable or out of reach: " + id);
        }
        for (const auto& input : options.input) {
            if (input=="advance") nextLine();
            else if (input.starts_with("interact:")) {
                if (!interact(input.substr(9))) throw std::runtime_error("Object unavailable or out of reach: " + input.substr(9));
            } else if (input.starts_with("choose:")) {
                const auto option=std::stoi(input.substr(7));
                if (option<1 || !choose(static_cast<std::size_t>(option-1)))
                    throw std::runtime_error("Unavailable dialogue choice: " + input);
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
            } else if (input=="strike") strikeRequested_=true;
            else throw std::runtime_error("Unknown input: " + input);
        }
    }

    int run(const InputArgs& opts) {
        auto last = SDL_GetTicks();
        std::uint64_t nextControlCheck = 0;
        int frame = 0;
        while (!quit_) {
            const auto now = SDL_GetTicks();
            const auto wasPaused = paused_;
            if (!opts.preview.empty() && now >= nextControlCheck) {
                nextControlCheck = now + 30;
                std::ifstream input(opts.preview / "control");
                std::string command;
                input >> command;
                if (command == "stop") break;
                if (command == "pause" || command == "resume") setPaused(command == "pause");
            }
            if (previewHost_) previewHost_->read(paused_,[this](const SDL_Event& event){ handle(event); });
            SDL_Event event;
            while (SDL_PollEvent(&event))
                if (!paused_ || event.type == SDL_EVENT_QUIT) handle(event);
            if (!paused_ && !wasPaused) update(std::clamp(static_cast<float>(now-last) / 1000.f,0.f,.04f));
            last = now;
            draw();
            const auto drewUi=drawUi();
            if (!opts.screenshot.empty() && (!opts.frames || frame+1>=opts.frames)) {
                std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
                    SDL_RenderReadPixels(renderer_.get(),nullptr),SDL_DestroySurface);
                if (!image || !SDL_SaveBMP(image.get(),opts.screenshot.string().c_str()))
                    throw std::runtime_error(SDL_GetError());
            }
            if (previewHost_ && !paused_) previewHost_->draw(renderer_.get(),now);
            SDL_RenderPresent(renderer_.get());
            if (drewUi) restoreWorldPresentation();
            const auto statePeriod=previewHost_ && combat_?5:15;
            if (!opts.stateFile.empty() && (paused_ != wasPaused || (!paused_ && frame%statePeriod==0) ||
                                            opts.frames || !opts.screenshot.empty())) {
                auto doors = Json::object();
                if (level_.map) for (const auto& door : level_.map->doors) doors[door.id] = door.open;
                auto audio = Json::object();
                for (const auto& [id, emitter] : level_.audioSources) {
                    const auto voice = voices_.find(id);
                    audio[id] = {{"enabled", emitter.active}, {"loop", emitter.source.loop},
                                 {"playing", voice != voices_.end() && voice->second->playing()},
                                 {"loops", voice != voices_.end() ? voice->second->loops() : 0u}};
                }
                const auto* story=textNovel_?&textNovel_->frame():nullptr;
                cn::writeJson(opts.stateFile,{{"audioSources",audio},{"scene",level_.id},{"novel",novel_},{"frame",frame},
                    {"paused",paused_},{"map",level_.mapId},{"pauseMenuOpen",pauseMenuOpen_},{"player",{level_.player.x,level_.player.y}},{"camera",{level_.width,level_.height}},
                    {"novelBlock",block_},{"novelLine",line_},
                    {"novelText",story?story->text:std::string{}},{"novelChoices",story?story->choices:std::vector<std::string>{}},
                    {"novelBackground",story?story->background:std::string{}},{"novelSprites",story?Json(story->sprites):Json::array()},
                    {"novelVoicePlaying",novelVoice_ && novelVoice_->playing()},
                    {"gameVariables",gameVariables_},{"sceneVariables",sceneVariables_.at(level_.id)},{"doors",doors},
                    {"combat",combat_?combat_->state():Json{}},{"inventory",inventory_.save()},{"health",combatHealth_},
                    {"inventoryOpen",inventoryOpen_},{"inventoryFocus",inventoryFocus_},
                    {"inventorySelected",inventorySelected_},{"inventoryNotice",inventoryNotice_},{"speedBoost",speedBoost_}});
            }
            if (opts.frames ? frame+1>=opts.frames : !opts.screenshot.empty()) break;
            if (!paused_) ++frame;
            SDL_Delay(paused_ ? 30 : 12);
        }
        if (quit_ || !opts.saveFile.empty()) checkpoint();
        if (!opts.expectedScene.empty() && level_.id != opts.expectedScene)
            throw std::runtime_error("Expected " + opts.expectedScene + ", reached " + level_.id);
        return 0;
    }

private:
    Project project_;
    Commands commands_;
    UiSetup setupUi_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> previewSurface_{nullptr,SDL_DestroySurface};
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_;
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> font_, heading_;
    std::string language_;
    cn::UiSources uiOverrides_,novelSources_;
    cn::ScriptSources scriptSources_;
    std::unique_ptr<cn::ResponsiveUi> ui_;
    std::string uiNovel_;
    std::unique_ptr<AudioVoice> sound_,novelVoice_;
    std::map<std::string, std::unique_ptr<AudioVoice>> voices_;
    Level level_;
    std::optional<Level> background_;
    fs::path saveFile_,pauseLayout_;
    cn::MapRenderer world_;
    Json strings_ = Json::object(), gameVariables_ = Json::object();
    Json novelLines_=Json::array();
    std::optional<cn::NovelSession> textNovel_;
    std::map<std::string,Json> sceneVariables_,combatProgress_;
    std::unique_ptr<cn::CombatWorld> combat_;
    std::vector<cn::MapSprite> actorSprites_;
    float combatTime_=0;
    int combatHealth_=5;
    cn::ItemCatalog items_;
    cn::Inventory inventory_;
    bool inventoryOpen_=false;
    int inventoryFocus_=0,inventorySelected_=-1;
    std::string inventoryNotice_;
    float inventoryNoticeTime_=0.f,speedBoost_=0.f;
    bool strikeRequested_=false;
    std::map<std::string,std::map<std::string,bool>> manualDoors_;
    std::optional<SDL_FPoint> worldPress_;
    std::string novel_, block_, hover_, press_;
    float toastTimeout_ = 0;
    int line_ = 0, focus_ = -1;
    int sceneOpenDepth_=0;
    bool quit_ = false;

    bool paused_ = false,pauseMenuOpen_=false;
    std::optional<PreviewHost> previewHost_;

    void setPaused(bool paused) {
        if (paused_ == paused) return;
        paused_ = paused;
        syncPauseAudio();
        if (paused) {
            if (previewHost_) previewHost_->clearKeys();
            press_.clear();
            worldPress_.reset();
        }
    }

    void syncPauseAudio() {
        const bool paused=paused_ || pauseMenuOpen_;
        if (sound_) sound_->setPaused(paused);
        if (novelVoice_) novelVoice_->setPaused(paused);
        for (auto& [id,voice] : voices_) voice->setPaused(paused);
    }

    void closePauseMenu() {
        if (!pauseMenuOpen_) return;
        ui_->close("pause");
        pauseMenuOpen_=false;
        syncPauseAudio();
    }

    void showPauseMenu() {
        if (pauseLayout_.empty() || pauseMenuOpen_ || !level_.map || novelBlocksGameplay() || inventoryOpen_ || hasModalInterface()) return;
        const auto override=uiOverrides_.find(fs::weakly_canonical(pauseLayout_));
        const auto layout=override==uiOverrides_.end()?cn::uiDocument(pauseLayout_,cn::UiRole::Rpg):
            cn::uiDocument(pauseLayout_,override->second,cn::UiRole::Rpg);
        if (layout.version!=2 || !layout.modal) throw std::runtime_error("Pause menu requires a modal version 2 UI document");
        ui().open("pause",layout);
        pauseMenuOpen_=true;
        syncPauseAudio();
        if (previewHost_) previewHost_->clearKeys();
        hover_.clear();
        press_.clear();
        worldPress_.reset();
        level_.walkTime=0.f;
        strikeRequested_=false;
    }

    void open(const std::string& id,const std::string& spawn={},bool save=true,std::string_view map={},bool startAutoplay=true) {
        if (sceneOpenDepth_>=32) throw std::runtime_error("Scene transitions form a loop");
        struct Opening { int& depth; ~Opening() { --depth; } };
        const Opening opening{++sceneOpenDepth_};
        auto next=load(project_,id,uiOverrides_,novelSources_,items_,map);
        if (!spawn.empty()) {
            if (!next.map || !next.map->spawns.contains(spawn))
                throw std::runtime_error("Unknown spawn " + spawn + " in " + id);
            next.player = next.map->spawns.at(spawn);
        }
        std::optional<Level> backdrop;
        if (!next.backgroundScene.empty()) {
            backdrop=load(project_,next.backgroundScene,uiOverrides_,novelSources_,items_,next.backgroundMap);
            if (backdrop->map && !next.backgroundSpawn.empty())
                backdrop->player=backdrop->map->spawns.at(next.backgroundSpawn);
        }
        closePauseMenu();
        sceneVariables_.try_emplace(id, next.variables);
        voices_.clear();
        combat_.reset();
        level_ = std::move(next);
        combatTime_=0;
        strikeRequested_=false;
        inventoryOpen_=false;
        inventorySelected_=-1;
        if (level_.map) {
            cn::applyLightConditions(*level_.map,gameVariables_,sceneVariables_.at(id));
            combat_=std::make_unique<cn::CombatWorld>(project_,*level_.map,level_.combatNodes,combatProgress_[level_.mapStateKey],scriptSources_,combatHealth_,maxHealth());
            if (!combat_->active()) combat_.reset();
        }
        level_.combatNodes.clear();
        background_=std::move(backdrop);
        if (level_.map) {
            const auto saved = manualDoors_.find(level_.mapStateKey);
            if (saved != manualDoors_.end()) {
                for (auto& door : level_.map->doors) {
                    const auto found = saved->second.find(door.id);
                    if (!door.openWhen && found != saved->second.end()) door.open = found->second;
                }
            }
        }
        worldPress_.reset();
        syncWorld(true);
        closeNovel();
        hover_.clear();
        press_.clear();
        block_.clear();
        focus_ = -1;
        reloadUi();
        restoreWorldPresentation();
        if (startAutoplay && !level_.autoplay.empty()) showNovel(level_.autoplay);
        if (save) checkpoint();
    }

    bool hasModalInterface() const {
        return pauseMenuOpen_ || std::ranges::any_of(level_.ui, [](const auto& layer) { return layer.second.modal; });
    }

    void reloadUi() {
        uiNovel_.clear();
        if (ui_) { ui_->clear(); ui_->setLanguage(language_); }
        std::ranges::stable_sort(level_.ui,{},[](const auto& layer){ return layer.second.order; });
        for (const auto& [key,document] : level_.ui) ui().open("hud:"+key,document);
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
        int width=0,height=0;
        SDL_GetRenderOutputSize(renderer_.get(),&width,&height);
        const auto mode=width>0 && height>0 && (width<level_.width || height<level_.height)?
            SDL_LOGICAL_PRESENTATION_LETTERBOX:SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
        if (!SDL_SetRenderLogicalPresentation(renderer_.get(),level_.width,level_.height,mode))
            throw std::runtime_error(SDL_GetError());
    }

    bool drawUi() {
        const auto* novel=activeNovel();
        const auto* document=novel && novel->ui?&*novel->ui:nullptr;
        if (document && uiNovel_!=novel->id) {
            ui().open("novel",*document);
            uiNovel_=novel->id;
        } else if (!document && !uiNovel_.empty()) {
            ui_->close("novel");
            uiNovel_.clear();
        }
        if (!ui_ || ui_->empty()) return false;
        cn::UiState state;
        state.title=project_.name();
        cn::applyRpgUiVariables(state,gameVariables_,sceneVariables_.at(level_.id),translate("Encounter"));
        if (combat_ && combat_->engaged() && !cn::combatSafeAt(*level_.map,level_.player)) {
            state.hasLives=true;
            state.lives=combat_->lives();
            state.lifeSlots.assign(maxHealth(),0);
            std::fill_n(state.lifeSlots.begin(),state.lives,1);
            if (state.lives==0) state.encounter=translate("Press R to return");
        }
        state.inNovel=novel!=nullptr;
        state.inventoryAvailable=level_.map && !items_.layout.empty() && !novelBlocksGameplay() && combatHealth_>0;
        state.inventoryOpen=inventoryOpen_;
        state.inventoryNotice=inventoryOpen_ || inventoryNoticeTime_>0.f?inventoryNotice_:std::string{};
        if (inventoryOpen_) cn::applyInventoryUi(state,items_,inventory_,inventoryFocus_,inventorySelected_,
                                                [this](const auto& text){return translate(text);});
        state.canResume=!saveFile_.empty() && fs::is_regular_file(saveFile_);
        if (textNovel_) {
            const auto& frame=textNovel_->frame();
            const auto asset=[this](const std::string& path) {
                return path.empty()?std::string{}:"/"+project_.asset(path).lexically_relative(project_.root()).generic_string();
            };
            state.speaker=translate(frame.speaker);
            state.text=translate(frame.text);
            state.portrait=asset(frame.portrait);
            state.novelBackground=asset(frame.background);
            state.novelLeft=asset(frame.sprites[0]);
            state.novelCenter=asset(frame.sprites[1]);
            state.novelRight=asset(frame.sprites[2]);
            state.novelFullscreen=novel->mode==cn::NovelMode::Fullscreen;
            state.novelRadio=novel->mode==cn::NovelMode::Overlay;
            state.canContinue=!state.novelRadio && frame.wait==cn::NovelFrame::Wait::Line;
            for (std::size_t i=0;i<frame.choices.size();++i)
                state.choices.push_back({int(i),translate(frame.choices[i])});
        } else if (document) {
            const auto& lines=novelLines_;
            if (line_<int(lines.size())) {
                const auto& line=lines.at(line_);
                state.speaker=translate(line.value("speaker",std::string{}));
                state.text=translate(line.at("text"));
                const auto portrait=line.value("portrait",std::string{});
                if (!portrait.empty()) state.portrait=project_.asset(portrait).generic_string();
                state.canContinue=true;
            } else {
                const auto options=choices(*novel);
                for (std::size_t i=0;i<options.size();++i)
                    state.choices.push_back({int(i),translate(options[i]->at("text"))});
                state.canContinue=options.empty();
            }
        }
        ui_->setState(state);
        int width=0,height=0;
        SDL_GetRenderOutputSize(renderer_.get(),&width,&height);
        if (width<=0 || height<=0) return false;
        SDL_SetRenderLogicalPresentation(renderer_.get(),0,0,SDL_LOGICAL_PRESENTATION_DISABLED);
        ui_->render(width,height,window_?SDL_GetWindowDisplayScale(window_.get()):1.f);
        return true;
    }

    bool runUiActions() {
        const auto actions=ui_->takeActions();
        for (const auto& command : actions) {
            if (command.starts_with("ui.language ")) {
                const auto language=command.substr(12);
                try {
                    const auto strings=cn::uiTranslations(project_.root(),language);
                    if (language=="en" || !strings.empty()) {
                        language_=language;
                        strings_=strings;
                        reloadUi();
                    }
                } catch (const std::exception& error) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot change language: %s",error.what());
                }
            } else if (command=="pause.open") showPauseMenu();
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
            } else if (command=="ui.continue") nextLine();
            else if (command.starts_with("ui.choose ")) {
                const auto index=std::string_view(command).substr(10);
                unsigned value=0;
                const auto end=index.data()+index.size();
                const auto parsed=std::from_chars(index.data(),end,value);
                if (parsed.ec==std::errc{} && parsed.ptr==end) choose(value);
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

    bool checkpoint() const {
        if (saveFile_.empty() || (!level_.map && !level_.saveNovel)) return true;
        try {
            Json save={{"scene",level_.id},{"map",level_.mapId},{"player",{level_.player.x,level_.player.y}},
                {"game",gameVariables_},{"scenes",sceneVariables_},{"doors",manualDoors_},{"combat",combatProgress_},{"health",combatHealth_},
                {"inventory",inventory_.save()},{"speedBoost",speedBoost_}};
            if (level_.saveNovel && activeNovel() && !textNovel_) save["novel"]={{"id",novel_},{"block",block_},{"line",line_}};
            cn::writeJson(saveFile_,save);
            return true;
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not save: %s", error.what());
            return false;
        }
    }

    bool resume() {
        if (saveFile_.empty() || !fs::is_regular_file(saveFile_)) return false;
        try {
            const auto save = cn::readJson(saveFile_);
            const auto scene = save.at("scene").get<std::string>();
            auto game = cn::variableDefaults(project_.data);
            for (const auto& [name, value] : save.at("game").items())
                if (game.contains(name)) cn::setVariable({cn::VariableRef::Scope::Game, name}, game, game, value);
            auto scenes = save.at("scenes").get<decltype(sceneVariables_)>();
            auto doors = save.at("doors").get<decltype(manualDoors_)>();
            const auto& player = save.at("player");
            const SDL_FPoint point{player.at(0),player.at(1)};
            auto inventory=save.contains("inventory") && !items_.layout.empty()
                ?cn::Inventory::restore(items_,save.at("inventory")):cn::Inventory{};
            const auto boost=std::clamp(save.value("speedBoost",0.f),0.f,300.f);
            auto map=save.value("map",std::string{});
            if (!save.contains("map")) {
                const auto source=project_.readScene(scene);
                if (const auto* legacy=cn::findSceneMap(source.at("objects"))) map=legacy->at("id");
            }
            const auto candidate=load(project_,scene,uiOverrides_,novelSources_,items_,map);
            if (!candidate.map && !candidate.saveNovel) return false;
            gameVariables_ = std::move(game);
            sceneVariables_ = std::move(scenes);
            manualDoors_ = std::move(doors);
            combat_.reset();
            combatProgress_=save.value("combat",decltype(combatProgress_){});
            combatHealth_=std::clamp(save.value("health",5),0,maxHealth());
            inventory_=std::move(inventory);
            speedBoost_=boost;
            open(scene,{},false,map);
            if (level_.map && cn::canWalk(*level_.map,playerBody(point.x,point.y)) &&
                (!combat_ || combat_->playerCanMove(point,point))) level_.player=point;
            if (level_.saveNovel && save.contains("novel")) {
                const auto& saved=save.at("novel");
                if (saved.at("id")==novel_ && !textNovel_) {
                    block_=saved.at("block");
                    filterNovelLines(story(*activeNovel()));
                    line_=std::clamp(saved.at("line").get<int>(),0,int(novelLines_.size()));
                }
            }
            syncAudio();
            checkpoint();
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

    void closeNovel() {
        novel_.clear();
        textNovel_.reset();
        novelVoice_.reset();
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
        return gameVariables_.value(name, false);
    }

    bool meets(const Json& conditions) const {
        const auto all=conditions.value("all",std::vector<std::string>{});
        const auto none=conditions.value("none",std::vector<std::string>{});
        const auto set=[this](const auto& name) { return flag(name); };
        return std::ranges::all_of(all,set) && std::ranges::none_of(none,set);
    }

    bool playerUpgrade(std::string_view stat) const {
        const auto config=project_.data.find("playerUpgrades");
        if (config==project_.data.end()) return false;
        const auto item=config->find(stat);
        return item!=config->end() && flag(item->get<std::string>());
    }

    int maxHealth() const { return 5+int(playerUpgrade("extraHeart")); }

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

    void playSound(const std::string& asset) {
        if (asset.empty()) return;
        if (auto voice = AudioVoice::play(project_.asset(asset))) sound_ = std::move(voice);
    }

    float sourceGain(const Level::Emitter& emitter) const {
        if (!level_.map || emitter.source.range == 0.f) return emitter.source.volume;
        const auto distance = std::hypot(level_.player.x - emitter.position.x, level_.player.y - emitter.position.y);
        return emitter.source.volume * std::clamp(1.f - distance / emitter.source.range, 0.f, 1.f);
    }

    void playSource(const std::string& id, const Level::Emitter& emitter) {
        if (!emitter.active || emitter.source.asset.empty()) return;
        auto voice = AudioVoice::play(project_.asset(emitter.source.asset), emitter.source.loop, sourceGain(emitter));
        if (voice) voices_[id] = std::move(voice);
        else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not play Audio Source %s: %s", id.c_str(), SDL_GetError());
    }

    void syncAudio() {
        const auto& local = sceneVariables_.at(level_.id);
        for (auto& [id, emitter] : level_.audioSources) {
            const auto& source = emitter.source;
            const bool active = source.enabled && (!source.enabledWhen ||
                cn::variable(*source.enabledWhen, gameVariables_, local).get<bool>() == source.enabledWhenValue);
            if (active != emitter.active) {
                emitter.active = active;
                if (!active) voices_.erase(id);
                else if (source.playOnAwake) playSource(id, emitter);
            }
            const auto voice = voices_.find(id);
            if (voice != voices_.end()) voice->second->setGain(sourceGain(emitter));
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
        if (cost>gameVariables_.value("orbs",0)) return "insufficient";
        if (stars>gameVariables_.value("stars",0)) return "notEnoughStars";
        auto inventory=inventory_;
        if (!item.empty() && !inventory.grant(items_,item)) return "inventoryFull";
        auto variables=gameVariables_;
        if (cost>0) variables.at("orbs")=variables.at("orbs").get<int>()-cost;
        if (stars>0) variables.at("stars")=variables.at("stars").get<int>()-stars;
        for (const auto& name : set) variables.at(name)=true;
        for (const auto& name : clear) variables.at(name)=false;
        const auto oldMax=maxHealth();
        const auto oldHealth=combatHealth_;
        std::swap(variables,gameVariables_);
        std::swap(inventory,inventory_);
        combatHealth_+=maxHealth()-oldMax;
        if (!checkpoint()) {
            std::swap(variables,gameVariables_);
            std::swap(inventory,inventory_);
            combatHealth_=oldHealth;
            return "saveFailed";
        }
        if (combat_ && combatHealth_!=oldHealth) combat_->setMaxHealth(maxHealth());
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
        playSound(current.value("sound", std::string{}));
        if (novelLines_.empty() && choices(novel).empty()) nextLine();
    }

    bool showNovel(const std::string& id,std::string_view entry={}) {
        const auto target=std::ranges::find(level_.novels,id,&Novel::id);
        if (target==level_.novels.end()) return false;
        if (textNovel_ && target->mode==cn::NovelMode::Overlay && novel_==id && entry.empty()) return true;
        closeNovel();
        novel_=id;
        if (target->program) {
            if (entry.empty()) entry=target->entry;
            cn::validateNovel(*target->program,project_,target->mode,gameVariables_,sceneVariables_.at(level_.id),entry);
            textNovel_.emplace(*target->program,entry);
            block_=entry.empty()?(target->program->entries.contains("start")?"start":target->program->labels.front()):std::string(entry);
            if (novelPausesWorld()) {
                worldPress_.reset();
                press_.clear();
                strikeRequested_=false;
            }
            advanceTextNovel(*target);
        } else {
            if (!entry.empty()) throw std::runtime_error("--novel-entry requires a text .novel");
            toastTimeout_=target->mode==cn::NovelMode::Overlay?target->script.value("seconds",4.5f):0.f;
            openBlock(*target,target->script.value("entry",std::string{}));
        }
        return true;
    }

    void advanceTextNovel(const Novel& novel) {
        using Wait=cn::NovelFrame::Wait;
        textNovel_->advance(*novel.program,gameVariables_,sceneVariables_.at(level_.id));
        const auto& frame=textNovel_->frame();
        line_=frame.line;
        novelVoice_.reset();
        toastTimeout_=0.f;
        if (textNovel_->changedVariables()) {
            syncWorld();
            checkpoint();
        }
        if (frame.wait==Wait::LoadScene) {
            const auto target=frame.scene;
            closeNovel();
            open(target);
        } else if (frame.wait==Wait::End) {
            closeNovel();
        } else if (frame.wait==Wait::Line) {
            if (!frame.voice.empty()) {
                novelVoice_=AudioVoice::play(project_.asset(frame.voice));
                if (!novelVoice_) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot play novel voice: %s",frame.voice.c_str());
            }
            if (novel.mode==cn::NovelMode::Overlay) {
                const auto length=std::ranges::count_if(translate(frame.text),[](unsigned char ch){ return (ch&0xc0)!=0x80; });
                toastTimeout_=frame.seconds>0.f?frame.seconds:std::clamp(1.3f+float(length)*.045f,2.f,8.f);
            }
        }
    }

    bool choose(std::size_t index) {
        const auto* novel = activeNovel();
        if (!novel) return false;
        if (textNovel_) {
            if (!textNovel_->choose(index)) return false;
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

    void nextLine() {
        const auto* novel = activeNovel();
        if (!novel) return;
        if (textNovel_) {
            if (textNovel_->frame().wait==cn::NovelFrame::Wait::Line) advanceTextNovel(*novel);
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
        closeNovel();
        if (!next.empty()) open(next, spawn);
    }

    void action(std::string command) {
        if (command.empty()) return;
        const auto space = command.find(' ');
        const auto kind = command.substr(0,space);
        const auto param = space == std::string::npos ? std::string{} : command.substr(space+1);
        if (kind == "quit") quit_ = true;
        else if (kind == "continue") { if (!resume() && !param.empty()) action("new_game " + param); }
        else if (kind == "new_game") {
            gameVariables_ = cn::variableDefaults(project_.data);
            sceneVariables_.clear();
            manualDoors_.clear();
            combat_.reset();
            combatProgress_.clear();
            combatHealth_=5;
            inventory_={};
            speedBoost_=0.f;
            open(param);
        } else if (kind == "load_scene") open(param);
        else if (kind == "main_menu") open(project_.startupScene());
        else if (kind == "dismiss_ui") {
            std::erase_if(level_.ui, [&](const auto& layer) { return layer.first == param; });
            if (ui_) ui_->close("hud:"+param);
            if (previewHost_) previewHost_->clearKeys();
            worldPress_.reset();
        }
        else if (kind == "start_novel") showNovel(param);
        else if (kind == "toggle_light") {
            if (!level_.map) return;
            auto& lights = level_.map->lights;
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
        } else throw std::runtime_error("Unknown UI action " + kind);
    }

    SDL_FRect playerBody(float x, float y) const {
        return cn::playerBody(*level_.map,{x,y});
    }

    bool available(const Level::Trigger& trigger) const {
        return meets(trigger.conditions) && (!trigger.require ||
            cn::variable(*trigger.require, gameVariables_, sceneVariables_.at(level_.id)).get<bool>());
    }

    void syncWorld(bool entering = false) {
        syncAudio();
        if (!level_.map) return;
        const auto player = playerBody(level_.player.x, level_.player.y);
        const auto& local = sceneVariables_.at(level_.id);
        for (auto& entry : level_.map->conditionalObstacles)
            entry.active = cn::variable(entry.activeWhen, gameVariables_, local).get<bool>() == entry.activeWhenValue;
        cn::applyLightConditions(*level_.map, gameVariables_, local);
        for (auto& light : level_.map->lights) {
            const auto condition=level_.visibility.find(light.id);
            if (condition!=level_.visibility.end()) light.conditionMet=light.conditionMet && meets(condition->second);
        }
        for (auto& door : level_.map->doors) {
            if (!door.openWhen) continue;
            const bool desired = cn::variable(*door.openWhen, gameVariables_, local).get<bool>() == door.openWhenValue;
            if (!entering && !desired && door.open && SDL_HasRectIntersectionFloat(&player, &door.bounds)) continue;
            door.open = desired;
        }
    }

    void perform(const Level::Trigger& trigger) {
        if (trigger.actions.empty()) { action(trigger.legacy); return; }
        // A scene transition replaces the current objects, so the sequence owns its data.
        const auto actions = trigger.actions;
        using Kind = cn::InteractionAction::Kind;
        for (const auto& entry : actions) {
            auto& local = sceneVariables_.at(level_.id);
            switch (entry.kind) {
            case Kind::SetVariable: cn::setVariable(entry.variable, gameVariables_, local, entry.value); break;
            case Kind::ToggleVariable:
                cn::setVariable(entry.variable, gameVariables_, local, !cn::variable(entry.variable, gameVariables_, local).get<bool>());
                break;
            case Kind::StartNovel: showNovel(entry.target); break;
            case Kind::LoadScene: open(entry.target,entry.spawn,true,entry.map); break;
            case Kind::ToggleLight: action("toggle_light " + entry.target); break;
            case Kind::PlayAudio:
                syncAudio();
                playSource(entry.target, level_.audioSources.at(entry.target));
                break;
            case Kind::StopAudio:
                syncAudio();
                voices_.erase(entry.target);
                break;
            case Kind::SetAudioEnabled:
                level_.audioSources.at(entry.target).source.enabled = entry.value.get<bool>();
                syncAudio();
                break;
            }
        }
        syncWorld();
        checkpoint();
    }

    SDL_FPoint cameraOrigin(const Level& area) const {
        const auto& map = *area.map;
        auto center=area.camera;
        if (area.follow || (!area.cameraTarget.empty() && area.cameraTarget==map.playerObjectId)) center=area.player;
        else if (!area.cameraTarget.empty()) {
            center=area.cameraTargetPosition;
            if (&area==&level_ && combat_)
                if (const auto live=combat_->actorPosition(area.cameraTarget)) center=*live;
        }
        return {
            cn::cameraOffset(center.x, area.width, map.columns * map.tileWidth),
            cn::cameraOffset(center.y, area.height, map.rows * map.tileHeight)};
    }

    float distanceTo(const SDL_FRect& bounds) const {
        const auto x=std::clamp(level_.player.x,bounds.x,bounds.x+bounds.w);
        const auto y=std::clamp(level_.player.y,bounds.y,bounds.y+bounds.h);
        return std::hypot(level_.player.x-x,level_.player.y-y);
    }

    bool interact(std::string_view target = {}, const SDL_FPoint* pressed = nullptr, const SDL_FPoint* released = nullptr) {
        if (!level_.map || (textNovel_ && novelPausesWorld())) return false;
        float reach = std::numeric_limits<float>::max();
        const Level::Trigger* picked = nullptr;
        const Level::Pickup* item = nullptr;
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
            if ((!target.empty() && target!=candidate.id) || inventory_.picked(level_.id,candidate.id)) continue;
            if (const auto current=distance(candidate.bounds);current<std::min(reach,candidate.item.reach)) {
                reach=current;
                item=&candidate;
            }
        }
        for (auto& candidate : level_.map->doors) {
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
            manualDoors_[level_.mapStateKey][door->id] = door->open;
            checkpoint();
            return true;
        }
        if (item) {
            if (inventory_.collect(items_,item->item,level_.id,item->id)) {
                inventoryNotice(translate("Picked up")+" · "+translate(items_.item(item->item.item).name));
                checkpoint();
                return true;
            }
            inventoryNotice(translate("No space for this item"));
            return false;
        }
        if (picked) { perform(*picked); return true; }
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
        if (!level_.map || items_.layout.empty() || novelBlocksGameplay() || combatHealth_<=0) return;
        if (ui_ && ui_->bounds("language-picker")) return;
        const auto draft=uiOverrides_.find(items_.layout);
        const auto layout=draft==uiOverrides_.end()?cn::uiDocument(items_.layout,cn::UiRole::Rpg)
            :cn::uiDocument(items_.layout,draft->second,cn::UiRole::Rpg);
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
            if (inventory_.slot(slot).count>0) inventorySelected_=slot;
        } else if (inventorySelected_==slot) inventorySelected_=-1;
        else if (inventory_.move(items_,inventorySelected_,slot)) {
            inventorySelected_=-1;
            checkpoint();
        } else inventoryNotice(translate("Item does not fit in this slot"));
    }

    void useInventoryItem(int slot) {
        const auto& stack=inventory_.slot(slot);
        if (stack.count==0 || combatHealth_<=0) return;
        const auto& item=items_.item(stack.item);
        if (item.effect==cn::ItemEffect::Heal) {
            if (combatHealth_>=maxHealth()) { inventoryNotice(translate("Max is at full health.")); return; }
            combatHealth_=std::min(maxHealth(),combatHealth_+item.hearts);
            if (combat_) combat_->heal(item.hearts);
        } else if (item.effect==cn::ItemEffect::Speed) {
            if (speedBoost_>0.f) { inventoryNotice(translate("Speed boost is already active")); return; }
            speedBoost_=item.seconds;
        } else return;
        inventoryNotice(translate("Used")+" · "+translate(item.name));
        inventory_.consume(slot);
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
        const auto& map=*level_.map;
        const auto player=level_.player;
        const auto facing=level_.facing;
        const auto add=[&](LightShape shape,SDL_FPoint center) {
            const auto radius=player_light_zones(shape).farRadius*map.tileWidth;
            lights.push_back({center,{player.x,player.y-map.playerFootprint.y/2.f},{radius,radius},
                              {1.f,.84f,.68f,.9f},1.5f,shape,facing});
        };
        if (inventory_.lightsOn()) for (auto index : {Inventory::head,Inventory::hand}) {
            const auto& slot=inventory_.slot(index);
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

    void handle(const SDL_Event& event) {
        if (event.type == SDL_EVENT_QUIT) { quit_ = true; return; }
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
        if (pauseMenuOpen_) {
            if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_ESCAPE)
                closePauseMenu();
            else handleUi(event);
            return;
        }
        if (inventoryOpen_) {
            if (event.type==SDL_EVENT_KEY_DOWN) inventoryKey(event.key.scancode,event.key.repeat);
            else handleUi(event);
            return;
        }
        if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode==SDL_SCANCODE_TAB &&
            level_.map && !items_.layout.empty() && !novelBlocksGameplay() && !hasModalInterface() &&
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
            else {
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
                else if (level_.map) {
                    const auto origin = cameraOrigin(level_);
                    worldPress_ = SDL_FPoint{position.x+origin.x,position.y+origin.y};
                }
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
                if (!element && worldPress && level_.map && (!novel || novel->mode==cn::NovelMode::Overlay)) {
                    const auto origin = cameraOrigin(level_);
                    const SDL_FPoint released{position.x+origin.x,position.y+origin.y};
                    interact({},&*worldPress,&released);
                }
            }
            return;
        }
        if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) return;
        const auto key = event.key.scancode;
        if (key == SDL_SCANCODE_ESCAPE) {
            if (const auto* novel=activeNovel(); novel && !textNovel_ && novel->script.value("closeOnEscape",false)) closeNovel();
            else if (level_.id == project_.startupScene()) quit_ = true;
            else if (!pauseLayout_.empty() && level_.map && !novelBlocksGameplay() && !hasModalInterface()) showPauseMenu();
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
        if (combat_ && !novelBlocksGameplay() && key==SDL_SCANCODE_SPACE) {
            strikeRequested_=true;
            return;
        }
        if (combat_ && combat_->lives()==0 && !novelBlocksGameplay() && key==SDL_SCANCODE_R) {
            combatHealth_=maxHealth();
            speedBoost_=0.f;
            const auto destinations=project_.data.value("combatRespawn",Json::array());
            for (const auto& destination : destinations) {
                if (!meets(destination)) continue;
                if (!level_.combatClearedFlag.empty()) gameVariables_.at("orbs")=0;
                open(destination.at("scene"),destination.value("spawn",std::string{}));
                return;
            }
            open(level_.id,{},true,level_.mapId);
            return;
        }
        if (level_.map && !items_.layout.empty() && !novelBlocksGameplay() && combatHealth_>0) {
            using cn::ItemEffect;
            if (key>=SDL_SCANCODE_1 && key<=SDL_SCANCODE_3) {
                std::optional<ItemEffect> light;
                if (key==SDL_SCANCODE_2) light=ItemEffect::Lamp;
                if (key==SDL_SCANCODE_3) light=ItemEffect::Flashlight;
                if (inventory_.selectLight(items_,light)) checkpoint();
                else inventoryNotice(translate("Could not change equipment."));
                return;
            }
            const std::string_view shortcut=SDL_GetScancodeName(key);
            if (!shortcut.empty()) for (int i=0;i<cn::Inventory::carried;++i) {
                const auto& item=inventory_.slot(i);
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
            interact();
        }
        if (key == SDL_SCANCODE_F && level_.map) {
            if (items_.layout.empty()) level_.map->lamp = !level_.map->lamp;
            else if (!novelBlocksGameplay()) {
                inventory_.toggleLights();
                checkpoint();
            }
        }
    }

    bool walk(float x, float y) const {
        return cn::canWalk(*level_.map, playerBody(x,y)) &&
            (!combat_ || combat_->playerCanMove(level_.player,{x,y}));
    }

    void update(float elapsed) {
        if (textNovel_ && !pauseMenuOpen_ && toastTimeout_>0.f) {
            if (novelVoice_ ? !novelVoice_->playing() : (toastTimeout_-=elapsed)<=0.f)
                nextLine();
        }
        if (inventoryOpen_ || hasModalInterface()) return;
        inventoryNoticeTime_=std::max(0.f,inventoryNoticeTime_-elapsed);
        if (!textNovel_ && toastTimeout_ > 0) { toastTimeout_ -= elapsed; if (toastTimeout_ <= 0) closeNovel(); }
        if (!level_.map) return;
        if (novelPausesWorld()) return;
        speedBoost_=std::max(0.f,speedBoost_-elapsed);
        if (combat_) {
            constexpr float tick=1.f/60.f;
            combatTime_+=elapsed;
            bool changed=false;
            while (combatTime_>=tick) {
                combatTime_-=tick;
                if (std::exchange(strikeRequested_,false)) combat_->strike(level_.player,level_.facing,1+int(playerUpgrade("heavyStrike")));
                changed|=combat_->step(tick,level_.player,gameVariables_);
            }
            combatHealth_=combat_->lives();
            if (!level_.combatClearedFlag.empty() && combat_->cleared() && !flag(level_.combatClearedFlag)) {
                gameVariables_.at(level_.combatClearedFlag)=true;
                if (level_.clearStars>0) gameVariables_.at("stars")=gameVariables_.at("stars").get<int>()+level_.clearStars;
                changed=true;
            }
            if (changed) checkpoint();
            if (combat_->lives()==0) { level_.walkTime=0; return; }
        }
        const bool* keys=SDL_GetKeyboardState(nullptr);
        const auto down=[&](SDL_Scancode key){ return previewHost_?previewHost_->held(key):keys[key]; };
        const float dx=static_cast<float>(down(SDL_SCANCODE_D) || down(SDL_SCANCODE_RIGHT)) -
                       static_cast<float>(down(SDL_SCANCODE_A) || down(SDL_SCANCODE_LEFT));
        const float dy=static_cast<float>(down(SDL_SCANCODE_S) || down(SDL_SCANCODE_DOWN)) -
                       static_cast<float>(down(SDL_SCANCODE_W) || down(SDL_SCANCODE_UP));
        const auto length = std::hypot(dx,dy);
        if (length == 0) { level_.walkTime = 0; return; }
        const auto distance=elapsed*level_.map->playerSpeed*(speedBoost_>0.f?1.25f:1.f)*(playerUpgrade("lightBoots")?1.1f:1.f);
        move(dx / length * distance, dy / length * distance, elapsed);
    }

    bool move(float dx, float dy, float elapsed) {
        if (!level_.map || level_.map->playerSpeed<=0.f || hasModalInterface() ||
            (textNovel_ && novelPausesWorld())) return false;
        level_.facing = {(dx > 0) - (dx < 0), (dy > 0) - (dy < 0)};
        const auto before = level_.player;
        const auto x = before.x + dx;
        const auto y = before.y + dy;
        if (walk(x,level_.player.y)) level_.player.x = x;
        if (walk(level_.player.x,y)) level_.player.y = y;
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

    void fill(SDL_FRect rect, SDL_Color color) {
        SDL_SetRenderDrawColor(renderer_.get(),color.r,color.g,color.b,color.a);
        SDL_RenderFillRect(renderer_.get(),&rect);
    }

    void text(const std::string& content, float x, float y, float width, bool centered=false, bool large=false) {
        cn::drawUiText(renderer_.get(),large?heading_.get():font_.get(),content,x,y,width,
                       centered?cn::TextAlignment::Center:cn::TextAlignment::Left);
    }

    std::string translate(const std::string& source) const { return strings_.value(source, source); }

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
        auto* texture = world_.image(renderer_.get(), project_.asset(asset));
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

    void draw() {
        SDL_SetRenderDrawColor(renderer_.get(),32,25,32,255);
        SDL_RenderClear(renderer_.get());
        if (background_ && background_->map) {
            const auto& preview = *background_;
            world_.draw(renderer_.get(), *preview.map, {cameraOrigin(preview), level_.width, level_.height, 1.f, level_.visibleLayers},
                        preview.player, preview.facing);
        }
        if (level_.map) {
            const auto& map = *level_.map;
            const auto origin=cameraOrigin(level_);
            actorSprites_.clear();
            if (combat_) combat_->submitSprites(actorSprites_);
            std::vector<std::string_view> picked;
            for (const auto& id : inventory_.pickups(level_.id)) picked.push_back(id);
            for (const auto& [id,condition] : level_.visibility) if (!meets(condition)) picked.push_back(id);
            std::ranges::sort(picked);
            world_.draw(renderer_.get(),map,{origin,level_.width,level_.height,1.f,level_.visibleLayers,{},picked},
                        level_.player,level_.facing,true,level_.walkTime,actorSprites_,playerLights());
            if (combat_) combat_->drawEffects(renderer_.get(),origin);
        }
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
        if (level_.map && !pauseMenuOpen_ && !inventoryOpen_ && !novelBlocksGameplay() && project_.data.value("interactionHints", false)) {
            std::string label;
            float best = std::numeric_limits<float>::max();
            for (const auto& candidate : level_.triggers) {
                if (candidate.onEnter || !available(candidate) || candidate.label.empty()) continue;
                const auto distance=distanceTo(candidate.bounds);
                if (distance<std::min(best,candidate.reach)) { label=candidate.label; best=distance; }
            }
            for (const auto& candidate : level_.pickups) {
                if (inventory_.picked(level_.id,candidate.id)) continue;
                const auto distance=distanceTo(candidate.bounds);
                if (distance<std::min(best,candidate.item.reach)) {
                    label=items_.item(candidate.item.item).name;
                    best=distance;
                }
            }
            if (!label.empty()) {
                const auto y = level_.height - 29.f;
                fill({12,y,level_.width-24.f,22}, {35,26,38,235});
                text("[E] " + translate(label), 20, y+3, level_.width-40.f);
            }
        }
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
                text(translate(line.value("speaker", std::string{})), left, box.y+6, box.w+box.x-left-9);
                text(translate(line.at("text")), left, box.y+28, box.w+box.x-left-9);
            } else if (!novel->ui) {
                const auto options = choices(*novel);
                for (std::size_t i = 0; i < options.size(); ++i) {
                    const auto rect = choiceBounds(*novel, i, options.size());
                    fill(rect, {62,47,49,255});
                    text(std::to_string(i+1) + ". " + translate(options[i]->at("text")), rect.x+6, rect.y+3, rect.w-12);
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
        if (!args.preview.empty()) {
            const auto snapshots=cn::readJson(args.preview / "scenes.json");
            for (const auto& [id,file] : snapshots.items()) {
                if (!project.data.at("scenes").contains(id) && !(id==cn::novelPreviewScene && id==args.scene && !args.novel.empty()))
                    throw std::runtime_error("Unknown preview scene: " + id);
                project.data["scenes"][id]=file;
            }
        }
        Game player(std::move(project),args,std::move(commands),std::move(setupUi));
        return player.run(args);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"C-Novels: %s\n",error.what());
        return 1;
    }
}
}
