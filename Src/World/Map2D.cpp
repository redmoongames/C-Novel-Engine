#include "World/Map2D.hpp"

#include "World/WorldItems.hpp"
#include "Core/Production.hpp"
#include "World/Navigation.hpp"
#include "Core/FrameProfile.hpp"
#include "Core/MapInstance.hpp"
#include "Core/SmartTile.hpp"

#include "stb_image.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <tuple>

namespace cn {
namespace {

constexpr auto gidMask = tileGidMask;

SDL_Color color(std::string_view hex) {
    unsigned value = 0;
    if ((hex.size()!=7 && hex.size()!=9) || hex.front()!='#') throw std::runtime_error("Expected #RRGGBB or #AARRGGBB color");
    const auto parsed = std::from_chars(hex.data() + 1, hex.data() + hex.size(), value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != hex.data() + hex.size()) throw std::runtime_error("Invalid RGB color");
    return {Uint8(value >> 16),Uint8(value >> 8),Uint8(value),hex.size()==9?Uint8(value >> 24):Uint8(255)};
}

SDL_FRect bounds(const Json& item, float width = 0, float height = 0) {
    return {item.value("x", 0.f), item.value("y", 0.f), item.value("width", width), item.value("height", height)};
}

fs::path projectFile(const Project& project, const fs::path& base, const std::string& path) {
    if (path.empty()) return {};
    const auto location = (base / fs::path(std::u8string(path.begin(), path.end()))).lexically_normal();
    if (!containsPath(project.root(), location)) throw std::runtime_error("Map reference is outside the project: " + path);
    return location;
}

Json properties(const Json& source) {
    auto result = Json::object();
    for (const auto& entry : source.value("properties", Json::array())) result[entry.at("name").get<std::string>()] = entry.at("value");
    return result;
}

template<class Cell>
void resizeMapCells(std::vector<Cell>& cells,MapGridSize previous,const Map2D& map) {
    if (previous.columns==map.columns && previous.rows==map.rows) return;
    std::vector<Cell> resized(std::size_t(map.columns)*map.rows);
    for (int y=0;y<previous.rows;++y) for (int x=0;x<previous.columns;++x) {
        const auto cell=cells[std::size_t(y)*previous.columns+x];
        if (!cell) continue;
        if (x>=map.columns || y>=map.rows) throw std::runtime_error("Новые границы карты обрезают тайлы или стены");
        resized[std::size_t(y)*map.columns+x]=cell;
    }
    cells=std::move(resized);
}

void loadTiled(Map2D& map,const Project& project,const Json& data,const fs::path& file,
               const Json& node,const Json& source,bool native) {
    if (data.value("orientation", std::string("orthogonal")) != "orthogonal" || data.value("infinite", false))
        throw std::runtime_error("Map2D requires a finite orthogonal Tiled map");
    map.floor = {0, 0, 0, 255};
    const auto rootName = node.value("objectAssetRoot", std::string{});
    const auto assetRoot = rootName.empty() ? file.parent_path().parent_path() : project.asset(rootName);
    const auto addAtlas = [&](const Json& reference, const fs::path& base) {
        const auto definition = reference.contains("source")
            ? projectFile(project, base, reference.at("source")) : file;
        const auto atlas = definition == file ? reference : readJson(definition);
        const auto columns = atlas.value("columns", 0);
        const auto width = atlas.value("tilewidth", 0), height = atlas.value("tileheight", 0);
        if (!atlas.contains("image") || columns < 1 || width < 1 || height < 1) return;
        const auto first = reference.at("firstgid").get<std::uint32_t>();
        const auto count = atlas.at("tilecount").get<int>();
        if (count < 1 || first == 0 || first > gidMask || std::uint32_t(count) > gidMask - first + 1)
            throw std::runtime_error("Invalid tile GID range: " + definition.string());
        for (const auto& entry : map.atlases)
            if (first < entry.first + entry.count && entry.first < first + count)
                throw std::runtime_error("Tile GID ranges overlap: " + definition.string());
        for (const auto& tile : atlas.value("tiles", Json::array())) {
            if (properties(tile).value("receivesWallLight", true)) continue;
            const auto id = tile.at("id").get<std::uint32_t>();
            if (id >= std::uint32_t(count)) throw std::runtime_error("Invalid tile ID: " + definition.string());
            map.unlitWallTiles.insert(first + id);
        }
        std::optional<SDL_FRect> tileBounds;
        const auto sizeX=data.value("tilewidth",map.tileWidth);
        const auto sizeY=data.value("tileheight",map.tileHeight);
        const auto tileSize=atlas.value("tilerendersize",std::string{});
        const auto offset=atlas.value("tileoffset",Json::object());
        if (tileSize=="tile" || !offset.empty() || (tileSize!="grid" && !native && file.extension()==".tmj" &&
            (width>sizeX || height>sizeY))) {
            const auto scaleX=float(map.tileWidth)/sizeX,scaleY=float(map.tileHeight)/sizeY;
            const auto drawWidth=tileSize=="grid"?float(map.tileWidth):width*scaleX;
            const auto drawHeight=tileSize=="grid"?float(map.tileHeight):height*scaleY;
            tileBounds=SDL_FRect{offset.value("x",0.f)*scaleX,
                map.tileHeight-drawHeight+offset.value("y",0.f)*scaleY,drawWidth,drawHeight};
        }
        map.atlases.push_back({first, count, columns, width, height, atlas.value("spacing", 0), atlas.value("margin", 0),
                               projectFile(project, definition.parent_path(), atlas.at("image")), definition,tileBounds});
    };
    const auto draft=source.find(mapAssetDraftField);
    const auto& edits=native&&draft!=source.end()?*draft:source;
    const auto stored=native&&draft==source.end()?data.value("tileContent",Json::object()):Json::object();
    for (const auto& reference : data.value("tilesets",Json::array())) addAtlas(reference, file.parent_path());
    for (const auto* content:{&stored,&edits})
        for (const auto& reference:content->value("extraTilesets",Json::array())) addAtlas(reference,project.root());
    std::sort(map.atlases.begin(), map.atlases.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const auto imported = node.value("sceneObjectLayers", Json::array());
    const auto collision = node.value("collisionConditions", Json::object());
    const auto movedCollisions = node.value("sceneCollisionIds", Json::array());
    for (const auto& layer : data.value("layers",Json::array())) {
        const auto name = layer.value("name", std::string{});
        const bool visible = layer.value("visible", true);
        if (layer.value("type", std::string{}) == "tilelayer" && visible) {
            TileLayer tiles{name, layer.at("width"), layer.at("height"), layer.at("data").get<std::vector<std::uint32_t>>()};
            const auto original=readMapGridSize(data);
            if (tiles.width != original.columns || tiles.height != original.rows ||
                tiles.cells.size() != std::size_t(original.columns) * original.rows)
                throw std::runtime_error("Tile layer dimensions differ from the map: " + name);
            for (const auto* content:{&stored,&edits}) {
                const auto overrides=content->value("tileEdits",Json::object());
                if (!overrides.contains(name)) continue;
                if (!overrides.at(name).is_object()) throw std::runtime_error("Tile overrides must be an object");
                for (const auto& [key, value] : overrides.at(name).items()) {
                    std::size_t index = 0;
                    const auto parsed = std::from_chars(key.data(), key.data() + key.size(), index);
                    if (parsed.ec != std::errc{} || parsed.ptr != key.data() + key.size() || index >= tiles.cells.size())
                        throw std::runtime_error("Tile override is outside the layer");
                    tiles.cells[index] = value.get<std::uint32_t>();
                }
            }
            resizeMapCells(tiles.cells,original,map);
            tiles.width=map.columns;
            tiles.height=map.rows;
            if (native && name=="walls") {
                for (int y=0;y<map.rows;++y) for (int x=0;x<map.columns;++x)
                    if (tiles.cells[y*map.columns+x]&gidMask)
                        map.wallCollision.push_back({float(x*map.tileWidth),float(y*map.tileHeight),float(map.tileWidth),float(map.tileHeight)});
            }
            auto& target = name == "props_front" || name == "overhead" ? map.front : map.back;
            target.push_back(std::move(tiles));
        }
        if (!layer.contains("objects") || std::find(imported.begin(), imported.end(), name) != imported.end()) continue;
        for (const auto& object : layer.at("objects")) {
            if (!object.value("visible", true)) continue;
            const auto type = object.value("type", std::string{});
            const auto label = object.value("name", std::string{});
            auto rect=bounds(object);
            const auto scaleX=float(map.tileWidth)/data.at("tilewidth").get<float>();
            const auto scaleY=float(map.tileHeight)/data.at("tileheight").get<float>();
            rect={rect.x*scaleX,rect.y*scaleY,rect.w*scaleX,rect.h*scaleY};
            if (name == "spawns" && !label.empty()) {
                map.spawns.emplace(label, SDL_FPoint{rect.x, rect.y});
                if (label == "start") map.spawn = {rect.x, rect.y};
            }
            if (name == "collision" && rect.w > 0 && rect.h > 0) {
                if (std::find(movedCollisions.begin(), movedCollisions.end(), object.at("id")) != movedCollisions.end()) continue;
                const auto condition = collision.find(std::to_string(object.at("id").get<int>()));
                if (condition != collision.end()) {
                    map.conditionalObstacles.push_back({rect, readVariableRef(condition->at("variable")),
                                                        condition->value("value", true)});
                } else if (type == "wall" || label == "Стена или пустота") map.wallCollision.push_back(rect);
                else map.obstacles.push_back(rect);
            }
            if (!visible || (name != "props_depth" && name != "lights" && !(name == "entities" && type == "door"))) continue;
            const auto props = properties(object);
            if (name == "props_depth" && props.contains("sprite")) {
                const auto depth = props.value("mount", std::string{}) == "ceiling"
                    ? std::numeric_limits<float>::infinity() : rect.y + rect.h + props.value("depth_offset", 0.f);
                MapSprite sprite{rect, projectFile(project, assetRoot, props.value("sprite_unlit", props.at("sprite").get<std::string>())), depth};
                if (props.contains("repair_prop") || props.value("sprite_frames", 1) > 1)
                    sprite.source = SDL_FRect{0, 0, rect.w, rect.h};
                map.sprites.push_back(std::move(sprite));
                if (props.contains("overlay_sprite"))
                    map.sprites.push_back({rect, projectFile(project, assetRoot, props.at("overlay_sprite")), depth});
            } else if (name == "props_depth" && type == "atlas_sprite") {
                const auto first = props.value("tileset_firstgid", 0u);
                const auto atlas = std::find_if(map.atlases.begin(), map.atlases.end(), [&](const auto& entry) { return entry.first == first; });
                if (atlas != map.atlases.end()) {
                    map.sprites.push_back({rect, atlas->image, rect.y + rect.h + props.value("depth_offset", 0.f),
                        SDL_FRect{props.at("source_x"), props.at("source_y"), props.at("source_width"), props.at("source_height")}});
                }
            } else if (name == "entities") {
                const auto rise = props.value("sprite_rise", 0.f);
                const SDL_FRect imageBounds{rect.x, rect.y - rise, rect.w, rect.h + rise};
                const bool hidden = props.value("hidden_fixture", false);
                map.doors.push_back({label, rect,
                    {imageBounds, hidden ? fs::path{} : projectFile(project, assetRoot, props.value("sprite_closed", std::string{})), rect.y + rect.h},
                    {imageBounds, hidden ? fs::path{} : projectFile(project, assetRoot, props.value("sprite_open", std::string{})), rect.y + rect.h},
                    props.value("starts_open", false)});
            } else if (name == "lights") {
                auto light = Json{{"id", label.empty() ? std::to_string(object.at("id").get<int>()) : label},
                                  {"x", rect.x}, {"y", rect.y}, {"enabled", true},
                                  {"shape", props.value("window_beam", false) ? "window" : "point"},
                                  {"radius", props.value("radius", 100.f)},
                                  {"intensity", std::clamp(props.value("intensity", .5f) * .36f, 0.f, 1.f)}};
                for (const char* key : {"color", "radius_y", "edge_softness", "shadow_origin_y"})
                    if (props.contains(key)) light[key] = props.at(key);
                map.lights.push_back(readMapLight(light));
            }
        }
    }
}

struct WallTiles {
    const Map2D& map;
    const TileLayer* floor;
    const TileLayer* walls;

    static std::uint32_t tile(const TileLayer* layer, int x, int y) {
        if (!layer || x < 0 || y < 0 || x >= layer->width || y >= layer->height) return 0;
        return layer->cells[y * layer->width + x] & gidMask;
    }

    std::optional<bool> surface(int x,int y) const {
        if (x<0 || y<0 || x>=map.columns || y>=map.rows) return {};
        const auto cell=map.wallComponents.find(y*map.columns+x);
        if (cell!=map.wallComponents.end()) return cell->second;
        if (const auto gid=tile(walls,x,y);gid) return !map.unlitWallTiles.contains(gid);
        return {};
    }

    bool open(int x,int y) const {
        if (x<0 || y<0 || x>=map.columns || y>=map.rows || surface(x,y)) return false;
        if (map.tiled) return tile(floor,x,y)!=0;
        const SDL_FPoint point{(x+.5f)*map.tileWidth,(y+.5f)*map.tileHeight};
        return std::ranges::none_of(map.walls,[&](const auto& wall){ return SDL_PointInRectFloat(&point,&wall); });
    }
    bool receivesLight(int x,int y) const { return surface(x,y).value_or(false); }
};

template<class Map,class Match>
auto findTileLayer(Map& map,Match matches) -> decltype(&map.back.front()) {
    for (auto* layers : {&map.back,&map.front})
        if (const auto layer=std::ranges::find_if(*layers,matches);layer!=layers->end()) return &*layer;
    return nullptr;
}

WallTiles wallTiles(const Map2D& map) {
    const auto find = [&](std::string_view name) {
        return findTileLayer(map,[&](const TileLayer& item){ return !item.streamed && (item.name==name || item.role==name); });
    };
    return {map,find("floor"),find("walls")};
}

float wallLightFalloff(float heightInTiles) {
    return 1.f / (1.f + .65f * heightInTiles);
}

std::optional<SceneLight> projectWallLight(const Map2D& map, const WallTiles& tiles, const MapLight& light) {
    const auto [x, y] = light.position;
    if (!(x >= 0.f && x < map.columns * map.tileWidth &&
                          y >= 0.f && y < map.rows * map.tileHeight)) return light.emitter;
    const int column = int(x / map.tileWidth), row = int(y / map.tileHeight);
    const auto surface=tiles.surface(column,row);
    if (!surface) return light.emitter;
    if (!*surface) return std::nullopt;
    if (map.tiled && !tiles.floor && map.wallComponents.empty()) return light.emitter;

    int base = row + 1;
    while (tiles.receivesLight(column, base)) ++base;
    if (!tiles.open(column, base)) return std::nullopt;

    const float floorY = float(base * map.tileHeight);
    const float height = floorY - y;
    auto emitter = light.emitter;
    // Keep the shape's center offset (e.g. the downward window beam) from the authored position.
    emitter.center.y += height + .5f;
    emitter.shadowOrigin = {x, floorY + .5f};
    emitter.floorEdge = floorY;
    emitter.color.a *= wallLightFalloff(height / map.tileHeight);
    return emitter;
}

void collectWallReceivers(Map2D& map) {
    const auto tiles = wallTiles(map);
    if (map.wallComponents.empty() && (!tiles.floor || !tiles.walls)) return;
    const float w = map.tileWidth, h = map.tileHeight;
    for (int x = 0; x < map.columns; ++x) {
        const float left = x * w;
        for (int y = map.rows - 1; y >= 0;) {
            if (!tiles.receivesLight(x, y)) {
                --y;
                continue;
            }
            const float top = y * h;
            if (tiles.open(x, y + 1)) {
                // Every course of a front-facing wall shares the same room-side floor sample.
                const SDL_FRect sample{left, top + h + std::min(1.f, h - 1.f), w, 1};
                const int bottom = y;
                do {
                    const int course = bottom - y;
                    map.wallReceivers.push_back({{left, y * h, w, h}, sample, WallSide::South,
                                                 .86f * wallLightFalloff(course), .86f * wallLightFalloff(course + 1)});
                    --y;
                } while (tiles.receivesLight(x, y));
                continue;
            }
            const SDL_FRect wall{left, top, w, h};
            if (tiles.open(x - 1, y)) map.wallReceivers.push_back({wall, {left - 2, top, 1, h}, WallSide::West, .80f, .54f});
            else if (tiles.open(x + 1, y)) map.wallReceivers.push_back({wall, {left + w + 1, top, 1, h}, WallSide::East, .80f, .54f});
            else if (tiles.open(x, y - 1)) map.wallReceivers.push_back({wall, {left, top - 2, w, 1}, WallSide::North, .80f, .40f});
            --y;
        }
    }
}

void addWall(Map2D& map,const Json& node) {
    const auto shape=readWallComponent(node);
    const auto x=node.value("x",0.f),y=node.value("y",0.f);
    const auto width=shape.columns*map.tileWidth,height=(shape.faceRows+shape.capRows)*map.tileHeight;
    if (!std::isfinite(x) || !std::isfinite(y) || x<0 || y<0 ||
        std::fmod(x,map.tileWidth)!=0 || std::fmod(y,map.tileHeight)!=0 ||
        x+width>map.columns*map.tileWidth || y+height>map.rows*map.tileHeight || height==0)
        throw std::runtime_error("Wall must occupy complete cells within its map: "+node.at("id").get<std::string>());
    const auto column=int(x/map.tileWidth),row=int(y/map.tileHeight);
    for (int dy=0;dy<shape.capRows+shape.faceRows;++dy)
        for (int dx=0;dx<shape.columns;++dx) {
            const auto [cell,added]=map.wallComponents.emplace((row+dy)*map.columns+column+dx,dy>=shape.capRows);
            if (!added) throw std::runtime_error("Overlapping Wall components: "+node.at("id").get<std::string>());
        }
    const SDL_FRect bounds{x,y,float(width),float(height)};
    map.wallCollision.push_back(bounds);
    if (!map.tiled) map.walls.push_back(bounds);
}

std::optional<SDL_FRect> spriteRegion(const Json& node) {
    if (!node.contains("spriteRegion")) return std::nullopt;
    const auto& region = node.at("spriteRegion");
    return SDL_FRect{region.at(0), region.at(1), region.at(2), region.at(3)};
}

void resolveSmartTiles(Map2D& map,TileLayer& layer,const std::unordered_map<std::size_t,SmartTile>& smartTiles) {
    const auto available=[&](std::uint32_t gid) {
        return std::ranges::any_of(map.atlases,[gid](const TileAtlas& atlas){
            return gid>=atlas.first && gid-atlas.first<std::uint32_t(atlas.count);
        });
    };
    for (const auto& [slot,tile]:smartTiles) {
        if (tile.rules.empty()) continue;
        const auto x=int(slot%layer.width),y=int(slot/layer.width);
        const auto base=layer.cells[slot]&gidMask;
        std::array<bool,smartTileOffsets.size()> occupied{},same{};
        for (std::size_t i=0;i<smartTileOffsets.size();++i) {
            const auto [dx,dy]=smartTileOffsets[i];
            const auto nx=x+dx,ny=y+dy;
            if (nx<0 || nx>=layer.width || ny<0 || ny>=layer.height) continue;
            const auto neighborSlot=std::size_t(ny)*layer.width+nx;
            const auto neighbor=layer.cells[neighborSlot]&gidMask;
            if (!neighbor) continue;
            occupied[i]=true;
            const auto smart=smartTiles.find(neighborSlot);
            const std::string_view group=smart==smartTiles.end()?std::string_view{}:smart->second.group;
            same[i]=tile.group.empty() && group.empty()?neighbor==base:tile.group==group;
        }
        for (const auto& rule:tile.rules) {
            const auto matches=[&](std::size_t i) {
                switch (rule.neighbors[i]) {
                case SmartNeighbor::Any: return true;
                case SmartNeighbor::Same: return same[i];
                case SmartNeighbor::Different: return !same[i];
                case SmartNeighbor::Empty: return !occupied[i];
                case SmartNeighbor::Occupied: return occupied[i];
                }
                return false;
            };
            bool matched=true;
            for (std::size_t i=0;i<smartTileOffsets.size() && matched;++i) matched=matches(i);
            if (!matched || !std::ranges::all_of(rule.frames,available)) continue;
            TileLayer::Appearance appearance{rule.frames.front()};
            if (rule.output==SmartOutput::Random) {
                auto hash=std::uint32_t(x)*0x9e3779b9u ^ std::uint32_t(y)*0x85ebca6bu;
                hash=(hash^(hash>>16))*0x7feb352du;
                appearance.gid=rule.frames[(hash^(hash>>15))%rule.frames.size()];
            } else if (rule.output==SmartOutput::Animation && rule.frames.size()>1) {
                appearance.frames=rule.frames;
                appearance.fps=rule.fps;
                map.animatedTiles=true;
            }
            layer.appearances.emplace(slot,std::move(appearance));
            break;
        }
    }
}

void loadTileLayer(Map2D& map,const Json& layer,const std::set<std::string>& hidden) {
    const auto& settings=layer.at("tileLayer");
    const auto order=tileLayerOrder(settings);
    TileLayer output{layer.at("id"),map.columns,map.rows,
        std::vector<std::uint32_t>(std::size_t(map.columns)*map.rows),true,settings.value("role",""),order};
    const auto collision=settings.value("collision",false);
    std::unordered_map<std::size_t,SmartTile> smartTiles;
    if (const auto children=layer.find("children");children!=layer.end()) for (const auto& object:*children) {
        if (!isTileObject(object) || !object.value("enabled",true) ||
            hidden.contains(object.at("id").get_ref<const std::string&>())) continue;
        const auto& tile=object.at("tile");
        const auto x=tile.at("x").get<int>(),y=tile.at("y").get<int>();
        if (x<0 || y<0 || x>=map.columns || y>=map.rows)
            throw std::runtime_error("Tile outside map: "+object.at("id").get<std::string>());
        const auto slot=std::size_t(y)*map.columns+x;
        if (output.cells[slot]) throw std::runtime_error("Multiple tiles in one layer cell");
        const auto gid=readTileGid(tile.at("gid"),true);
        output.cells[slot]=gid;
        if (const auto component=object.find("smartTile");component!=object.end()) {
            auto smart=readSmartTile(*component);
            if (smart.enabled) smartTiles.emplace(slot,std::move(smart));
        }
        if (collision && (gid&gidMask)) {
            map.wallComponents[int(slot)]=true;
            map.wallCollision.push_back({float(x*map.tileWidth),float(y*map.tileHeight),float(map.tileWidth),float(map.tileHeight)});
        }
    }
    resolveSmartTiles(map,output,smartTiles);
    (order>0?map.front:map.back).push_back(std::move(output));
}

void loadFurniture(Map2D& map,const Project& project,const Json& node,bool object,const std::string& id,int layer,
                   std::map<fs::path,Json>& furnitureAssets) {
    const auto emptyArtwork=Json::object();
    const auto& artworkProperties = !object ? node : node.contains("sprite") ? node.at("sprite") : emptyArtwork;
    const auto asset = artworkProperties.value("asset", std::string{});
    const auto defaultWidth = object ? 16.f : 32.f;
    const auto rect = SDL_FRect{node.value("x",0.f),node.value("y",0.f),
                                artworkProperties.value("width",node.value("width",defaultWidth)),
                                artworkProperties.value("height",node.value("height",16.f))};
    SDL_FRect footprint = rect;
    SDL_FRect artwork = rect;
    bool solid = !asset.empty() || !map.tiled;
    std::string surface = "floor";
    using Plane=MapSprite::Plane;
    const auto placement=spritePlacement(artworkProperties);
    auto kind=placement.value_or(FurnitureKind::FloorObject);
    const auto reference=node.find(stateSpriteReferenceField);
    const bool anchored=object && spriteAnchorAtPosition(reference==node.end()?artworkProperties:*reference);
    const auto depth = [&](SDL_FRect imageBounds) {
        return artworkProperties.value("overhead", false) ? std::numeric_limits<float>::infinity()
            : (anchored?rect.y:imageBounds.y+imageBounds.h) + artworkProperties.value("depthOffset", 0.f);
    };
    fs::path image;
    std::optional<SDL_FRect> region;
    bool flip=false;
    if (asset.empty()) {
        if (!object && !map.tiled) map.placeholders.push_back({rect,layer,id});
    } else if (fs::path(asset).extension() == ".furniture") {
        const auto definition = project.asset(asset);
        auto cached = furnitureAssets.find(definition);
        if (cached == furnitureAssets.end()) cached = furnitureAssets.emplace(definition, readJson(definition)).first;
        const auto& furniture = cached->second;
        const auto& views = furniture.at("views");
        const auto key = artworkProperties.value("orientation", furniture.value("defaultView", std::string("front")));
        if (!views.contains(key)) throw std::runtime_error("Furniture view " + key + " is unavailable: " + asset);
        const auto& view = views.at(key);
        const auto cells=furnitureCells(furniture,key);
        footprint.w=float(cells.x*map.tileWidth);
        footprint.h=float(cells.y*map.tileHeight);
        const auto width = view.value("width", footprint.w), height = view.value("height", footprint.h);
        const auto offset = view.value("offset", Json::array({(footprint.w - width) / 2, footprint.h - height}));
        artwork = {rect.x + offset.at(0).get<float>(), rect.y + offset.at(1).get<float>(), width, height};
        const auto adjust = artworkProperties.value("spriteOffset", Json::array({0, 0}));
        artwork.x += adjust.at(0).get<float>();
        artwork.y += adjust.at(1).get<float>();
        kind=placement.value_or(furnitureKind(furniture));
        solid=kind==FurnitureKind::FloorObject;
        image=project.asset(view.at("image"));
        region=spriteRegion(view);
        flip=view.value("flipX",false);
    } else {
        image=project.asset(asset);
        region=spriteRegion(artworkProperties);
        flip=artworkProperties.value("flipX",false);
    }
    if (reference!=node.end()) {
        SDL_FRect base{rect.x,rect.y,reference->value("width",node.value("width",defaultWidth)),
                      reference->value("height",node.value("height",16.f))};
        auto baseFootprint=base;
        if (fs::path(reference->value("asset",std::string{})).extension()==".furniture") {
            Json referenceNode={{"x",rect.x},{"y",rect.y},{"id",id},{"type","Object"},{"sprite",*reference}};
            if (node.contains("width")) referenceNode["width"]=node.at("width");
            if (node.contains("height")) referenceNode["height"]=node.at("height");
            Map2D geometry;
            geometry.tileWidth=map.tileWidth;
            geometry.tileHeight=map.tileHeight;
            loadFurniture(geometry,project,referenceNode,true,id,layer,furnitureAssets);
            const auto& furniture=geometry.furniture.at(id);
            base=furniture.artwork;
            baseFootprint=furniture.footprint;
        }
        footprint=baseFootprint;
        footprint.w=node.value("width",footprint.w);
        footprint.h=node.value("height",footprint.h);
        if (!anchored) {
            artwork.x=base.x+reference->value("anchorX",base.w*.5f)-artworkProperties.value("anchorX",artwork.w*.5f);
            artwork.y=base.y+reference->value("anchorY",base.h)-artworkProperties.value("anchorY",artwork.h);
        }
    }
    if (anchored) {
        artwork.x=rect.x-artworkProperties.value("anchorX",artwork.w*.5f);
        artwork.y=rect.y-artworkProperties.value("anchorY",artwork.h);
    }
    artwork.x+=artworkProperties.value("offsetX",0.f);
    artwork.y+=artworkProperties.value("offsetY",0.f);
    if (node.contains("colliderBounds")) {
        const auto& box=node.at("colliderBounds");
        footprint={rect.x+box.at(0).get<float>(),rect.y+box.at(1).get<float>(),box.at(2),box.at(3)};
    }
    auto plane=Plane::Depth;
    if (kind==FurnitureKind::Ceiling) {
        plane=Plane::Ceiling;
        surface="ceiling";
    } else if (kind==FurnitureKind::WallTexture || kind==FurnitureKind::FloorTexture) {
        surface=kind==FurnitureKind::WallTexture?"wall":"floor";
        if (placement || (!artworkProperties.contains("depthOffset") && !artworkProperties.value("overhead",false)))
            plane=Plane::Surface;
    }
    if (!image.empty()) {
        const auto cover=plane==Plane::Ceiling?std::optional{footprint}:std::nullopt;
        const auto opacity=std::clamp(artworkProperties.value("coveredOpacity",.5f),0.f,1.f);
        const auto drawDepth=depth(artwork);
        MapSprite sprite{artwork,image,drawDepth,region,flip,id,layer,plane,cover,opacity};
        sprite.rotation=artworkProperties.value("rotation",0.f);
        sprite.rotationCenter={rect.x-artwork.x,rect.y-artwork.y};
        sprite.flipY=artworkProperties.value("flipY",false);
        sprite.sortingLayer=artworkProperties.value("sortingLayer",0);
        sprite.sortingOrder=artworkProperties.value("sortingOrder",0);
        map.sprites.push_back(sprite);
        const auto overlay=artworkProperties.value("overlayAsset",std::string{});
        if (!overlay.empty()) {
            sprite.image=project.asset(overlay);
            sprite.source=node.contains("health")?region:std::nullopt;
            sprite.flipX=node.contains("health") && flip;
            map.sprites.push_back(std::move(sprite));
        }
    }
    if (!id.empty() && (!object || node.contains("sprite") || node.value("collider",false)))
        map.furniture.emplace(id,MapFurniture{artwork,footprint,std::move(surface),kind,
            anchored?std::optional{SDL_FPoint{rect.x,rect.y}}:std::nullopt});
    const bool collider=object?node.value("collider",false):node.value("solid",solid);
    const auto health=node.find("health");
    const bool actor=object && health!=node.end() && health->is_object() && health->value("enabled",true);
    const bool switchesCollider=object && node.contains("state") && node.contains("collider");
    const bool blocks=!actor && (!switchesCollider && placement?kind==FurnitureKind::FloorObject:kind!=FurnitureKind::Ceiling && collider);
    const bool casts=artworkProperties.value("castsShadows",false);
    if (blocks && kind==FurnitureKind::FloorObject && !id.empty() && map.furniture.contains(id) && plainMapProp(node))
        map.props.emplace(id,MapProp{{rect.x,rect.y},map.obstacles.size(),casts?std::optional{map.casters.size()}:std::nullopt});
    if (blocks) map.obstacles.push_back(footprint);
    if (casts) map.casters.push_back(footprint);
}

void loadObjects(Map2D& map,const Project& project,const Json& nodes,std::map<fs::path,Json>& furnitureAssets,
                 std::optional<ContainerCatalog>& worldItems,std::string_view omittedObject,const std::set<std::string>& hidden,const Json& game,const Json* scene) {
    for (const auto& authored : nodes) {
        std::optional<Json> effective;
        if (authored.contains("states")) effective=applyObjectState(authored,readInitialObjectState(authored,&game,scene));
        const auto& node=effective?*effective:authored;
        const auto type = sceneObjectType(node);
        const bool object = node.value("type",std::string{}) == "Object";
        const auto id = node.value("id", std::string{});
        const bool omitted=hidden.contains(id) || (!omittedObject.empty() && id==omittedObject);
        const bool legacyLight = type == "Light2D" || type == "Light";
        const bool objectLight = object && node.contains("lightSource");
        if (legacyLight || objectLight) {
            const auto& light = legacyLight ? node : node.at("lightSource");
            const auto source = light.value("source", std::string{});
            if (!source.empty()) {
                auto old = std::find_if(map.lights.begin(), map.lights.end(), [&](const auto& entry) { return entry.id == source; });
                if (old != map.lights.end()) map.lights.erase(old);
            }
        }
        if (legacyLight) {
            if (!omitted) {
                auto light=readMapLight(node);
                light.layer=objectLayer(node);
                map.lights.push_back(std::move(light));
            }
            continue;
        }
        if (type=="Player" && (omitted || !node.value("enabled",true))) {
            map.drawPlayer=false;
            map.playerSpeed=0.f;
        }
        if (omitted || !node.value("enabled", true)) continue;
        if (isTileLayerObject(node)) loadTileLayer(map,node,hidden);
        const auto spriteStart = map.sprites.size();
        const auto layer=objectLayer(node);
        if (objectLight) map.lights.push_back(readObjectLight(node));
        if (object && node.contains("wall")) addWall(map,node);
        if (type == "Player") {
            const auto& player=componentSettings(node,"player");
            const auto& sprite=componentSettings(node,"sprite");
            const auto& movement=componentSettings(node,"movement");
            const auto rect = bounds(node);
            if (!node.value("useMapSpawn",false)) map.spawn={rect.x,rect.y};
            map.playerLayer=layer;
            map.playerObjectId=id;
            map.drawPlayer=!object || node.contains("sprite");
            const auto facing=player.value("orientation",std::string{"front"});
            map.playerFacing=facing=="left"?SDL_Point{-1,0}:facing=="right"?SDL_Point{1,0}:SDL_Point{0,1};
            map.lamp=player.value("flashlight",false);
            map.playerImage=projectFile(project,project.root(),sprite.value("asset",std::string{}));
            map.playerSource=spriteRegion(sprite);
            map.playerSpeed=(!object || node.contains("movement")) && movement.value("enabled",true)?
                std::clamp(movement.value("speed",86.f),1.f,500.f):0.f;
            map.playerFootAnchorY=std::clamp(player.value("footAnchorY",.5f),0.f,1.f);
            map.playerFootprint={player.value("footWidth",8.f),player.value("footHeight",8.f)};
            map.playerAnchor={sprite.value("anchorX",12.f),sprite.value("anchorY",27.f)};
            map.playerSize={sprite.value("width",24.f),sprite.value("height",28.f)};
            map.walkFrames=std::clamp(sprite.value("walkFrames",0),0,60);
            map.walkCycle=std::max(.01f,sprite.value("walkCycle",.43f));
        }
        if (node.contains("itemWorld")) {
            if (!worldItems) worldItems=readContainerCatalog(project);
            const auto definition=readWorldItem(node,*worldItems);
            const auto& item=worldItems->items.at(definition.stack.item);
            const auto& image=item.worldSprite.empty()?item.icon:item.worldSprite;
            const WorldItem entry{definition,{node.value("x",0.f),node.value("y",0.f)},{},layer};
            map.sprites.push_back(worldItemSprite(entry,image.empty()?fs::path{}:project.asset(image),id));
            map.authoredInteractionAreas.push_back({entry.bounds(),definition.reach});
        } else if (type=="Furniture" || (object && type!="Player"))
            loadFurniture(map,project,node,object,id,layer,furnitureAssets);
        if (type == "Interaction2D") {
            const auto rect = bounds(node, 16, 16);
            const auto asset = node.value("asset", std::string{});
            if (!asset.empty()) {
                map.sprites.push_back({rect, project.asset(asset), rect.y + rect.h + node.value("depthOffset", 0.f),
                                       spriteRegion(node), node.value("flipX", false)});
            } else if (node.value("placeholder", true)) map.placeholders.push_back({rect,layer,id});
            if (node.contains("footprint")) {
                const auto& body = node.at("footprint");
                map.obstacles.push_back({rect.x + body.at(0).get<float>(), rect.y + body.at(1).get<float>(),
                                         body.at(2), body.at(3)});
            }
        } else if (type == "Door2D") {
            const auto body = doorBounds(node, map.tileWidth, map.tileHeight);
            const auto rise = node.value("spriteRise", 0.f);
            const SDL_FRect sprite{body.x, body.y - rise, body.w, body.h + rise};
            map.doors.push_back({node.at("id"), body,
                                {sprite, projectFile(project, project.root(), node.value("asset", std::string{})), body.y + body.h},
                                {sprite, projectFile(project, project.root(), node.value("openAsset", std::string{})), body.y + body.h},
                                node.value("open", false),
                                node.contains("openWhen") ? std::optional{readVariableRef(node.at("openWhen"))} : std::nullopt,
                                node.contains("widthCells"), node.value("axis", std::string("horizontal")) == "vertical", node.value("openWhenValue", true),layer});
        } else if (type == "ShadowCaster2D") {
            const auto rect = bounds(node, 16, 16);
            if (rect.w > 0 && rect.h > 0) map.casters.push_back(rect);
        }
        for (const auto* key:{"resourceNode","craftStation","buildDesk"})
            if (node.contains(key)) map.authoredInteractionAreas.push_back({mapInteractionBounds(map,node),
                productionReach(node.at(key))});
        if (node.contains("containerWorld"))
            map.authoredInteractionAreas.push_back({mapInteractionBounds(map,node),worldContainerReach(node)});
        if (node.contains("on_enter"))
            map.authoredInteractionAreas.push_back({mapInteractionBounds(map,node)});
        else if (node.contains("on_interaction") || (type=="Trigger" && (node.contains("action") || node.contains("novel"))))
            map.authoredInteractionAreas.push_back({mapInteractionBounds(map,node),std::max(0.f,node.value("reach",20.f))});
        for (auto index=spriteStart; index<map.sprites.size(); ++index) {
            map.sprites[index].objectId=id;
            map.sprites[index].layer=layer;
        }
        if (node.contains("children")) loadObjects(map,project,node.at("children"),furnitureAssets,worldItems,omittedObject,hidden,game,scene);
    }
}

void cutWallRects(std::vector<SDL_FRect>& walls, const SDL_FRect& opening) {
    std::vector<SDL_FRect> remaining;
    for (const auto& wall : walls) {
        SDL_FRect overlap;
        if (!SDL_GetRectIntersectionFloat(&wall, &opening, &overlap)) {
            remaining.push_back(wall);
            continue;
        }
        const float overlapRight = overlap.x + overlap.w, overlapBottom = overlap.y + overlap.h;
        for (const auto rect : {SDL_FRect{wall.x, wall.y, wall.w, overlap.y - wall.y},
                                SDL_FRect{wall.x, overlapBottom, wall.w, wall.y + wall.h - overlapBottom},
                                SDL_FRect{wall.x, overlap.y, overlap.x - wall.x, overlap.h},
                                SDL_FRect{overlapRight, overlap.y, wall.x + wall.w - overlapRight, overlap.h}}) {
            if (rect.w > 0 && rect.h > 0) remaining.push_back(rect);
        }
    }
    walls = std::move(remaining);
}

void cutDoorOpenings(Map2D& map) {
    auto* walls=findTileLayer(map,[](const auto& layer){ return layer.name=="walls"; });
    auto* floor=findTileLayer(map,[](const auto& layer){ return layer.name=="floor" || layer.role=="floor"; });
    for (const auto& door : map.doors) {
        if (!door.cutsWall) continue;
        cutWallRects(map.walls, door.bounds);
        cutWallRects(map.wallCollision, door.bounds);
        if (!walls) continue;
        const auto x0 = int(door.bounds.x) / map.tileWidth, y0 = int(door.bounds.y) / map.tileHeight;
        const auto x1 = x0 + int(door.bounds.w) / map.tileWidth, y1 = y0 + int(door.bounds.h) / map.tileHeight;
        const auto cell = [&](int x, int y) { return y * map.columns + x; };
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
            walls->cells[cell(x,y)] = 0;
            if (!floor || floor->cells[cell(x,y)]) continue;
            const auto sample = [&](int sx, int sy) {
                if (sx < 0 || sx >= map.columns || sy < 0 || sy >= map.rows) return std::uint32_t{0};
                return floor->cells[cell(sx,sy)];
            };
            auto tile = door.vertical ? sample(x0-1,y) : sample(x,y0-1);
            if (!tile) tile = door.vertical ? sample(x1,y) : sample(x,y1);
            floor->cells[cell(x,y)] = tile;
        }
    }
}

}

const Json* findMap2D(const Json& nodes,std::string_view id) {
    return findSceneMap(nodes,id);
}

const Json* sceneMap(const Json& scene,std::string_view requested) {
    const auto configured=scene.value("defaultMap",std::string{});
    const auto id=requested.empty()?std::string_view(configured):requested;
    const auto* map=findMap2D(scene.at("objects"),id);
    if (!map && !id.empty()) throw std::runtime_error("Map 2D недоступна: "+std::string(id));
    return map;
}

const Json* editingMap(const Document& document) {
    const auto& nodes=document.data.at("objects");
    if (document.data.contains("editorFolders") && document.data.at("editorFolders").contains(document.selected)) {
        const auto& folder=document.data.at("editorFolders").at(document.selected);
        if (const auto* owner=sceneOwner(nodes,folder.at("owner").get_ref<const std::string&>()))
            if (const auto* map=findMap2D(nodes,owner->at("id").get_ref<const std::string&>())) return map;
    }
    if (const auto* owner=sceneOwner(nodes,document.selected); owner && owner->at("type")=="Map2D")
        if (const auto* map=findMap2D(nodes,owner->at("id").get_ref<const std::string&>())) return map;
    if (!document.editorMap.empty())
        if (const auto* map=findMap2D(nodes,document.editorMap)) return map;
    const auto configured=document.data.value("defaultMap",std::string{});
    if (!configured.empty())
        if (const auto* map=findMap2D(nodes,configured)) return map;
    return findMap2D(nodes);
}

std::string_view spritePlacementName(FurnitureKind kind) {
    switch (kind) {
        case FurnitureKind::FloorTexture: return "floor-decor";
        case FurnitureKind::WallTexture: return "wall-decor";
        case FurnitureKind::FloorObject: return "furniture";
        case FurnitureKind::Ceiling: return "ceiling-overlay";
    }
    throw std::runtime_error("Unknown Sprite placement");
}

std::optional<FurnitureKind> spritePlacement(const Json& sprite) {
    const auto role=sprite.value("placement",std::string{});
    if (role.empty()) return {};
    for (const auto kind : {FurnitureKind::FloorTexture,FurnitureKind::WallTexture,FurnitureKind::FloorObject,FurnitureKind::Ceiling})
        if (role==spritePlacementName(kind)) return kind;
    throw std::runtime_error("Unknown Sprite placement: "+role);
}

FurnitureKind furnitureKind(const Json& definition) {
    const auto placement=definition.value("placement",std::string{"floor"});
    if (placement=="wall") return FurnitureKind::WallTexture;
    if (placement=="ceiling") return FurnitureKind::Ceiling;
    if (placement!="floor") throw std::runtime_error("Неизвестный тип размещения: "+placement);
    return definition.value("solid",true)?FurnitureKind::FloorObject:FurnitureKind::FloorTexture;
}

SDL_FPoint furnitureCells(const Json& definition,const std::string& orientation) {
    const auto& view=definition.at("views").at(orientation);
    const bool own=view.contains("footprint");
    const auto& cells=own?view.at("footprint"):definition.at("footprint");
    const bool rotate=!own && (orientation=="left" || orientation=="right");
    if (!cells.is_array() || cells.size()!=2 || !cells[0].is_number() || !cells[1].is_number())
        throw std::runtime_error("Укажите ширину и глубину основания в клетках");
    const SDL_FPoint size{cells[rotate?1:0].get<float>(),cells[rotate?0:1].get<float>()};
    if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x<=0 || size.y<=0 || size.x>4096 || size.y>4096)
        throw std::runtime_error("Некорректный размер основания объекта");
    return size;
}

