#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Core/ItemContainers.hpp"
#include "Core/Production.hpp"
#include "Core/Construction.hpp"
#include "Core/GameClock.hpp"
#include "Core/Crafting.hpp"
#include "Core/QuestBook.hpp"
#include "Core/Project.hpp"
#include "Core/AssetPackage.hpp"
#include "Core/NovelView.hpp"
#include "Core/GameScreen.hpp"
#include "Core/SceneAsset.hpp"
#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"
#include "Core/Interface.hpp"
#include "Core/MapInstance.hpp"
#include "Core/Novel.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/Rooms.hpp"
#include "Core/SmartTile.hpp"
#include "Core/SpriteAnimation.hpp"
#include "Core/TileChunks.hpp"

#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cn {
namespace {
std::string nonce() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

std::string newPackageName(std::string_view title) {
    std::string package;
    for (const auto letter : title) {
        if (letter>='A' && letter<='Z') package+=static_cast<char>(letter-'A'+'a');
        else if ((letter>='a' && letter<='z') || (letter>='0' && letter<='9')) package+=letter;
        else if (!package.empty() && package.back()!='-') package+='-';
        if (package.size()>=48) break;
    }
    if (!package.empty() && package.back()=='-') package.pop_back();
    if (package.empty()) package="game";
    return package+"-"+nonce();
}

template <class NodeArray>
auto findIn(NodeArray& nodes, std::string_view id) -> decltype(&nodes.front()) {
    if (!nodes.is_array()) return nullptr;
    for (auto& node : nodes) {
        if (jsonStringEquals(node.at("id"),id)) return &node;
        if (node.contains("children"))
            if (auto* child = findIn(node.at("children"), id)) return child;
    }
    return nullptr;
}

void validateCanvasTarget(const Project& project,const Json& roots,const std::string& id,const GameScreen* screen) {
    const auto* target=findNode(roots,id);
    if (!target || sceneObjectType(*target)!="Interface" || target->contains("novelView") || !target->value("enabled",true))
        throw std::runtime_error("Unavailable scene Canvas "+id);
    const auto file=project.asset(target->at("asset"));
    if (file.extension()!=".ui" || uiDocument(file,UiRole::Rpg).version!=2)
        throw std::runtime_error("Expected a version 2 RPG Canvas: "+id);
    if (screen && !screen->containsCanvas(id)) throw std::runtime_error("Canvas is missing from Game Screen: "+id);
}

void validateNodes(const Project& project, const Json& nodes, std::map<std::string,std::string>& ids, const ObjectMetadata& metadata,
                   const ItemCatalog& items,const Json& game,const Json& scene,std::string_view sceneId,Json& issues,bool parentEnabled,
                   const GameScreen* screen,const Json* parent=nullptr,bool inMap=false,const Json* roots=nullptr) {
    if (!nodes.is_array()) throw std::runtime_error("objects must be an array");
    if (!roots) roots=&nodes;
    for (const auto& node : nodes) {
        const auto id = node.at("id").get<std::string>();
        const auto type = sceneObjectType(node);
        const auto displayType=type=="Interface"?"Canvas":type;
        if (id.empty()) throw std::runtime_error("Empty object ID on "+displayType);
        const auto [used,added]=ids.emplace(id,displayType);
        if (!added) throw std::runtime_error("Duplicate object ID: "+id+" ("+used->second+" and "+displayType+")");
        if (node.contains("enabled") && !node.at("enabled").is_boolean()) throw std::runtime_error("Invalid enabled field: " + id);
        if (const auto bounds=node.find("colliderBounds");bounds!=node.end()) {
            if (!bounds->is_array() || bounds->size()!=4 || std::ranges::any_of(*bounds,[](const Json& value){
                return !value.is_number() || !std::isfinite(value.get<float>());
            }) || bounds->at(2)<=0 || bounds->at(3)<=0)
                throw std::runtime_error(id+" colliderBounds requires [x, y, width, height] with positive size");
        }
        if (type=="TopDownMechanic") {
            if (parent) throw std::runtime_error(id+" requires a scene root");
            if (node.contains("tileSize")) readTileSize(node.at("tileSize"));
            const auto& children=node.at("children");
            if (!children.is_array() || std::ranges::count_if(children,[](const Json& child){
                    return sceneObjectType(child)=="Map2D";
                })>1) throw std::runtime_error(id+" can contain at most one Map 2D");
            if (const auto camera=node.find("mainCamera");camera!=node.end() &&
                (!camera->is_string() || (*camera!="" && !mechanicMainCamera(*roots,node))))
                throw std::runtime_error(id+" has an invalid Main Camera reference: "+camera->dump());
        }
        if (type=="Map2D" && node.contains("mapSize")) readMapGridSize(node.at("mapSize"));
        if (type=="Map2D" && node.contains("tileSize")) readTileSize(node.at("tileSize"));
        if (type=="Map2D" && node.contains("spawnPoints")) validateMapSpawnPoints(node.at("spawnPoints"));
        if (node.contains("chunkLayers")) {
            if (type!="Map2D") throw std::runtime_error(id+" needs a Map 2D for streamed tile layers");
            const auto& source=mapTileSource(node);
            if (source.contains("roomLayout")) throw std::runtime_error(id+" needs a tile map for streamed art");
            const auto grid=node.contains("mapSize")?readMapGridSize(node.at("mapSize")):
                source.contains("tileGrid")?readMapGridSize(source.at("tileGrid")):
                readMapGridSize(readJson(project.asset(source.at("asset"))));
            for (const auto& layer:readTileChunkLayers(project,node))
                for (const auto& [cell,path]:layer.paths) {
                    if (cell.first*layer.size>=grid.columns || cell.second*layer.size>=grid.rows)
                        throw std::runtime_error("Tile chunk is outside the map: "+path.filename().string());
                    readTileChunk(path,layer.size);
                }
        }
        if (node.contains("portable")) {
            if (!inMap) throw std::runtime_error(id+" needs a map for its portable prop");
            readPortableProp(node);
        }
        if (node.contains("routine")) {
            if (!inMap) throw std::runtime_error(id+" needs a map for its NPC routine");
            const auto routine=readNpcRoutine(node);
            const GameClock clock(project.data);
            for (const auto& destination:routine.schedule)
                if (!destination.phase.empty() && !clock.hasPhase(destination.phase))
                    throw std::runtime_error(id+" references unknown clock phase "+destination.phase);
        }
        const auto tag=objectTag(node);
        if (std::find(metadata.tags.begin(),metadata.tags.end(),tag)==metadata.tags.end())
            throw std::runtime_error(id+" references unknown tag "+tag);
        if (metadata.layers[objectLayer(node)].empty())
            throw std::runtime_error(id+" references an unnamed layer");
        for (const auto* key:{"camera","player","mapItems","movement","followObject"})
            if (node.contains(key) && !node.at(key).is_object())
                throw std::runtime_error(id+" has an invalid component: "+key);
        if (hasCameraComponent(node)) readLayerMask(componentSettings(node,"camera"),"cullingMask");
        readCrtScanlines(node);
        if (node.contains("followObject")) {
            const auto& follow=node.at("followObject");
            if (!hasCameraComponent(node) || (follow.contains("target") && !follow.at("target").is_string()) ||
                (follow.contains("enabled") && !follow.at("enabled").is_boolean()))
                throw std::runtime_error(id+" has invalid Follow Object settings");
        }
        if (node.contains("movement")) {
            const auto& movement=node.at("movement");
            const auto speed=movement.value("speed",86.);
            if (!(speed>=1. && speed<=500.) || (movement.contains("enabled") && !movement.at("enabled").is_boolean()))
                throw std::runtime_error(id+" has invalid Movement settings");
        }
        if (type=="Interface" && node.contains("canvas")) {
            const auto& canvas=node.at("canvas");
            const auto input=canvas.value("input",std::string{});
            const auto asset=node.value("asset",std::string{});
            if ((canvas.contains("order") && !canvas.at("order").is_number_integer()) ||
                (canvas.contains("focus") && !canvas.at("focus").is_string()) ||
                (canvas.contains("openOnStart") && !canvas.at("openOnStart").is_boolean()) ||
                (!input.empty() && input!="modal" && input!="overlay"))
                throw std::runtime_error(id+" has invalid Canvas settings");
            const auto file=project.asset(asset);
            if (file.extension()!=".ui")
                throw std::runtime_error(id+" requires a version 2 .ui asset for Canvas settings");
            auto document=uiDocument(file);
            if (document.version!=2) throw std::runtime_error(id+" requires a version 2 .ui asset for Canvas settings");
            applyCanvasSettings(document,canvas);
        }
        if (node.contains("novelView")) {
            readNovelView(project,node);
            textNovelView(project.asset(node.at("asset")));
        }
        bool textNovel=false;
        if (type=="VisualNovel") {
            if (node.value("packageComponent",std::string{})==visualNovelPackage.component)
                requireAssetComponent(project,visualNovelPackage);
            const auto mode=novelMode(node.value("mode",std::string{"modal"}));
            const auto asset=node.value("asset",std::string{});
            if (!asset.empty()) {
                const auto file=project.asset(asset);
                const auto source=readText(file);
                textNovel=isTextNovel(source);
                if (textNovel) {
                    try {
                        const auto program=compileProjectNovel(source,file,project.data);
                        validateNovel(program,project,mode,game,scene,node.value("entry",std::string{}));
                        validateNovelTranslations(program,project,id);
                        for (const auto& instruction:program.instructions) {
                            if (instruction.kind!=NovelInstruction::Kind::CanvasAction) continue;
                            try { validateCanvasTarget(project,*roots,instruction.text,screen); }
                            catch (const std::exception& error) { throw NovelSourceError(file,instruction.line,error.what()); }
                        }
                    } catch (const NovelSourceError& error) {
                        issues.push_back({{"code","novel.invalid"},{"severity","error"},
                                          {"path",error.file.lexically_relative(project.root()).generic_string()},
                                          {"line",error.line},{"scene",sceneId},{"object",id},{"message",error.detail}});
                    }
                }
            }
            if (const auto* canvas=novelViewCanvas(*roots,node)) {
                if (!textNovel) throw std::runtime_error(id+" requires a text novel to use a scene Canvas");
                textNovelView(project.asset(canvas->at("asset")));
            }
        }
        for (const auto key : {"asset", "layout", "style"}) {
            if (!node.contains(key)) continue;
            const auto file = node.at(key).get<std::string>();
            if (file.empty()) continue;
            const auto path=project.asset(file);
            if (!fs::is_regular_file(path)) throw std::runtime_error(id + " references missing " + file);
            if (textNovel && std::string_view(key)=="layout") textNovelView(path);
            else if (path.extension()==".ui") {
                if (type=="Interface" && std::string_view(key)=="asset") {
                    if (uiDocument(path).version==1) interfaceElements(path,UiRole::Rpg);
                }
                else if (type=="VisualNovel" && std::string_view(key)=="layout")
                    interfaceElements(path,novelUiRole(node.value("mode",std::string{"modal"})));
            }
        }
        if (type=="TileMap2D" && !isTileLayerObject(node) &&
            (!parent || sceneObjectType(*parent)!="Map2D" || node.value("asset",std::string{}).empty()))
            throw std::runtime_error(id+" requires a Map2D parent");
        if (node.contains("tileLayer")) {
            if (!isTileLayerObject(node) || !inMap) throw std::runtime_error(id+" requires an Object inside Map2D");
            tileLayerOrder(node.at("tileLayer"));
            std::set<std::pair<int,int>> cells;
            for (const auto& child:node.value("children",Json::array())) {
                if (!isTileObject(child)) continue;
                const auto& tile=child.at("tile");
                if (!tile.at("x").is_number_integer() || !tile.at("y").is_number_integer() ||
                    tile.at("x")<0 || tile.at("x")>4095 || tile.at("y")<0 || tile.at("y")>4095 ||
                    !cells.emplace(tile.at("x").get<int>(),tile.at("y").get<int>()).second)
                    throw std::runtime_error(id+" has invalid or duplicate tile coordinates");
                readTileGid(tile.at("gid"),true);
            }
        }
        if (isTileObject(node) && (!parent || !isTileLayerObject(*parent) || node.contains("tileLayer")))
            throw std::runtime_error(id+" requires a parent with a Tile Map 2D component");
        if (node.contains("smartTile")) {
            if (!isTileObject(node)) throw std::runtime_error(id+" requires a Tile 2D component");
            readSmartTile(node.at("smartTile"));
        }
        if ((type=="Map2D" || type=="TileMap2D") && node.contains("roomLayout")) {
            const auto kit=readRoomKit(project,node.at("asset"));
            auto layout=node.at("roomLayout");
            if (parent && sceneObjectType(*parent)=="TopDownMechanic" && parent->contains("tileSize"))
                layout["cellSize"]=parent->at("tileSize");
            else if (type=="Map2D" && node.contains("tileSize")) layout["cellSize"]=node.at("tileSize");
            const auto plan=readRoomPlan(layout);
            const auto& sizes=kit.data.at("cellSizes");
            if (std::find(sizes.begin(),sizes.end(),plan.cellSize)==sizes.end())
                throw std::runtime_error(id+" requires a compatible room kit grid");
            if (std::ranges::none_of(plan.floor,[](const auto& cell){return !cell.empty();}))
                throw std::runtime_error(id+" requires at least one floor cell");
            const auto conflicts=roomConflicts(plan);
            if (!conflicts.empty()) {
                const auto cell=conflicts.front().lower;
                throw std::runtime_error(id+" has a room wall clearance conflict at "+roomKey(cell)+
                    " (requires "+std::to_string(plan.requiredClearance())+" empty cells)");
            }
        }
        if (node.at("type")=="Object" && node.contains("sprite")) {
            const auto& sprite=node.at("sprite");
            if (spriteAnchorAtPosition(sprite) && (type=="Player" || node.contains("health")))
                throw std::runtime_error(id+" sprite anchor mode is for map objects");
            const auto file=sprite.value("asset",std::string{});
            if (!file.empty() && !fs::is_regular_file(project.asset(file)))
                throw std::runtime_error(id + " references missing Sprite asset");
        }
        if (node.contains("wall")) readWallComponent(node);
        if (node.contains("animation")) readSpriteAnimation(project,node);
        validateCombatComponents(project,node);
        if (node.contains("itemPickup")) readItemPickup(node,items);
        if (!inMap && (node.contains("itemWorld") || node.contains("inventoryMagnet") || node.contains("carry") ||
                       node.contains("resourceNode") || node.contains("craftStation") || node.contains("buildZone") || node.contains("buildDesk")))
            throw std::runtime_error(id+" requires a map for its world gameplay component");
        if (node.contains("spawner")) {
            const auto prefab=node.at("spawner").value("asset",std::string{});
            if (!prefab.empty()) combatPrefab(project,prefab);
        }
        const bool enabled = parentEnabled && node.value("enabled", true);
        const auto validateActions=[&](const Json& object) {
            for (const auto* field : {"on_interaction", "on_enter"})
                if (object.contains(field))
                    for (const auto& action : readInteraction(project,object,game,scene,field)) {
                        using Kind=InteractionAction::Kind;
                        if (action.kind==Kind::ScriptEvent) {
                            const auto* target=findNode(*roots,action.target);
                            if (!target || !target->contains("script") ||
                                scriptMode(target->at("script"))!=ScriptMode::Gameplay ||
                                !target->at("script").value("enabled",true) ||
                                target->at("script").value("asset",std::string{}).empty())
                                throw std::runtime_error(id+" references unavailable gameplay script "+action.target);
                        }
                        if (action.kind==Kind::OpenUi || action.kind==Kind::CloseUi || action.kind==Kind::ToggleUi)
                            validateCanvasTarget(project,*roots,action.target,screen);
                        if (action.kind==Kind::SetState) {
                            const auto* target=findNode(*roots,action.target);
                            if (!target || !target->contains("states"))
                                throw std::runtime_error(id+" references unavailable stateful object "+action.target);
                            applyObjectState(*target,action.value.get_ref<const std::string&>());
                        }
                        if (action.kind==Kind::PlayAnimation) {
                            const auto* target=action.target==id?&object:findNode(*roots,action.target);
                            const auto contains=[&](const Json& candidate) {
                                return candidate.contains("animation") && candidate.at("animation").is_object() &&
                                    candidate.at("animation").at("clips").contains(action.value.get_ref<const std::string&>());
                            };
                            if (!target || (!contains(*target) && std::ranges::none_of(
                                target->value("states",Json::array()),contains)))
                                throw std::runtime_error(id+" references unavailable animation on "+action.target);
                        }
                        if (action.kind==Kind::SetTime) {
                            GameClock clock(project.data);
                            if (!clock.setTime(action.value.at(0),action.value.at(1)))
                                throw std::runtime_error(id+" references time outside the configured game clock");
                        }
                        if (action.kind!=InteractionAction::Kind::LoadScene || action.map.empty()) continue;
                        const auto target=project.readScene(action.target);
                        if (!findSceneMap(target.at("objects"),action.map))
                            throw std::runtime_error(id+" references unavailable map "+action.map+" in "+action.target);
                    }
        };
        if (enabled) {
            if ((node.contains("on_interaction") || node.contains("on_enter") || type=="Trigger") && node.contains("when"))
                validateInteractionConditions(node.at("when"));
            validateActions(node);
        }
        if (node.contains("states")) {
            readInitialObjectState(node,&game,&scene);
            for (const auto& state:node.at("states")) {
                const auto active=applyObjectState(node,state.at("id").get_ref<const std::string&>());
                if (const auto sprite=active.find("sprite");sprite!=active.end()) {
                    for (const auto* field:{"asset","overlayAsset"}) {
                        const auto asset=sprite->value(field,std::string{});
                        if (!asset.empty() && !fs::is_regular_file(project.asset(asset)))
                            throw std::runtime_error(id+" state references missing Sprite asset "+asset);
                    }
                }
                if (const auto audio=readAudioSource(active);audio && !audio->asset.empty() &&
                    !fs::is_regular_file(project.asset(audio->asset)))
                    throw std::runtime_error(id+" state references missing Audio Source asset "+audio->asset);
                if (active.contains("animation")) readSpriteAnimation(project,active);
                if (enabled) validateActions(active);
            }
        }
        const bool childrenInMap=type=="Map2D" || type=="TopDownMechanic" || (inMap && type!="Interface");
        if (node.contains("children")) validateNodes(project,node.at("children"),ids,metadata,items,game,scene,
                                                     sceneId,issues,enabled,screen,&node,childrenInMap,roots);
    }
}
}

