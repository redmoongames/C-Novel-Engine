#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

inline constexpr std::uint32_t tileGidMask=0x0fffffffu;
inline constexpr std::array smartTileOffsets{
    std::pair{-1,-1},std::pair{0,-1},std::pair{1,-1},std::pair{-1,0},
    std::pair{1,0},std::pair{-1,1},std::pair{0,1},std::pair{1,1}
};

enum class SmartNeighbor { Any, Same, Different, Empty, Occupied };
enum class SmartOutput { Fixed, Random, Animation };
inline constexpr std::array smartNeighborNames{"any","same","different","empty","occupied"};
inline constexpr std::array smartOutputNames{"fixed","random","animation"};
inline constexpr int maxSmartRules=128, maxSmartFrames=128, maxSmartFps=60;

struct SmartTileRule {
    std::array<SmartNeighbor,smartTileOffsets.size()> neighbors{};
    SmartOutput output=SmartOutput::Fixed;
    std::vector<std::uint32_t> frames;
    unsigned fps=8;
};

struct SmartTile {
    bool enabled=true;
    std::string group;
    std::vector<SmartTileRule> rules;
};

std::uint32_t readTileGid(const Json& value,bool allowFlags=false);
SmartTile readSmartTile(const Json& data);

}