SDL_FRect doorBounds(const Json& node, int tileWidth, int tileHeight) {
    if (!node.contains("widthCells")) return bounds(node, 16, 16);
    const int width = node.at("widthCells");
    const auto axis = node.value("axis", std::string("horizontal"));
    if (width < 2 || width > 4 || (axis != "horizontal" && axis != "vertical"))
        throw std::runtime_error("Door requires size 2×2, 3×2 or 4×2 and a valid wall axis");
    const auto grid = bounds(node);
    const bool vertical = axis == "vertical";
    return {std::round(grid.x / tileWidth) * tileWidth, std::round(grid.y / tileHeight) * tileHeight,
            float((vertical ? 2 : width) * tileWidth), float((vertical ? width : 2) * tileHeight)};
}

SDL_FRect mapInteractionBounds(const Map2D& map,const Json& node) {
    if (sceneObjectType(node)=="Door2D") return doorBounds(node,map.tileWidth,map.tileHeight);
    if (node.at("type")=="Object") {
        const auto shape=map.furniture.find(node.at("id").get_ref<const std::string&>());
        if (shape!=map.furniture.end()) return shape->second.footprint;
    }
    return bounds(node,16,16);
}

MapSprite playerSprite(const Map2D& map,SDL_FPoint player,SDL_Point facing,float walkTime) {
    auto heroSource = map.playerSource;
    if (heroSource && map.walkFrames > 0) {
        const int row = facing.x ? (facing.x < 0 ? 2 : 3) : (facing.y < 0 ? 1 : 0);
        const int frame = walkTime > 0 ? 1 + int(std::fmod(walkTime, map.walkCycle) / map.walkCycle * map.walkFrames) : 0;
        heroSource->x += frame * heroSource->w;
        heroSource->y += row * heroSource->h;
    }
    return {{player.x - map.playerAnchor.x, player.y - map.playerAnchor.y, map.playerSize.x, map.playerSize.y},
                         map.playerImage, player.y, heroSource};
}

