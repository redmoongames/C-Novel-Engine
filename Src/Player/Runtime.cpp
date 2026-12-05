#include "Player/Runtime.hpp"
#include "Core/Project.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cmath>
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
    std::string action, expectedScene, scene, language;
    fs::path screenshot, stateFile;
    int frames = 0;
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
        else if (arg == "--expect-scene") result.expectedScene = argv[i];
        else if (arg == "--scene") result.scene = argv[i];
        else if (arg == "--state") result.stateFile = argv[i];
        else if (arg == "--shot") result.screenshot = argv[i];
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
};

struct Novel {
    std::string id, mode;
    Json script;
    SDL_FRect box{};
};

std::string attr(xmlNode* node, const char* name) {
    xmlChar* raw = xmlGetProp(node, BAD_CAST name);
    if (!raw) return {};
    std::string result(reinterpret_cast<const char*>(raw));
    xmlFree(raw);
    return result;
}

float coord(xmlNode* node, const char* name, float fallback) {
    const auto value = attr(node, name);
    return value.empty() ? fallback : std::stof(value);
}

std::vector<Element> rml(const fs::path& file) {
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> document(xmlReadFile(file.string().c_str(), nullptr, XML_PARSE_NONET), xmlFreeDoc);
    if (!document) throw std::runtime_error("Invalid RML: " + file.string());
    std::vector<Element> result;
    const auto collect = [&](const auto& visit, xmlNode* node) -> void {
        for (; node; node = node->next) {
            if (node->type != XML_ELEMENT_NODE) continue;
            const std::string tag(reinterpret_cast<const char*>(node->name));
            if (tag == "button" || tag == "h1" || tag == "p" || tag == "div") {
                Element element;
                element.tag = tag;
                element.id = attr(node, "id");
                element.click = attr(node, "onclick");
                element.hover = attr(node, "onmouseover");
                element.down = attr(node, "onmousedown");
                element.up = attr(node, "onmouseup");
                element.bounds = {coord(node,"x",0),coord(node,"y",0),coord(node,"width",160),coord(node,"height",24)};
                if (auto* content = xmlNodeGetContent(node)) {
                    element.text = reinterpret_cast<const char*>(content);
                    xmlFree(content);
                }
                result.push_back(std::move(element));
            }
            visit(visit, node->children);
        }
    };
    collect(collect, xmlDocGetRootElement(document.get()));
    return result;
}

SDL_FRect rectangle(const Json& item, float defaultWidth, float defaultHeight) {
    return {item.value("x",0.f),item.value("y",0.f),item.value("width",defaultWidth),item.value("height",defaultHeight)};
}

struct Level {
    std::string id;
    int width = 480, height = 270, tile = 16, columns = 0, rows = 0;
    SDL_Color floor{64,50,50,255};
    SDL_FPoint player{64,64};
    std::vector<SDL_FRect> walls, furniture, lights;
    std::vector<std::pair<SDL_FRect,std::string>> triggers;
    std::vector<Element> elements;
    std::vector<Novel> novels;
    std::string autoplay;
};

