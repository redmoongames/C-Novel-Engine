#include "Core/Inventory.hpp"

#include "Core/Interface.hpp"

#include <algorithm>
#include <cmath>

namespace cn {
namespace {

int quantity(const Json& value,int maximum) {
    if (!value.is_number_integer() || value<1 || value>maximum)
        throw std::runtime_error("Invalid inventory quantity");
    return value.get<int>();
}

ItemEffect effect(const std::string& kind) {
    if (kind=="lamp") return ItemEffect::Lamp;
    if (kind=="flashlight") return ItemEffect::Flashlight;
    if (kind=="heal") return ItemEffect::Heal;
    if (kind=="speed") return ItemEffect::Speed;
    throw std::runtime_error("Unknown item effect: "+kind);
}

bool isLight(ItemEffect item) {
    return item==ItemEffect::Lamp || item==ItemEffect::Flashlight;
}

}

const ItemDefinition& ItemCatalog::item(std::string_view id) const {
    if (const auto it=items.find(id);it!=items.end()) return it->second;
    throw std::runtime_error("Unknown inventory item: "+std::string(id));
}

ItemCatalog readItemCatalog(const Project& project) {
    ItemCatalog catalog;
    const auto config=project.data.find("inventory");
    if (config==project.data.end()) return catalog;
    catalog.layout=project.asset(config->at("layout"));
    const auto layout=uiDocument(catalog.layout,UiRole::Rpg);
    if (layout.version!=2 || !layout.modal) throw std::runtime_error("Inventory needs a modal version 2 RPG UI");
    const auto& definitions=config->at("items");
    if (!definitions.is_object()) throw std::runtime_error("Inventory items must be an object");
    for (const auto& [id,data] : definitions.items()) {
        ItemDefinition item{data.at("name"),data.value("description",std::string{}),
                            data.value("icon",std::string{}),effect(data.at("effect")),
                            data.value("shortcut",std::string{})};
        if (id.empty() || item.name.empty()) throw std::runtime_error("Inventory item needs an ID and name");
        if (!item.icon.empty()) {
            const auto icon=project.asset(item.icon);
            if (!fs::is_regular_file(icon)) throw std::runtime_error("Missing inventory icon: "+item.icon);
            item.icon="/"+icon.lexically_relative(project.root()).generic_string();
        }
        item.stackLimit=quantity(data.value("stackLimit",Json(1)),isLight(item.effect)?1:99);
        item.carryLimit=quantity(data.value("carryLimit",Json(isLight(item.effect)?1:item.stackLimit*Inventory::carried)),
                                 isLight(item.effect)?1:99*Inventory::carried);
        if (item.effect==ItemEffect::Heal) item.hearts=quantity(data.at("hearts"),5);
        if (item.effect==ItemEffect::Speed) {
            item.seconds=data.at("seconds").get<float>();
            if (!(item.seconds>0.f && item.seconds<=300.f)) throw std::runtime_error("Invalid duration for "+id);
        }
        catalog.items.emplace(id,std::move(item));
    }
    return catalog;
}

ItemPickup readItemPickup(const Json& object,const ItemCatalog& catalog) {
    const auto& data=object.at("itemPickup");
    if (object.at("type")!="Object" || !std::isfinite(object.at("x").get<float>()) ||
        !std::isfinite(object.at("y").get<float>()) || object.value("collider",false))
        throw std::runtime_error("An item pickup needs a positioned, non-solid Object");
    ItemPickup pickup{data.at("item"),1,data.value("reach",20.f),data.value("enabled",true)};
    if (!(pickup.reach>0.f && pickup.reach<=128.f)) throw std::runtime_error("Invalid item pickup reach");
    if (!pickup.item.empty()) pickup.count=quantity(data.value("count",Json(1)),catalog.item(pickup.item).stackLimit);
    return pickup;
}

const std::set<std::string,std::less<>>& Inventory::pickups(std::string_view scene) const {
    static const std::set<std::string,std::less<>> empty;
    const auto it=picked_.find(scene);
    return it==picked_.end()?empty:it->second;
}

bool Inventory::picked(std::string_view scene,std::string_view id) const { return pickups(scene).contains(id); }

bool Inventory::collect(const ItemCatalog& catalog,const ItemPickup& pickup,std::string_view scene,std::string_view id) {
    if (!pickup.enabled || pickup.item.empty() || pickup.count<1 || picked(scene,id)) return false;
    if (!grant(catalog,pickup.item,pickup.count)) return false;
    picked_[std::string(scene)].insert(std::string(id));
    return true;
}

bool Inventory::grant(const ItemCatalog& catalog,std::string_view id,int count) {
    if (count<1) return false;
    const auto& item=catalog.item(id);
    int owned=count;
    for (const auto& slot : slots_) if (slot.item==id) owned+=slot.count;
    if (owned>item.carryLimit) return false;
    auto next=slots_;
    int remaining=count;
    for (int i=0;i<carried && remaining>0;++i) {
        auto& slot=next[i];
        if (slot.item!=id) continue;
        const int added=std::min(item.stackLimit-slot.count,remaining);
        slot.count+=added;
        remaining-=added;
    }
    for (int i=0;i<carried && remaining>0;++i) {
        if (next[i].count>0) continue;
        const int added=std::min(item.stackLimit,remaining);
        next[i]={std::string(id),added};
        remaining-=added;
    }
    if (remaining!=0) return false;
    slots_=std::move(next);
    return true;
}

bool Inventory::accepts(const ItemCatalog& catalog,int index,const ItemStack& stack) {
    if (index<carried || stack.count==0) return true;
    const auto item=catalog.item(stack.item).effect;
    return item==ItemEffect::Flashlight || (index==hand && item==ItemEffect::Lamp);
}

bool Inventory::canMove(const ItemCatalog& catalog,int from,int to) const {
    if (from<0 || from>=slotCount || to<0 || to>=slotCount || from==to) return false;
    const auto& source=slots_[from];
    const auto& target=slots_[to];
    return source.count>0 && accepts(catalog,to,source) && accepts(catalog,from,target) &&
           (source.item!=target.item || target.count<catalog.item(source.item).stackLimit);
}

bool Inventory::move(const ItemCatalog& catalog,int from,int to) {
    if (!canMove(catalog,from,to)) return false;
    auto& source=slots_[from];
    auto& target=slots_[to];
    if (target.count>0 && source.item==target.item) {
        const auto count=std::min(catalog.item(source.item).stackLimit-target.count,source.count);
        target.count+=count;
        source.count-=count;
        if (source.count==0) source={};
    } else std::swap(source,target);
    return true;
}

bool Inventory::selectLight(const ItemCatalog& catalog,std::optional<ItemEffect> light) {
    auto next=*this;
    const int target=light==ItemEffect::Flashlight?head:hand;
    const auto matches=[&](const ItemStack& stack) {
        return light && stack.count>0 && catalog.item(stack.item).effect==*light;
    };
    const auto carriedEnd=next.slots_.begin()+carried;
    for (auto index : {head,hand}) {
        if (next.slots_[index].count==0 || (index==target && matches(next.slots_[index]))) continue;
        const auto empty=std::find_if(next.slots_.begin(),carriedEnd,[](const auto& slot){return slot.count==0;});
        if (empty==carriedEnd || !next.move(catalog,index,int(empty-next.slots_.begin()))) return false;
    }
    if (light && !matches(next.slots_[target])) {
        const auto found=std::find_if(next.slots_.begin(),carriedEnd,matches);
        if (found==carriedEnd || !next.move(catalog,int(found-next.slots_.begin()),target)) return false;
    }
    if (light) next.lightsOn_=true;
    *this=std::move(next);
    return true;
}

void Inventory::consume(int index) {
    auto& stack=slots_.at(index);
    if (stack.count>0 && --stack.count==0) stack={};
}

Json Inventory::save() const {
    auto slots=Json::array();
    for (const auto& item : slots_)
        slots.push_back(item.count==0?Json():Json{{"item",item.item},{"count",item.count}});
    return {{"slots",std::move(slots)},{"picked",picked_},{"lightsOn",lightsOn_}};
}

Inventory Inventory::restore(const ItemCatalog& catalog,const Json& data) {
    Inventory inventory;
    const auto& slots=data.at("slots");
    if (!slots.is_array() || slots.size()!=slotCount) throw std::runtime_error("Invalid inventory slots");
    std::map<std::string,int> owned;
    for (int i=0;i<slotCount;++i) {
        const auto& saved=slots.at(i);
        if (saved.is_null()) continue;
        const auto id=saved.at("item").get<std::string>();
        const auto& item=catalog.item(id);
        ItemStack stack{id,quantity(saved.at("count"),item.stackLimit)};
        owned[id]+=stack.count;
        if (!accepts(catalog,i,stack) || owned[id]>item.carryLimit)
            throw std::runtime_error("Invalid equipment in saved inventory");
        inventory.slots_[i]=std::move(stack);
    }
    const auto& picked=data.at("picked");
    if (!picked.is_object()) throw std::runtime_error("Invalid saved pickups");
    for (const auto& [scene,objects] : picked.items()) {
        if (!objects.is_array()) throw std::runtime_error("Invalid saved pickups");
        inventory.picked_[scene]=objects.get<std::set<std::string,std::less<>>>();
    }
    inventory.lightsOn_=data.value("lightsOn",true);
    return inventory;
}

}
