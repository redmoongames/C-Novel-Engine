#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Core/Project.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Interface.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/Rooms.hpp"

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
                   const ItemCatalog& items,const Json& game,const Json& scene,bool parentEnabled) {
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
        if (type=="Map2D" && node.contains("roomLayout")) {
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
                        const auto target=readJson(project.scenePath(action.target));
                        if (!findSceneMap(target.at("objects"),action.map))
                            throw std::runtime_error(id+" references unavailable map "+action.map+" in "+action.target);
                    }
        if (node.contains("children")) validateNodes(project,node.at("children"),ids,metadata,items,game,scene,enabled);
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
    const fs::path temp = path.string() + ".tmp-" + nonce();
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

const Json* findSceneMap(const Json& nodes,std::string_view id) {
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (node.value("type","")=="Map2D" && !node.value("asset","").empty() &&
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
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:\t\r\n") != std::string::npos)
        throw std::runtime_error("Enter a project name without path separators");
    if (!fs::is_directory(directory)) throw std::runtime_error("Select an existing parent directory");
    const auto target = directory / name;
    if (fs::exists(target)) throw std::runtime_error("A file or project with that name already exists");
    const auto staging = directory / (".cnovels-create-" + nonce());
    if (!fs::create_directory(staging)) throw std::runtime_error("Cannot create project staging directory");
    try {
        fs::copy(starter, staging, fs::copy_options::recursive);
        fs::create_directories(staging / scriptAssetsDirectory);
        const auto manifest = staging / "project.cnproj";
        auto config = readJson(manifest);
        config["name"] = name;
        writeJson(manifest, config);
        fs::rename(staging, target);
        return open(target);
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
            const auto scene = readJson(scenePath(id));
            if (scene.at("schema") != 1 || scene.at("id") != id) throw std::runtime_error("Mismatched scene schema or ID");
            const auto defaultMap=scene.value("defaultMap",std::string{});
            if (!defaultMap.empty() && !findSceneMap(scene.at("objects"),defaultMap))
                throw std::runtime_error("Unavailable default map: "+defaultMap);
            const auto backgroundMap=scene.value("backgroundMap",std::string{});
            if (!backgroundMap.empty()) {
                const auto background=readJson(scenePath(scene.at("backgroundScene").get_ref<const std::string&>()));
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

Document::Document(fs::path file) : path(std::move(file)), disk_(readText(path)), saved_(Json::parse(disk_)) {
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

void Document::save() {
    if (!dirty()) return;
    if (readText(path) != disk_) throw std::runtime_error("Scene was changed externally. Save a recovery copy before reopening.");
    writeJson(path, data);
    disk_ = readText(path);
    saved_ = data;
}
}
