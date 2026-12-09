#include "Studio/MapPlacement.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace cn::studio {
namespace {

using Rule = MoveObject::Rule;

Rule furnitureRule(FurnitureKind kind) {
    switch (kind) {
    case FurnitureKind::FloorTexture: return Rule::FloorTexture;
    case FurnitureKind::WallTexture: return Rule::Wall;
    case FurnitureKind::Ceiling: return Rule::Ceiling;
    case FurnitureKind::FloorObject: return Rule::Floor;
    }
    return Rule::Floor;
}

SDL_FRect translated(SDL_FRect rect, SDL_FPoint delta) {
    rect.x += delta.x;
    rect.y += delta.y;
    return rect;
}

const TileLayer* layer(const Map2D& map, std::string_view name) {
    const auto found = std::find_if(map.back.begin(), map.back.end(), [&](const auto& entry) { return entry.name == name; });
    return found == map.back.end() ? nullptr : &*found;
}

bool hasTile(const TileLayer* layer, int x, int y) {
    return layer && x >= 0 && x < layer->width && y >= 0 && y < layer->height &&
        (layer->cells[y * layer->width + x] & 0x0FFFFFFFu);
}

bool overlaps(SDL_FRect a, SDL_FRect b) {
    return a.w>0 && a.h>0 && b.w>0 && b.h>0 &&
        a.x<b.x+b.w && a.x+a.w>b.x && a.y<b.y+b.h && a.y+a.h>b.y;
}

bool intersects(SDL_FRect rect, const std::vector<SDL_FRect>& obstacles) {
    return std::any_of(obstacles.begin(), obstacles.end(), [&](const auto& entry) {
        return overlaps(rect, entry);
    });
}

SDL_FRect spawnBounds(const Map2D& map) {
    return {map.spawn.x - map.playerFootprint.x / 2, map.spawn.y - map.playerFootprint.y * map.playerFootAnchorY,
            map.playerFootprint.x, map.playerFootprint.y};
}

std::string_view placementProblem(const Map2D& map, const MoveObject& object, SDL_FRect box) {
    if (box.w<=0 || box.h<=0) return "Некорректный размер объекта";
    if (box.x < 0 || box.y < 0 || box.x + box.w > map.columns * map.tileWidth || box.y + box.h > map.rows * map.tileHeight)
        return "За пределами карты";
    if (object.rule==Rule::Bounds || object.rule==Rule::Ceiling) return {};

    const auto floor = layer(map, "floor");
    const auto walls = layer(map, "walls");
    const int firstX = int(box.x / map.tileWidth), firstY = int(box.y / map.tileHeight);
    const int lastX = int(std::ceil((box.x + box.w) / map.tileWidth));
    const int lastY = int(std::ceil((box.y + box.h) / map.tileHeight));
    bool anyWall = intersects(box, map.walls) || intersects(box, map.wallCollision);
    bool completeFloor = true;
    const auto surface=wallFace(map,firstX,firstY);
    bool wallAnchor = surface.value_or(false);
    const SDL_FRect anchorCell{float(firstX * map.tileWidth), float(firstY * map.tileHeight),
                              float(map.tileWidth), float(map.tileHeight)};
    if (!surface) wallAnchor = intersects(anchorCell,map.walls) || intersects(anchorCell,map.wallCollision);
    for (int row = firstY; row < lastY; ++row) for (int col = firstX; col < lastX; ++col) {
        anyWall = anyWall || hasTile(walls, col, row);
        completeFloor = completeFloor && (!floor || hasTile(floor, col, row));
    }

    if (object.rule == Rule::Wall && !wallAnchor) return "Нужна стена";
    if (object.rule == Rule::WallOpening && !anyWall) return "Для проёма нужна стена";
    if ((object.rule==Rule::Floor || object.rule==Rule::FloorTexture) && (anyWall || !completeFloor))
        return "Нужен свободный пол";
    if (object.rule==Rule::FloorTexture) return {};

    for (const auto& [id, furniture] : map.furniture) {
        const auto surface = object.rule == Rule::Wall ? "wall" : "floor";
        if (furniture.surface==surface && furniture.kind!=FurnitureKind::FloorTexture && overlaps(box,furniture.footprint))
            return "Место занято мебелью";
    }
    if (object.rule == Rule::Wall) return {};
    for (const auto& door : map.doors)
        if (overlaps(box, door.bounds)) return "Место занято дверью";
    const auto staticCount = map.obstacles.size() - std::min(map.obstacles.size(), map.wallCollision.size());
    const auto lastObstacle = object.rule == Rule::WallOpening ? map.obstacles.begin() + staticCount : map.obstacles.end();
    if (std::any_of(map.obstacles.begin(), lastObstacle, [&](const auto& rect) { return overlaps(box, rect); }))
        return "Место занято препятствием";
    for (const auto& obstacle : map.conditionalObstacles)
        if (obstacle.active && overlaps(box, obstacle.bounds)) return "Место занято препятствием";
    if (object.checkSpawn) {
        const auto start = spawnBounds(map);
        if (overlaps(box, playerCellBounds(map,map.spawn))) return "Здесь появляется игрок";
        for (const auto& [id, spawn] : map.spawns) {
            const SDL_FPoint delta{spawn.x - map.spawn.x, spawn.y - map.spawn.y};
            const auto body = translated(start, delta);
            if (overlaps(box, body)) return "Здесь точка появления";
        }
    }
    return {};
}

}

