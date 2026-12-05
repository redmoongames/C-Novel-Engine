#include "Player/Runtime.hpp"
#include "Core/Project.hpp"
#include "Core/Interface.hpp"
#include "World/Map2D.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace CNovels {
namespace {
using cn::Json;
using cn::Project;
namespace fs = std::filesystem;

struct InputArgs {
    fs::path project, font;
    std::string action, expectedScene, scene, language, spawn;
    fs::path screenshot, stateFile, saveFile;
    std::vector<std::string> interactions;
    std::vector<SDL_FPoint> movement;
    int frames = 0, advance = 0;
};

InputArgs options(int argc, char** argv) {
    InputArgs result;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (++i == argc) throw std::runtime_error(std::string(arg) + " requires a value");
        if (arg == "--project") result.project = argv[i];
        else if (arg == "--font") result.font = argv[i];
        else if (arg == "--frames") result.frames = std::stoi(argv[i]);
        else if (arg == "--activate") result.action = argv[i];
        else if (arg == "--interact") result.interactions.emplace_back(argv[i]);
        else if (arg == "--expect-scene") result.expectedScene = argv[i];
        else if (arg == "--scene") result.scene = argv[i];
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
    SDLSession() {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) throw std::runtime_error(SDL_GetError());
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
};

struct Novel {
    std::string id, mode;
    Json script;
    SDL_FRect box{};
};

std::vector<Element> rml(const fs::path& file) {
    std::vector<Element> result;
    for (auto& item : cn::interfaceElements(file)) {
        const auto& b=item.bounds;
        std::optional<SDL_Color> color;
        if (item.background) {
            const auto& rgb=*item.background;
            color=SDL_Color{rgb[0],rgb[1],rgb[2],rgb[3]};
        }
        result.push_back({std::move(item.id),std::move(item.tag),std::move(item.text),std::move(item.click),
                          std::move(item.hover),std::move(item.down),std::move(item.up),{b[0],b[1],b[2],b[3]},color});
    }
    return result;
}

SDL_FRect rectangle(const Json& item, float defaultWidth, float defaultHeight) {
    return {item.value("x",0.f),item.value("y",0.f),item.value("width",defaultWidth),item.value("height",defaultHeight)};
}

struct Level {
    std::string id;
    int width = 480, height = 270;
    SDL_FPoint player{64,64}, camera{240,135};
    SDL_Point facing{0,1};
    float walkTime = 0;
    bool follow = true;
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
    };
    Json variables = Json::object();
    std::vector<Trigger> triggers;
    std::vector<Element> elements;
    std::vector<Novel> novels;
    std::string autoplay, backgroundScene, backgroundSpawn;
};

