#pragma once

#include "Core/Project.hpp"

#include <map>
#include <optional>

namespace cn {

inline constexpr int roomTopPadding = 25;
inline constexpr int roomSidePadding = 1;
inline constexpr int roomPlanLimit = 64;
inline constexpr int maxRoomWallHeight = roomTopPadding-1;
inline constexpr int defaultRoomClearance = 1;

struct RoomCell {
    int x, y;
    auto operator<=>(const RoomCell&) const = default;
};

struct RoomConflict {
    RoomCell lower;
    int gap;
    std::optional<RoomCell> blocker;
};

struct RoomFace {
    RoomCell start;
    int length;
};

struct RoomPlan {
    int columns, rows, cellSize, wallHeight, clearanceAboveWall;
    std::vector<std::string> floor;
    std::map<std::string,Json,std::less<>> zones;
    std::set<RoomCell> openings;
    std::set<RoomCell> masonry;

    bool contains(RoomCell cell) const;
    std::string_view zone(RoomCell cell) const;
    bool walkable(RoomCell cell) const { return !zone(cell).empty(); }
    int requiredClearance() const { return wallHeight+clearanceAboveWall; }
};

struct RoomAtlas {
    fs::path definition, image;
    int columns, rows, cell, count;
};

struct RoomKit {
    fs::path root;
    Json data;
    std::map<std::string,RoomAtlas,std::less<>> atlases;

    fs::path file(std::string_view relative) const;
};

std::string roomKey(RoomCell cell);
Json newRoomPlan(int cellSize, int wallHeight, int columns=32, int rows=24,
                 int clearanceAboveWall=defaultRoomClearance);
RoomPlan readRoomPlan(const Json& data);
std::vector<RoomConflict> roomConflicts(const RoomPlan& plan);
std::vector<RoomFace> roomFaces(const RoomPlan& plan, const std::vector<RoomConflict>& conflicts);
RoomKit readRoomKit(const Project& project, const std::string& asset);

}
