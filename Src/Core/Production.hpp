#pragma once

#include "Core/Crafting.hpp"

namespace cn {

struct ResourceDrop {
    WorldItemDefinition item;
    float x,y;
};

struct ResourceNode {
    int hits,energy;
    float reach;
    std::string tool,toolContainer,energyVariable,depletedState;
    std::vector<ResourceDrop> drops;
};

struct CraftStationPoint {
    std::string recipe;
    int workTicks;
    float reach;
    bool acceptCarry;
};

float productionReach(const Json& component);
ResourceNode readResourceNode(const Json& node,const ContainerCatalog& containers,const Json& game);
CraftStationPoint readCraftStationPoint(const Json& node,const CraftingCatalog& catalog);
void validateProductionComponents(const Json& node,const ContainerCatalog& containers,
                                  const CraftingCatalog& crafting,const Json& game);

}
