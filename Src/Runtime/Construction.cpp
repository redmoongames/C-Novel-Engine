#include "Runtime/Construction.hpp"

#include <cmath>

namespace cn {
namespace {

Json stacks(const std::vector<ContainerStack>& source) {
    auto result=Json::array();
    for (const auto& item:source)
        result.push_back({{"item",item.item},{"count",item.count},{"quality",item.quality}});
    return result;
}

std::vector<ContainerStack> readStacks(const Json& data,const ContainerCatalog& items) {
    if (!data.is_array() || data.size()>64) throw std::runtime_error("Invalid saved construction materials");
    std::vector<ContainerStack> result;
    for (const auto& item:data) {
        const auto id=item.at("item").get<std::string>();
        const auto& count=item.at("count");
        const auto& quality=item.at("quality");
        if (!items.items.contains(id) || !count.is_number_integer() || count<1 || count>100000 ||
            !quality.is_number_integer() || quality<0 || quality>5)
            throw std::runtime_error("Invalid saved construction material: "+id);
        result.push_back({id,count.get<int>(),quality.get<int>()});
    }
    return result;
}

SDL_FRect rotateBounds(SDL_FRect box,SDL_FPoint center,int turns) {
    const auto x=box.x-center.x,y=box.y-center.y;
    switch (turns) {
        case 1: return {center.x-y-box.h,center.y+x,box.h,box.w};
        case 2: return {center.x-x-box.w,center.y-y-box.h,box.w,box.h};
        case 3: return {center.x+y,center.y-x-box.w,box.h,box.w};
        default: return box;
    }
}

}

Json Construction::save() const {
    if (sites.empty() && nextId==1) return {};
    auto placed=Json::object();
    for (const auto& [id,site]:sites)
        placed[id]={{"zone",site.zone},{"blueprint",site.blueprint},{"container",site.container},
                    {"position",{site.position.x,site.position.y}},{"remaining",site.remaining},{"quarterTurns",site.quarterTurns},
                    {"paid",stacks(site.paid)},{"refund",stacks(site.refund)}};
    return {{"sites",std::move(placed)},{"nextId",nextId}};
}

Construction Construction::restore(const Json& data,const ContainerCatalog& items) {
    Construction result;
    if (data.is_null()) return result;
    const auto& next=data.at("nextId");
    const auto& sites=data.at("sites");
    if (!next.is_number_unsigned() || next==0 || !sites.is_object())
        throw std::runtime_error("Invalid saved construction state");
    result.nextId=next.get<std::uint64_t>();
    for (const auto& [id,entry]:sites.items()) {
        const auto& position=entry.at("position");
        const auto& remaining=entry.at("remaining");
        const auto turns=entry.value("quarterTurns",Json(0));
        if (!turns.is_number_integer() || turns<0 || turns>3 || !id.starts_with("@build.") || !position.is_array() || position.size()!=2 ||
            !remaining.is_number_integer() || remaining<0 || remaining>100000)
            throw std::runtime_error("Invalid saved construction site: "+id);
        ConstructionSite site{entry.at("zone"),entry.at("blueprint"),entry.at("container"),
            {position.at(0),position.at(1)},remaining.get<int>(),turns.get<int>(),
            readStacks(entry.at("paid"),items),readStacks(entry.at("refund"),items)};
        const bool validContainer=site.container.empty()?(site.paid.empty() && site.refund.empty()):items.containers.contains(site.container);
        if (!std::isfinite(site.position.x) || !std::isfinite(site.position.y) || !validContainer)
            throw std::runtime_error("Invalid saved construction placement: "+id);
        result.sites.emplace(id,std::move(site));
    }
    return result;
}

MapPropArtwork constructionArtwork(const Project& project,const Map2D& map,const Blueprint& blueprint,
                                    const std::string& id,SDL_FPoint position,int quarterTurns,bool completed) {
    auto node=blueprint.geometry;
    node["id"]=id;
    node["x"]=position.x;
    node["y"]=position.y;
    auto artwork=readMapProp(project,map,node);
    artwork.furniture.footprint=rotateBounds(artwork.furniture.footprint,position,quarterTurns);
    if (!completed) {
        const auto& box=artwork.furniture.artwork;
        MapSprite scaffold{box,blueprint.scaffoldSprite.empty()?fs::path{}:project.asset(blueprint.scaffoldSprite),
            position.y,{},false,id,objectLayer(node)};
        if (blueprint.scaffoldSprite.empty()) {
            scaffold.bounds=artwork.furniture.footprint;
            scaffold.fallback=SDL_Color{174,140,90,255};
        }
        scaffold.rotationCenter={position.x-box.x,position.y-box.y};
        artwork.sprites={std::move(scaffold)};
        artwork.castsShadow=false;
    }
    for (auto& sprite:artwork.sprites)
        if (!sprite.fallback) sprite.rotation+=90.f*quarterTurns;
    artwork.furniture.artwork=rotateBounds(artwork.furniture.artwork,position,quarterTurns);
    return artwork;
}

const char* checkBuildZonePlacement(const BuildZone& zone,SDL_FRect box) {
    if (box.x<zone.x || box.y<zone.y || box.x+box.w>zone.x+zone.width || box.y+box.h>zone.y+zone.height)
        return "Outside the build zone";
    for (const auto& reservation:zone.reserved) {
        const SDL_FRect bounds{reservation.x,reservation.y,reservation.width,reservation.height};
        if (SDL_HasRectIntersectionFloat(&box,&bounds)) return "Passage reserved";
    }
    return nullptr;
}

SDL_FPoint snapToBuildZone(const BuildZone& zone,SDL_FPoint point) {
    return {zone.x+(std::floor((point.x-zone.x)/zone.grid)+.5f)*zone.grid,
            zone.y+(std::floor((point.y-zone.y)/zone.grid)+.5f)*zone.grid};
}

}
