#pragma once

#include "Runtime/CombatWorld.hpp"
#include "Runtime/WorldEffects.hpp"

namespace cn {

struct World2D {
    explicit World2D(Map2D loaded):map(std::move(loaded)) {}

    Map2D map;
    std::unique_ptr<CombatWorld> combat;
    MapRenderer renderer;
    WorldEffects effects;
    std::uint64_t ticks=0;
};

}