SDL_FRect playerCellBounds(const Map2D& map, SDL_FPoint position) {
    return {std::floor(position.x/map.tileWidth)*map.tileWidth,
            std::floor(position.y/map.tileHeight)*map.tileHeight,
            float(map.tileWidth),float(map.tileHeight)};
}

MovePosition furniturePosition(const Map2D& map,FurnitureKind kind,SDL_FPoint cells,SDL_FPoint anchor) {
    MoveObject object;
    object.rule=furnitureRule(kind);
    object.checkSpawn=kind==FurnitureKind::FloorObject;
    const SDL_FRect footprint{anchor.x,anchor.y,cells.x*map.tileWidth,cells.y*map.tileHeight};
    return {anchor,footprint,placementProblem(map,object,footprint)};
}

std::optional<SDL_FPoint> nearestFurniturePosition(const Map2D& map,FurnitureKind kind,SDL_FPoint cells,
                                                    SDL_FPoint anchor,bool keepExact) {
    if (!std::isfinite(anchor.x) || !std::isfinite(anchor.y) ||
        std::abs(anchor.x)>1e7 || std::abs(anchor.y)>1e7) return std::nullopt;
    MoveObject object;
    object.rule=furnitureRule(kind);
    object.checkSpawn=kind==FurnitureKind::FloorObject;
    const float width=cells.x*map.tileWidth,height=cells.y*map.tileHeight;
    const auto fits=[&](SDL_FPoint point) {
        return placementProblem(map,object,{point.x,point.y,width,height}).empty();
    };
    if (keepExact && fits(anchor)) return anchor;
    const auto centerX=int(std::floor(anchor.x/map.tileWidth)),centerY=int(std::floor(anchor.y/map.tileHeight));
    constexpr int radius=16;
    std::optional<SDL_FPoint> best;
    float nearest=std::numeric_limits<float>::max();
    for (int row=std::max(0,centerY-radius);row<=std::min(map.rows-int(std::ceil(cells.y)),centerY+radius);++row) {
        for (int col=std::max(0,centerX-radius);col<=std::min(map.columns-int(std::ceil(cells.x)),centerX+radius);++col) {
            const SDL_FPoint point{float(col*map.tileWidth),float(row*map.tileHeight)};
            const auto distance=std::hypot(point.x-anchor.x,point.y-anchor.y);
            if (distance<nearest && fits(point)) {
                nearest=distance;
                best=point;
            }
        }
    }
    return best;
}

bool snapsToGrid(const Json& node) {
    const auto type=sceneObjectType(node);
    return node.value("snapToGrid", node.contains("sprite") || type=="Furniture" || type=="Door2D" || type=="Player");
}