std::optional<float> parseDecimalFloat(std::string_view text) {
    if (text.empty() || text.front()=='+') return std::nullopt;
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    float value=0.f;
    if (!(input>>std::noskipws>>value) || !input.eof() || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::string readText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + path.string());
    std::ostringstream data;
    data << input.rdbuf();
    if (input.bad()) throw std::runtime_error("Cannot read " + path.string());
    return data.str();
}

Json readJson(const fs::path& path) {
    return Json::parse(readText(path));
}

namespace {

void syncFile(const fs::path& path,bool directory=false) {
#ifdef _WIN32
    const auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),path.string());
    const auto error=FlushFileBuffers(handle)?0:static_cast<int>(GetLastError());
    CloseHandle(handle);
    if (error) throw std::system_error(error,std::system_category(),path.string());
#else
    const int fd=::open(path.c_str(),O_CLOEXEC|(directory?O_RDONLY|O_DIRECTORY:O_WRONLY));
    if (fd<0) throw std::system_error(errno,std::generic_category(),path.string());
    int result;
    do { result=::fsync(fd); } while (result<0 && errno==EINTR);
    const auto error=errno;
    ::close(fd);
    if (result<0) throw std::system_error(error,std::generic_category(),path.string());
#endif
}

void writeAtomicText(const fs::path& path,std::string_view text,bool durable) {
    const auto parent=path.parent_path();
#ifndef _WIN32
    auto existing=parent;
    if (durable) while (!fs::exists(existing)) existing=existing.parent_path();
#endif
    fs::create_directories(parent);
    auto temp=path;
    temp+=".tmp-"+nonce();
    try {
        std::ofstream output(temp, std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(text.data(),static_cast<std::streamsize>(text.size()));
        output.close();
        if (durable) syncFile(temp);
#ifdef _WIN32
        for (int attempt=0;!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);++attempt) {
            const auto code=GetLastError();
            if (attempt==20 || (code!=ERROR_SHARING_VIOLATION && code!=ERROR_ACCESS_DENIED && code!=ERROR_LOCK_VIOLATION))
                throw std::system_error(static_cast<int>(code),std::system_category(),path.string());
            // A reader may still hold the previous file open during atomic publication.
            Sleep(10);
        }
#else
        fs::rename(temp, path);
        if (durable) {
            for (auto directory=parent;directory!=existing;directory=directory.parent_path()) syncFile(directory,true);
            syncFile(existing,true);
        }
#endif
    } catch (...) {
        std::error_code error;
        fs::remove(temp, error);
        throw;
    }
}

}

