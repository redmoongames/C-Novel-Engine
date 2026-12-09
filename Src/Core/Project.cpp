#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Core/Project.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Interface.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/Rooms.hpp"
#include "Core/SmartTile.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cn {
namespace {
std::string nonce() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

template <class NodeArray>
auto findIn(NodeArray& nodes, std::string_view id) -> decltype(&nodes.front()) {
    if (!nodes.is_array()) return nullptr;
    for (auto& node : nodes) {
        if (node.at("id") == id) return &node;
        if (node.contains("children"))
            if (auto* child = findIn(node.at("children"), id)) return child;
    }
    return nullptr;
}

void validateNodes(const Project& project, const Json& nodes, std::set<std::string>& ids, const ObjectMetadata& metadata,
                   const ItemCatalog& items,const Json& game,const Json& scene,bool parentEnabled,
                   const Json* parent=nullptr,bool inMap=false) {
    if (!nodes.is_array()) throw std::runtime_error("objects must be an array");
    for (const auto& node : nodes) {
        const auto id = node.at("id").get<std::string>();
        const auto type = sceneObjectType(node);
        if (id.empty() || !ids.insert(id).second) throw std::runtime_error("Duplicate or empty object ID: " + id);
        if (node.contains("enabled") && !node.at("enabled").is_boolean()) throw std::runtime_error("Invalid enabled field: " + id);
        const auto tag=objectTag(node);
        if (std::find(metadata.tags.begin(),metadata.tags.end(),tag)==metadata.tags.end())
            throw std::runtime_error(id+" references unknown tag "+tag);
        if (metadata.layers[objectLayer(node)].empty())
            throw std::runtime_error(id+" references an unnamed layer");
        if (type=="Camera") readLayerMask(node,"cullingMask");
        if (type=="Interface" && node.contains("canvas")) {
            const auto& canvas=node.at("canvas");
            const auto input=canvas.value("input",std::string{});
            const auto asset=node.value("asset",std::string{});
            if ((canvas.contains("order") && !canvas.at("order").is_number_integer()) ||
                (canvas.contains("focus") && !canvas.at("focus").is_string()) ||
                (!input.empty() && input!="modal" && input!="overlay"))
                throw std::runtime_error(id+" has invalid Canvas settings");
            const auto file=project.asset(asset);
            if (file.extension()!=".ui" || uiDocument(file,UiRole::Rpg).version!=2)
                throw std::runtime_error(id+" requires a version 2 .ui asset for Canvas settings");
        }
        for (const auto key : {"asset", "layout", "style"}) {
            if (!node.contains(key)) continue;
            const auto file = node.at(key).get<std::string>();
            if (file.empty()) continue;
            const auto path=project.asset(file);
            if (!fs::is_regular_file(path)) throw std::runtime_error(id + " references missing " + file);
            if (path.extension()==".ui") {
                if (type=="Interface" && std::string_view(key)=="asset")
                    interfaceElements(path,UiRole::Rpg);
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
            const auto plan=readRoomPlan(node.at("roomLayout"));
            const auto& sizes=kit.data.at("cellSizes");
            if (std::find(sizes.begin(),sizes.end(),plan.cellSize)==sizes.end())
                throw std::runtime_error(id+" requires a compatible room kit grid");
            if (std::ranges::none_of(plan.floor,[](const auto& cell){return !cell.empty();}))
                throw std::runtime_error(id+" requires at least one floor cell");
            const auto conflicts=roomConflicts(plan);
            if (!conflicts.empty()) {
                const auto cell=conflicts.front().lower;
                throw std::runtime_error(id+" has a room wall clearance conflict at "+roomKey(cell)+
                    " (requires "+std::to_string(plan.wallHeight+1)+" empty cells)");
            }
        }
        if (node.at("type")=="Object" && node.contains("sprite")) {
            const auto file=node.at("sprite").value("asset",std::string{});
            if (!file.empty() && !fs::is_regular_file(project.asset(file)))
                throw std::runtime_error(id + " references missing Sprite asset");
        }
        if (node.contains("wall")) readWallComponent(node);
        validateCombatComponents(project,node);
        if (node.contains("itemPickup")) readItemPickup(node,items);
        if (node.contains("spawner")) {
            const auto prefab=node.at("spawner").value("asset",std::string{});
            if (!prefab.empty()) combatPrefab(project,prefab);
        }
        const bool enabled = parentEnabled && node.value("enabled", true);
        if (enabled)
            for (const auto* field : {"on_interaction", "on_enter"})
                if (node.contains(field))
                    for (const auto& action : readInteraction(project,node,game,scene,field)) {
                        if (action.kind!=InteractionAction::Kind::LoadScene || action.map.empty()) continue;
                        const auto target=project.readScene(action.target);
                        if (!findSceneMap(target.at("objects"),action.map))
                            throw std::runtime_error(id+" references unavailable map "+action.map+" in "+action.target);
                    }
        const bool childrenInMap=type=="Map2D" || (inMap && type!="Interface");
        if (node.contains("children")) validateNodes(project,node.at("children"),ids,metadata,items,game,scene,
                                                     enabled,&node,childrenInMap);
    }
}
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

void writeText(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    auto temp=path;
    temp+=".tmp-"+nonce();
    try {
        std::ofstream output(temp, std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(text.data(),static_cast<std::streamsize>(text.size()));
        output.close();
#ifdef _WIN32
        if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), path.string());
#else
        fs::rename(temp, path);
#endif
    } catch (...) {
        std::error_code error;
        fs::remove(temp, error);
        throw;
    }
}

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
    return type=="Map2D" || type=="Interface";
}