bool canWalk(const Map2D& map, SDL_FRect body) {
    if (body.x < 0 || body.y < 0 || body.x + body.w >= map.columns * map.tileWidth ||
        body.y + body.h >= map.rows * map.tileHeight) return false;
    for (const auto& bounds : map.obstacles) if (SDL_HasRectIntersectionFloat(&body, &bounds)) return false;
    for (const auto& entry : map.conditionalObstacles)
        if (entry.active && SDL_HasRectIntersectionFloat(&body, &entry.bounds)) return false;
    for (const auto& door : map.doors)
        if (!door.open && SDL_HasRectIntersectionFloat(&body, &door.bounds)) return false;
    return true;
}

void drawMapGeometry(SDL_Renderer* renderer,const Map2D& map,const MapViewport& view,SDL_FPoint player,
                     std::span<const MapInteractionArea> interactions) {
    const SDL_FRect screen{0,0,float(view.width),float(view.height)};
    const auto project=[&](SDL_FRect rect) {
        return SDL_FRect{(rect.x-view.origin.x)*view.scale,(rect.y-view.origin.y)*view.scale,
                         rect.w*view.scale,rect.h*view.scale};
    };
    const auto outline=[&](SDL_FRect rect,SDL_Color color) {
        if (!SDL_HasRectIntersectionFloat(&screen,&rect)) return;
        SDL_SetRenderDrawColor(renderer,color.r,color.g,color.b,36);
        SDL_RenderFillRect(renderer,&rect);
        SDL_SetRenderDrawColor(renderer,color.r,color.g,color.b,color.a);
        SDL_RenderRect(renderer,&rect);
    };
    SDL_BlendMode blend=SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer,&blend);
    SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
    constexpr SDL_Color blocker{250,97,102,230};
    constexpr SDL_Color target{255,202,99,235};
    for (const auto& rect:map.obstacles) outline(project(rect),blocker);
    for (const auto& obstacle:map.conditionalObstacles)
        if (obstacle.active) outline(project(obstacle.bounds),blocker);
    for (const auto& door:map.doors)
        if (!door.open) outline(project(door.bounds),blocker);
    for (const auto& interaction:interactions) {
        const auto rect=project(interaction.bounds);
        const auto radius=interaction.reach*view.scale;
        outline(rect,target);
        if (radius<=0) continue;
        const SDL_FRect envelope{rect.x-radius,rect.y-radius,rect.w+2*radius,rect.h+2*radius};
        if (!SDL_HasRectIntersectionFloat(&screen,&envelope)) continue;
        const SDL_FPoint corners[]{{rect.x+rect.w,rect.y},{rect.x+rect.w,rect.y+rect.h},
                                   {rect.x,rect.y+rect.h},{rect.x,rect.y}};
        constexpr int segments=6;
        std::array<SDL_FPoint,4*(segments+1)+1> points;
        for (int corner=0;corner<4;++corner) for (int step=0;step<=segments;++step) {
            const auto angle=(float(corner-1)+float(step)/segments)*std::numbers::pi_v<float>/2;
            points[corner*(segments+1)+step]={corners[corner].x+radius*std::cos(angle),
                                            corners[corner].y+radius*std::sin(angle)};
        }
        points.back()=points.front();
        SDL_SetRenderDrawColor(renderer,target.r,target.g,target.b,144);
        SDL_RenderLines(renderer,points.data(),points.size());
    }
    const auto drawSpawn=[&](SDL_FPoint spawn) {
        const auto point=project({spawn.x,spawn.y,0.f,0.f});
        constexpr float radius=5.f;
        SDL_SetRenderDrawColor(renderer,104,197,245,245);
        SDL_RenderLine(renderer,point.x-radius,point.y,point.x+radius,point.y);
        SDL_RenderLine(renderer,point.x,point.y-radius,point.x,point.y+radius);
    };
    drawSpawn(map.spawn);
    for (const auto& [name,spawn]:map.spawns)
        if (spawn.x!=map.spawn.x || spawn.y!=map.spawn.y) drawSpawn(spawn);
    outline(project(playerBody(map,player)),{100,233,163,245});
    SDL_SetRenderDrawBlendMode(renderer,blend);
}

