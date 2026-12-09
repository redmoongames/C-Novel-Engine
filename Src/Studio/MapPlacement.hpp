#pragma once

#include "World/Map2D.hpp"

namespace cn::studio {

struct MoveObject {
    enum class Rule { Bounds, Floor, FloorTexture, Wall, Ceiling, Door, WallOpening };

    enum class Snap { Free, Pixel, TileOrigin, TileCenter };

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

struct SceneObjectMove {
    MoveObject object;
    Map2D backdrop;
    std::optional<Map2D> editorPreview;

    Map2D& preview() { return editorPreview?*editorPreview:backdrop; }
};

SceneObjectMove prepareSceneObjectMove(const Project& project, const Document& document,
                                       const Map2D& visible,const std::string& id,bool previewVisibility=false);

SDL_FRect playerCellBounds(const Map2D& map, SDL_FPoint position);
MovePosition furniturePosition(const Map2D& map,FurnitureKind kind,SDL_FPoint cells,SDL_FPoint anchor);
std::optional<SDL_FPoint> nearestFurniturePosition(const Map2D& map,FurnitureKind kind,SDL_FPoint cells,
                                                    SDL_FPoint anchor,bool keepExact);
MoveObject movingObject(const Map2D& map, const Json& node, bool includeSprites = true);
MovePosition movePosition(const Map2D& mapWithoutObject, const MoveObject& object, double x, double y);
bool snapsToGrid(const Json& node);
SDL_FPoint snapToGrid(const Map2D& map, const Json& node, double x, double y);
bool moveSceneObject(const Project& project, Document& document, const std::string& id, double x, double y);
void setObjectPosition(Json& node, std::optional<double> x, std::optional<double> y);
void applyPlacementVariables(Map2D& map, const Json& game, const Json& scene);

}
