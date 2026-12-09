#pragma once

#include "Core/Prefab.hpp"
#include "Core/Project.hpp"
#include "World/Map2D.hpp"

namespace cn::studio {

inline constexpr auto mapFileDraftField="mapFileDraft";

void validateObjectAudio(const Project& project, const Json& node, const Json& scene);
void setObjectComponent(const Project& project, Document& document, const std::string& id, const std::string& key,
                        const Json& value);
using cn::objectPrefab;
using cn::prefabFromObject;
void refreshObjectPrefab(const Project& project,Document& document,const std::string& id);
void convertFurniture(const Project& project, Document& document, const std::string& id);
std::string furnitureOrientation(const Project& project, const Json& definition);
void placeFurnitureAsset(const Project& project, Document& document, const std::string& file, const std::string& id,
                         std::optional<SDL_FPoint> anchor={});
bool attachTileset(const Project& project, Document& document, const std::string& asset);
void transferTileMapSource(Json& from,Json& to);
void normalizeMapSource(Json& map);
std::string newMapAssetId();
Json newEditableMapAsset(const std::string& owner);
Json makeTopDownMechanic(const std::string& id,Json map,int tileSize);
Json makeTileLayer(const std::string& id,const std::string& name,int order=0,bool collision=false);
Json mapFileData(const Json& node,const Json& scene,const Json* stored=nullptr,Json* aliases=nullptr);
std::string nextMapFile(const Project& project,const Json& scene);
void assignNewMapFile(const Project& project,const Json& scene,Json& map);
std::string bindMapFile(const Project& project,Json& scene,const std::string& target,const std::string& path);
void addMapInstance(const Project& project,Document& document,const std::string& id,const std::string& path);
void loadMapAssetDraft(const Project& project,Json& node);
void loadMapAssetDrafts(const Project& project,Json& scene);
bool needsMapAssetSave(const Project& project,const Json& node,const Json* scene=nullptr,const Json* savedScene=nullptr);
bool hasUnsavedMapAssets(const Project& project,const Json& scene,const Json* savedScene=nullptr);
void saveMapAsset(const Project& project,const Json& node,const JsonWriter& write=writeJson);
void saveSceneMapAssets(const Project& project,Json& scene,const JsonWriter& write=writeJson,const Json* savedScene=nullptr);
void paintTile(const Project& project, Document& document, const std::string& layer, int x, int y, std::uint32_t gid);
void paintTiles(const Project& project, Document& document, const std::string& layer,
                std::span<const RoomCell> cells, std::uint32_t gid,const Json& smartTile={});

}
