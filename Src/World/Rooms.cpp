#include "World/Rooms.hpp"

#include "World/Map2D.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cn {
namespace {
const Json empty=Json::object();

const Json& section(const Json& data,std::string_view key) {
    const auto it=data.find(key);
    return it==data.end()?empty:*it;
}

int wrap(int value,int mod) { return (value%mod+mod)%mod; }

const Json& material(const Json& data,std::string_view id) {
    for (const auto& entry:data)
        if (jsonStringEquals(entry.at("id"),id)) return entry;
    throw std::runtime_error("Unknown room wall material: "+std::string(id));
}

std::string finish(const RoomPlan& plan,const Json& layout,const Json& defaults,RoomCell cell,const char* key,bool wall) {
    if (wall) {
        const auto& surface=section(section(layout,"surfaces"),roomKey(cell));
        if (surface.contains(key)) return surface.at(key);
    }
    return plan.zones.at(std::string(plan.zone(cell))).value(key,defaults.at(key).get<std::string>());
}
}

std::optional<RoomCell> RoomWorld::wallAt(int x,int y,int mapColumns) const {
    if (x<0 || y<0 || x>=mapColumns || std::size_t(y)*mapColumns+x>=wallBase.size()) return std::nullopt;
    const int base=wallBase[y*mapColumns+x];
    if (base<0) return std::nullopt;
    return RoomCell{x-roomSidePadding,base};
}

