#pragma once

#include "Core/Construction.hpp"
#include "World/Map2D.hpp"

namespace cn {

struct ConstructionSite {
    std::string zone,blueprint,container;
    SDL_FPoint position;
    int remaining,quarterTurns;
    std::vector<ContainerStack> paid,refund;
};

struct Construction {
    std::map<std::string,ConstructionSite,std::less<>> sites;
    std::uint64_t nextId = 1;

    Json save() const;
    static Construction restore(const Json& data,const ContainerCatalog& items);
};

MapPropArtwork constructionArtwork(const Project& project,const Map2D& map,const Blueprint& blueprint,
                                    const std::string& id,SDL_FPoint position,int quarterTurns,bool completed);
const char* checkBuildZonePlacement(const BuildZone& zone,SDL_FRect footprint);
SDL_FPoint snapToBuildZone(const BuildZone& zone,SDL_FPoint point);

}
