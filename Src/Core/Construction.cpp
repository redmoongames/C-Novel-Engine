#include "Core/Construction.hpp"

#include "Core/AssetPackage.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Prefab.hpp"

#include <cmath>

namespace cn {
namespace {

float dimension(const Json& data,const char* key,float fallback,float minimum,float maximum) {
    const auto value=data.value(key,fallback);
    if (!std::isfinite(value) || value<minimum || value>maximum)
        throw std::runtime_error(std::string("Invalid Construction setting: ")+key);
    return value;
}

std::vector<ContainerStack> materials(const Json& data,const ContainerCatalog& items) {
    if (!data.is_object() || data.size()>64) throw std::runtime_error("Blueprint materials must be an object");
    std::vector<ContainerStack> result;
    for (const auto& [id,count]:data.items()) {
        const auto item=items.items.find(id);
        if (item==items.items.end() || !count.is_number_integer() || count<1 || count>100000)
            throw std::runtime_error("Invalid Blueprint material: "+id);
        result.push_back({id,count.get<int>(),item->second.quality});
    }
    return result;
}

}

void requireConstructionPackage(const Project& project) {
    requireAssetComponent(project,constructionPackage);
}

bool hasConstructionPackage(const Project& project) {
    try { requireConstructionPackage(project); return true; }
    catch (const std::exception&) { return false; }
}

Blueprint readBlueprint(const Project& project,const std::string& path,const ContainerCatalog& items,const CraftingCatalog& crafting) {
    const auto file=project.asset(path);
    if (file.extension()!=".blueprint") throw std::runtime_error("Choose a .blueprint asset: "+path);
    const auto data=readJson(file);
    if (data.value("schema",0)!=1) throw std::runtime_error("Unsupported Blueprint schema: "+path);
    const auto id=data.at("id").get<std::string>();
    const auto steps=data.value("steps",Json(1));
    if (id.empty() || !steps.is_number_integer() || steps<1 || steps>100000)
        throw std::runtime_error("Invalid Blueprint ID or work steps: "+path);
    const auto prefab=data.at("prefab").get<std::string>();
    auto geometry=objectPrefab(project,prefab);
    std::optional<CraftStationPoint> station;
    if (geometry.contains("craftStation")) {
        station=readCraftStationPoint(geometry,crafting);
        geometry.erase("craftStation");
    }
    if (!plainMapProp(geometry) || !geometry.value("collider",false) ||
        geometry.value("sprite",Json::object()).value("asset",std::string{}).empty() || geometry.contains("buildZone") ||
        geometry.contains("buildDesk") || geometry.contains("containerWorld") || geometry.contains("container") ||
        geometry.contains("itemWorld") || geometry.contains("inventoryMagnet") || geometry.contains("resourceNode") ||
        geometry.contains("script") || geometry.contains("states"))
        throw std::runtime_error("Blueprint needs a solid prefab with optional Crafting Station: "+prefab);
    const auto scaffold=data.value("scaffoldSprite",std::string{});
    if (!scaffold.empty() && !fs::is_regular_file(project.asset(scaffold)))
        throw std::runtime_error("Missing Blueprint scaffold sprite: "+scaffold);
    return {id,data.value("name",id),prefab,scaffold,steps.get<int>(),data.value("rotatable",false),
            materials(data.at("materials"),items),
            materials(data.value("refund",Json::object()),items),std::move(geometry),std::move(station)};
}

void validateZoneBlueprint(const BuildZone& zone,const Blueprint& blueprint) {
    if (zone.materials.empty() && (!blueprint.materials.empty() || !blueprint.refund.empty()))
        throw std::runtime_error("Blueprint needs a Build Zone material container: "+blueprint.id);
}

BuildZone readBuildZone(const Json& node,const ContainerCatalog& items) {
    const auto& data=node.at("buildZone");
    const auto source=data.value("materials",std::string{});
    if (source.starts_with('@') || (!source.empty() && !items.containers.contains(source)))
        throw std::runtime_error("Unknown Build Zone material container: "+source);
    const auto files=data.at("blueprints").get<std::vector<std::string>>();
    if (files.empty() || files.size()>64 ||
        std::set<std::string,std::less<>>(files.begin(),files.end()).size()!=files.size())
        throw std::runtime_error("Build Zone needs 1 to 64 distinct Blueprint assets");
    const auto x=node.at("x").get<float>(),y=node.at("y").get<float>();
    if (!std::isfinite(x) || !std::isfinite(y)) throw std::runtime_error("Invalid Build Zone position");
    const auto width=dimension(data,"width",128.f,1.f,8192.f),height=dimension(data,"height",128.f,1.f,8192.f);
    const auto entries=data.value("reserved",Json::array());
    if (!entries.is_array() || entries.size()>64) throw std::runtime_error("Build Zone reserved areas must be an array of up to 64 rectangles");
    std::vector<BuildReservation> reserved;
    for (const auto& entry:entries) {
        if (!entry.is_array() || entry.size()!=4)
            throw std::runtime_error("Build Zone reserved area needs [x, y, width, height]");
        const auto left=entry.at(0).get<float>(),top=entry.at(1).get<float>();
        const auto w=entry.at(2).get<float>(),h=entry.at(3).get<float>();
        if (!(left>=0.f && top>=0.f && w>0.f && h>0.f && left+w<=width && top+h<=height))
            throw std::runtime_error("Build Zone reserved area must fit inside the zone");
        reserved.push_back({x+left,y+top,w,h});
    }
    return {x,y,width,height,dimension(data,"grid",16.f,1.f,256.f),source,files,std::move(reserved)};
}

BuildDesk readBuildDesk(const Json& node) {
    const auto& data=node.at("buildDesk");
    const auto id=data.at("zone").get<std::string>();
    if (id.empty()) throw std::runtime_error("Build Desk needs a Build Zone");
    return {id,productionReach(data)};
}

}