MapPropArtwork readMapProp(const Project& project,const Map2D& map,const Json& object) {
    if (!object.value("enabled",true) || !plainMapProp(object) || object.contains("script") || object.contains("visibility"))
        throw std::runtime_error("A placeable prefab must contain a plain Object");
    const auto id=object.at("id").get<std::string>();
    Map2D geometry;
    geometry.tileWidth=map.tileWidth;
    geometry.tileHeight=map.tileHeight;
    geometry.tiled=map.tiled;
    std::map<fs::path,Json> furnitureAssets;
    loadFurniture(geometry,project,object,true,id,objectLayer(object),furnitureAssets);
    if (!geometry.props.contains(id) || geometry.sprites.empty())
        throw std::runtime_error("A placeable prefab needs a Sprite and a solid floor footprint");
    return {std::move(geometry.furniture.at(id)),std::move(geometry.sprites),!geometry.casters.empty()};
}

std::vector<MapSprite> previewObjectState(const Project& project,const Json& node,std::string_view state,int tileSize) {
    auto active=applyObjectState(node,state);
    Map2D geometry;
    geometry.tileWidth=geometry.tileHeight=tileSize;
    std::map<fs::path,Json> furnitureAssets;
    loadFurniture(geometry,project,active,true,node.at("id"),0,furnitureAssets);
    return std::move(geometry.sprites);
}

