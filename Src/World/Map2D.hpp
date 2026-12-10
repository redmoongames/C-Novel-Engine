#pragma once

#include "Core/Project.hpp"
#include "Core/Gameplay.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/TileChunks.hpp"
#include "World/Lighting.hpp"
#include "World/Rooms.hpp"

#include <map>
#include <list>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace cn {

struct FrameProfile;

struct TileAtlas {
    std::uint32_t first;
    int count, columns, width, height, spacing, margin;
    fs::path image, definition;
    std::optional<SDL_FRect> tileBounds;
};

struct TileLayer {
    struct Appearance {
        std::uint32_t gid;
        std::vector<std::uint32_t> frames;
        unsigned fps=0;
    };
    std::string name;
    int width, height;
    std::vector<std::uint32_t> cells;
    bool authored=false;
    std::string role;
    int orderInLayers=0;
    std::unordered_map<std::size_t,Appearance> appearances;
    struct Stream {
        TileChunkLayer definition;
        struct CachedChunk {
            std::pair<int,int> cell;
            std::vector<std::uint32_t> tiles;
        };
        mutable std::list<CachedChunk> cache;
        std::uint32_t tile(int x,int y) const;
    };
    std::shared_ptr<Stream> streamed;

    std::uint32_t displayedTile(std::size_t slot,std::uint64_t timeMs) const;
};

inline constexpr auto editableMapFormat="cnovels-map";
inline constexpr auto mapAssetDraftField="mapAssetDraft";

enum class FurnitureKind { WallTexture, FloorTexture, Ceiling, FloorObject };

FurnitureKind furnitureKind(const Json& definition);
std::optional<FurnitureKind> spritePlacement(const Json& sprite);
std::string_view spritePlacementName(FurnitureKind kind);
SDL_FPoint furnitureCells(const Json& definition,const std::string& orientation);

struct MapSprite {
    enum class Plane { Depth, Surface, Ceiling };
    SDL_FRect bounds;
    fs::path image;
    float depth;
    std::optional<SDL_FRect> source;
    bool flipX = false;
    std::string objectId;
    int layer = 0;
    Plane plane = Plane::Depth;
    std::optional<SDL_FRect> cover;
    float coveredOpacity = .5f;
    float opacity = 1.f;
    float rotation=0.f;
    SDL_FPoint rotationCenter{};
    bool flipY=false;
    int sortingLayer=0,sortingOrder=0;
    std::optional<SDL_Color> fallback;
};

struct MapDoor {
    std::string id;
    SDL_FRect bounds;
    MapSprite closedSprite, openSprite;
    bool open;
    std::optional<VariableRef> openWhen;
    bool cutsWall = false;
    bool vertical = false;
    bool openWhenValue = true;
    int layer = 0;
};

struct MapLight {
    std::string id;
    SDL_FPoint position;
    SceneLight emitter;
    bool enabled;
    std::optional<VariableRef> enabledWhen;
    bool enabledWhenValue = true;
    int layer = 0;
    bool conditionMet = true;
    std::optional<SDL_FRect> combatSafeArea;
    std::vector<std::string> phases;
    float flicker=0.f,flickerHz=7.f;

    void translate(SDL_FPoint delta);
    bool active() const { return enabled && conditionMet; }
};

struct MapObstacle {
    SDL_FRect bounds;
    VariableRef activeWhen;
    bool activeWhenValue;
    bool active = true;
};

struct MapFurniture {
    SDL_FRect artwork, footprint;
    std::string surface;
    FurnitureKind kind=FurnitureKind::FloorObject;
    std::optional<SDL_FPoint> spriteAnchor;

    SDL_FPoint feet() const;
    void translate(SDL_FPoint delta);
};

struct MapProp {
    SDL_FPoint position;
    std::size_t obstacle;
    std::optional<std::size_t> caster;
};

struct MapPropArtwork {
    MapFurniture furniture;
    std::vector<MapSprite> sprites;
    bool castsShadow=false;
};

struct MapPlaceholder {
    SDL_FRect bounds;
    int layer;
    std::string objectId;
};

struct MapInteractionArea {
    SDL_FRect bounds;
    float reach=0.f;
};