Level load(const Project& project, const std::string& id) {
    Level level;
    level.id = id;
    const auto source = cn::readJson(project.scenePath(id));
    const auto game = cn::variableDefaults(project.data);
    level.variables = cn::variableDefaults(source);
    level.backgroundScene = source.value("backgroundScene", std::string{});
    level.backgroundSpawn = source.value("backgroundSpawn", std::string{});
    if (const auto* map = cn::findMap2D(source.at("objects"))) {
        level.map = cn::loadMap2D(project, *map);
        level.player = level.map->spawn;
        level.facing = level.map->playerFacing;
    }
    const auto gather = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes) {
            if (!node.value("enabled",true)) continue;
            const auto type = node.at("type").get<std::string>();
            const auto asset = node.value("asset",std::string{});
            if (type == "Camera") {
                level.width = node.value("width",480);
                level.height = node.value("height",270);
                if (level.width < 64 || level.height < 64 || level.width > 4096 || level.height > 4096)
                    throw std::runtime_error("Camera size is outside 64–4096 px");
                level.follow = node.value("follow", true);
                level.visibleLayers=cn::readLayerMask(node,"cullingMask");
                level.camera = {node.value("x", level.width / 2.f), node.value("y", level.height / 2.f)};
            } else if (type == "Interface" && !asset.empty()) {
                auto elements = rml(project.asset(asset));
                for (auto& element : elements) {
                    if (element.id == "game-title") element.text = project.name();
                    level.elements.push_back(std::move(element));
                }
            } else if (type == "VisualNovel" && !asset.empty()) {
                Novel novel{node.at("id"),node.value("mode",std::string("modal")),cn::readJson(project.asset(asset)),{14,168,452,89}};
                const auto layout = node.value("layout",std::string{});
                if (!layout.empty()) {
                    auto elements = rml(project.asset(layout));
                    if (!elements.empty()) novel.box = elements.front().bounds;
                }
                if (node.value("autoplay",false)) level.autoplay = novel.id;
                level.novels.push_back(std::move(novel));
            }
            if (type == "Trigger" || node.contains("on_interaction") || node.contains("on_enter")) {
                auto legacy = node.value("action", std::string{});
                const auto novel = node.value("novel", std::string{});
                if (legacy.empty() && !novel.empty()) legacy = "start_novel " + novel;
                const bool onEnter = node.contains("on_enter");
                const auto actions = onEnter
                    ? cn::readInteraction(Json{{"on_interaction", node.at("on_enter")}}, game, level.variables)
                    : cn::readInteraction(node, game, level.variables);
                if (!actions.empty() || !legacy.empty()) {
                    auto region = rectangle(node, 16, 16);
                    if (type == "Door2D" && level.map) region = cn::doorBounds(node, level.map->tileWidth, level.map->tileHeight);
                    std::optional<cn::VariableRef> require;
                    if (node.contains("require")) {
                        require = cn::readVariableRef(node.at("require"));
                        if (!cn::variable(*require, game, level.variables).is_boolean())
                            throw std::runtime_error("Trigger condition must reference a boolean variable");
                    }
                    level.triggers.push_back({node.at("id"), node.value("label", node.value("name", std::string{})), region, std::move(legacy), actions, onEnter,
                                              std::max(0.f, node.value("reach", 20.f)), std::move(require)});
                }
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    gather(gather,source.at("objects"));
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
        const auto missing = action.kind == Kind::LoadScene ? !project.data.at("scenes").contains(action.target)
                           : action.kind == Kind::StartNovel ? std::none_of(level.novels.begin(), level.novels.end(),
                               [&](const auto& novel) { return novel.id == action.target; })
                           : action.kind == Kind::ToggleLight ? !level.map || std::none_of(level.map->lights.begin(), level.map->lights.end(),
                               [&](const auto& light) { return light.id == action.target; })
                           : false;
        if (missing) throw std::runtime_error("Unknown interaction target " + action.target + " on " + trigger.id);
    }
    return level;
}