namespace {
float snapAxis(double value, int tile, MoveObject::Snap mode) {
    switch (mode) {
    case MoveObject::Snap::TileCenter: return float((std::floor(value/tile)+.5)*tile);
    case MoveObject::Snap::TileOrigin: return float(std::round(value/tile)*tile);
    case MoveObject::Snap::Pixel: return float(std::round(value));
    case MoveObject::Snap::Free: return float(value);
    }
    return float(value);
}
}

SDL_FPoint snapToGrid(const Map2D& map, const Json& node, double x, double y) {
    const auto mode=sceneObjectType(node)=="Player"?MoveObject::Snap::TileCenter:MoveObject::Snap::TileOrigin;
    return {snapAxis(x,map.tileWidth,mode),snapAxis(y,map.tileHeight,mode)};
}

MoveObject movingObject(const Map2D& map, const Json& node, bool includeSprites) {
    MoveObject result;
    const auto id = node.at("id").get<std::string>();
    const auto type = sceneObjectType(node);
    const bool autoSpawn=type=="Player" && node.value("useMapSpawn",false);
    const auto x=autoSpawn?map.spawn.x:node.at("x").get<float>();
    const auto y=autoSpawn?map.spawn.y:node.at("y").get<float>();
    result.origin = {x, y};
    result.footprint = {x, y, node.value("width", 12.f), node.value("height", 12.f)};
    if (includeSprites)
        for (const auto& sprite : map.sprites)
            if (sprite.objectId == id) result.sprites.push_back(sprite);

    if (node.contains("wall")) {
        const auto shape=readWallComponent(node);
        result.footprint={x,y,float(shape.columns*map.tileWidth),float((shape.faceRows+shape.capRows)*map.tileHeight)};
        result.snap=MoveObject::Snap::TileOrigin;
        return result;
    }
    if (const auto furniture = map.furniture.find(id); furniture != map.furniture.end() && type != "Door2D" && type != "Player") {
        const auto& item = furniture->second;
        result.footprint = item.footprint;
        result.rule=furnitureRule(item.kind);
        result.snap = MoveObject::Snap::TileOrigin;
        result.checkSpawn = true;
    } else if (type == "Door2D") {
        const auto door = std::find_if(map.doors.begin(), map.doors.end(), [&](const auto& item) { return item.id == id; });
        if (door == map.doors.end()) throw std::runtime_error("Дверь отсутствует на карте");
        result.footprint = door->bounds;
        result.origin = {door->bounds.x, door->bounds.y};
        result.rule = door->cutsWall ? Rule::WallOpening : Rule::Door;
        result.snap = MoveObject::Snap::TileOrigin;
        result.checkSpawn = true;
        result.vertical = door->vertical;
        const auto& sprite = door->open ? door->openSprite : door->closedSprite;
        if (includeSprites && !sprite.image.empty()) result.sprites.push_back(sprite);
    } else if (type == "Player") {
        result.footprint = {x-map.tileWidth/2.f,y-map.tileHeight/2.f,float(map.tileWidth),float(map.tileHeight)};
        result.rule = Rule::Floor;
        result.snap = MoveObject::Snap::TileCenter;
        if (includeSprites && !map.playerImage.empty())
            result.sprites.push_back(playerSprite(map,result.origin,map.playerFacing));
    } else if (type == "Light2D" || type == "Light" || (type == "Object" && node.contains("lightSource"))) {
        result.footprint = {x, y, 1, 1};
    } else if (type == "Interaction2D" && node.contains("footprint")) {
        const auto& body = node.at("footprint");
        result.footprint = {x + body.at(0).get<float>(), y + body.at(1).get<float>(), body.at(2), body.at(3)};
        result.rule = Rule::Floor;
        result.checkSpawn = true;
    }
    if (node.contains("snapToGrid") || node.at("type")=="Object") {
        if (!snapsToGrid(node)) result.snap=MoveObject::Snap::Free;
        else if (result.snap!=MoveObject::Snap::TileCenter) result.snap=MoveObject::Snap::TileOrigin;
    }
    return result;
}