void buildRoomMap(Map2D& map,const RoomKit& kit,const Json& layout) {
    auto plan=readRoomPlan(layout);
    const int size=plan.cellSize;
    const auto key=std::to_string(size);
    if (std::find(kit.data.at("cellSizes").begin(),kit.data.at("cellSizes").end(),size)==kit.data.at("cellSizes").end())
        throw std::runtime_error("Room kit does not support a "+key+" px grid");
    map.tiled=true;
    map.floor={0,0,0,255};
    map.tileWidth=map.tileHeight=size;
    map.columns=plan.columns+2*roomSidePadding;
    map.rows=plan.rows+roomTopPadding+1;
    const int count=map.columns*map.rows;
    auto conflicts=roomConflicts(plan);
    auto faces=roomFaces(plan,conflicts);
    map.room.emplace(RoomWorld{std::move(plan),std::move(faces),std::move(conflicts),std::vector<int>(count,-1)});
    const auto& room=*map.room;
    const auto& floors=kit.data.at("floors");
    const auto& walls=kit.data.at("walls");
    const auto& defaults=kit.data.at("defaults");
    std::uint32_t gid=1;
    for (const auto& [name,atlas]:kit.atlases) {
        if (atlas.cell!=size) continue;
        map.atlases.push_back({gid,atlas.count,atlas.columns,size,size,0,0,atlas.image,atlas.definition});
        gid+=atlas.count;
    }
    const auto atlasFor=[&](const std::string& name)->const TileAtlas& {
        const auto path=kit.file(name);
        const auto found=std::find_if(map.atlases.begin(),map.atlases.end(),[&](const auto& atlas){return atlas.definition==path;});
        if (found==map.atlases.end()) throw std::runtime_error("Room tile requires a compatible tileset: "+name);
        return *found;
    };
    const auto index=[&](RoomCell cell){return (cell.y+roomTopPadding)*map.columns+cell.x+roomSidePadding;};
    const auto overridden=[&](const Json& overrides,const std::string& at,std::uint32_t fallback) {
        const auto it=overrides.find(at);
        if (it==overrides.end()) return fallback;
        const auto& atlas=atlasFor(it->at("tileset").get<std::string>());
        const int tile=it->at("index");
        if (tile<0 || tile>=atlas.count) throw std::runtime_error("Room tile override exceeds its atlas");
        return atlas.first+tile;
    };
    TileLayer floor{"floor",map.columns,map.rows,std::vector<std::uint32_t>(count)};
    TileLayer wall{"walls",map.columns,map.rows,std::vector<std::uint32_t>(count)};
    std::map<std::string,const TileAtlas*,std::less<>> floorAtlases;
    for (const auto& [id,data]:floors.items())
        floorAtlases[id]=&atlasFor(data.at("variants").at(key).at("tileset"));
    bool spawned=false;
    std::size_t usedFloorTiles=0,usedWallTiles=0,usedSurfaces=0;
    for (int y=0;y<room.plan.rows;++y) for (int x=0;x<room.plan.columns;++x) {
        const RoomCell cell{x,y};
        if (!room.plan.walkable(cell)) continue;
        const auto id=finish(room.plan,layout,defaults,cell,"floor",false);
        const auto& atlas=*floorAtlases.at(id);
        const auto& repeat=floors.at(id).at("repeatCells");
        const auto tile=atlas.first+wrap(y,repeat[1])*atlas.columns+wrap(x,repeat[0]);
        if (section(layout,"floorTiles").contains(roomKey(cell))) ++usedFloorTiles;
        floor.cells[index(cell)]=overridden(section(layout,"floorTiles"),roomKey(cell),tile);
        if (!spawned) {
            map.spawn={(x+roomSidePadding+.5f)*size,(y+roomTopPadding+.75f)*size};
            spawned=true;
        }
    }
    if (!spawned) map.spawn={(room.plan.columns/2.f+roomSidePadding)*size,(roomTopPadding+4.f)*size};
    map.spawns.emplace("start",map.spawn);

    const auto& wallAtlas=atlasFor(walls.at("variants").at(key).at("tileset"));
    std::map<std::string,const Json*,std::less<>> wallMaterials;
    for (const auto& face:room.faces) for (int x=face.start.x;x<face.start.x+face.length;++x) {
        const RoomCell base{x,face.start.y};
        if (section(layout,"surfaces").contains(roomKey(base))) ++usedSurfaces;
        const auto id=finish(room.plan,layout,defaults,base,"wall",true);
        if (!wallMaterials.contains(id)) wallMaterials[id]=&material(walls.at("stamps"),id);
        const auto& stamp=*wallMaterials.at(id);
        const auto& rect=stamp.at("atlasRect16");
        const int startX=rect[0].get<int>()/16, startY=rect[1].get<int>()/16;
        const int repeatX=rect[2].get<int>()/16, repeatY=rect[3].get<int>()/16;
        for (int rise=1;rise<=room.plan.wallHeight;++rise) {
            const int row=room.plan.wallHeight-rise;
            int textureY=wrap(startY+base.y-rise,repeatY);
            if (stamp.contains("bands16")) {
                const auto& bands=stamp.at("bands16");
                const int top=bands.at("top").get<int>()/16, middle=bands.at("middle").get<int>()/16;
                const int bottom=bands.at("bottom").get<int>()/16;
                const int visibleTop=std::min(top,std::max(0,room.plan.wallHeight-bottom));
                if (row<visibleTop) textureY=top-visibleTop+row;
                else if (rise<=bottom) textureY=top+middle+bottom-rise;
                else textureY=top+wrap(row-visibleTop,middle);
                textureY+=startY;
            } else textureY=startY+wrap(base.y-rise,repeatY);
            const auto gid=wallAtlas.first+textureY*wallAtlas.columns+startX+wrap(x,repeatX);
            const auto slot=index({x,base.y-rise});
            const auto overrideKey=roomKey(base)+","+std::to_string(rise);
            if (section(layout,"wallTiles").contains(overrideKey)) ++usedWallTiles;
            wall.cells[slot]=overridden(section(layout,"wallTiles"),overrideKey,gid);
            map.room->wallBase[slot]=base.y;
        }
        map.wallCollision.push_back({float((x+roomSidePadding)*size),float((base.y+roomTopPadding-room.plan.wallHeight)*size),
            float(size),float(room.plan.wallHeight*size)});
    }
    const auto& masonry=atlasFor(walls.at("masonry").at(key).at("tileset"));
    for (const auto cell:room.plan.masonry) {
        if (room.wallBase[index(cell)]<0)
            wall.cells[index(cell)]=masonry.first+wrap(cell.x,masonry.columns);
    }
    map.room->orphanedFinish=section(layout,"floorTiles").size()-usedFloorTiles+
        section(layout,"wallTiles").size()-usedWallTiles+section(layout,"surfaces").size()-usedSurfaces;
    // Void remains physically closed, independently of the appearance of the facade.
    for (int y=0;y<map.rows;++y) for (int x=0;x<map.columns;) {
        const auto open=[&](int column){return room.plan.walkable(room.atMapCell(column,y));};
        if (open(x)) { ++x; continue; }
        const int start=x;
        while (x<map.columns && !open(x)) ++x;
        map.obstacles.push_back({float(start*size),float(y*size),float((x-start)*size),float(size)});
    }
    map.back.push_back(std::move(floor));
    map.back.push_back(std::move(wall));
}
}