class Game {
public:
    Game(Project project, const InputArgs& options, Commands commands)
        : project_(std::move(project)), commands_(std::move(commands)), window_(nullptr,SDL_DestroyWindow), renderer_(nullptr,SDL_DestroyRenderer),
          font_(nullptr,TTF_CloseFont), heading_(nullptr,TTF_CloseFont) {
        const auto flags = SDL_WINDOW_RESIZABLE | (options.frames || !options.screenshot.empty() ? SDL_WINDOW_HIDDEN : 0);
        window_.reset(SDL_CreateWindow(project_.name().c_str(), 960, 540, flags));
        if (!window_) throw std::runtime_error(SDL_GetError());
        renderer_.reset(SDL_CreateRenderer(window_.get(), nullptr));
        if (!renderer_) throw std::runtime_error(SDL_GetError());
        SDL_SetRenderDrawBlendMode(renderer_.get(),SDL_BLENDMODE_BLEND);
        auto font = options.font.empty() ? project_.asset("Assets/Fonts/Montserrat-Regular.ttf") : options.font;
        font_.reset(TTF_OpenFont(font.string().c_str(),13));
        heading_.reset(TTF_OpenFont(font.string().c_str(),28));
        if (!font_ || !heading_) throw std::runtime_error(SDL_GetError());
        const auto language = options.language.empty() ? project_.data.value("language", std::string{}) : options.language;
        if (!language.empty()) {
            if (language.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") != std::string::npos)
                throw std::runtime_error("Invalid locale");
            const auto filename = project_.asset("Assets/Locales/" + language + ".json");
            if (fs::exists(filename)) strings_ = cn::readJson(filename);
        }
        saveFile_ = options.saveFile;
        if (saveFile_.empty() && !options.frames && options.screenshot.empty() &&
            project_.data.value("saveGame", false)) {
            const auto package = project_.data.at("packageName").get<std::string>();
            const std::unique_ptr<char, decltype(&SDL_free)> directory(SDL_GetPrefPath("C-Novels", package.c_str()), SDL_free);
            if (directory) saveFile_ = fs::path(directory.get()) / "save.json";
        }
        gameVariables_ = cn::variableDefaults(project_.data);
        open(options.scene.empty() ? project_.startupScene() : options.scene, options.spawn);
        if (!options.action.empty()) {
            const auto button = std::find_if(level_.elements.begin(),level_.elements.end(),
                                              [&](const auto& item){ return item.id == options.action; });
            if (button == level_.elements.end()) throw std::runtime_error("Button not found: " + options.action);
            action(button->click);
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
    }

    int run(const InputArgs& opts) {
        auto last = SDL_GetTicks();
        for (int frame = 0; !quit_; ++frame) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) handle(event);
            const auto now = SDL_GetTicks();
            update(std::clamp(static_cast<float>(now-last) / 1000.f,0.f,.04f));
            last = now;
            draw();
            if (!opts.screenshot.empty()) {
                std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
                    SDL_RenderReadPixels(renderer_.get(),nullptr),SDL_DestroySurface);
                if (!image || !SDL_SaveBMP(image.get(),opts.screenshot.string().c_str()))
                    throw std::runtime_error(SDL_GetError());
            }
            SDL_RenderPresent(renderer_.get());
            if (!opts.stateFile.empty() && (frame%15==0 || opts.frames || !opts.screenshot.empty())) {
                auto doors = Json::object();
                if (level_.map) for (const auto& door : level_.map->doors) doors[door.id] = door.open;
                cn::writeJson(opts.stateFile,{{"scene",level_.id},{"novel",novel_},{"frame",frame},
                    {"player",{level_.player.x,level_.player.y}},{"camera",{level_.width,level_.height}},
                    {"novelBlock",block_},{"novelLine",line_},
                    {"gameVariables",gameVariables_},{"sceneVariables",sceneVariables_.at(level_.id)},{"doors",doors}});
            }
            if (!opts.screenshot.empty() || (opts.frames && frame+1 >= opts.frames)) break;
            SDL_Delay(12);
        }
        if (quit_ || !opts.saveFile.empty()) checkpoint();
        if (!opts.expectedScene.empty() && level_.id != opts.expectedScene)
            throw std::runtime_error("Expected " + opts.expectedScene + ", reached " + level_.id);
        return 0;
    }