MovePosition movePosition(const Map2D& map, const MoveObject& object, double x, double y) {
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7 || std::abs(y) > 1e7)
        return {object.origin, object.footprint, "Некорректная позиция"};
    const SDL_FPoint position{snapAxis(x,map.tileWidth,object.snap),snapAxis(y,map.tileHeight,object.snap)};
    auto footprint=translated(object.footprint,{position.x-object.origin.x,position.y-object.origin.y});
    if (object.snap==MoveObject::Snap::TileCenter) {
        footprint=playerCellBounds(map,position);
        const auto current=playerCellBounds(map,object.origin);
        if (footprint.x==current.x && footprint.y==current.y) return {object.origin,footprint,{}};
    }
    return {position, footprint, placementProblem(map, object, footprint)};
}

SceneObjectMove prepareSceneObjectMove(const Project& project, const Document& document,
                                       const Map2D& visible,const std::string& id,bool previewVisibility) {
    if (project.locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    const auto* map=sceneOwner(document.data.at("objects"),id);
    if (map && map->at("type")!="Map2D") map=nullptr;
    const auto* node=map?findNode(document.data.at("objects"),id):nullptr;
    if (!node || !node->contains("x") || !node->contains("y"))
        throw std::runtime_error("Укажите объект на карте");
    if (document.editorLocked.contains(id) || !node->value("enabled",true))
        throw std::runtime_error("Объект заблокирован или отключён");
    SceneObjectMove move{movingObject(visible,*node),loadSceneMap2D(project,document.data.at("objects"),*map,id),{}};
    const auto game=variableDefaults(project.data),scene=variableDefaults(document.data);
    applyPlacementVariables(move.backdrop,game,scene);
    if (previewVisibility && !document.editorHidden.empty()) {
        move.editorPreview=loadSceneMap2D(project,document.data.at("objects"),*map,id,document.editorHidden);
        applyPlacementVariables(*move.editorPreview,game,scene);
    }
    return move;
}

bool moveSceneObject(const Project& project, Document& document, const std::string& idName, double x, double y) {
    const auto* map=sceneOwner(document.data.at("objects"),idName);
    if (map && map->at("type")!="Map2D") map=nullptr;
    if (!map) throw std::runtime_error("Откройте редактируемую 2D-карту");
    auto world=loadSceneMap2D(project,document.data.at("objects"),*map);
    applyPlacementVariables(world,variableDefaults(project.data),variableDefaults(document.data));
    const auto prepared=prepareSceneObjectMove(project,document,world,idName);
    const auto& object=prepared.object;
    const auto target=movePosition(prepared.backdrop,object,x,y);
    if (target.position.x==object.origin.x && target.position.y==object.origin.y &&
        std::isfinite(x) && std::isfinite(y) && std::abs(x)<1e7 && std::abs(y)<1e7) return false;
    if (!target.problem.empty()) throw std::runtime_error(std::string(target.problem));
    document.change([&](Json& data) {
        auto& current=*cn::findNode(data.at("objects"),idName);
        cn::studio::setObjectPosition(current,target.position.x,target.position.y);
        if (current.contains("wall")) {
            const auto* owner=sceneOwner(data.at("objects"),idName);
            loadSceneMap2D(project,data.at("objects"),*owner);
        }
    });
    return true;
}

void setObjectPosition(Json& node,std::optional<double> x,std::optional<double> y) {
    if (x || y) node.erase("useMapSpawn");
    if (x) node["x"]=*x;
    if (y) {
        const auto type=node.value("type",std::string{});
        if ((type=="Light2D" || type=="Light") && node.contains("shadow_origin_y"))
            node["shadow_origin_y"]=node.at("shadow_origin_y").get<double>()+*y-node.value("y",0.);
        node["y"]=*y;
    }
}

void applyPlacementVariables(Map2D& map, const Json& game, const Json& scene) {
    for (auto& door : map.doors)
        if (door.openWhen) door.open = variable(*door.openWhen, game, scene).get<bool>() == door.openWhenValue;
    applyLightConditions(map,game,scene);
    for (auto& obstacle : map.conditionalObstacles)
        obstacle.active = variable(obstacle.activeWhen, game, scene).get<bool>() == obstacle.activeWhenValue;
}

}