void addMapProp(Map2D& map,const std::string& id,SDL_FPoint position,MapPropArtwork artwork) {
    const auto footprint=artwork.furniture.footprint;
    map.props.emplace(id,MapProp{position,map.obstacles.size(),
                                  artwork.castsShadow?std::optional{map.casters.size()}:std::nullopt});
    map.furniture.emplace(id,std::move(artwork.furniture));
    for (auto& sprite : artwork.sprites) map.sprites.push_back(std::move(sprite));
    if (artwork.castsShadow) map.casters.push_back(footprint);
    map.obstacles.push_back(footprint);
}

SDL_FPoint MapFurniture::feet() const {
    return spriteAnchor.value_or(SDL_FPoint{footprint.x+footprint.w*.5f,footprint.y+footprint.h});
}

void MapFurniture::translate(SDL_FPoint delta) {
    artwork.x+=delta.x;
    artwork.y+=delta.y;
    footprint.x+=delta.x;
    footprint.y+=delta.y;
    if (spriteAnchor) {
        spriteAnchor->x+=delta.x;
        spriteAnchor->y+=delta.y;
    }
}

void moveMapProp(Map2D& map,const std::string& id,SDL_FPoint position) {
    auto& prop=map.props.at(id);
    const SDL_FPoint delta{position.x-prop.position.x,position.y-prop.position.y};
    const auto shift=[&](SDL_FRect& bounds) { bounds.x+=delta.x; bounds.y+=delta.y; };
    auto& furniture=map.furniture.at(id);
    furniture.translate(delta);
    map.obstacles.at(prop.obstacle)=furniture.footprint;
    if (prop.caster) map.casters.at(*prop.caster)=furniture.footprint;
    for (auto& sprite : map.sprites) if (sprite.objectId==id) {
        shift(sprite.bounds);
        sprite.depth+=delta.y;
    }
    prop.position=position;
}