private:
    Project project_;
    Commands commands_;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_;
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_;
    std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)> font_, heading_;
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> sound_{nullptr, SDL_DestroyAudioStream};
    Level level_;
    std::optional<Level> background_;
    fs::path saveFile_;
    cn::MapRenderer world_;
    Json strings_ = Json::object(), gameVariables_ = Json::object();
    std::map<std::string,Json> sceneVariables_;
    std::map<std::string,std::map<std::string,bool>> manualDoors_;
    std::optional<SDL_FPoint> worldPress_;
    std::string novel_, block_, hover_, press_;
    float toastTimeout_ = 0;
    int line_ = 0, focus_ = -1;
    bool quit_ = false;

    void open(const std::string& id, const std::string& spawn = {}, bool save = true) {
        auto next = load(project_,id);
        if (!spawn.empty()) {
            if (!next.map || !next.map->spawns.contains(spawn))
                throw std::runtime_error("Unknown spawn " + spawn + " in " + id);
            next.player = next.map->spawns.at(spawn);
        }
        sceneVariables_.try_emplace(id, next.variables);
        level_ = std::move(next);
        background_.reset();
        if (!level_.backgroundScene.empty()) {
            background_ = load(project_, level_.backgroundScene);
            if (background_->map && !level_.backgroundSpawn.empty())
                background_->player = background_->map->spawns.at(level_.backgroundSpawn);
        }
        if (level_.map) {
            const auto saved = manualDoors_.find(id);
            if (saved != manualDoors_.end()) {
                for (auto& door : level_.map->doors) {
                    const auto found = saved->second.find(door.id);
                    if (!door.openWhen && found != saved->second.end()) door.open = found->second;
                }
            }
        }
        worldPress_.reset();
        syncWorld(true);
        toastTimeout_ = 0;
        hover_.clear();
        press_.clear();
        novel_.clear();
        block_.clear();
        focus_ = -1;
        if (!SDL_SetRenderLogicalPresentation(renderer_.get(),level_.width,level_.height,SDL_LOGICAL_PRESENTATION_INTEGER_SCALE))
            throw std::runtime_error(SDL_GetError());
        if (!level_.autoplay.empty()) showNovel(level_.autoplay);
        if (save) checkpoint();
    }

    void checkpoint() const {
        if (saveFile_.empty() || !level_.map) return;
        try {
            cn::writeJson(saveFile_, {{"scene",level_.id},{"player",{level_.player.x,level_.player.y}},
                {"game",gameVariables_},{"scenes",sceneVariables_},{"doors",manualDoors_}});
        } catch (const std::exception& error) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not save: %s", error.what());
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
            if (!load(project_, scene).map) return false;
            gameVariables_ = std::move(game);
            sceneVariables_ = std::move(scenes);
            manualDoors_ = std::move(doors);
            open(scene, {}, false);
            if (walk(point.x, point.y)) level_.player = point;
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

    const Json& story(const Novel& novel) const {
        return novel.script.contains("blocks") ? novel.script.at("blocks").at(block_) : novel.script;
    }

    bool flag(const std::string& name) const {
        return gameVariables_.value(name, false);
    }

    std::vector<const Json*> choices(const Novel& novel) const {
        const auto& current = story(novel);
        const auto optionsFrom = current.value("optionsFrom", std::string{});
        const auto& source = optionsFrom.empty() ? current : novel.script.at("blocks").at(optionsFrom);
        std::vector<const Json*> available;
        const auto options = source.find("options");
        if (options == source.end()) return available;
        for (const auto& option : *options) {
            const auto need = option.value("all", std::vector<std::string>{});
            const auto exclude = option.value("none", std::vector<std::string>{});
            const auto isSet = [&](const auto& name) { return flag(name); };
            if (std::all_of(need.begin(), need.end(), isSet) && std::none_of(exclude.begin(), exclude.end(), isSet))
                available.push_back(&option);
        }
        return available;
    }

    void playSound(const std::string& asset) {
        if (asset.empty() || !SDL_InitSubSystem(SDL_INIT_AUDIO)) return;
        SDL_AudioSpec format;
        Uint8* buffer = nullptr;
        Uint32 size = 0;
        if (!SDL_LoadWAV(project_.asset(asset).string().c_str(), &format, &buffer, &size)) return;
        sound_.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr));
        if (sound_) {
            SDL_PutAudioStreamData(sound_.get(), buffer, int(size));
            SDL_ResumeAudioStreamDevice(sound_.get());
        }
        SDL_free(buffer);
    }

    void openBlock(const Novel& novel, const std::string& block) {
        block_ = block;
        line_ = 0;
        const auto& current = story(novel);
        for (const auto& name : current.value("setFlags", std::vector<std::string>{})) gameVariables_.at(name) = true;
        for (const auto& name : current.value("clearFlags", std::vector<std::string>{})) gameVariables_.at(name) = false;
        syncWorld();
        checkpoint();
        playSound(current.value("sound", std::string{}));
    }

    void showNovel(const std::string& id) {
        novel_ = id;
        if (const auto* novel = activeNovel()) {
            openBlock(*novel, novel->script.value("entry", std::string{}));
            toastTimeout_ = novel->mode == "overlay" ? novel->script.value("seconds", 4.5f) : 0;
        } else novel_.clear();
    }

    bool choose(std::size_t index) {
        const auto* novel = activeNovel();
        if (!novel || line_ < int(story(*novel).at("lines").size())) return false;
        const auto options = choices(*novel);
        if (index >= options.size()) return false;
        const auto target = options[index]->at("next").get<std::string>();
        openBlock(*novel, target);
        return true;
    }

    void nextLine() {
        const auto* novel = activeNovel();
        if (!novel) return;
        const auto& current = story(*novel);
        if (line_ < int(current.at("lines").size())) ++line_;
        if (line_ < int(current.at("lines").size()) || !choices(*novel).empty()) return;
        const auto next = current.value("next", std::string{});
        const auto spawn = current.value("spawn", std::string{});
        novel_.clear();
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
            open(param);
        } else if (kind == "load_scene") open(param);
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
        const auto foot = level_.map->playerFootprint;
        return {x - foot.x / 2, y - foot.y * level_.map->playerFootAnchorY, foot.x, foot.y};
    }

    bool available(const Level::Trigger& trigger) const {
        return !trigger.require || cn::variable(*trigger.require, gameVariables_, sceneVariables_.at(level_.id)).get<bool>();
    }

    void syncWorld(bool entering = false) {
        if (!level_.map) return;
        const auto player = playerBody(level_.player.x, level_.player.y);
        const auto& local = sceneVariables_.at(level_.id);
        for (auto& entry : level_.map->conditionalObstacles)
            entry.active = cn::variable(entry.activeWhen, gameVariables_, local).get<bool>() == entry.activeWhenValue;
        for (auto& light : level_.map->lights)
            if (light.enabledWhen)
                light.enabled = cn::variable(*light.enabledWhen, gameVariables_, local).get<bool>() == light.enabledWhenValue;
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
            case Kind::LoadScene: open(entry.target, entry.spawn); break;
            case Kind::ToggleLight: action("toggle_light " + entry.target); break;
            }
        }
        syncWorld();
        checkpoint();
    }

    SDL_FPoint cameraOrigin(const Level& area) const {
        const auto& map = *area.map;
        const auto center = area.follow ? area.player : area.camera;
        return {
            cn::cameraOffset(center.x, area.width, map.columns * map.tileWidth),
            cn::cameraOffset(center.y, area.height, map.rows * map.tileHeight)};
    }

    bool interact(std::string_view target = {}, const SDL_FPoint* pressed = nullptr, const SDL_FPoint* released = nullptr) {
        if (!level_.map) return false;
        float reach = std::numeric_limits<float>::max();
        const Level::Trigger* picked = nullptr;
        cn::MapDoor* door = nullptr;
        const auto distance = [&](const SDL_FRect& bounds) {
            if (pressed && (!SDL_PointInRectFloat(pressed, &bounds) || !SDL_PointInRectFloat(released, &bounds))) return std::numeric_limits<float>::max();
            const auto x = std::clamp(level_.player.x, bounds.x, bounds.x + bounds.w);
            const auto y = std::clamp(level_.player.y, bounds.y, bounds.y + bounds.h);
            return std::hypot(level_.player.x - x, level_.player.y - y);
        };
        for (const auto& trigger : level_.triggers) {
            if ((!target.empty() && trigger.id != target) || trigger.onEnter || !available(trigger)) continue;
            if (const auto current = distance(trigger.bounds); current < std::min(reach, trigger.reach)) { reach = current; picked = &trigger; }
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
            manualDoors_[level_.id][door->id] = door->open;
            checkpoint();
            return true;
        }
        if (picked) { perform(*picked); return true; }
        return false;
    }

    bool visible(const Element& item) const {
        return item.id != "continue-game" || (!saveFile_.empty() && fs::is_regular_file(saveFile_));
    }

    const Element* hit(SDL_FPoint location) const {
        for (auto iter = level_.elements.rbegin(); iter != level_.elements.rend(); ++iter)
            if (iter->tag == "button" && visible(*iter) && SDL_PointInRectFloat(&location,&iter->bounds)) return &*iter;
        return nullptr;
    }

    void handle(const SDL_Event& event) {
        if (event.type == SDL_EVENT_QUIT) { quit_ = true; return; }
        if (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            SDL_FPoint position;
            bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
            SDL_RenderCoordinatesFromWindow(renderer_.get(),motion ? event.motion.x : event.button.x,
                                           motion ? event.motion.y : event.button.y,&position.x,&position.y);
            if (const auto* novel = activeNovel(); novel && novel->mode == "modal") {
                if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                    const auto options = choices(*novel);
                    if (line_ >= int(story(*novel).at("lines").size()) && !options.empty()) {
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
                if (!element && worldPress && level_.map && (!novel || novel->mode!="modal")) {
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
            if (level_.id == project_.startupScene()) quit_ = true;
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
        if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_SPACE) {
            if (const auto* novel = activeNovel(); novel && novel->mode == "modal") { if (!choose(0)) nextLine(); }
            else if (focus_ >= 0) action(level_.elements[focus_].click);
            else if (level_.id == project_.startupScene()) {
                const auto button = std::find_if(level_.elements.begin(),level_.elements.end(),[](auto& item){ return item.tag == "button"; });
                if (button != level_.elements.end()) action(button->click);
            }
        }
        if (key == SDL_SCANCODE_R && !activeNovel()) {
            for (const auto& novel : level_.novels) if (novel.mode == "overlay") { showNovel(novel.id); break; }
        }
        if (key == SDL_SCANCODE_E) {
            if (activeNovel()) { nextLine(); return; }
            interact();
        }
        if (key == SDL_SCANCODE_F && level_.map) level_.map->lamp = !level_.map->lamp;
    }

    bool walk(float x, float y) const {
        return cn::canWalk(*level_.map, playerBody(x, y));
    }

    void update(float elapsed) {
        if (toastTimeout_ > 0) { toastTimeout_ -= elapsed; if (toastTimeout_ <= 0) novel_.clear(); }
        if (!level_.map) return;
        if (const auto* novel = activeNovel(); novel && novel->mode == "modal") return;
        const bool* state = SDL_GetKeyboardState(nullptr);
        const float dx = static_cast<float>(state[SDL_SCANCODE_D] || state[SDL_SCANCODE_RIGHT]) -
                         static_cast<float>(state[SDL_SCANCODE_A] || state[SDL_SCANCODE_LEFT]);
        const float dy = static_cast<float>(state[SDL_SCANCODE_S] || state[SDL_SCANCODE_DOWN]) -
                         static_cast<float>(state[SDL_SCANCODE_W] || state[SDL_SCANCODE_UP]);
        const auto length = std::hypot(dx,dy);
        if (length == 0) { level_.walkTime = 0; return; }
        const auto distance = elapsed * level_.map->playerSpeed;
        move(dx / length * distance, dy / length * distance, elapsed);
    }

    bool move(float dx, float dy, float elapsed) {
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
        if (content.empty()) return;
        std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            TTF_RenderText_Blended_Wrapped(large?heading_.get():font_.get(),content.c_str(),content.size(),
                                           {244,231,211,255},static_cast<int>(std::max(1.f,width))),SDL_DestroySurface);
        if (!surface) return;
        std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture(
            SDL_CreateTextureFromSurface(renderer_.get(),surface.get()),SDL_DestroyTexture);
        if (!texture) return;
        SDL_FRect target{x+(centered?(width-surface->w)/2:0),y,static_cast<float>(surface->w),static_cast<float>(surface->h)};
        SDL_RenderTexture(renderer_.get(),texture.get(),nullptr,&target);
    }

    std::string translate(const std::string& source) const { return strings_.value(source, source); }

    SDL_FRect novelBox(const Novel& novel) const {
        auto box = novel.box;
        if (novel.mode == "modal") box.y += level_.height - 270.f;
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
            world_.draw(renderer_.get(), map, {cameraOrigin(level_), level_.width, level_.height, 1.f, level_.visibleLayers}, level_.player, level_.facing, true, level_.walkTime);
        }
        for (std::size_t i=0;i<level_.elements.size();++i) {
            const auto& item = level_.elements[i];
            if (item.tag == "img") {
                if (!item.text.empty()) picture(item.text, item.bounds);
                continue;
            }
            if (!visible(item)) continue;
            if (item.background) fill(item.bounds, *item.background);
            const bool button = item.tag == "button";
            if (button) {
                const auto color = press_ == item.id ? SDL_Color{157,103,64,255} :
                      (hover_ == item.id || focus_ == static_cast<int>(i) ? SDL_Color{106,75,58,255} : SDL_Color{62,47,49,255});
                fill(item.bounds,color);
            }
            auto label = item.text;
            if (item.id == "new-game") label = strings_.value("new_game",label);
            text(translate(label),item.bounds.x + (button?2:0),item.bounds.y + (button?5:0),item.bounds.w - (button?4:0),button || item.tag=="h1",item.tag=="h1");
        }
        if (level_.map && !activeNovel() && project_.data.value("interactionHints", false)) {
            const Level::Trigger* closest = nullptr;
            float best = std::numeric_limits<float>::max();
            for (const auto& candidate : level_.triggers) {
                if (candidate.onEnter || !available(candidate) || candidate.label.empty()) continue;
                const auto bounds = candidate.bounds;
                const auto x = std::clamp(level_.player.x, bounds.x, bounds.x + bounds.w);
                const auto y = std::clamp(level_.player.y, bounds.y, bounds.y + bounds.h);
                const auto distance = std::hypot(level_.player.x - x, level_.player.y - y);
                if (distance < std::min(best, candidate.reach)) { closest = &candidate; best = distance; }
            }
            if (closest) {
                const auto y = level_.height - 29.f;
                fill({12,y,level_.width-24.f,22}, {35,26,38,235});
                text("[E] " + translate(closest->label), 20, y+3, level_.width-40.f);
            }
        }
        if (const auto* novel = activeNovel()) {
            const auto& current = story(*novel);
            const auto& lines = current.at("lines");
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
                fill(box, {35,26,38,245});
                const auto portrait = line.value("portrait", std::string{});
                const auto left = box.x + (portrait.empty() ? 9.f : 74.f);
                if (!portrait.empty()) picture(portrait, {box.x+5,box.y+5,64,box.h-10}, true);
                text(translate(line.value("speaker", std::string{})), left, box.y+6, box.w+box.x-left-9);
                text(translate(line.at("text")), left, box.y+28, box.w+box.x-left-9);
            } else {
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

int Run(int argc, char** argv, Commands commands) {
    try {
        const auto args = options(argc,argv);
        SDLSession sdl;
        Game player(Project::open(args.project),args,std::move(commands));
        return player.run(args);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"C-Novels: %s\n",error.what());
        return 1;
    }
}
}