void writeText(const fs::path& path,std::string_view text) { writeAtomicText(path,text,false); }

void writeDurableText(const fs::path& path,std::string_view text) { writeAtomicText(fs::absolute(path),text,true); }

void writeJson(const fs::path& path, const Json& value) { writeText(path,value.dump(2)+'\n'); }

bool containsPath(const fs::path& base, const fs::path& candidate) {
    const auto relative = fs::weakly_canonical(candidate).lexically_relative(fs::weakly_canonical(base));
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

Json* findNode(Json& nodes, std::string_view id) { return findIn(nodes, id); }
const Json* findNode(const Json& nodes, std::string_view id) { return findIn(nodes, id); }

WallComponent readWallComponent(const Json& object) {
    const auto& wall=object.at("wall");
    const auto rows=[&](const char* key,int fallback,int minimum) {
        const auto value=wall.value(key,Json(fallback));
        if (!value.is_number_integer() || value<minimum || value>4096)
            throw std::runtime_error(std::string("Wall has invalid ")+key);
        return value.get<int>();
    };
    if (object.value("type","")!="Object" || !wall.is_object())
        throw std::runtime_error("Wall requires an Object component");
    return {rows("columns",1,1),rows("faceRows",1,0),rows("capRows",0,0)};
}

bool sceneRoot(const Json& node) {
    const auto type=node.value("type",std::string{});
    return type=="Map2D" || type=="Interface" || type=="TopDownMechanic";
}

const Json* novelViewCanvas(const Json& objects,const Json& novel) {
    const auto id=novel.value("viewCanvas",std::string{});
    if (id.empty()) return nullptr;
    const auto at=std::ranges::find_if(objects,[&](const Json& node){ return node.at("id")==id; });
    if (at==objects.end() || sceneObjectType(*at)!="Interface" || at->value("asset",std::string{}).empty())
        throw std::runtime_error("Novel View must reference a Canvas in the scene: "+id);
    return &*at;
}

const Json* mechanicMember(const Json& mechanic,std::string_view type) {
    const auto children=mechanic.find("children");
    if (children==mechanic.end() || !children->is_array()) return nullptr;
    for (const auto& child:*children)
        if (sceneObjectType(child)==type || (type=="MapItems" && child.contains("mapItems"))) return &child;
    if (type=="MapItems")
        for (const auto& child:*children)
            if (const auto* member=mechanicMember(child,type)) return member;
    return nullptr;
}

bool hasCameraComponent(const Json& node) {
    return node.value("type","")=="Camera" || (node.contains("camera") && node.at("camera").is_object());
}

std::optional<CrtScanlines> readCrtScanlines(const Json& node) {
    const auto settings=node.find("crtScanlines");
    if (settings==node.end()) return std::nullopt;
    const auto prefix=node.at("id").get<std::string>()+" CRT Scanlines ";
    if (!hasCameraComponent(node)) throw std::runtime_error(prefix+"requires a Camera");
    if (!settings->is_object() || (settings->contains("enabled") && !settings->at("enabled").is_boolean()))
        throw std::runtime_error(prefix+"has invalid settings");
    const auto number=[&](const char* field,double fallback,double minimum,double maximum) {
        const auto value=settings->find(field);
        if (value==settings->end()) return fallback;
        if (value->is_number()) {
            const auto v=value->get<double>();
            if (v>=minimum && v<=maximum) return v;
        }
        throw std::runtime_error(prefix+"has an invalid "+field);
    };
    CrtScanlines scanlines;
    scanlines.enabled=settings->value("enabled",scanlines.enabled);
    scanlines.pitch=number("pitch",scanlines.pitch,2.,80.);
    scanlines.thickness=std::min(number("thickness",scanlines.thickness,.5,80.),scanlines.pitch);
    scanlines.opacity=number("opacity",scanlines.opacity,0.,100.);
    scanlines.softness=std::min(number("softness",scanlines.softness,0.,40.),scanlines.thickness/2.);
    scanlines.offset=std::min(number("offset",scanlines.offset,0.,79.5),scanlines.pitch-.5);
    return scanlines;
}

const Json& componentSettings(const Json& node,std::string_view component) {
    const auto found=node.find(component);
    return found!=node.end() && found->is_object()?*found:node;
}

bool hasCameraTargetPosition(const Json& node) {
    return sceneObjectType(node)=="Player" || isTileObject(node) ||
        (node.contains("x") && node.at("x").is_number() && node.contains("y") && node.at("y").is_number());
}

bool canFollowObject(const Json& nodes,const Json& camera,const Json& target) {
    const auto& cameraId=camera.at("id").get_ref<const std::string&>();
    const auto& targetId=target.at("id").get_ref<const std::string&>();
    if (cameraId==targetId || !hasCameraTargetPosition(target)) return false;
    const auto* mechanic=topDownMechanic(nodes,cameraId);
    if (mechanic!=topDownMechanic(nodes,targetId)) return false;
    if (mechanic) return true;
    const auto* owner=sceneOwner(nodes,cameraId);
    return !owner || owner==sceneOwner(nodes,targetId);
}

bool cameraFollowsLegacyPlayer(const Json& camera) {
    return !camera.contains("followObject") &&
        componentSettings(camera,"camera").value("follow",camera.value("type","")=="Camera");
}

const Json* cameraFollowTarget(const Json& nodes,const Json& camera) {
    const auto it=camera.find("followObject");
    if (it==camera.end() || !it->is_object() || !it->value("enabled",true)) return nullptr;
    const auto id=it->value("target",std::string{});
    if (id.empty()) return nullptr;
    const auto find=[&](auto& self,const Json& objects)->const Json* {
        for (const auto& object:objects) {
            if (!object.value("enabled",true)) continue;
            if (object.at("id")==id) return &object;
            if (object.contains("children"))
                if (const auto* target=self(self,object.at("children"))) return target;
        }
        return nullptr;
    };
    const auto* target=find(find,nodes);
    return target && canFollowObject(nodes,camera,*target)?target:nullptr;
}

const Json* mechanicMainCamera(const Json& mechanic,bool activeOnly) {
    if (!mechanic.contains("children") || (activeOnly && !mechanic.value("enabled",true))) return nullptr;
    const auto& children=mechanic.at("children");
    const auto configured=mechanic.find("mainCamera");
    if (configured!=mechanic.end() && (!configured->is_string() || *configured=="")) return nullptr;
    const auto match=[&](const Json& node){
        return hasCameraComponent(node) && (configured==mechanic.end() || node.at("id")==*configured);
    };
    if (configured==mechanic.end())
        for (const auto& child:children)
            if (match(child) && (!activeOnly || child.value("enabled",true))) return &child;
    const auto find=[&](auto& self,const Json& nodes)->const Json* {
        for (const auto& node:nodes) {
            if (activeOnly && !node.value("enabled",true)) continue;
            if (match(node)) return &node;
            if (node.contains("children"))
                if (const auto* camera=self(self,node.at("children"))) return camera;
        }
        return nullptr;
    };
    return find(find,children);
}

namespace {
const Json* sceneLevelCamera(const Json& nodes,const Json& id,bool activeOnly) {
    for (const auto& node:nodes) {
        if (sceneRoot(node) || (activeOnly && !node.value("enabled",true))) continue;
        if (node.at("id")==id && hasCameraComponent(node)) return &node;
        if (sceneObjectType(node)=="Group" && node.contains("children"))
            if (const auto* camera=sceneLevelCamera(node.at("children"),id,activeOnly)) return camera;
    }
    return nullptr;
}
}

const Json* mechanicMainCamera(const Json& nodes,const Json& mechanic,bool activeOnly) {
    if (activeOnly && !mechanic.value("enabled",true)) return nullptr;
    if (const auto* camera=mechanicMainCamera(mechanic,activeOnly)) return camera;
    const auto id=mechanic.find("mainCamera");
    if (id==mechanic.end() || !id->is_string() || *id=="") return nullptr;
    return sceneLevelCamera(nodes,*id,activeOnly);
}

bool canUseMechanicMainCamera(const Json& nodes,const Json& mechanic,const Json& camera) {
    if (!hasCameraComponent(camera)) return false;
    const auto& id=camera.at("id");
    const auto children=mechanic.find("children");
    return (children!=mechanic.end() && findNode(*children,id.get_ref<const std::string&>())) ||
        sceneLevelCamera(nodes,id,false);
}

void normalizeMechanicObjects(Json& nodes) {
    const auto moveFields=[](Json& node,const char* key,std::initializer_list<const char*> fields){
        if (!node.contains(key)) node[key]=Json::object();
        if (!node.at(key).is_object()) return;
        for (const auto* field:fields) {
            if (!node.contains(field)) continue;
            if (!node.at(key).contains(field)) node[key][field]=std::move(node.at(field));
            node.erase(field);
        }
    };
    const auto normalize=[&](auto& self,Json& children,bool insideMechanic)->void {
        for (auto& node:children) {
            const auto type=node.value("type",std::string{});
            const bool mechanic=type=="TopDownMechanic";
            if ((insideMechanic && type=="Camera") ||
                (type=="Object" && hasCameraComponent(node) && node.at("camera").empty())) {
                if (type=="Camera" && !node.contains("follow") && !componentSettings(node,"camera").contains("follow"))
                    node["follow"]=true;
                moveFields(node,"camera",{"width","height","follow","cullingMask"});
                if (type=="Camera") node["type"]="Object";
            }
            const bool legacyPlayerObject=type=="Object" && node.contains("player") && node.at("player").is_object() &&
                (node.contains("asset") || node.contains("speed") ||
                 (node.at("player").empty() && !node.contains("sprite") && !node.contains("movement")));
            if ((insideMechanic && type=="Player") || legacyPlayerObject) {
                moveFields(node,"player",{"orientation","flashlight","footAnchorY","footWidth","footHeight"});
                moveFields(node,"sprite",{"asset","width","height","spriteRegion","anchorX","anchorY","walkFrames","walkCycle"});
                moveFields(node,"movement",{"speed"});
                if (!node.at("player").contains("orientation")) node["player"]["orientation"]="front";
                if (auto& movement=node.at("movement");movement.contains("speed") && movement.at("speed").is_number())
                    movement["speed"]=std::clamp(movement.at("speed").get<double>(),1.,500.);
                node["type"]="Object";
            }
            if (insideMechanic && type=="MapItems") {
                node["type"]="Object";
                node["mapItems"]=Json::object();
            }
            if (node.contains("children")) self(self,node.at("children"),insideMechanic || mechanic);
            if (mechanic && !node.contains("mainCamera")) {
                const auto* camera=mechanicMainCamera(node);
                node["mainCamera"]=camera?camera->at("id"):Json("");
            }
        }
    };
    normalize(normalize,nodes,false);
    const auto findPlayer=[&](auto& self,const Json& objects)->const Json* {
        for (const auto& object:objects)
            if (sceneObjectType(object)=="Player") return &object;
        for (const auto& object:objects)
            if (sceneObjectType(object)!="TopDownMechanic" && object.contains("children"))
                if (const auto* player=self(self,object.at("children"))) return player;
        return nullptr;
    };
    const auto migrateFollow=[&](auto& self,Json& objects,const Json* player)->void {
        for (auto& object:objects) {
            if (hasCameraComponent(object) && cameraFollowsLegacyPlayer(object) && player &&
                canFollowObject(nodes,object,*player)) {
                object["followObject"]={{"target",player->at("id")}};
                if (object.contains("camera")) object["camera"].erase("follow");
                else object.erase("follow");
            }
            if (object.contains("children")) {
                auto& children=object.at("children");
                const auto type=sceneObjectType(object);
                self(self,children,type=="TopDownMechanic"?findPlayer(findPlayer,children):player);
            }
        }
    };
    migrateFollow(migrateFollow,nodes,nullptr);
}

const Json* maplessMechanicCamera(const Json& nodes,bool borrowedOnly) {
    for (const auto& node:nodes) {
        if (sceneObjectType(node)!="TopDownMechanic" || !node.value("enabled",true) || mechanicMember(node,"Map2D"))
            continue;
        const auto* camera=mechanicMainCamera(nodes,node,true);
        if (camera && (!borrowedOnly || !topDownMechanic(nodes,camera->at("id").get_ref<const std::string&>())))
            return camera;
    }
    return nullptr;
}

const Json* topDownMechanic(const Json& nodes,std::string_view id) {
    const Json objectId=id;
    for (const auto& node:nodes)
        if (sceneObjectType(node)=="TopDownMechanic" &&
            (node.at("id")==objectId || (node.contains("children") && findNode(node.at("children"),id)))) return &node;
    return nullptr;
}

bool isMechanicMap(const Json& nodes,std::string_view id) {
    const auto* mechanic=topDownMechanic(nodes,id);
    const auto* map=mechanic?mechanicMember(*mechanic,"Map2D"):nullptr;
    return map && jsonStringEquals(map->at("id"),id);
}

const Json& mapItemRoot(const Json& nodes,const Json& map) {
    if (const auto* mechanic=topDownMechanic(nodes,map.at("id").get_ref<const std::string&>()))
        if (const auto* items=mechanicMember(*mechanic,"MapItems")) return *items;
    return map;
}

const Json* sceneOwner(const Json& nodes,std::string_view id) {
    const auto locate=[&](auto& self,const Json& children,const Json* owner)->std::pair<bool,const Json*> {
        for (const auto& node : children) {
            const auto* root=sceneObjectType(node)=="TopDownMechanic"?mechanicMember(node,"Map2D"):sceneRoot(node)?&node:owner;
            if (jsonStringEquals(node.at("id"),id)) return {true,root};
            if (node.contains("children")) {
                const auto result=self(self,node.at("children"),root);
                if (result.first) return result;
            }
        }
        return {false,nullptr};
    };
    return locate(locate,nodes,nullptr).second;
}

namespace {
template<class Value>
Value& tileSource(Value& map) {
    if (map.contains("asset") || map.contains("tileGrid")) return map;
    if (map.contains("children"))
        for (auto& child:map.at("children"))
            if (child.value("type",std::string{})=="TileMap2D" && child.contains("asset") && !isTileLayerObject(child)) return child;
    return map;
}
}

const Json& mapTileSource(const Json& map) { return tileSource(map); }
Json& mapTileSource(Json& map) { return tileSource(map); }

MapGridSize readMapGridSize(const Json& dimensions) {
    const auto& width=dimensions.at("width");
    const auto& height=dimensions.at("height");
    for (const auto* axis:{&width,&height})
        if (!axis->is_number_integer() || axis->get<double>()<1 || axis->get<double>()>maxMapCellsPerAxis)
            throw std::runtime_error("Map size must fit 1–4096 cells per axis");
    return {width.get<int>(),height.get<int>()};
}

int readTileSize(const Json& value,int minimum) {
    if (!value.is_number_integer() || value<minimum || value>maxTileSize)
        throw std::runtime_error("Tile size must be an integer from "+std::to_string(minimum)+
                                 " to "+std::to_string(maxTileSize)+" px");
    return value.get<int>();
}

MapTilePixels mapTilePixels(const Project& project,const Json& map) {
    if (map.contains("tileSize")) {
        const auto size=readTileSize(map.at("tileSize"));
        return {size,size};
    }
    const auto& source=mapTileSource(map);
    if (source.contains("roomLayout")) {
        const auto size=readTileSize(source.at("roomLayout").at("cellSize"),1);
        return {size,size};
    }
    const auto data=source.contains("tileGrid")?source.at("tileGrid"):readJson(project.asset(source.at("asset")));
    if (data.contains("tilewidth"))
        return {readTileSize(data.at("tilewidth"),1),readTileSize(data.at("tileheight"),1)};
    const auto size=readTileSize(data.at("tileSize"),1);
    return {size,size};
}

MapGridSize mapGridSize(const Project& project,const Json& map) {
    const auto& source=mapTileSource(map);
    if (source.contains("roomLayout")) {
        const auto& room=source.at("roomLayout");
        return {room.at("columns").get<int>(),room.at("rows").get<int>()};
    }
    if (map.contains("mapSize")) return readMapGridSize(map.at("mapSize"));
    if (source.contains("tileGrid")) return readMapGridSize(source.at("tileGrid"));
    return readMapGridSize(readJson(project.asset(source.at("asset"))));
}
bool isTileLayerObject(const Json& node) {
    const auto type=node.value("type","");
    return (type=="Object" || type=="TileMap2D") && node.contains("tileLayer");
}

bool isTileObject(const Json& node) {
    const auto type=node.value("type","");
    return type=="Tile2D" || (type=="Object" && node.contains("tile"));
}

int tileLayerOrder(const Json& settings) {
    const auto order=settings.find("orderInLayers");
    if (order==settings.end()) return settings.value("foreground",false)?1:0;
    if (!order->is_number_integer() || order->get<double>() < -maxTileLayerOrder || order->get<double>() > maxTileLayerOrder)
        throw std::runtime_error("Order In Layers must be an integer from -100000 to 100000");
    return order->get<int>();
}

void normalizeTileObjects(Json& nodes) {
    for (auto& node : nodes) {
        if (isTileLayerObject(node) && node.at("type")=="TileMap2D") node["type"]="Object";
        if (node.value("type","")=="Tile2D" && node.contains("tile")) node["type"]="Object";
        if (node.contains("children")) normalizeTileObjects(node.at("children"));
    }
}
bool isMapFile(const Json& data) {
    return data.value("format","")=="cnovels-map" && data.value("schema",0)==2 &&
           data.contains("object") && sceneObjectType(data.at("object"))=="Map2D";
}

const Json* findSceneMap(const Json& nodes,std::string_view id) {
    const Json objectId=id;
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (node.value("type","")=="Map2D" && (node.contains("mapFile") || node.contains("tileGrid") || !mapTileSource(node).value("asset","").empty()) &&
            (id.empty() || node.at("id")==objectId)) return &node;
        if (node.contains("children"))
            if (const auto* found=findSceneMap(node.at("children"),id)) return found;
    }
    return nullptr;
}

