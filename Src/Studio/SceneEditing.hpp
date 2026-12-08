#pragma once

#include "Core/Project.hpp"
#include "World/Map2D.hpp"

namespace cn::studio {

void validateObjectAudio(const Project& project, const Json& node, const Json& scene);
void setObjectComponent(const Project& project, Document& document, const std::string& id, const std::string& key,
                        const Json& value);
Json objectPrefab(const Project& project,const std::string& asset);
Json prefabFromObject(const Json& object);
void refreshObjectPrefab(const Project& project,Document& document,const std::string& id);
void convertFurniture(const Project& project, Document& document, const std::string& id);
std::string furnitureOrientation(const Project& project, const Json& definition);
void placeFurnitureAsset(const Project& project, Document& document, const std::string& file, const std::string& id,
                         std::optional<SDL_FPoint> anchor={});
bool attachTileset(const Project& project, Document& document, const std::string& asset);
void paintTile(const Project& project, Document& document, const std::string& layer, int x, int y, std::uint32_t gid);
void paintTiles(const Project& project, Document& document, const std::string& layer,
                std::span<const RoomCell> cells, std::uint32_t gid);

}