struct Map2D {
    int tileWidth = 16, tileHeight = 16, columns = 0, rows = 0;
    SDL_Color floor{64, 50, 50, 255};
    SDL_Color ambient{255, 255, 255, 255};
    SDL_Color gridColor{160,170,182,55};
    float gridWidth=1;
    bool tiled = false, lighting = false;
    bool lamp = false, drawPlayer = true, animatedTiles = false;
    int layer = 0, playerLayer = 0;
    SDL_Point playerFacing{0,1};
    SDL_FPoint spawn{64, 64};
    std::map<std::string, SDL_FPoint> spawns;
    fs::path playerImage;
    std::string playerObjectId;
    float playerSpeed = 86.f;
    float playerFootAnchorY = .5f;
    SDL_FPoint playerFootprint{8, 8};
    SDL_FPoint playerAnchor{12, 27};
    SDL_FPoint playerSize{24, 28};
    int walkFrames = 0;
    float walkCycle = .43f;
    std::optional<SDL_FRect> playerSource;
    std::vector<TileAtlas> atlases;
    std::vector<TileLayer> back, front;
    std::vector<MapSprite> sprites;
    std::map<std::string, MapFurniture> furniture;
    std::map<std::string, MapProp, std::less<>> props;
    std::vector<SDL_FRect> walls, wallCollision, obstacles, casters;
    std::vector<MapPlaceholder> placeholders;
    std::vector<MapDoor> doors;
    std::vector<MapObstacle> conditionalObstacles;
    std::vector<MapInteractionArea> authoredInteractionAreas;
    std::unordered_set<std::uint32_t> unlitWallTiles;
    std::map<int,bool> wallComponents;
    std::vector<WallLightReceiver> wallReceivers;
    std::vector<MapLight> lights;
    std::optional<RoomWorld> room;
};

const Json* findMap2D(const Json& nodes,std::string_view id={});
const Json* sceneMap(const Json& scene,std::string_view requested={});
const Json* editingMap(const Document& document);
std::optional<bool> wallFace(const Map2D& map,int column,int row);
Map2D loadMap2D(const Project& project,const Json& mapNode,std::string_view omittedObject={},
                const std::set<std::string>& hidden={},const Json* sceneVariables=nullptr);
Json sceneMapChildren(const Json& nodes,const Json& map);
Map2D loadSceneMap2D(const Project& project,const Json& nodes,const Json& map,std::string_view omittedObject={},
                     const std::set<std::string>& hidden={},const Json* sceneVariables=nullptr);
MapLight readMapLight(const Json& node);
MapLight readObjectLight(const Json& object);
void applyLightConditions(Map2D& map, const Json& game, const Json& scene,std::string_view phase={});
bool combatSafeAt(const Map2D& map,SDL_FPoint position);
SDL_FRect doorBounds(const Json& node, int tileWidth, int tileHeight);
SDL_FRect mapInteractionBounds(const Map2D& map,const Json& node);
MapSprite playerSprite(const Map2D& map, SDL_FPoint position, SDL_Point facing, float walkTime = 0.f);
bool canWalk(const Map2D& map, SDL_FRect body);
MapPropArtwork readMapProp(const Project& project,const Map2D& map,const Json& object);
std::vector<MapSprite> previewObjectState(const Project& project,const Json& node,std::string_view state,int tileSize);
void addMapProp(Map2D& map,const std::string& id,SDL_FPoint position,MapPropArtwork artwork);
void moveMapProp(Map2D& map,const std::string& id,SDL_FPoint position);
void removeMapProp(Map2D& map,const std::string& id);
float cameraOffset(float center, float frame, float world);
SDL_FPoint cameraTargetPosition(const Map2D& map,const Json& object);

struct MapViewport {
    SDL_FPoint origin;
    int width, height;
    float scale = 1.f;
    LayerMask layers = allLayers;
    std::string_view suppressedObject{};
    std::span<const std::string_view> suppressedSelection{}; // Sorted object IDs.
    bool showImplicitPlayer = true;
    struct Colors {
        std::optional<SDL_Color> floor, light;
        std::span<const std::string> lightIds{};
    } colors{};
    std::optional<std::uint64_t> tileTimeMs;
    fs::path referenceImage;
    SDL_FPoint referencePosition{};
    float referenceOpacity=1.f;
    bool showTiles=true;
};

void drawMapGeometry(SDL_Renderer* renderer,const Map2D& map,const MapViewport& view,SDL_FPoint player,
                     std::span<const MapInteractionArea> interactions);

class MapRenderer {
public:
    void draw(SDL_Renderer* renderer, const Map2D& map, MapViewport view, SDL_FPoint player,
              SDL_Point facing, bool lighting = true, float walkTime = 0.f,
              std::span<const MapSprite> dynamicSprites = {},std::span<const SceneLight> playerLights = {},
              FrameProfile* profile=nullptr);
    SDL_Texture* image(SDL_Renderer* renderer, const fs::path& path);

private:
    using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
    std::map<fs::path, Texture> images_;
    std::weak_ptr<const RoomRaster> roomRaster_;
    Texture roomTexture_{nullptr,SDL_DestroyTexture};
    SceneLighting lighting_;
};

}