std::string sceneObjectType(const Json& node) {
    auto type=node.value("type",std::string{});
    if (type!="Object") return type;
    if (node.contains("player")) return "Player";
    if (hasCameraComponent(node)) return "Camera";
    if (node.contains("mapItems")) return "MapItems";
    if (node.contains("door")) return "Door2D";
    if (node.contains("shadowCaster")) return "ShadowCaster2D";
    if (node.contains("trigger")) return "Trigger";
    if (node.contains("interaction2D")) return "Interaction2D";
    return type;
}

std::vector<std::uint8_t> wallCells(const Json& map, const Json& edits) {
    const auto columns = map.at("width").get<int>();
    const auto rows = map.at("height").get<int>();
    if (columns<1 || rows<1 || columns>1024 || rows>1024) throw std::runtime_error("Map size must fit 1024 × 1024 cells");
    std::vector<std::uint8_t> cells(static_cast<std::size_t>(columns*rows));
    for (const auto& box : map.at("walls")) {
        const auto x=box.at(0).get<int>(), y=box.at(1).get<int>();
        const auto width=box.at(2).get<int>(), height=box.at(3).get<int>();
        if (x<0 || y<0 || width<0 || height<0 || x>columns || y>rows || width>columns-x || height>rows-y)
            throw std::runtime_error("Wall is outside the tile map");
        for (auto row=y; row<y+height; ++row)
            std::fill_n(cells.begin()+row*columns+x,width,1);
    }
    for (const auto& [key,wall] : edits.items()) {
        std::size_t used=0;
        const auto index=std::stoul(key,&used);
        if (used!=key.size() || index>=cells.size() || !wall.is_boolean()) throw std::runtime_error("Invalid wall cell");
        cells[index]=wall.get<bool>()?1:0;
    }
    return cells;
}

