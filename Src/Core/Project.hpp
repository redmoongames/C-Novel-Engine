#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace cn {
namespace fs = std::filesystem;
using Json = nlohmann::json;
inline constexpr auto scriptAssetsDirectory = "Assets/Scripts";

std::string readText(const fs::path& path);
Json readJson(const fs::path& path);
void writeText(const fs::path& path, std::string_view text);
void writeJson(const fs::path& path, const Json& value);
bool containsPath(const fs::path& base, const fs::path& candidate);
Json* findNode(Json& nodes, std::string_view id);
const Json* findNode(const Json& nodes, std::string_view id);
const Json* sceneOwner(const Json& nodes,std::string_view id);
const Json* findSceneMap(const Json& nodes,std::string_view id={});
const Json& mapTileSource(const Json& map);
Json& mapTileSource(Json& map);
bool isTileLayerObject(const Json& node);
bool isTileObject(const Json& node);
inline constexpr int maxTileLayerOrder=100000;
int tileLayerOrder(const Json& settings);
void normalizeTileObjects(Json& nodes);
bool isMapFile(const Json& data);
bool sceneRoot(const Json& node);
struct WallComponent { int columns, faceRows, capRows; };
WallComponent readWallComponent(const Json& object);
std::string sceneObjectType(const Json& node);
std::vector<std::uint8_t> wallCells(const Json& map, const Json& edits);

struct Project {
    fs::path manifest;
    Json data;

    static Project open(const fs::path& path);
    static Project create(const fs::path& directory, const std::string& name, const fs::path& starter);
    static Project create(const fs::path& directory, const std::string& name, const fs::path& folder,
                          const fs::path& starter);
    static bool validFolderName(const fs::path& folder);
    fs::path root() const { return manifest.parent_path(); }
    fs::path asset(const std::string& relative) const;
    fs::path scenePath(std::string_view id) const;
    Json readScene(std::string_view id) const;
    std::string name() const { return data.at("name"); }
    std::string startupScene() const { return data.at("startup").at("scene"); }
    bool locked() const { return data.value("runtime", std::string{}) == "locked"; }
    Json validate() const;
};

Json readMapFile(const Project& project,const std::string& path);
void loadSceneMapFiles(const Project& project,Json& scene,bool allowMissing=false);

struct Document {
    explicit Document(fs::path file,const std::function<void(Json&)>& loadAssets={});
    fs::path path;
    Json data;
    std::string selected = "scene";
    std::string editorMap;
    std::vector<std::string> additionalSelected;
    bool isSelected(std::string_view id) const;
    std::vector<std::string> selection() const;
    void selectObject(std::string id);
    void retainExistingSelection();
    std::set<std::string> editorHidden, editorLocked;
    bool isEditorHidden(const std::string& id) const;
    const std::string& baseRevision() const { return disk_; }

    bool dirty() const;
    void change(const std::function<void(Json&)>& edit);
    bool undo();
    bool redo();
    void save(const std::function<void(Json&)>& saveAssets={});
    void bindSavedFile(fs::path file);

private:
    std::string disk_;
    Json saved_;
    std::vector<Json> undo_, redo_;
};
}
