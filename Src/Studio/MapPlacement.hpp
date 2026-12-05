#pragma once

#include "World/Map2D.hpp"

namespace cn::studio {

struct MoveObject {
    enum class Rule { Bounds, Floor, FloorTexture, Wall, Ceiling, Door, WallOpening };

    enum class Snap { Pixel, TileOrigin, TileCenter };

    Rule rule = Rule::Bounds;
    SDL_FPoint origin;
    SDL_FRect footprint;
    std::vector<MapSprite> sprites;
    Snap snap = Snap::Pixel;
    bool checkSpawn = false;
    bool vertical = false;
};

struct MovePosition {
    SDL_FPoint position;
    SDL_FRect footprint;
    std::string_view problem;
};

SDL_FRect playerCellBounds(const Map2D& map, SDL_FPoint position);
std::optional<SDL_FPoint> nearestFurniturePosition(const Map2D& map,FurnitureKind kind,SDL_FPoint cells,
                                                    SDL_FPoint anchor,bool keepExact);
MoveObject movingObject(const Map2D& map, const Json& node);
MovePosition movePosition(const Map2D& mapWithoutObject, const MoveObject& object, double x, double y);
void setObjectPosition(Json& node, std::optional<double> x, std::optional<double> y);
void applyPlacementVariables(Map2D& map, const Json& game, const Json& scene);

}