Project Project::open(const fs::path& path) {
    const auto manifest = fs::canonical(fs::is_directory(path) ? path / "project.cnproj" : path);
    Project project{manifest, readJson(manifest)};
    if (project.data.at("schema").get<int>() != 1) throw std::runtime_error("Unsupported project schema");
    if (project.name().empty()) throw std::runtime_error("Project name is empty");
    project.scenePath(project.startupScene());
    return project;
}

bool Project::showEngineLogo() const {
    const auto& startup=data.at("startup");
    const auto setting=startup.find("showEngineLogo");
    if (setting==startup.end()) return true;
    if (!setting->is_boolean()) throw std::runtime_error("startup.showEngineLogo must be a boolean");
    return setting->get<bool>();
}

ApplicationSettings Project::applicationSettings() const {
    const auto settings=data.find("application");
    if (settings==data.end()) return {};
    if (!settings->is_object()) throw std::runtime_error("Application settings must be an object");
    const auto label=[&](const char* key) {
        const auto value=settings->find(key);
        if (value==settings->end()) return std::string{};
        if (!value->is_string() || value->get_ref<const std::string&>().find('\0')!=std::string::npos)
            throw std::runtime_error(std::string("Invalid application setting: ")+key);
        return value->get<std::string>();
    };
    const auto number=settings->value("buildNumber",Json(0));
    if (!number.is_number_integer() || number<0 || number>65535)
        throw std::runtime_error("Application build number must be an integer from 0 to 65535");
    return {label("displayName"),label("publisher"),label("description"),label("icon"),number.get<int>()};
}

fs::path Project::applicationIconPath(std::string_view icon) const {
    const fs::path relative(std::u8string(icon.begin(),icon.end()));
    const auto path=root()/relative;
    if (relative.empty() || relative.has_root_path() || !containsPath(root(),path) ||
        !containsPath(root()/"Assets",path) || !fs::is_regular_file(path))
        throw std::runtime_error("Choose an existing application icon inside the project's Assets folder");
    return path;
}

ApplicationIcon readApplicationIcon(const fs::path& path) {
    const auto fail=[] { return std::runtime_error("Application icon must be a readable square PNG up to 4096 pixels"); };
    constexpr std::size_t maxFileSize=64*1024*1024;
    if (fs::file_size(path)>maxFileSize) throw fail();
    const auto bytes=readText(path);
    if (bytes.size()>maxFileSize) throw fail();
    const auto* data=reinterpret_cast<const stbi_uc*>(bytes.data());
    const auto length=static_cast<int>(bytes.size());
    int width=0,height=0,channels=0;
    if (!stbi_info_from_memory(data,length,&width,&height,&channels) ||
        width<1 || width!=height || width>4096) throw fail();
    const std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(data,length,&width,&height,&channels,STBI_rgb_alpha),stbi_image_free);
    if (!pixels) throw fail();
    const auto pixelBytes=static_cast<std::size_t>(width)*height*4;
    return {width,std::vector<std::uint8_t>(pixels.get(),pixels.get()+pixelBytes)};
}

Project Project::create(const fs::path& directory, const std::string& name, const fs::path& starter) {
    return create(directory,name,fs::path(std::u8string(name.begin(),name.end())),starter);
}

bool Project::validFolderName(const fs::path& folder) {
    if (folder.empty() || folder!=folder.filename() || folder=="." || folder=="..") return false;
    const auto name=folder.u16string();
    if (name.find_first_of(u"/\\:")!=std::u16string::npos ||
        std::ranges::any_of(name,[](char16_t ch){ return ch<32; })) return false;
#ifdef _WIN32
    if (name.find_first_of(u"<>\"|?*")!=std::u16string::npos || name.back()==u'.' || name.back()==u' ') return false;
#endif
    return true;
}

Project Project::create(const fs::path& directory,const std::string& name,const fs::path& folder,const fs::path& starter,
                        bool currentSceneFormat) {
    return create(directory,name,folder,starter,CreationOptions{.currentSceneFormat=currentSceneFormat});
}

Project Project::create(const fs::path& directory,const std::string& name,const fs::path& folder,const fs::path& starter,
                        CreationOptions options) {
    if (name.find_first_not_of(" \t\r\n")==std::string::npos || name.find_first_of("\r\n\t")!=std::string::npos)
        throw std::runtime_error("Enter a project name on one line");
    if (!validFolderName(folder)) throw std::runtime_error("Enter a valid project folder name");
    if (!fs::is_directory(directory)) throw std::runtime_error("Select an existing parent directory");
    const auto parent=fs::canonical(directory);
    const auto target=parent/folder;
    if (fs::exists(fs::symlink_status(target))) throw std::runtime_error("A file or project with that name already exists");
    const auto staging=parent/(".cnovels-create-"+nonce());
    if (!fs::create_directory(staging)) throw std::runtime_error("Cannot create project staging directory");
    try {
        fs::copy(starter, staging, fs::copy_options::recursive);
        fs::create_directories(staging / scriptAssetsDirectory);
        const auto manifest = staging / "project.cnproj";
        auto config = readJson(manifest);
        config["name"] = name;
        if (!options.inheritPackageName && config.contains("packageName")) config["packageName"]=newPackageName(name);
        writeJson(manifest, config);
        auto project=open(manifest);
        if (options.currentSceneFormat) for (const auto& [id,location]:config.at("scenes").items()) {
            const auto path=project.scenePath(id);
            writeJson(path,upgradeSceneAsset(readJson(path)));
        }
        if (fs::exists(fs::symlink_status(target))) throw std::runtime_error("A file or project with that name already exists");
        fs::rename(staging, target);
        project.manifest=target/manifest.filename();
        return project;
    } catch (...) {
        std::error_code error;
        fs::remove_all(staging, error);
        throw;
    }
}

