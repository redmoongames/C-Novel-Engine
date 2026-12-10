#include "Core/Crafting.hpp"

#include "Core/GameClock.hpp"
#include "Core/Gameplay.hpp"

#include <cmath>
#include <limits>

namespace cn {
namespace {

int integer(const Json& value,int minimum,int maximum) {
    if (!value.is_number_integer() || value<minimum || value>maximum)
        throw std::runtime_error("Invalid crafting integer: "+value.dump());
    return value.get<int>();
}

CraftItem readCraftItem(const ContainerCatalog& catalog,const std::string& id,const Json& data,bool anyQuality=false) {
    const auto item=catalog.items.find(id);
    if (item==catalog.items.end()) throw std::runtime_error("Unknown recipe item: "+id);
    const auto count=integer(data.is_object()?data.value("count",Json(1)):data,1,100000);
    const auto quality=data.is_object() && data.contains("quality")?integer(data.at("quality"),0,5):
        anyQuality?-1:item->second.quality;
    return {id,count,quality};
}

std::vector<CraftItem> readCraftItems(const ContainerCatalog& catalog,const Json& data,bool anyQuality=false) {
    if (!data.is_object()) throw std::runtime_error("Recipe materials must be an object");
    std::vector<CraftItem> result;
    for (const auto& [id,entry]:data.items()) result.push_back(readCraftItem(catalog,id,entry,anyQuality));
    return result;
}

Json itemData(const CraftItem& item) {
    return {{"item",item.item},{"count",item.count},{"quality",item.quality}};
}

}

Json CraftRecipe::reservation() const {
    auto inputs=Json::array(),fuelItems=Json::array();
    for (const auto& item:ingredients) inputs.push_back(itemData(item));
    for (const auto& item:fuel) fuelItems.push_back(itemData(item));
    return {{"ingredients",inputs},{"fuel",fuelItems},{"energy",energy},{"energyVariable",energyVariable},
            {"output",itemData(output)},{"ticks",ticks}};
}

CraftingCatalog readCraftingCatalog(const Json& manifest,const ContainerCatalog& items) {
    CraftingCatalog catalog;
    const auto stations=manifest.value("stations",Json::object());
    const auto recipes=manifest.value("recipes",Json::object());
    const auto vars=variableDefaults(manifest);
    if (!stations.is_object() || !recipes.is_object()) throw std::runtime_error("stations and recipes must be objects");
    for (const auto& [id,data]:stations.items()) {
        CraftStation station{data.at("input"),data.value("output",data.at("input").get<std::string>()),
            data.value("fuel",data.at("input").get<std::string>()),data.value("automatic",std::string{}),
            integer(data.value("queueLimit",Json(4)),1,64),data.value("manual",false)};
        if (id.empty() || !items.containers.contains(station.input) || !items.containers.contains(station.output) ||
            !items.containers.contains(station.fuel)) throw std::runtime_error("Invalid crafting station: "+id);
        if (station.manual && !station.automatic.empty())
            throw std::runtime_error("A manual station cannot start recipes automatically: "+id);
        catalog.stations.emplace(id,std::move(station));
    }
    for (const auto& [id,data]:recipes.items()) {
        const auto station=data.at("station").get<std::string>();
        if (id.empty() || !catalog.stations.contains(station)) throw std::runtime_error("Invalid recipe station: "+id);
        const auto duration=data.value("seconds",0.);
        if (!std::isfinite(duration) || duration<0. || duration>86400.) throw std::runtime_error("Invalid recipe duration: "+id);
        const auto energy=integer(data.value("energy",Json(0)),0,100000);
        const auto energyVariable=data.value("energyVariable",std::string{});
        const auto unlock=data.value("unlockVariable",std::string{});
        if (energy && (!vars.contains(energyVariable) || !vars.at(energyVariable).is_number_integer()))
            throw std::runtime_error("Recipe energy needs an integer game variable: "+id);
        if (!unlock.empty() && (!vars.contains(unlock) || !vars.at(unlock).is_boolean()))
            throw std::runtime_error("Recipe unlock needs a boolean game variable: "+id);
        const auto& output=data.at("output");
        catalog.recipes.emplace(id,CraftRecipe{data.value("name",id),station,unlock,energyVariable,
            static_cast<int>(std::ceil(duration*simulationTicksPerSecond)),energy,
            readCraftItems(items,data.value("ingredients",Json::object())),
            readCraftItems(items,data.value("tools",Json::object()),true),
            readCraftItems(items,data.value("fuel",Json::object())),
            readCraftItem(items,output.at("item"),output)});
    }
    for (const auto& [id,station]:catalog.stations)
        if (!station.automatic.empty() && (!catalog.recipes.contains(station.automatic) ||
            catalog.recipes.at(station.automatic).station!=id))
            throw std::runtime_error("Invalid automatic recipe on station: "+id);
    return catalog;
}

std::optional<ItemContainers> Crafting::reserve(std::string_view id,const ItemContainers& inventory,const Json& game) const {
    const auto found=catalog_->recipes.find(id);
    if (found==catalog_->recipes.end()) return std::nullopt;
    const auto& recipe=found->second;
    const auto& station=catalog_->stations.at(recipe.station);
    const auto queue=queues_.find(recipe.station);
    if ((queue!=queues_.end() && int(queue->second.size())>=station.queueLimit) ||
        (!recipe.unlockVariable.empty() && !game.at(recipe.unlockVariable).get<bool>()) ||
        (recipe.energy && game.at(recipe.energyVariable)<recipe.energy)) return std::nullopt;
    for (const auto& tool:recipe.tools)
        if (inventory.count(station.input,tool.item,tool.quality<0?std::nullopt:std::optional{tool.quality})<tool.count)
            return std::nullopt;
    auto reserved=inventory;
    for (const auto& item:recipe.ingredients)
        if (!reserved.remove(station.input,item.item,item.count,item.quality)) return std::nullopt;
    for (const auto& item:recipe.fuel)
        if (!reserved.remove(station.fuel,item.item,item.count,item.quality)) return std::nullopt;
    return reserved;
}

bool Crafting::canCraft(std::string_view id,const ItemContainers& inventory,const Json& game) const {
    return reserve(id,inventory,game).has_value();
}

bool Crafting::start(std::string_view id,ItemContainers& inventory,Json& game) {
    auto reserved=reserve(id,inventory,game);
    if (!reserved) return false;
    const auto& recipe=catalog_->recipes.find(id)->second;
    const Job job{std::string(id),recipe.ticks};
    auto& jobs=queues_[recipe.station];
    if (!jobs.empty() || recipe.ticks || !finish(recipe.station,job,*reserved)) jobs.push_back(job);
    if (recipe.energy) game.at(recipe.energyVariable)=game.at(recipe.energyVariable).get<std::int64_t>()-recipe.energy;
    inventory=std::move(*reserved);
    return true;
}

bool Crafting::cancel(std::string_view id,int index,ItemContainers& inventory,Json& game) {
    const auto found=queues_.find(id);
    if (found==queues_.end() || index<1 || index>int(found->second.size())) return false;
    const auto& job=found->second.at(index-1);
    const auto& recipe=catalog_->recipes.at(job.recipe);
    const auto& station=catalog_->stations.find(id)->second;
    auto refunded=inventory;
    for (const auto& item:recipe.ingredients)
        if (!refunded.add(station.input,item.item,item.count,item.quality)) return false;
    for (const auto& item:recipe.fuel)
        if (!refunded.add(station.fuel,item.item,item.count,item.quality)) return false;
    if (recipe.energy) {
        auto& energy=game.at(recipe.energyVariable);
        if (energy>std::numeric_limits<std::int64_t>::max()-recipe.energy) return false;
        energy=energy.get<std::int64_t>()+recipe.energy;
    }
    found->second.erase(found->second.begin()+index-1);
    inventory=std::move(refunded);
    return true;
}

bool Crafting::finish(std::string_view id,const Job& job,ItemContainers& inventory) const {
    const auto& output=catalog_->recipes.at(job.recipe).output;
    return inventory.add(catalog_->stations.find(id)->second.output,output.item,output.count,output.quality);
}

bool Crafting::advance(std::string_view id,int ticks,ItemContainers& inventory) {
    auto& jobs=queues_.find(id)->second;
    auto& first=jobs.front();
    first.ticks=std::max(0,first.ticks-ticks);
    if (first.ticks || !finish(id,first,inventory)) return false;
    jobs.erase(jobs.begin());
    return true;
}

bool Crafting::work(std::string_view id,int ticks,ItemContainers& inventory) {
    const auto station=catalog_->stations.find(id);
    const auto jobs=queues_.find(id);
    if (station==catalog_->stations.end() || !station->second.manual || ticks<=0 ||
        jobs==queues_.end() || jobs->second.empty()) return false;
    const auto progressed=jobs->second.front().ticks>0;
    return advance(id,ticks,inventory) || progressed;
}

bool Crafting::step(ItemContainers& inventory,Json& game) {
    bool changed=false;
    for (const auto& [id,station]:catalog_->stations) {
        const auto jobs=queues_.find(id);
        if (jobs==queues_.end() || jobs->second.empty()) {
            if (!station.automatic.empty()) changed=start(station.automatic,inventory,game) || changed;
        } else changed=advance(id,station.manual?0:1,inventory) || changed;
    }
    return changed;
}

Json Crafting::queue(std::string_view id) const {
    auto result=Json::array();
    const auto found=queues_.find(id);
    if (found!=queues_.end())
        for (const auto& job:found->second)
            result.push_back({{"recipe",job.recipe},{"seconds",double(job.ticks)/simulationTicksPerSecond}});
    return result;
}

Json Crafting::output(std::string_view id) const {
    const auto found=catalog_->recipes.find(id);
    return found==catalog_->recipes.end()?Json(nullptr):itemData(found->second.output);
}

Json Crafting::save() const {
    auto queues=Json::object();
    for (const auto& [id,jobs]:queues_) {
        if (jobs.empty()) continue;
        auto& saved=queues[id]=Json::array();
        const auto& station=catalog_->stations.at(id);
        for (const auto& job:jobs)
            saved.push_back({{"recipe",job.recipe},{"ticks",job.ticks},{"reservation",catalog_->recipes.at(job.recipe).reservation()},
                             {"containers",{station.input,station.output,station.fuel}}});
    }
    return {{"version",1},{"queues",queues}};
}

Crafting Crafting::restore(const CraftingCatalog& catalog,const Json& state) {
    if (!state.at("version").is_number_integer() || state.at("version")!=1 || !state.at("queues").is_object())
        throw std::runtime_error("Unsupported saved crafting state");
    Crafting result(catalog);
    for (const auto& [id,jobs]:state.at("queues").items()) {
        const auto& station=catalog.stations.at(id);
        if (!jobs.is_array() || jobs.size()>static_cast<std::size_t>(station.queueLimit))
            throw std::runtime_error("Invalid saved crafting queue: "+id);
        for (const auto& job:jobs) {
            const auto recipeId=job.at("recipe").get<std::string>();
            const auto& recipe=catalog.recipes.at(recipeId);
            if (recipe.station!=id || job.at("reservation")!=recipe.reservation() ||
                job.at("containers")!=Json::array({station.input,station.output,station.fuel}))
                throw std::runtime_error("Saved recipe or station changed: "+recipeId);
            result.queues_[id].push_back({recipeId,integer(job.at("ticks"),0,recipe.ticks)});
        }
    }
    return result;
}

}