void removeMapProp(Map2D& map,const std::string& id) {
    const auto prop=map.props.at(id);
    map.props.erase(id);
    map.furniture.erase(id);
    std::erase_if(map.sprites,[&](const auto& sprite){ return sprite.objectId==id; });
    map.obstacles.erase(map.obstacles.begin()+prop.obstacle);
    if (prop.caster) map.casters.erase(map.casters.begin()+*prop.caster);
    for (auto& [key,other]:map.props) {
        if (other.obstacle>prop.obstacle) --other.obstacle;
        if (prop.caster && other.caster && *other.caster>*prop.caster) --*other.caster;
    }
}

float cameraOffset(float center, float frame, float world) {
    const auto limit = world - frame;
    return std::floor(limit < 0.f ? limit / 2.f : std::clamp(center - frame / 2.f, 0.f, limit));
}

SDL_FPoint cameraTargetPosition(const Map2D& map,const Json& object) {
    if (object.at("id")==map.playerObjectId) return map.spawn;
    if (isTileObject(object)) {
        const auto& tile=object.at("tile");
        return {(tile.at("x").get<float>()+.5f)*map.tileWidth,(tile.at("y").get<float>()+.5f)*map.tileHeight};
    }
    return {object.value("x",0.f),object.value("y",0.f)};
}

MapLight readMapLight(const Json& node) {
    const auto ink = color(node.value("color", std::string("#FFDDA6")));
    const auto shape = node.value("shape", std::string("point"));
    LightShape lightShape;
    if (shape == "point") lightShape = LightShape::Radial;
    else if (shape == "window") lightShape = LightShape::Window;
    else if (shape == "spot") lightShape = LightShape::Flashlight;
    else throw std::runtime_error("Light shape must be point, window or spot");
    const auto x = node.value("x", 0.f), y = node.value("y", 0.f);
    const auto radius = node.value("radius", 100.f);
    const auto radiusY = node.value("radius_y", radius);
    const auto intensity = node.value("intensity", 1.f);
    const auto softness = node.value("softness", 2.f);
    const auto edge = node.value("edge_softness", defaultLightEdgeSoftness);
    if (radius < 1 || radius > 4096 || radiusY < 1 || radiusY > 4096 ||
        intensity < 0 || intensity > 1 || softness < 0 || softness > 64 || edge < 0 || edge > 100)
        throw std::runtime_error("Invalid light radius, intensity or softness");
    const auto angle = node.value("angle", 90.f) * .01745329252f;
    const auto dx = std::cos(angle), dy = std::sin(angle);
    const SDL_Point direction{int(std::lround(dx)), int(std::lround(dy))};
    const auto centerY = shape == "window" ? y + radiusY * .36f : y;
    MapLight light{node.at("id"), {x, y}, {{x, centerY}, {x, node.value("shadow_origin_y", y)}, {radius, radiusY},
            {ink.r / 255.f, ink.g / 255.f, ink.b / 255.f, intensity}, softness, lightShape, direction, edge,
            node.value("castsShadows", true)}, node.value("enabled", true),
            node.contains("enabledWhen") ? std::optional{readVariableRef(node.at("enabledWhen"))} : std::nullopt,
            node.value("enabledWhenValue", true)};
    light.phases=node.value("enabledPhases",std::vector<std::string>{});
    if (const auto flicker=node.find("flicker");flicker!=node.end()) {
        light.flicker=flicker->value("amount",.15f);
        light.flickerHz=flicker->value("hz",7.f);
        if (!(light.flicker>=0.f && light.flicker<=1.f && light.flickerHz>=.1f && light.flickerHz<=30.f))
            throw std::runtime_error("Light flicker needs amount in [0,1] and hz in [.1,30]");
    }
    if (node.value("combatSafe",false)) {
        const auto width=node.value("safeWidth",radius*2.f),height=node.value("safeHeight",radiusY*2.f);
        const auto offsetX=node.value("safeOffsetX",0.f),offsetY=node.value("safeOffsetY",0.f);
        if (!(width>=1.f && width<=8192.f && height>=1.f && height<=8192.f))
            throw std::runtime_error("Invalid combat safe light dimensions");
        if (!std::isfinite(offsetX) || !std::isfinite(offsetY))
            throw std::runtime_error("Invalid combat safe light offset");
        light.combatSafeArea=SDL_FRect{x+offsetX-width/2.f,y+offsetY-height/2.f,width,height};
    }
    return light;
}

void MapLight::translate(SDL_FPoint delta) {
    position.x += delta.x;
    position.y += delta.y;
    emitter.center.x += delta.x;
    emitter.center.y += delta.y;
    emitter.shadowOrigin.x += delta.x;
    emitter.shadowOrigin.y += delta.y;
    if (combatSafeArea) {
        combatSafeArea->x += delta.x;
        combatSafeArea->y += delta.y;
    }
}

MapLight readObjectLight(const Json& object) {
    auto source = object.at("lightSource");
    const auto offsetX = source.value("offsetX", 0.f);
    const auto offsetY = source.value("offsetY", 0.f);
    if (!std::isfinite(offsetX) || !std::isfinite(offsetY))
        throw std::runtime_error("Invalid object light offset");
    source["id"] = object.at("id");
    source["x"] = offsetX;
    source["y"] = offsetY;
    auto light = readMapLight(source);
    light.translate({object.at("x").get<float>(), object.at("y").get<float>()});
    light.layer = objectLayer(object);
    return light;
}

bool combatSafeAt(const Map2D& map,SDL_FPoint position) {
    return std::ranges::any_of(map.lights,[&](const auto& light) {
        return light.active() && light.combatSafeArea && SDL_PointInRectFloat(&position,&*light.combatSafeArea);
    });
}

void applyLightConditions(Map2D& map, const Json& game, const Json& scene,std::string_view phase) {
    for (auto& light : map.lights)
        light.conditionMet = (!light.enabledWhen ||
            variable(*light.enabledWhen, game, scene).get<bool>() == light.enabledWhenValue) &&
            (light.phases.empty() || std::ranges::find(light.phases,phase)!=light.phases.end());
}

std::optional<bool> wallFace(const Map2D& map,int column,int row) {
    return wallTiles(map).surface(column,row);
}

std::uint32_t TileLayer::displayedTile(std::size_t slot,std::uint64_t timeMs) const {
    if (streamed) return streamed->tile(static_cast<int>(slot%width),static_cast<int>(slot/width));
    const auto base=cells[slot];
    if (appearances.empty()) return base;
    const auto appearance=appearances.find(slot);
    if (appearance==appearances.end()) return base;
    const auto& [gid,frames,fps]=appearance->second;
    if (frames.empty()) return gid|(base&~gidMask);
    const auto elapsed=timeMs%(1000*frames.size());
    const auto frame=elapsed*fps/1000%frames.size();
    return frames[frame]|(base&~gidMask);
}

std::uint32_t TileLayer::Stream::tile(int x,int y) const {
    const int size=definition.size;
    const std::pair cell{x/size,y/size};
    auto found=std::ranges::find(cache,cell,&CachedChunk::cell);
    if (found==cache.end()) {
        const auto source=definition.paths.find(cell);
        if (source==definition.paths.end()) return 0;
        constexpr std::size_t cacheLimit=24;
        cache.push_front({cell,readTileChunk(source->second,size)});
        if (cache.size()>cacheLimit) cache.pop_back();
    } else cache.splice(cache.begin(),cache,found);
    return cache.front().tiles[(y%size)*size+x%size];
}