fs::path Project::asset(const std::string& relative) const {
    const fs::path path(relative);
    if (path.empty() || path.is_absolute() || !containsPath(root(), root() / path))
        throw std::runtime_error("Path is outside the project: " + relative);
    return root() / path;
}

fs::path Project::scenePath(std::string_view id) const {
    return asset(data.at("scenes").at(std::string(id)).get<std::string>());
}

Json readMapFile(const Project& project,const std::string& path) {
    auto file=readJson(project.asset(path));
    if (!isMapFile(file)) throw std::runtime_error("Invalid Map 2D file: "+path);
    if (const auto id=file.find("assetId");id!=file.end() && (!id->is_string() || id->get_ref<const std::string&>().empty()))
        throw std::runtime_error("Invalid Map 2D asset ID: "+path);
    auto& object=file.at("object");
    if (object.contains("children")) normalizeTileObjects(object.at("children"));
    return file;
}

struct MapAssetCatalog {
    std::map<std::string,std::vector<std::string>,std::less<>> paths;
};

namespace {

std::shared_ptr<const MapAssetCatalog> buildMapAssetCatalog(const Project& project) {
    auto catalog=std::make_shared<MapAssetCatalog>();
    const auto assets=project.asset("Assets");
    if (!fs::is_directory(assets)) return catalog;
    for (const auto& entry:fs::recursive_directory_iterator(assets,fs::directory_options::skip_permission_denied)) {
        if (entry.path().extension()!=".map" || entry.is_symlink() || !entry.is_regular_file()) continue;
        const auto relative=entry.path().lexically_relative(project.root()).generic_string();
        try {
            const auto file=readJson(entry.path());
            if (!isMapFile(file)) continue;
            const auto id=file.find("assetId");
            if (id!=file.end() && id->is_string() && !id->get_ref<const std::string&>().empty())
                catalog->paths[id->get_ref<const std::string&>()].push_back(relative);
        } catch (const std::exception&) {
            // A direct reference reports an unreadable map with its path.
        }
    }
    for (auto& [id,paths]:catalog->paths) std::ranges::sort(paths);
    return catalog;
}

MapResource readMapResource(const Project& project,const Json& instance,
                            std::shared_ptr<const MapAssetCatalog>& catalog) {
    const auto hint=instance.at("mapFile").get<std::string>();
    if (!instance.contains("mapAssetId")) return {hint,readMapFile(project,hint)};

    const auto id=instance.at("mapAssetId");
    if (!id.is_string() || id.get_ref<const std::string&>().empty())
        throw std::runtime_error("Invalid Map 2D asset ID in reference: "+hint);
    const auto& assetId=id.get_ref<const std::string&>();
    const auto assets=project.asset("Assets");
    const auto hintPath=project.asset(hint);
    if (!containsPath(assets,hintPath)) throw std::runtime_error("Map 2D asset is outside Assets: "+hint);
    if (!catalog) catalog=buildMapAssetCatalog(project);
    const auto found=catalog->paths.find(assetId);
    if (found!=catalog->paths.end() && found->second.size()!=1)
        throw std::runtime_error("Ambiguous Map 2D asset ID: "+assetId);

    // Older projects can point directly at map data with a different suffix.
    // Compare aliases by their resolved path to avoid counting the same file twice.
    if (fs::is_regular_file(hintPath) && (hintPath.extension()!=".map" || fs::is_symlink(hintPath))) {
        std::optional<Json> direct;
        try {
            auto resource=readMapFile(project,hint);
            if (resource.value("assetId","")==assetId) direct=std::move(resource);
        } catch (const std::exception&) {}
        if (direct) {
            if (found!=catalog->paths.end() &&
                fs::canonical(hintPath)!=fs::canonical(project.asset(found->second.front())))
                throw std::runtime_error("Ambiguous Map 2D asset ID: "+assetId);
            return {hint,std::move(*direct)};
        }
    }

    if (found==catalog->paths.end())
        throw std::runtime_error("Missing Map 2D asset ID: "+assetId+" (last path: "+hint+")");
    const auto& path=found->second.front();
    auto resource=readMapFile(project,path);
    if (!resource.contains("assetId") || resource.at("assetId")!=assetId)
        throw std::runtime_error("Map 2D asset ID changed while reading "+path);
    return {path,std::move(resource)};
}

constexpr std::string_view mapInstanceFields[]={"name","enabled","tag","layer","editorName","editorIcon","gridColor","gridWidth",
                                               "spawnPoints","chunkLayers"};
}

void Project::indexMapAssets() {
    mapAssetCatalog=buildMapAssetCatalog(*this);
}

MapResource readMapResource(const Project& project,const Json& instance) {
    auto catalog=project.mapAssetCatalog;
    return readMapResource(project,instance,catalog);
}

Json mapInstanceProperties(const Json& map) {
    auto properties=Json::object();
    for (const auto key:mapInstanceFields)
        if (map.contains(key)) properties[key]=map.at(key);
    return properties;
}

void loadSceneMapFiles(const Project& project,Json& scene,bool allowMissing) {
    std::set<fs::path> resources;
    auto catalog=project.mapAssetCatalog;
    const auto sceneId=scene.value("id",std::string{});
    const auto loadMaps=[&](auto& self,Json& nodes)->void {
        for (auto& node:nodes) {
            if (sceneObjectType(node)=="TopDownMechanic" && node.contains("children")) {
                self(self,node.at("children"));
                continue;
            }
            if (sceneObjectType(node)!="Map2D" || !node.contains("mapFile")) continue;
            const auto& sourceNode=mapTileSource(node);
            const auto id=node.at("id").get<std::string>();
            try {
                if (sourceNode.contains("tileGrid") || sourceNode.contains("asset")) {
                    resources.insert(fs::weakly_canonical(project.asset(node.at("mapFile"))));
                    continue;
                }
                auto [path,file]=readMapResource(project,node,catalog);
                const auto resolved=fs::weakly_canonical(project.asset(path));
                const bool scoped=node.value("mapObjectScope",resources.contains(resolved));
                auto aliases=instantiateMapObjects(file,node,sceneId,scoped);
                auto source=std::move(file.at("object"));
                if (const auto properties=node.find("mapInstance");properties!=node.end()) {
                    if (!properties->is_object() || mapInstanceProperties(*properties)!=*properties)
                        throw std::runtime_error("Invalid Map 2D instance properties on "+id);
                    for (const auto key:mapInstanceFields) source.erase(key);
                    source.update(*properties);
                }
                source["mapFile"]=path;
                if (file.contains("assetId")) source["mapAssetId"]=file.at("assetId");
                if (scoped || node.contains("mapObjectScope")) source["mapObjectScope"]=scoped;
                if (!aliases.empty()) source["mapObjectAliases"]=std::move(aliases);
                if (file.contains("editorFolders")) {
                    for (const auto& [key,folder]:file.at("editorFolders").items())
                        if (scene.contains("editorFolders") && scene.at("editorFolders").contains(key))
                            throw std::runtime_error("Duplicate Map 2D folder ID: "+key);
                    for (auto& [key,folder]:file.at("editorFolders").items()) {
                        scene["editorFolders"][key]=std::move(folder);
                    }
                }
                resources.insert(resolved);
                node=std::move(source);
            } catch (const std::exception&) {
                if (!allowMissing) throw;
            }
        }
    };
    loadMaps(loadMaps,scene.at("objects"));
    normalizeTileObjects(scene.at("objects"));
    normalizeMechanicObjects(scene.at("objects"));
}

Json Project::readScene(std::string_view id) const {
    auto scene=readJson(scenePath(id));
    decodeSceneAsset(scene);
    loadSceneMapFiles(*this,scene);
    return scene;
}

