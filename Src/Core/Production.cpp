#include "Core/Production.hpp"

#include <algorithm>
#include <cmath>

namespace cn {
namespace {

int positiveInteger(const Json& data,const char* key,int fallback,int minimum,int maximum) {
    const auto value=data.value(key,Json(fallback));
    if (!value.is_number_integer() || value<minimum || value>maximum)
        throw std::runtime_error(std::string("Invalid production setting: ")+key);
    return value.get<int>();
}

float bounded(const Json& data,const char* key,float fallback,float minimum,float maximum) {
    const auto value=data.value(key,fallback);
    if (!std::isfinite(value) || value<minimum || value>maximum)
        throw std::runtime_error(std::string("Invalid production setting: ")+key);
    return value;
}

}

float productionReach(const Json& component) {
    return bounded(component,"reach",24.f,1.f,4096.f);
}

ResourceNode readResourceNode(const Json& node,const ContainerCatalog& containers,const Json& game) {
    const auto& data=node.at("resourceNode");
    ResourceNode result{positiveInteger(data,"hits",1,1,100000),positiveInteger(data,"energy",0,0,100000),
        productionReach(data),data.value("tool",std::string{}),data.value("toolContainer",std::string{}),
        data.value("energyVariable",std::string{}),data.value("depletedState",std::string{})};
    if (!result.tool.empty() && !containers.items.contains(result.tool))
        throw std::runtime_error("Unknown Resource Node tool: "+result.tool);
    if (!result.toolContainer.empty() && !containers.containers.contains(result.toolContainer))
        throw std::runtime_error("Unknown Resource Node tool container: "+result.toolContainer);
    if (result.energy && (!game.contains(result.energyVariable) || !game.at(result.energyVariable).is_number_integer()))
        throw std::runtime_error("Resource Node energy requires an integer game variable");
    const auto& drops=data.at("drops");
    if (!drops.is_array() || drops.empty() || drops.size()>64)
        throw std::runtime_error("Resource Node requires between 1 and 64 Item World drops");
    for (const auto& drop:drops)
        result.drops.push_back({readWorldItem({{"itemWorld",drop}},containers),
            bounded(drop,"x",0.f,-256.f,256.f),bounded(drop,"y",0.f,-256.f,256.f)});
    return result;
}

CraftStationPoint readCraftStationPoint(const Json& node,const CraftingCatalog& catalog) {
    const auto& data=node.at("craftStation");
    const auto recipe=data.at("recipe").get<std::string>();
    if (!catalog.recipes.contains(recipe)) throw std::runtime_error("Unknown Crafting Station recipe: "+recipe);
    return {recipe,positiveInteger(data,"workTicks",30,1,3600),productionReach(data),data.value("acceptCarry",false)};
}

void validateProductionComponents(const Json& node,const ContainerCatalog& containers,
                                  const CraftingCatalog& crafting,const Json& game) {
    if (node.contains("resourceNode")) {
        const auto resource=readResourceNode(node,containers,game);
        if (!resource.depletedState.empty() &&
            (!node.contains("states") || std::ranges::none_of(node.at("states"),[&](const auto& state) {
                return state.at("id")==resource.depletedState;
            }))) throw std::runtime_error("Unknown Resource Node depleted state: "+resource.depletedState);
    }
    if (node.contains("craftStation")) (void)readCraftStationPoint(node,crafting);
    if ((node.contains("resourceNode") || node.contains("craftStation")) &&
        (node.contains("itemWorld") || node.contains("itemPickup") || node.contains("containerWorld") ||
         (node.contains("resourceNode") && node.contains("craftStation"))))
        throw std::runtime_error("A production point requires its own interaction object");
}

}