Map2D loadMap2D(const Project& project,const Json& node,std::string_view omittedObject,
                const std::set<std::string>& hidden,const Json* sceneVariables) {
    const auto& source=mapTileSource(node);
    const bool inlineGrid=source.contains("tileGrid");
    if (!inlineGrid && !source.contains("asset") && node.contains("mapFile"))
        throw std::runtime_error("Не удалось открыть карту: "+node.at("mapFile").get<std::string>());
    const auto file=inlineGrid?project.asset(node.value("mapFile","Assets/Map/Map2D.map")):project.asset(source.at("asset"));
    Map2D map;
    const auto overrideSize=node.contains("tileSize")?readTileSize(node.at("tileSize")):0;
    const bool rooms=source.contains("roomLayout");
    map.layer=objectLayer(node);
    map.lighting = node.value("lighting", true);
    map.ambient = color(node.value("ambient", std::string("#504858")));
    if (rooms) {
        const auto kit=readRoomKit(project,source.at("asset"));
        auto layout=source.at("roomLayout");
        if (overrideSize) layout["cellSize"]=overrideSize;
        buildRoomMap(map,kit,layout);
        decorateRoomMap(map,kit,layout);
    } else {
        const auto data=inlineGrid?source.at("tileGrid"):readJson(file);
        const bool native=inlineGrid?data.contains("tilewidth"):data.value("format",std::string{})==editableMapFormat;
        if (native && !inlineGrid && data.value("schema",0)!=1) throw std::runtime_error("Unsupported editable tile map schema");
        map.tiled=file.extension()==".tmj"||native;
        map.tileWidth = readTileSize(data.at(map.tiled ? "tilewidth" : "tileSize"),1);
        map.tileHeight = map.tiled ? readTileSize(data.at("tileheight"),1) : map.tileWidth;
        const auto original=readMapGridSize(data);
        const auto dimensions=node.contains("mapSize")?readMapGridSize(node.at("mapSize")):original;
        map.columns=dimensions.columns;
        map.rows=dimensions.rows;
        if (overrideSize) map.tileWidth=map.tileHeight=overrideSize;
        if (map.tiled) {
            loadTiled(map,project,data,file,node,source,native);
        } else {
            if (source.contains("extraTilesets")) loadTiled(map,project,Json::object(),file,node,source,false);
            map.floor = color(data.value("floor", std::string("#403232")));
            auto cells = wallCells(data, source.value("wallCells", Json::object()));
            resizeMapCells(cells,original,map);
            for (int y = 0; y < map.rows; ++y) {
                for (int x = 0; x < map.columns;) {
                    if (!cells[y * map.columns + x]) { ++x; continue; }
                    const auto first = x;
                    while (x < map.columns && cells[y * map.columns + x]) ++x;
                    const SDL_FRect wall{float(first * map.tileWidth), float(y * map.tileHeight),
                                         float((x - first) * map.tileWidth), float(map.tileHeight)};
                    map.walls.push_back(wall);
                    map.wallCollision.push_back(wall);
                }
            }
        }
    }
    for (auto& definition:readTileChunkLayers(project,node)) {
        const auto front=definition.foreground;
        TileLayer layer{definition.name,map.columns,map.rows,{}};
        for (const auto& [cell,path]:definition.paths)
            if (cell.first*definition.size>=map.columns || cell.second*definition.size>=map.rows)
                throw std::runtime_error("Streamed tile chunk lies outside the map: "+path.filename().string());
        layer.streamed=std::make_shared<TileLayer::Stream>(TileLayer::Stream{std::move(definition),{}});
        (front?map.front:map.back).push_back(std::move(layer));
    }
    if (node.contains("backgroundColor")) map.floor=color(node.at("backgroundColor").get_ref<const std::string&>());
    if (node.contains("gridColor")) map.gridColor=color(node.at("gridColor").get_ref<const std::string&>());
    map.gridWidth=std::clamp(node.value("gridWidth",1.f),0.f,8.f);
    if (const auto points=node.find("spawnPoints");points!=node.end()) {
        validateMapSpawnPoints(*points);
        for (const auto& [name,point]:points->items()) {
            const SDL_FPoint position{point.at(0),point.at(1)};
            map.spawns.insert_or_assign(name,position);
            if (name=="start") map.spawn=position;
        }
    }
    for (auto& sprite : map.sprites) sprite.layer=map.layer;
    for (auto& door : map.doors) door.layer=map.layer;
    for (auto& light : map.lights) light.layer=map.layer;
    std::map<fs::path, Json> furnitureAssets;
    std::optional<ContainerCatalog> worldItems;
    const auto baseBack=map.back.size(),baseFront=map.front.size();
    loadObjects(map,project,node.value("children",Json::array()),furnitureAssets,worldItems,omittedObject,hidden,
                variableDefaults(project.data),sceneVariables);
    const auto byOrder=[](const TileLayer& a,const TileLayer& b){ return a.orderInLayers<b.orderInLayers; };
    std::stable_sort(map.back.begin()+baseBack,map.back.end(),byOrder);
    std::stable_sort(map.front.begin()+baseFront,map.front.end(),byOrder);
    for (const auto& door : map.doors) {
        if (door.cutsWall && (door.bounds.x < 0 || door.bounds.y < 0 ||
            door.bounds.x + door.bounds.w > map.columns * map.tileWidth ||
            door.bounds.y + door.bounds.h > map.rows * map.tileHeight))
            throw std::runtime_error("Door opening is outside the map: " + door.id);
    }
    cutDoorOpenings(map);
    if (!map.wallComponents.empty()) {
        for (const auto& door : map.doors) {
            if (!door.cutsWall) continue;
            std::erase_if(map.wallComponents,[&](const auto& cell){
                const SDL_FPoint center{(cell.first%map.columns+.5f)*map.tileWidth,
                                        (cell.first/map.columns+.5f)*map.tileHeight};
                return SDL_PointInRectFloat(&center,&door.bounds);
            });
        }
    }
    if (map.tiled || !map.wallComponents.empty()) collectWallReceivers(map);
    map.obstacles.insert(map.obstacles.end(), map.wallCollision.begin(), map.wallCollision.end());
    map.casters.insert(map.casters.end(), map.wallCollision.begin(), map.wallCollision.end());
    return map;
}

Json sceneMapChildren(const Json& nodes,const Json& map) {
    auto children=map.value("children",Json::array());
    if (const auto* mechanic=topDownMechanic(nodes,map.at("id").get_ref<const std::string&>())) {
        for (const auto& member:mechanic->at("children"))
            if (sceneObjectType(member)!="Map2D") children.push_back(member);
    }
    return children;
}

Map2D loadSceneMap2D(const Project& project,const Json& nodes,const Json& map,std::string_view omittedObject,
                     const std::set<std::string>& hidden,const Json* sceneVariables) {
    const auto* mechanic=topDownMechanic(nodes,map.at("id").get_ref<const std::string&>());
    if (!mechanic) return loadMap2D(project,map,omittedObject,hidden,sceneVariables);
    auto view=map;
    if (mechanic->contains("tileSize")) view["tileSize"]=mechanic->at("tileSize");
    for (const auto* field:{"gridColor","gridWidth"}) {
        if (mechanic->contains(field)) view[field]=mechanic->at(field);
        else view.erase(field);
    }
    view["children"]=sceneMapChildren(nodes,map);
    auto world=loadMap2D(project,view,omittedObject,hidden,sceneVariables);
    if (world.playerObjectId.empty()) {
        world.drawPlayer=false;
        world.playerSpeed=0.f;
    }
    return world;
}

SDL_Texture* MapRenderer::image(SDL_Renderer* renderer, const fs::path& path) {
    if (path.empty()) return nullptr;
    if (auto found = images_.find(path); found != images_.end()) return found->second.get();
    const auto data = readText(path);
    if (data.size() > std::numeric_limits<int>::max()) throw std::runtime_error("Image file is too large");
    int width, height;
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()), int(data.size()), &width, &height, nullptr, 4), stbi_image_free);
    if (!pixels) throw std::runtime_error("Could not decode PNG " + path.string());
    Texture texture(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, width, height), SDL_DestroyTexture);
    if (!texture || !SDL_UpdateTexture(texture.get(), nullptr, pixels.get(), width * 4) ||
        !SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST) || !SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_BLEND))
        throw std::runtime_error(SDL_GetError());
    return images_.emplace(path, std::move(texture)).first->second.get();
}