Json Project::validate() const {
    Json issues = Json::array();
    try {
        const auto application=applicationSettings();
        if (!application.icon.empty()) (void)readApplicationIcon(applicationIconPath(application.icon));
    } catch (const std::exception& error) {
        issues.push_back({{"code","application.invalid"},{"severity","error"},{"path",manifest.filename().generic_string()},
                          {"field","application"},{"message",error.what()}});
    }
    const auto catalog=mapAssetCatalog?mapAssetCatalog:buildMapAssetCatalog(*this);
    for (const auto& [id,paths]:catalog->paths)
        if (paths.size()>1)
            issues.push_back({{"code","asset.duplicate_id"},{"severity","error"},{"path",paths.front()},
                              {"related",paths},{"message","Ambiguous Map 2D asset ID: "+id}});
    std::optional<ContainerCatalog> containers;
    std::optional<CraftingCatalog> crafting;
    try {
        validateGameplayModules(data);
        containers=readContainerCatalog(*this);
        crafting=readCraftingCatalog(data,*containers);
        readQuestCatalog(data,*containers);
        (void)GameClock(data);
    } catch (const std::exception& error) {
        issues.push_back({{"code","module.invalid"},{"severity","error"},{"path",manifest.filename().generic_string()},
                          {"field","modules"},{"message",error.what()}});
    }
    try {
        if (steamAppId(data)) (void)steamAchievementBindings(data);
        readAudioBusGains(data);
        readMusicDucking(data);
        (void)showEngineLogo();
        const auto& startup = data.at("startup");
        if (startup.contains("source")) {
            const auto source = startup.at("source").get<std::string>();
            if (!fs::is_regular_file(asset(source))) throw std::runtime_error("Missing startup source: " + source);
        }
        if (!fs::is_regular_file(scenePath(startupScene()))) throw std::runtime_error("Missing startup scene");
    } catch (const std::exception& error) {
        issues.push_back({{"path", manifest.filename().string()}, {"message", error.what()}});
    }
    try {
        novelEndings(data);
        readProjectNovelCast(*this);
        for (const auto& sound:novelDeliveryAssets(data))
            if (!fs::is_regular_file(asset(sound)))
                throw std::runtime_error("novelDelivery references a missing sound: "+sound);
        for (const auto& voice:novelAutoVoiceAssets(data))
            if (!fs::is_regular_file(asset(voice)))
                throw std::runtime_error("novelVoices references a missing recording: "+voice);
        for (const auto* key:{"pauseMenu","saveMenu","settingsMenu","historyMenu","endingsMenu"}) {
            const auto path=data.value(key,std::string{});
            if (path.empty()) continue;
            const auto file=asset(path);
            const auto layout=uiDocument(file,UiRole::Rpg);
            if (file.extension()!=".ui" || layout.version!=2 || !layout.modal)
                throw std::runtime_error(std::string(key)+" requires a modal version 2 .ui document");
            if (std::string_view(key)!="pauseMenu") {
                const auto package=data.value("packageName",std::string{});
                if (package.empty() || package=="." || package==".." ||
                    package.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=std::string::npos)
                    throw std::runtime_error(std::string(key)+" requires a valid packageName");
            }
        }
    } catch (const std::exception& error) {
        issues.push_back({{"path",manifest.filename().string()},{"message",error.what()}});
    }
    ObjectMetadata metadata;
    ItemCatalog items;
    try {
        metadata=objectMetadata(data);
        items=readItemCatalog(*this);
    } catch (const std::exception& error) {
        issues.push_back({{"path", manifest.filename().string()}, {"message", error.what()}});
        return issues;
    }
    for (const auto& [id, file] : data.at("scenes").items()) {
        try {
            const auto scene = readScene(id);
            if (scene.contains("hudSafeArea")) hudInsets(scene.at("hudSafeArea"));
            if (scene.at("id") != id) throw std::runtime_error("Mismatched scene ID");
            if (containers) addSceneContainers(*this,scene,*containers);
            if (containers && crafting) {
                const auto game=variableDefaults(data);
                const auto production=[&](auto& self,const Json& nodes)->void {
                    for (const auto& node:nodes) {
                        try {
                            validateProductionComponents(node,*containers,*crafting,game);
                            if (node.contains("buildZone") || node.contains("buildDesk"))
                                requireConstructionPackage(*this);
                            if (node.contains("buildZone")) {
                                const auto zone=readBuildZone(node,*containers);
                                for (const auto& path:zone.blueprints)
                                    validateZoneBlueprint(zone,readBlueprint(*this,path,*containers,*crafting));
                            }
                            if (node.contains("buildDesk")) {
                                const auto desk=readBuildDesk(node);
                                const auto* zone=findNode(scene.at("objects"),desk.zone);
                                const auto& object=node.at("id").get_ref<const std::string&>();
                                if (!zone || !zone->contains("buildZone") ||
                                    sceneOwner(scene.at("objects"),object)!=sceneOwner(scene.at("objects"),desk.zone))
                                    throw std::runtime_error("Build Desk needs a Build Zone on the same map: "+desk.zone);
                            }
                        }
                        catch (const std::exception& error) {
                            throw std::runtime_error(node.value("id",std::string{})+": "+error.what());
                        }
                        if (node.contains("children")) self(self,node.at("children"));
                    }
                };
                production(production,scene.at("objects"));
            }
            validateSceneMusic(*this,readSceneMusic(scene));
            const auto weather=readWeather(scene);
            if (!weather.phases.empty()) {
                const GameClock clock(data);
                for (const auto& phase:weather.phases)
                    if (!clock.hasPhase(phase)) throw std::runtime_error("Weather references unknown clock phase "+phase);
            }
            const auto defaultMap=scene.value("defaultMap",std::string{});
            if (!defaultMap.empty() && !findSceneMap(scene.at("objects"),defaultMap))
                throw std::runtime_error("Unavailable default map: "+defaultMap);
            const auto backgroundScene=scene.value("backgroundScene",std::string{});
            const auto backgroundMap=scene.value("backgroundMap",std::string{});
            if ((!backgroundScene.empty() || !backgroundMap.empty()) && !data.at("scenes").contains(backgroundScene)) {
                const auto message=backgroundScene.empty()?"A background map requires a background scene":
                    "Unknown background scene: "+backgroundScene;
                issues.push_back({{"code","scene.reference"},{"severity","error"},{"path",file},{"scene",id},
                                  {"field","backgroundScene"},{"message",message}});
            } else if (!backgroundMap.empty()) {
                const auto background=readScene(backgroundScene);
                if (!findSceneMap(background.at("objects"),backgroundMap))
                    issues.push_back({{"code","scene.reference"},{"severity","error"},{"path",file},{"scene",id},
                                      {"field","backgroundMap"},{"message","Unavailable background map: "+backgroundMap}});
            }
            std::map<std::string,std::string> ids{{"scene","Scene"}};
            const auto screen=readGameScreen(scene);
            if (screen) validateGameScreen(*this,scene,*screen);
            validateNodes(*this,scene.at("objects"),ids,metadata,items,variableDefaults(data),variableDefaults(scene),id,issues,true,
                          screen?&*screen:nullptr);
        } catch (const std::exception& error) {
            issues.push_back({{"path", file}, {"scene",id}, {"message", error.what()}});
        }
    }
    return issues;
}

Document::Document(fs::path file,const std::function<void(Json&)>& loadAssets)
    : path(std::move(file)), disk_(readText(path)), saved_(Json::parse(disk_)) {
    if (loadAssets) loadAssets(saved_);
    data = saved_;
}

bool Document::isSelected(std::string_view id) const {
    return selected == id || std::find(additionalSelected.begin(), additionalSelected.end(), id) != additionalSelected.end();
}

std::vector<std::string> Document::selection() const {
    std::vector<std::string> result{selected};
    result.insert(result.end(), additionalSelected.begin(), additionalSelected.end());
    return result;
}

void Document::selectObject(std::string id) {
    selected = std::move(id);
    additionalSelected.clear();
}

bool Document::isEditorHidden(const std::string& id) const {
    if (editorHidden.contains("scene") || editorHidden.contains(id)) return true;
    const auto& nodes=data.at("objects");
    for (const auto& hidden : editorHidden)
        if (const auto* parent=findNode(nodes,hidden);
            parent && parent->contains("children") && findNode(parent->at("children"),id)) return true;
    return false;
}

void Document::retainExistingSelection() {
    const auto& nodes = data.at("objects");
    const auto exists=[&](const std::string& id){
        return findNode(nodes,id) || (data.contains("editorFolders") && data.at("editorFolders").contains(id));
    };
    std::erase_if(additionalSelected, [&](const auto& id) { return !exists(id); });
    if (selected == "scene" || exists(selected)) return;
    if (additionalSelected.empty()) selected = "scene";
    else {
        selected = std::move(additionalSelected.back());
        additionalSelected.pop_back();
    }
}

bool Document::dirty() const { return data != saved_; }

