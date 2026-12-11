#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace cn {
namespace fs = std::filesystem;
using Json = nlohmann::json;

inline bool jsonStringEquals(const Json& value,std::string_view expected) {
    const auto* text=value.get_ptr<const Json::string_t*>();
    return text && std::string_view(*text)==expected;
}

struct Project;
struct MapAssetCatalog;
inline constexpr auto scriptAssetsDirectory = "Assets/Scripts";

std::optional<float> parseDecimalFloat(std::string_view text);
std::string readText(const fs::path& path);
Json readJson(const fs::path& path);
void writeText(const fs::path& path, std::string_view text);
void writeDurableText(const fs::path& path, std::string_view text);
void writeJson(const fs::path& path, const Json& value);
using JsonWriter=std::function<void(const fs::path&,const Json&)>;
bool containsPath(const fs::path& base, const fs::path& candidate);
Json* findNode(Json& nodes, std::string_view id);
const Json* findNode(const Json& nodes, std::string_view id);
const Json* sceneOwner(const Json& nodes,std::string_view id);
const Json* topDownMechanic(const Json& nodes,std::string_view id);
const Json* mechanicMember(const Json& mechanic,std::string_view type);
const Json* mechanicMainCamera(const Json& mechanic,bool activeOnly=false);
const Json* mechanicMainCamera(const Json& nodes,const Json& mechanic,bool activeOnly=false);
bool canUseMechanicMainCamera(const Json& nodes,const Json& mechanic,const Json& camera);
bool hasCameraComponent(const Json& node);
struct CrtScanlines {
    bool enabled=true;
    double pitch=12., thickness=4., opacity=23., softness=1.25, offset=0.;
    bool operator==(const CrtScanlines&) const=default;
};
std::optional<CrtScanlines> readCrtScanlines(const Json& node);
bool hasCameraTargetPosition(const Json& node);
const Json& componentSettings(const Json& node,std::string_view component);
bool canFollowObject(const Json& nodes,const Json& camera,const Json& target);
const Json* cameraFollowTarget(const Json& nodes,const Json& camera);
bool cameraFollowsLegacyPlayer(const Json& camera);
void normalizeMechanicObjects(Json& nodes);
const Json* maplessMechanicCamera(const Json& nodes,bool borrowedOnly=false);
bool isMechanicMap(const Json& nodes,std::string_view id);
const Json& mapItemRoot(const Json& nodes,const Json& map);
const Json* findSceneMap(const Json& nodes,std::string_view id={});
const Json& mapTileSource(const Json& map);
Json& mapTileSource(Json& map);
inline constexpr int maxMapCellsPerAxis=4096;
struct MapGridSize { int columns, rows; };
MapGridSize readMapGridSize(const Json& dimensions);
MapGridSize mapGridSize(const Project& project,const Json& map);
inline constexpr int minTileSizeOverride=8, maxTileSize=128;
int readTileSize(const Json& value,int minimum=minTileSizeOverride);
struct MapTilePixels { int width, height; };
MapTilePixels mapTilePixels(const Project& project,const Json& map);
bool isTileLayerObject(const Json& node);
bool isTileObject(const Json& node);
inline constexpr int maxTileLayerOrder=100000;
int tileLayerOrder(const Json& settings);
void normalizeTileObjects(Json& nodes);
bool isMapFile(const Json& data);
bool sceneRoot(const Json& node);
const Json* novelViewCanvas(const Json& objects,const Json& novel);
struct WallComponent { int columns, faceRows, capRows; };
WallComponent readWallComponent(const Json& object);
std::string sceneObjectType(const Json& node);
std::vector<std::uint8_t> wallCells(const Json& map, const Json& edits);

struct ApplicationSettings {
    std::string displayName,publisher,description,icon;
    int buildNumber=0;
};

struct ApplicationIcon {
    int size;
    std::vector<std::uint8_t> rgba;
};

ApplicationIcon readApplicationIcon(const fs::path& path);

struct Project {
    struct CreationOptions {
        bool currentSceneFormat=false;
        bool inheritPackageName=true;
    };

    fs::path manifest;
    Json data;
    std::shared_ptr<const MapAssetCatalog> mapAssetCatalog{};

    static Project open(const fs::path& path);
    static Project create(const fs::path& directory, const std::string& name, const fs::path& starter);
    static Project create(const fs::path& directory, const std::string& name, const fs::path& folder,
                          const fs::path& starter,bool currentSceneFormat=false);
    static Project create(const fs::path& directory, const std::string& name, const fs::path& folder,
                          const fs::path& starter,CreationOptions options);
    static bool validFolderName(const fs::path& folder);
    fs::path root() const { return manifest.parent_path(); }
    fs::path asset(const std::string& relative) const;
    fs::path scenePath(std::string_view id) const;
    Json readScene(std::string_view id) const;
    void indexMapAssets();
    std::string name() const { return data.at("name"); }
    std::string language() const {
        const auto configured=data.value("language",std::string{});
        return configured.empty()?"en":configured;
    }
    std::string startupScene() const { return data.at("startup").at("scene"); }
    bool showEngineLogo() const;
    ApplicationSettings applicationSettings() const;
    fs::path applicationIconPath(std::string_view icon) const;
    bool locked() const { return data.value("runtime", std::string{}) == "locked"; }
    Json validate() const;
};

Json readMapFile(const Project& project,const std::string& path);
struct MapResource {
    std::string path;
    Json data;
};
MapResource readMapResource(const Project& project,const Json& instance);
Json mapInstanceProperties(const Json& map);
void loadSceneMapFiles(const Project& project,Json& scene,bool allowMissing=false);

struct Document {
    struct LinkedScenes {
        std::vector<std::string> ids;
        std::string origin;
        bool applied=true;
        bool saved=false;
        bool retained=true;
        std::uint64_t operation=0;
    };
    using HistoryGroup = std::shared_ptr<LinkedScenes>;
    struct PreparedEdit {
        Json data;
        std::string backward,forward;
    };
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
    const Json& savedData() const { return saved_; }

    bool dirty() const;
    Document fork() const;
    void change(const std::function<void(Json&)>& edit);
    void replace(Json updated,HistoryGroup group={});
    std::optional<PreparedEdit> prepareReplace(Json updated) const;
    void applyReplace(PreparedEdit edit,HistoryGroup group={});
    HistoryGroup historyGroup(bool redo);
    std::uint64_t historyOperation(bool redo);
    bool hasGroupedHistory() const;
    void reserveHistoryStep(bool redo);
    std::optional<Json> previewHistoryStep(bool redo);
    void applyHistoryStep(bool redo,Json updated);
    bool undo();
    bool redo();
    void rebaseCurrent(Json normalized);
    void save(const std::function<void(Json&)>& saveAssets={});
    void markSaved(std::string revision,Json snapshot);
    void bindSavedFile(fs::path file);

private:
    Document()=default;
    struct HistoryEntry {
        std::string backward,forward;
        HistoryGroup group;
        std::uint64_t operation;
    };
    void pruneHistory();
    void limitHistory();
    void transferHistoryStep(bool redo);
    bool stepHistory(bool redo);
    std::string disk_;
    Json saved_;
    std::vector<HistoryEntry> undo_, redo_;
};
}