void MapRenderer::draw(SDL_Renderer* renderer, const Map2D& map, MapViewport view, SDL_FPoint player, SDL_Point facing,
                       bool showLighting,float walkTime,std::span<const MapSprite> dynamicSprites,
                       std::span<const SceneLight> playerLights,FrameProfile* profile) {
    const auto projectRect = [&](SDL_FRect rect) {
        return SDL_FRect{(rect.x - view.origin.x) * view.scale, (rect.y - view.origin.y) * view.scale,
                         rect.w * view.scale, rect.h * view.scale};
    };
    const auto roomRect = [&](SDL_FRect rect) {
        const auto x=std::round((rect.x-view.origin.x)*view.scale);
        const auto y=std::round((rect.y-view.origin.y)*view.scale);
        const auto right=std::round((rect.x+rect.w-view.origin.x)*view.scale);
        const auto bottom=std::round((rect.y+rect.h-view.origin.y)*view.scale);
        return SDL_FRect{x,y,right-x,bottom-y};
    };
    const SDL_FRect screen{0, 0, float(view.width), float(view.height)};
    const auto fill = [&](SDL_FRect rect, SDL_Color ink) {
        SDL_SetRenderDrawColor(renderer, ink.r, ink.g, ink.b, ink.a);
        rect = projectRect(rect);
        SDL_RenderFillRect(renderer, &rect);
    };
    float left=0.f,top=0.f,right=float(map.tileWidth),bottom=float(map.tileHeight);
    for (const auto& atlas:map.atlases) if (atlas.tileBounds) {
        const auto b=*atlas.tileBounds;
        left=std::min(left,b.x);
        top=std::min(top,b.y);
        right=std::max(right,b.x+b.w);
        bottom=std::max(bottom,b.y+b.h);
    }
    const auto cell=[](double axis,int size,int limit) {
        return static_cast<int>(std::clamp(axis/size,0.,double(limit)));
    };
    const auto x0=cell(view.origin.x-right+map.tileWidth,map.tileWidth,map.columns);
    const auto y0=cell(view.origin.y-bottom+map.tileHeight,map.tileHeight,map.rows);
    const auto x1=static_cast<int>(std::clamp(std::ceil((view.origin.x+view.width/view.scale-left)/map.tileWidth),0.f,float(map.columns)));
    const auto y1=static_cast<int>(std::clamp(std::ceil((view.origin.y+view.height/view.scale-top)/map.tileHeight),0.f,float(map.rows)));
    const auto tileTime=view.tileTimeMs.value_or(SDL_GetTicks());
    const auto tiles = [&](const std::vector<TileLayer>& layers,bool authoredOnly=false) {
        if (!view.showTiles) return;
        for (const auto& layer : layers) {
            if (authoredOnly && !layer.authored) continue;
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
                const auto cell = layer.displayedTile(y * layer.width + x,tileTime);
                const auto gid = cell & gidMask;
                if (!gid) continue;
                const auto atlas = std::find_if(map.atlases.begin(), map.atlases.end(), [&](const auto& item) {
                    return gid >= item.first && gid - item.first < std::uint32_t(item.count);
                });
                if (atlas == map.atlases.end()) continue;
                const auto slot = int(gid - atlas->first);
                const SDL_FRect src{float(atlas->margin + slot % atlas->columns * (atlas->width + atlas->spacing)),
                                   float(atlas->margin + slot / atlas->columns * (atlas->height + atlas->spacing)),
                                   float(atlas->width), float(atlas->height)};
                auto tile=atlas->tileBounds.value_or(SDL_FRect{0,0,float(map.tileWidth),float(map.tileHeight)});
                tile.x+=x*map.tileWidth;
                tile.y+=y*map.tileHeight;
                const auto dst=map.room?roomRect(tile):projectRect(tile);
                if (dst.w<=0 || dst.h<=0 || !SDL_HasRectIntersectionFloat(&screen,&dst)) continue;
                auto* texture = image(renderer, atlas->image);
                const bool flipX = (cell & 0x80000000u) != 0, flipY = (cell & 0x40000000u) != 0;
                if (cell & 0x20000000u) {
                    SDL_Vertex vertices[4];
                    for (int i = 0; i < 4; ++i) {
                        const bool right = (i & 1) != 0, bottom = (i & 2) != 0;
                        vertices[i] = {{dst.x + right * dst.w, dst.y + bottom * dst.h}, {1, 1, 1, 1},
                                       {(src.x + (bottom != flipY) * src.w) / texture->w,
                                        (src.y + (right != flipX) * src.h) / texture->h}};
                    }
                    constexpr int indices[]{0, 1, 3, 0, 3, 2};
                    SDL_RenderGeometry(renderer, texture, vertices, 4, indices, 6);
                } else {
                    const auto flip = static_cast<SDL_FlipMode>((flipX ? SDL_FLIP_HORIZONTAL : 0) | (flipY ? SDL_FLIP_VERTICAL : 0));
                    if (flip == SDL_FLIP_NONE) SDL_RenderTexture(renderer, texture, &src, &dst);
                    else SDL_RenderTextureRotated(renderer, texture, &src, &dst, 0, nullptr, flip);
                }
            }
        }
    };
    const auto included=[&](int layer) { return (view.layers & layerBit(layer))!=0; };
    const auto suppressed=[&](std::string_view id) {
        return !id.empty() && (id==view.suppressedObject ||
            std::binary_search(view.suppressedSelection.begin(),view.suppressedSelection.end(),id));
    };
    if (included(map.layer)) {
        SDL_BlendMode blend;
        SDL_GetRenderDrawBlendMode(renderer,&blend);
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        fill({0, 0, float(map.columns * map.tileWidth), float(map.rows * map.tileHeight)},
             view.colors.floor.value_or(map.floor));
        SDL_SetRenderDrawBlendMode(renderer,blend);
        if (!view.referenceImage.empty()) {
            auto* texture=image(renderer,view.referenceImage);
            const auto dst=projectRect({view.referencePosition.x,view.referencePosition.y,float(texture->w),float(texture->h)});
            SDL_SetTextureAlphaModFloat(texture,view.referenceOpacity);
            SDL_RenderTexture(renderer,texture,nullptr,&dst);
            SDL_SetTextureAlphaModFloat(texture,1.f);
        }
        if (!map.room || !map.room->decor) tiles(map.back);
        for (const auto& wall : map.walls) fill(wall, {86, 80, 105, 255});
        if (map.room && map.room->decor) {
            const auto& raster=map.room->decor;
            if (roomRaster_.lock()!=raster || !roomTexture_) {
                roomTexture_.reset(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,
                                                     raster->width,raster->height));
                if (!roomTexture_ || !SDL_UpdateTexture(roomTexture_.get(),nullptr,raster->pixels.data(),raster->width*4) ||
                    !SDL_SetTextureScaleMode(roomTexture_.get(),SDL_SCALEMODE_NEAREST) ||
                    !SDL_SetTextureBlendMode(roomTexture_.get(),SDL_BLENDMODE_BLEND))
                    throw std::runtime_error(SDL_GetError());
                roomRaster_=raster;
            }
            const auto bounds=roomRect({0,0,float(raster->width),float(raster->height)});
            SDL_RenderTexture(renderer,roomTexture_.get(),nullptr,&bounds);
            tiles(map.back,true);
        }
    }
    for (const auto& item : map.placeholders)
        if (included(item.layer) && !suppressed(item.objectId)) fill(item.bounds, {142, 95, 58, 255});

    using Plane=MapSprite::Plane;
    std::vector<const MapSprite*> surfaces,visible,ceilings;
    const auto offer = [&](const MapSprite& sprite) {
        const auto dst = projectRect(sprite.bounds);
        if (sprite.rotation==0.f && !SDL_HasRectIntersectionFloat(&screen,&dst)) return;
        auto& queue=sprite.plane==Plane::Surface?surfaces:sprite.plane==Plane::Ceiling?ceilings:visible;
        queue.push_back(&sprite);
    };
    for (const auto& sprite : map.sprites)
        if (included(sprite.layer) && !suppressed(sprite.objectId)) offer(sprite);
    for (const auto& sprite : dynamicSprites)
        if (included(sprite.layer)) offer(sprite);
    const bool drawPlayer=map.drawPlayer && (view.showImplicitPlayer || !map.playerObjectId.empty());
    const auto hero=playerSprite(map,player,facing,walkTime);
    const auto renderSprite=[&](const MapSprite* sprite) {
        auto dst = projectRect(sprite->bounds);
        if (sprite==&hero || (!map.playerObjectId.empty() && sprite->objectId==map.playerObjectId)) {
            // Snap the rendered player to the same grid as the floored camera offset.
            dst.x=std::floor(dst.x);
            dst.y=std::floor(dst.y);
        }
        if (auto* tex = image(renderer, sprite->image)) {
            const auto& region = sprite->source;
            const auto* source = region ? &*region : nullptr;
            const bool covered=sprite->cover && drawPlayer && SDL_PointInRectFloat(&player,&*sprite->cover);
            const auto opacity=sprite->opacity*(covered?sprite->coveredOpacity:1.f);
            float alpha=1.f;
            if (opacity!=1.f) {
                SDL_GetTextureAlphaModFloat(tex,&alpha);
                SDL_SetTextureAlphaModFloat(tex,alpha*opacity);
            }
            const auto flip=static_cast<SDL_FlipMode>((sprite->flipX?SDL_FLIP_HORIZONTAL:0)|(sprite->flipY?SDL_FLIP_VERTICAL:0));
            const SDL_FPoint pivot{sprite->rotationCenter.x*view.scale,sprite->rotationCenter.y*view.scale};
            if (flip!=SDL_FLIP_NONE || sprite->rotation!=0.f)
                SDL_RenderTextureRotated(renderer,tex,source,&dst,sprite->rotation,&pivot,flip);
            else SDL_RenderTexture(renderer,tex,source,&dst);
            if (opacity!=1.f) SDL_SetTextureAlphaModFloat(tex,alpha);
        } else if (sprite->fallback) {
            fill(sprite->bounds,*sprite->fallback);
        } else if (sprite == &hero) {
            fill({player.x - 4, player.y - 8, 8, 12}, {111, 199, 177, 255});
            fill({player.x - 3, player.y - 11, 6, 6}, {253, 213, 167, 255});
        }
    };
    for (const auto* sprite : surfaces) renderSprite(sprite);
    for (const auto& door : map.doors) {
        if (!included(door.layer) || suppressed(door.id)) continue;
        const auto& sprite = door.open ? door.openSprite : door.closedSprite;
        if (!sprite.image.empty()) {
            offer(sprite);
        } else if (door.cutsWall) {
            const auto d = door.bounds;
            const float edge = 3.f, frame = 4.f;
            const auto center = door.vertical ? d.x + d.w / 2.f : d.y + d.h / 2.f;
            if (door.vertical) {
                fill({center-frame, d.y, frame*2, edge}, {142,118,97,255});
                fill({center-frame, d.y+d.h-edge, frame*2, edge}, {142,118,97,255});
                if (!door.open) fill({center-edge, d.y+edge, edge*2, d.h-edge*2}, {117,76,51,255});
            } else {
                fill({d.x, center-frame, edge, frame*2}, {142,118,97,255});
                fill({d.x+d.w-edge, center-frame, edge, frame*2}, {142,118,97,255});
                if (!door.open) fill({d.x+edge, center-edge, d.w-edge*2, edge*2}, {117,76,51,255});
            }
        }
    }
    if (drawPlayer && included(map.playerLayer) && !suppressed(map.playerObjectId)) offer(hero);
    std::stable_sort(visible.begin(),visible.end(),[](const auto* a,const auto* b){
        return std::tie(a->sortingLayer,a->sortingOrder,a->depth)<std::tie(b->sortingLayer,b->sortingOrder,b->depth);
    });
    for (const auto* sprite : visible) renderSprite(sprite);
    if (included(map.layer)) tiles(map.front);
    for (const auto* sprite : ceilings) renderSprite(sprite);
    if (!showLighting || !map.lighting) return;

    ProfileTimer lightingTimer(profile?&profile->lightingMs:nullptr);
    ProfileTimer setupTimer(profile?&profile->lightSetupMs:nullptr);
    lighting_.clear(std::min(64, int(std::ceil(2 * map.tileHeight * view.scale))));
    for (auto receiver : map.wallReceivers) {
        receiver.surface = projectRect(receiver.surface);
        if (!SDL_HasRectIntersectionFloat(&receiver.surface, &screen)) continue;
        receiver.floorSample = projectRect(receiver.floorSample);
        lighting_.add_wall_receiver(receiver);
    }
    for (const auto& rect : map.casters) lighting_.add_occluder(projectRect(rect));
    for (const auto& door : map.doors) if (!door.open) lighting_.add_occluder(projectRect(door.bounds));
    const auto emit=[&](SceneLight emitter) {
        const auto center = projectRect({emitter.center.x, emitter.center.y, 0, 0});
        const auto origin = projectRect({emitter.shadowOrigin.x, emitter.shadowOrigin.y, 0, 0});
        emitter.center = {center.x, center.y};
        emitter.shadowOrigin = {origin.x, origin.y};
        if (emitter.floorEdge) *emitter.floorEdge = (*emitter.floorEdge - view.origin.y) * view.scale;
        emitter.radius.x *= view.scale;
        emitter.radius.y *= view.scale;
        emitter.softness *= view.scale;
        lighting_.add_light(emitter);
    };
    const auto wallLayout = wallTiles(map);
    for (const auto& light : map.lights) {
        if (!light.active() || !included(light.layer)) continue;
        if (auto emitter = projectWallLight(map, wallLayout, light)) {
            if (light.flicker>0.f) {
                const auto t=static_cast<float>(tileTime%600000)*.0062831853f*light.flickerHz;
                const auto offset=light.position.x*.021f+light.position.y*.034f;
                const auto wave=.5f+.25f*(std::sin(t+offset)+std::sin(t*1.837f-offset));
                emitter->color.a*=1.f-light.flicker*wave;
            }
            if (const auto& ink=view.colors.light;ink && std::ranges::find(view.colors.lightIds,light.id)!=view.colors.lightIds.end())
                emitter->color={ink->r/255.f,ink->g/255.f,ink->b/255.f,emitter->color.a};
            emit(*emitter);
        }
    }
    for (const auto& light : playerLights) emit(light);
    if (playerLights.empty() && map.lamp) {
        const auto position = projectRect({player.x, player.y - 4, 0, 0});
        const SDL_FPoint center{position.x, position.y};
        const auto radius = 150.f * view.scale;
        lighting_.add_light({center, center, {radius, radius}, {1, .84f, .68f, .9f}, 1.5f * view.scale,
                             LightShape::Flashlight, facing});
    }
    setupTimer.stop();
    if (!lighting_.apply(renderer,view.width,view.height,map.ambient,profile)) throw std::runtime_error(SDL_GetError());
}

}