namespace {

constexpr std::size_t historyLimit=16*1024*1024;
constexpr std::size_t historySteps=128;

std::string memberPath(const std::string& path,std::string_view name) {
    auto result=path+'/';
    for (const auto ch:name) {
        if (ch=='~') result+="~0";
        else if (ch=='/') result+="~1";
        else result+=ch;
    }
    return result;
}

void splicePatch(Json& patch,const std::string& path,std::size_t first,std::size_t remove,
                 const Json& target,std::size_t insert) {
    for (auto index=first+remove;index>first;--index)
        patch.push_back({{"op","remove"},{"path",path+'/'+std::to_string(index-1)}});
    for (auto index=first;index<first+insert;++index)
        patch.push_back({{"op","add"},{"path",path+'/'+std::to_string(index)},{"value",target.at(index)}});
}

void documentDelta(const Json& before,const Json& after,const std::string& path,Json& backward,Json& forward) {
    if (before==after) return;
    if (before.is_object() && after.is_object()) {
        for (const auto& [key,value]:before.items()) {
            const auto next=after.find(key);
            const auto field=memberPath(path,key);
            if (next!=after.end()) documentDelta(value,*next,field,backward,forward);
            else {
                backward.push_back({{"op","add"},{"path",field},{"value",value}});
                forward.push_back({{"op","remove"},{"path",field}});
            }
        }
        for (const auto& [key,value]:after.items()) {
            if (before.contains(key)) continue;
            const auto field=memberPath(path,key);
            backward.push_back({{"op","remove"},{"path",field}});
            forward.push_back({{"op","add"},{"path",field},{"value",value}});
        }
    } else if (before.is_array() && after.is_array()) {
        if (before.size()==after.size()) {
            for (std::size_t index=0;index<before.size();++index)
                documentDelta(before.at(index),after.at(index),path+'/'+std::to_string(index),backward,forward);
        } else {
            std::size_t first=0,tail=0;
            const auto common=std::min(before.size(),after.size());
            while (first<common && before.at(first)==after.at(first)) ++first;
            while (tail<common-first && before.at(before.size()-tail-1)==after.at(after.size()-tail-1)) ++tail;
            const auto removed=before.size()-first-tail;
            const auto inserted=after.size()-first-tail;
            splicePatch(forward,path,first,removed,after,inserted);
            splicePatch(backward,path,first,inserted,before,removed);
        }
    } else {
        backward.push_back({{"op","replace"},{"path",path},{"value",before}});
        forward.push_back({{"op","replace"},{"path",path},{"value",after}});
    }
}

std::pair<std::string,std::string> historyDelta(const Json& before,const Json& after) {
    auto backward=Json::array(), forward=Json::array();
    documentDelta(before,after,{},backward,forward);
    return {backward.dump(),forward.dump()};
}

void dropHistory(auto& history,std::size_t count) {
    const auto end=history.begin()+count;
    for (auto entry=history.begin();entry!=end;++entry)
        if (entry->group) entry->group->retained=false;
    history.erase(history.begin(),end);
}

void pruneDroppedGroups(auto& history) {
    for (std::size_t count=history.size();count>0;--count) {
        const auto& group=history[count-1].group;
        if (group && !group->retained) {
            // Older deltas depend on crossing this now unavailable operation.
            dropHistory(history,count);
            return;
        }
    }
}

bool applyArraySplice(Json& data,const Json& patch) {
    if (patch.empty()) return false;
    const auto& operation=patch.front().at("op").get_ref<const std::string&>();
    const bool insert=operation=="add";
    if (!insert && operation!="remove") return false;
    const auto& firstPath=(insert?patch.front():patch.back()).at("path").get_ref<const std::string&>();
    const auto slash=firstPath.rfind('/');
    if (slash==firstPath.npos) return false;
    const auto parent=firstPath.substr(0,slash);
    const auto firstIndex=firstPath.data()+slash+1;
    const auto end=firstPath.data()+firstPath.size();
    std::size_t first=0;
    const auto number=std::from_chars(firstIndex,end,first);
    if (number.ec!=std::errc{} || number.ptr!=end) return false;
    auto& target=data.at(Json::json_pointer(parent));
    if (!target.is_array() || first>target.size()) return false;
    auto& array=target.get_ref<Json::array_t&>();
    const auto count=patch.size();
    if ((insert && count>array.max_size()-array.size()) || (!insert && count>array.size()-first))
        return false;
    for (std::size_t index=0;index<count;++index) {
        const auto& entry=patch.at(index);
        const auto position=insert?first+index:first+count-index-1;
        if (entry.at("op")!=operation || entry.at("path")!=parent+'/'+std::to_string(position))
            return false;
    }

    // Allocate and copy before changing the array so a failed preflight leaves data intact.
    if (insert) {
        std::vector<Json> values;
        values.reserve(count);
        for (const auto& entry:patch) values.push_back(entry.at("value"));
        array.reserve(array.size()+count);
        array.insert(array.begin()+first,std::make_move_iterator(values.begin()),std::make_move_iterator(values.end()));
    } else array.erase(array.begin()+first,array.begin()+first+count);
    return true;
}

}

void Document::change(const std::function<void(Json&)>& edit) {
    auto updated = data;
    edit(updated);
    replace(std::move(updated));
}

Document Document::fork() const {
    Document result;
    result.path=path;
    result.disk_=disk_;
    result.saved_=saved_;
    result.data=data;
    result.editorLocked=editorLocked;
    return result;
}

void Document::replace(Json updated,HistoryGroup group) {
    if (auto edit=prepareReplace(std::move(updated))) applyReplace(std::move(*edit),std::move(group));
}

std::optional<Document::PreparedEdit> Document::prepareReplace(Json updated) const {
    if (updated==data) return std::nullopt;
    auto [backward,forward]=historyDelta(data,updated);
    return PreparedEdit{std::move(updated),std::move(backward),std::move(forward)};
}

void Document::applyReplace(PreparedEdit edit,HistoryGroup group) {
    static std::atomic_uint64_t nextOperation{1};
    const auto operation=group && group->operation?group->operation:nextOperation++;
    if (group) group->operation=operation;
    reserveHistoryStep(false);
    dropHistory(redo_,redo_.size());
    undo_.push_back({std::move(edit.backward),std::move(edit.forward),std::move(group),operation});
    data=std::move(edit.data);
    limitHistory();
}

std::uint64_t Document::historyOperation(bool redo) {
    pruneHistory();
    const auto& history=redo?redo_:undo_;
    return history.empty()?0:history.back().operation;
}

Document::HistoryGroup Document::historyGroup(bool redo) {
    pruneHistory();
    const auto& history=redo?redo_:undo_;
    return history.empty()?nullptr:history.back().group;
}

bool Document::hasGroupedHistory() const {
    const auto grouped=[](const auto& entry){ return entry.group && entry.group->retained && entry.group->ids.size()>1; };
    return std::ranges::any_of(undo_,grouped) || std::ranges::any_of(redo_,grouped);
}

void Document::reserveHistoryStep(bool redo) {
    auto& history=redo?redo_:undo_;
    if (history.size()==history.capacity()) history.reserve(history.size()+1);
}

void Document::pruneHistory() {
    pruneDroppedGroups(undo_);
    pruneDroppedGroups(redo_);
}

void Document::limitHistory() {
    pruneHistory();
    std::size_t bytes=0;
    for (const auto* history:{&undo_,&redo_})
        for (const auto& entry:*history) bytes+=entry.backward.size()+entry.forward.size();
    while (undo_.size()+redo_.size()>1 && (undo_.size()+redo_.size()>historySteps || bytes>historyLimit)) {
        auto& history=undo_.size()>1 || redo_.empty()?undo_:redo_;
        bytes-=history.front().backward.size()+history.front().forward.size();
        dropHistory(history,1);
    }
}

std::optional<Json> Document::previewHistoryStep(bool redo) {
    pruneHistory();
    auto& history=redo?redo_:undo_;
    if (history.empty()) return std::nullopt;
    const auto& patch=redo?history.back().forward:history.back().backward;
    return data.patch(Json::parse(patch));
}

void Document::transferHistoryStep(bool redo) {
    auto& from=redo?redo_:undo_;
    auto& to=redo?undo_:redo_;
    to.push_back(std::move(from.back()));
    from.pop_back();
}

void Document::applyHistoryStep(bool redo,Json updated) {
    if ((redo?redo_:undo_).empty()) throw std::logic_error("No prepared document history step");
    reserveHistoryStep(!redo);
    transferHistoryStep(redo);
    data=std::move(updated);
}

bool Document::stepHistory(bool redo) {
    pruneHistory();
    const auto& source=redo?redo_:undo_;
    if (source.empty()) return false;
    const auto patch=Json::parse(redo?source.back().forward:source.back().backward);
    reserveHistoryStep(!redo);
    if (!applyArraySplice(data,patch)) data=data.patch(patch);
    transferHistoryStep(redo);
    return true;
}

bool Document::undo() {
    return stepHistory(false);
}

bool Document::redo() {
    return stepHistory(true);
}

void Document::rebaseCurrent(Json normalized) {
    if (normalized==data) {
        data=std::move(normalized);
        return;
    }
    const auto previous=previewHistoryStep(false);
    const auto next=previewHistoryStep(true);
    auto backward=previous?historyDelta(*previous,normalized):std::pair<std::string,std::string>{};
    auto forward=next?historyDelta(normalized,*next):std::pair<std::string,std::string>{};
    if (previous) {
        undo_.back().backward=std::move(backward.first);
        undo_.back().forward=std::move(backward.second);
    }
    if (next) {
        redo_.back().backward=std::move(forward.first);
        redo_.back().forward=std::move(forward.second);
    }
    data=std::move(normalized);
    limitHistory();
}

void Document::save(const std::function<void(Json&)>& saveAssets) {
    const bool sceneDirty=dirty();
    if (!sceneDirty && !saveAssets) return;
    if (readText(path) != disk_) throw std::runtime_error("Scene was changed externally. Save a recovery copy before reopening.");
    auto serialized=data;
    if (saveAssets) saveAssets(serialized);
    if (!sceneDirty) return;
    if (serialized.contains("objects") && serialized.value("schema",1)==sceneSchemaVersion)
        serialized=encodeSceneAsset(std::move(serialized));
    writeJson(path,serialized);
    disk_ = readText(path);
    saved_ = data;
}

void Document::bindSavedFile(fs::path file) {
    auto disk=readText(file);
    path=std::move(file);
    markSaved(std::move(disk),data);
}

void Document::markSaved(std::string revision,Json snapshot) {
    disk_=std::move(revision);
    saved_=std::move(snapshot);
}
}
