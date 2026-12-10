#pragma once

#include "Core/Production.hpp"

namespace cn {

void requireConstructionPackage(const Project& project);
bool hasConstructionPackage(const Project& project);

struct BuildReservation {
    float x,y,width,height;
};

struct Blueprint {
    std::string id,name,prefab,scaffoldSprite;
    int steps;
    bool rotatable;
    std::vector<ContainerStack> materials,refund;
    Json geometry;
    std::optional<CraftStationPoint> station;
};

struct BuildZone {
    float x,y,width,height,grid;
    std::string materials;
    std::vector<std::string> blueprints;
    std::vector<BuildReservation> reserved;
};

struct BuildDesk {
    std::string zone;
    float reach;
};

Blueprint readBlueprint(const Project& project,const std::string& path,const ContainerCatalog& items,const CraftingCatalog& crafting);
void validateZoneBlueprint(const BuildZone& zone,const Blueprint& blueprint);
BuildZone readBuildZone(const Json& node,const ContainerCatalog& items);
BuildDesk readBuildDesk(const Json& node);

}
