#pragma once

#include "Core/Rooms.hpp"

#include <cstdint>
#include <memory>

namespace cn {

struct Map2D;

struct RoomRaster {
    int width, height;
    std::vector<std::uint8_t> pixels;
};

struct RoomWorld {
    RoomPlan plan;
    std::vector<RoomFace> faces;
    std::vector<RoomConflict> conflicts;
    std::vector<int> wallBase;
    std::shared_ptr<const RoomRaster> decor;
    std::size_t orphanedFinish=0;

    RoomCell atMapCell(int x,int y) const { return {x-roomSidePadding,y-roomTopPadding}; }
    std::optional<RoomCell> wallAt(int x,int y,int mapColumns) const;
};

void buildRoomMap(Map2D& map,const RoomKit& kit,const Json& layout);
void decorateRoomMap(Map2D& map,const RoomKit& kit,const Json& layout);

}