Level load(const Project& project, const std::string& id) {
    Level level;
    level.id = id;
    const auto source = cn::readJson(project.scenePath(id));
    const auto gather = [&](const auto& self, const Json& nodes) -> void {
        for (const auto& node : nodes) {
            if (!node.value("enabled",true)) continue;
            const auto type = node.at("type").get<std::string>();
            const auto asset = node.value("asset",std::string{});
            if (type == "Map2D" && !asset.empty()) {
                const auto map = cn::readJson(project.asset(asset));
                level.tile = map.at("tileSize");
                level.columns = map.at("width");
                level.rows = map.at("height");
                if (level.tile < 1 || level.tile > 128 || level.columns < 1 || level.rows < 1 ||
                    level.columns > 4096 || level.rows > 4096)
                    throw std::runtime_error("Invalid map dimensions");
                const auto color = map.value("floor",std::string("#403232"));
                if (color.size() == 7 && color[0] == '#') {
                    const auto hex = static_cast<unsigned>(std::stoul(color.substr(1), nullptr, 16));
                    level.floor = {static_cast<Uint8>(hex >> 16),static_cast<Uint8>(hex >> 8),static_cast<Uint8>(hex),255};
                }
                const auto scale = static_cast<float>(level.tile);
                const auto cells = cn::wallCells(map,node.value("wallCells",Json::object()));
                for (int y=0;y<level.rows;++y) for (int x=0;x<level.columns;) {
                    if (!cells[y*level.columns+x]) { ++x; continue; }
                    const auto first=x;
                    while (x<level.columns && cells[y*level.columns+x]) ++x;
                    level.walls.push_back({first*scale,y*scale,(x-first)*scale,scale});
                }
            } else if (type == "Camera") {
                level.width = node.value("width",480);
                level.height = node.value("height",270);
                if (level.width < 64 || level.height < 64 || level.width > 4096 || level.height > 4096)
                    throw std::runtime_error("Camera size is outside 64–4096 px");
            } else if (type == "Player") {
                level.player = {node.value("x",80.f),node.value("y",104.f)};
            } else if (type == "Furniture") {
                level.furniture.push_back(rectangle(node,32,16));
            } else if (type == "Light") {
                level.lights.push_back(rectangle(node,4,4));
            } else if (type == "Trigger") {
                level.triggers.emplace_back(rectangle(node,16,16),node.value("novel",std::string{}));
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
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    gather(gather,source.at("objects"));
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
        if (!options.language.empty()) {
            if (options.language.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") != std::string::npos)
                throw std::runtime_error("Invalid locale");
            const auto filename = project_.asset("Assets/Locales/" + options.language + ".json");
            if (fs::exists(filename)) strings_ = cn::readJson(filename);
        }
        open(options.scene.empty() ? project_.startupScene() : options.scene);
        if (!options.action.empty()) {
            const auto button = std::find_if(level_.elements.begin(),level_.elements.end(),
                                              [&](const auto& item){ return item.id == options.action; });
            if (button == level_.elements.end()) throw std::runtime_error("Button not found: " + options.action);
            action(button->click);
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
            if (!opts.stateFile.empty() && (frame%15==0 || opts.frames))
                cn::writeJson(opts.stateFile,{{"scene",level_.id},{"novel",novel_},{"frame",frame},
                    {"player",{level_.player.x,level_.player.y}},{"camera",{level_.width,level_.height}}});
            if (!opts.screenshot.empty() || (opts.frames && frame+1 >= opts.frames)) break;
            SDL_Delay(12);
        }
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
    Level level_;
    Json strings_ = Json::object();
    std::string novel_, hover_, press_;
    float toastTimeout_ = 0;
    int line_ = 0, focus_ = -1;
    bool quit_ = false;

    void open(const std::string& id) {
        auto next = load(project_,id);
        level_ = std::move(next);
        hover_.clear();
        press_.clear();
        novel_.clear();
        focus_ = -1;
        if (!SDL_SetRenderLogicalPresentation(renderer_.get(),level_.width,level_.height,SDL_LOGICAL_PRESENTATION_INTEGER_SCALE))
            throw std::runtime_error(SDL_GetError());
        if (!level_.autoplay.empty()) showNovel(level_.autoplay);
    }

    const Novel* activeNovel() const {
        const auto iter = std::find_if(level_.novels.begin(),level_.novels.end(),[&](const auto& item){ return item.id == novel_; });
        return iter == level_.novels.end() ? nullptr : &*iter;
    }

    void showNovel(const std::string& id) {
        novel_ = id;
        line_ = 0;
        if (const auto* novel = activeNovel()) toastTimeout_ = novel->mode == "overlay" ? 4.5f : 0;
        else novel_.clear();
    }

    void nextLine() {
        const auto* novel = activeNovel();
        if (!novel) return;
        if (++line_ < static_cast<int>(novel->script.at("lines").size())) return;
        auto next = novel->script.value("next",std::string{});
        novel_.clear();
        if (!next.empty()) open(next);
    }

    void action(std::string command) {
        if (command.empty()) return;
        const auto space = command.find(' ');
        const auto kind = command.substr(0,space);
        const auto param = space == std::string::npos ? std::string{} : command.substr(space+1);
        if (kind == "quit") quit_ = true;
        else if (kind == "new_game" || kind == "load_scene") open(param);
        else if (kind == "start_novel") showNovel(param);
        else if (kind == "command") {
            const auto arg = param.find(' ');
            const auto name = param.substr(0,arg);
            const auto found = commands_.find(name);
            if (found == commands_.end()) throw std::runtime_error("Unregistered C++ action " + name);
            const auto target = found->second(arg==std::string::npos?std::string_view{}:std::string_view(param).substr(arg+1));
            if (!target.empty()) open(target);
        } else throw std::runtime_error("Unknown UI action " + kind);
    }

    const Element* hit(SDL_FPoint location) const {
        for (auto iter = level_.elements.rbegin(); iter != level_.elements.rend(); ++iter)
            if (iter->tag == "button" && SDL_PointInRectFloat(&location,&iter->bounds)) return &*iter;
        return nullptr;
    }

    void handle(const SDL_Event& event) {
        if (event.type == SDL_EVENT_QUIT) { quit_ = true; return; }
        if (event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            SDL_FPoint position;
            bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
            SDL_RenderCoordinatesFromWindow(renderer_.get(),motion ? event.motion.x : event.button.x,
                                           motion ? event.motion.y : event.button.y,&position.x,&position.y);
            const auto* element = hit(position);
            const auto id = element ? element->id : std::string{};
            if (motion && id != hover_) { hover_ = id; if (element) action(element->hover); }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
                press_ = id;
                if (element) action(element->down);
            }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                const auto clicked = id == press_;
                const auto scene = level_.id;
                const auto click = element ? element->click : std::string{};
                press_.clear();
                if (element) action(element->up);
                if (clicked && scene == level_.id) action(click);
            }
            return;
        }
        if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) return;
        const auto key = event.key.scancode;
        if (key == SDL_SCANCODE_ESCAPE) { if (level_.id == project_.startupScene()) quit_ = true; else open(project_.startupScene()); return; }
        if (key == SDL_SCANCODE_TAB) {
            for (std::size_t n=0; n<level_.elements.size(); ++n) {
                focus_ = (focus_+1) % static_cast<int>(level_.elements.size());
                if (level_.elements[focus_].tag == "button") break;
            }
        }
        if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_SPACE) {
            if (const auto* novel = activeNovel(); novel && novel->mode == "modal") nextLine();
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
            for (const auto& [bounds,id] : level_.triggers) {
                SDL_FRect distance{bounds.x-20,bounds.y-20,bounds.w+40,bounds.h+40};
                if (SDL_PointInRectFloat(&level_.player,&distance)) { showNovel(id); break; }
            }
        }
    }

    bool walk(float x, float y) const {
        const SDL_FRect body{x-4,y-4,8,8};
        if (x < 4 || y < 4 || x+4 >= level_.columns*level_.tile || y+4 >= level_.rows*level_.tile) return false;
        for (const auto& bounds : level_.walls) if (SDL_HasRectIntersectionFloat(&body,&bounds)) return false;
        for (const auto& bounds : level_.furniture) if (SDL_HasRectIntersectionFloat(&body,&bounds)) return false;
        return true;
    }

    void update(float elapsed) {
        if (toastTimeout_ > 0) { toastTimeout_ -= elapsed; if (toastTimeout_ <= 0) novel_.clear(); }
        if (!level_.columns) return;
        if (const auto* novel = activeNovel(); novel && novel->mode == "modal") return;
        const bool* state = SDL_GetKeyboardState(nullptr);
        const float dx = static_cast<float>(state[SDL_SCANCODE_D] || state[SDL_SCANCODE_RIGHT]) -
                         static_cast<float>(state[SDL_SCANCODE_A] || state[SDL_SCANCODE_LEFT]);
        const float dy = static_cast<float>(state[SDL_SCANCODE_S] || state[SDL_SCANCODE_DOWN]) -
                         static_cast<float>(state[SDL_SCANCODE_W] || state[SDL_SCANCODE_UP]);
        const auto length = std::hypot(dx,dy);
        if (length == 0) return;
        const auto x = level_.player.x + dx / length * elapsed * 86;
        const auto y = level_.player.y + dy / length * elapsed * 86;
        if (walk(x,level_.player.y)) level_.player.x = x;
        if (walk(level_.player.x,y)) level_.player.y = y;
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

    void draw() {
        SDL_SetRenderDrawColor(renderer_.get(),32,25,32,255);
        SDL_RenderClear(renderer_.get());
        if (level_.columns) {
            const float ox = std::clamp(level_.player.x-level_.width/2.f,0.f,std::max(0.f,level_.columns*level_.tile-level_.width*1.f));
            const float oy = std::clamp(level_.player.y-level_.height/2.f,0.f,std::max(0.f,level_.rows*level_.tile-level_.height*1.f));
            const auto local = [ox,oy](SDL_FRect rect){rect.x-=ox;rect.y-=oy;return rect;};
            fill({-ox,-oy,static_cast<float>(level_.columns*level_.tile),static_cast<float>(level_.rows*level_.tile)},level_.floor);
            SDL_SetRenderDrawColor(renderer_.get(),122,100,100,75);
            for (int x=0;x<=level_.columns;++x) SDL_RenderLine(renderer_.get(),x*level_.tile-ox,0,x*level_.tile-ox,level_.height);
            for (int y=0;y<=level_.rows;++y) SDL_RenderLine(renderer_.get(),0,y*level_.tile-oy,level_.width,y*level_.tile-oy);
            for (const auto& wall : level_.walls) fill(local(wall),{86,80,105,255});
            for (const auto& item : level_.furniture) fill(local(item),{142,95,58,255});
            for (const auto& light : level_.lights) fill(local(light),{245,190,92,255});
            for (const auto& trigger : level_.triggers) fill(local(trigger.first),{117,100,73,255});
            fill({level_.player.x-4-ox,level_.player.y-8-oy,8,12},{111,199,177,255});
            fill({level_.player.x-3-ox,level_.player.y-11-oy,6,6},{253,213,167,255});
        }
        for (std::size_t i=0;i<level_.elements.size();++i) {
            const auto& item = level_.elements[i];
            const bool button = item.tag == "button";
            if (button) {
                const auto color = press_ == item.id ? SDL_Color{157,103,64,255} :
                      (hover_ == item.id || focus_ == static_cast<int>(i) ? SDL_Color{106,75,58,255} : SDL_Color{62,47,49,255});
                fill(item.bounds,color);
            }
            auto label = item.text;
            if (item.id == "new-game") label = strings_.value("new_game",label);
            text(label,item.bounds.x + (button?2:0),item.bounds.y + (button?5:0),item.bounds.w - (button?4:0),button || item.tag=="h1",item.tag=="h1");
        }
        if (const auto* novel = activeNovel(); novel && !novel->script.at("lines").empty()) {
            auto box = novel->box;
            if (novel->mode == "modal") box.y += level_.height-270;
            box.w = std::min(box.w,level_.width-box.x-10);
            fill(box,{35,26,38,245});
            const auto& line = novel->script.at("lines").at(line_);
            text(line.value("speaker",std::string{}),box.x+9,box.y+6,box.w-18);
            text(line.at("text"),box.x+9,box.y+28,box.w-18);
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