const Json* sceneOwner(const Json& nodes,std::string_view id) {
    const auto locate=[&](auto& self,const Json& children,const Json* owner)->std::pair<bool,const Json*> {
        for (const auto& node : children) {
            const auto* root=sceneRoot(node)?&node:owner;
            if (node.at("id")==id) return {true,root};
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
        throw std::runtime_error("Order In Layers должен быть целым числом от -100000 до 100000");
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
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (node.value("type","")=="Map2D" && (node.contains("mapFile") || node.contains("tileGrid") || !mapTileSource(node).value("asset","").empty()) &&
            (id.empty() || node.at("id")==id)) return &node;
        if (node.contains("children"))
            if (const auto* found=findSceneMap(node.at("children"),id)) return found;
    }
    return nullptr;
}

std::string sceneObjectType(const Json& node) {
    auto type=node.value("type",std::string{});
    if (type!="Object") return type;
    if (node.contains("camera")) return "Camera";
    if (node.contains("player")) return "Player";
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

Project Project::create(const fs::path& directory,const std::string& name,const fs::path& folder,const fs::path& starter) {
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
        writeJson(manifest, config);
        auto project=open(manifest);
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
    auto& object=file.at("object");
    if (object.contains("children")) normalizeTileObjects(object.at("children"));
    return file;
}

void loadSceneMapFiles(const Project& project,Json& scene,bool allowMissing) {
    for (auto& node:scene.at("objects")) {
        if (sceneObjectType(node)!="Map2D" || !node.contains("mapFile")) continue;
        const auto id=node.at("id").get<std::string>();
        const auto path=node.at("mapFile").get<std::string>();
        try {
            auto file=readMapFile(project,path);
            auto source=std::move(file.at("object"));
            const auto stored=source.at("id").get<std::string>();
            source["id"]=id;
            source["mapFile"]=path;
            if (file.contains("editorFolders")) {
                for (auto& [key,folder]:file.at("editorFolders").items()) {
                    if (folder.at("owner")!=stored) continue;
                    folder["owner"]=id;
                    if (folder.at("parent")==stored) folder["parent"]=id;
                    scene["editorFolders"][key]=std::move(folder);
                }
            }
            node=std::move(source);
        } catch (const std::exception&) {
            if (!allowMissing) throw;
        }
    }
    normalizeTileObjects(scene.at("objects"));
}

Json Project::readScene(std::string_view id) const {
    auto scene=readJson(scenePath(id));
    loadSceneMapFiles(*this,scene);
    return scene;
}

Json Project::validate() const {
    Json issues = Json::array();
    try {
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
        const auto pause=data.value("pauseMenu",std::string{});
        if (!pause.empty()) {
            const auto file=asset(pause);
            const auto layout=uiDocument(file,UiRole::Rpg);
            if (file.extension()!=".ui" || layout.version!=2 || !layout.modal)
                throw std::runtime_error("Pause menu requires a modal version 2 .ui document");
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
            if (scene.at("schema") != 1 || scene.at("id") != id) throw std::runtime_error("Mismatched scene schema or ID");
            const auto defaultMap=scene.value("defaultMap",std::string{});
            if (!defaultMap.empty() && !findSceneMap(scene.at("objects"),defaultMap))
                throw std::runtime_error("Unavailable default map: "+defaultMap);
            const auto backgroundMap=scene.value("backgroundMap",std::string{});
            if (!backgroundMap.empty()) {
                const auto background=readScene(scene.at("backgroundScene").get_ref<const std::string&>());
                if (!findSceneMap(background.at("objects"),backgroundMap))
                    throw std::runtime_error("Unavailable background map: "+backgroundMap);
            }
            std::set<std::string> ids{"scene"};
            validateNodes(*this,scene.at("objects"),ids,metadata,items,variableDefaults(data),variableDefaults(scene),true);
        } catch (const std::exception& error) {
            issues.push_back({{"path", file}, {"message", error.what()}});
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

void Document::change(const std::function<void(Json&)>& edit) {
    auto updated = data;
    edit(updated);
    if (updated == data) return;
    if (undo_.size() == 128) undo_.erase(undo_.begin());
    undo_.push_back(std::move(data));
    redo_.clear();
    data = std::move(updated);
}

bool Document::undo() {
    if (undo_.empty()) return false;
    redo_.push_back(std::move(data));
    data = std::move(undo_.back());
    undo_.pop_back();
    return true;
}

bool Document::redo() {
    if (redo_.empty()) return false;
    undo_.push_back(std::move(data));
    data = std::move(redo_.back());
    redo_.pop_back();
    return true;
}

void Document::save(const std::function<void(Json&)>& saveAssets) {
    const bool sceneDirty=dirty();
    if (!sceneDirty && !saveAssets) return;
    if (readText(path) != disk_) throw std::runtime_error("Scene was changed externally. Save a recovery copy before reopening.");
    auto serialized=data;
    if (saveAssets) saveAssets(serialized);
    if (!sceneDirty) return;
    writeJson(path, serialized);
    disk_ = readText(path);
    saved_ = data;
}

void Document::bindSavedFile(fs::path file) {
    auto disk=readText(file);
    path=std::move(file);
    disk_=std::move(disk);
    saved_=data;
}
}
