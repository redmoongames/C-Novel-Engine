#include "Core/ItemContainers.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace cn {
namespace {

constexpr int maxStack=100000;
constexpr int maxQuality=5;

int integer(const Json& value,int minimum,int maximum) {
    if (!value.is_number_integer() || value<minimum || value>maximum)
        throw std::runtime_error("Invalid inventory integer: "+value.dump());
    return value.get<int>();
}

bool validId(std::string_view id) {
    return !id.empty() && id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")==id.npos;
}

std::set<std::string,std::less<>> tags(const Json& value) {
    if (!value.is_array()) throw std::runtime_error("Inventory tags must be an array");
    std::set<std::string,std::less<>> result;
    for (const auto& entry:value) {
        const auto& tag=entry.get_ref<const std::string&>();
        if (tag.empty() || !result.insert(tag).second) throw std::runtime_error("Duplicate or empty inventory tag");
    }
    return result;
}

}

ContainerCatalog readContainerCatalog(const Project& project) {
    ContainerCatalog catalog;
    const auto items=project.data.value("items",Json::object());
    const auto containers=project.data.value("containers",Json::object());
    if (!items.is_object() || !containers.is_object()) throw std::runtime_error("items and containers must be objects");
    for (const auto& [id,data]:items.items()) {
        if (!validId(id) || !data.is_object()) throw std::runtime_error("Invalid item: "+id);
        ContainerItem item;
        item.name=data.value("name",id);
        item.description=data.value("description",std::string{});
        item.category=data.value("category",std::string{});
        item.useEvent=data.value("useEvent",std::string{});
        item.icon=data.value("icon",std::string{});
        item.tags=tags(data.value("tags",Json::array()));
        item.stackLimit=integer(data.value("stackLimit",Json(1)),1,maxStack);
        item.quality=integer(data.value("quality",Json(0)),0,maxQuality);
        item.weight=data.value("weight",0.);
        if (!std::isfinite(item.weight) || item.weight<0.) throw std::runtime_error("Invalid item weight: "+id);
        if (!item.icon.empty() && !fs::is_regular_file(project.asset(item.icon))) throw std::runtime_error("Missing item icon: "+id);
        catalog.items.emplace(id,std::move(item));
    }
    int total=0;
    for (const auto& [id,data]:containers.items()) {
        if (!validId(id) || !data.is_object()) throw std::runtime_error("Invalid container: "+id);
        ContainerDefinition definition{integer(data.at("capacity"),1,4096),
            integer(data.value("stackLimit",Json(maxStack)),1,maxStack),tags(data.value("allowedTags",Json::array()))};
        total+=definition.capacity;
        if (total>4096) throw std::runtime_error("Inventory supports up to 4096 total slots");
        catalog.containers.emplace(id,std::move(definition));
    }
    return catalog;
}

ItemContainers::ItemContainers(const ContainerCatalog& catalog):catalog_(&catalog) {
    for (const auto& [id,definition]:catalog.containers) containers_[id].slots.resize(definition.capacity);
}

int ItemContainers::limit(std::string_view container,std::string_view item) const {
    const auto destination=catalog_->containers.find(container);
    const auto definition=catalog_->items.find(item);
    if (destination==catalog_->containers.end() || definition==catalog_->items.end()) return 0;
    const auto& rules=destination->second;
    const auto& data=definition->second;
    if (!rules.allowedTags.empty() && std::ranges::none_of(data.tags,[&](const auto& tag){return rules.allowedTags.contains(tag);}))
        return 0;
    return std::min(rules.stackLimit,data.stackLimit);
}

bool ItemContainers::canAdd(std::string_view container,std::string_view item,int amount,std::optional<int> quality) const {
    const auto capacity=limit(container,item);
    if (capacity==0 || amount<=0) return false;
    const auto stars=quality.value_or(catalog_->items.find(item)->second.quality);
    if (stars<0 || stars>maxQuality) return false;
    for (const auto& stack:containers_.find(container)->second.slots) {
        if (!stack) amount-=capacity;
        else if (stack->item==item && stack->quality==stars) amount-=capacity-stack->count;
        if (amount<=0) return true;
    }
    return false;
}

bool ItemContainers::add(std::string_view container,std::string_view item,int amount,std::optional<int> quality) {
    if (!canAdd(container,item,amount,quality)) return false;
    const auto capacity=limit(container,item);
    const auto stars=quality.value_or(catalog_->items.find(item)->second.quality);
    auto& slots=containers_.find(container)->second.slots;
    for (auto& stack:slots) {
        if (!stack || stack->item!=item || stack->quality!=stars) continue;
        const auto added=std::min(amount,capacity-stack->count);
        stack->count+=added;
        amount-=added;
        if (amount==0) return true;
    }
    for (auto& stack:slots) {
        if (stack) continue;
        const auto added=std::min(amount,capacity);
        stack=ContainerStack{std::string(item),added,stars};
        amount-=added;
        if (amount==0) break;
    }
    return true;
}

int ItemContainers::count(std::string_view container,std::string_view item,std::optional<int> quality) const {
    const auto found=containers_.find(container);
    if (found==containers_.end()) return 0;
    int total=0;
    for (const auto& stack:found->second.slots)
        if (stack && stack->item==item && (!quality || stack->quality==*quality)) total+=stack->count;
    return total;
}

bool ItemContainers::remove(std::string_view container,std::string_view item,int amount,std::optional<int> quality) {
    if (amount<=0 || count(container,item,quality)<amount) return false;
    for (auto& stack:containers_.find(container)->second.slots) {
        if (!stack || stack->item!=item || (quality && stack->quality!=*quality)) continue;
        const auto removed=std::min(amount,stack->count);
        stack->count-=removed;
        if (!stack->count) stack.reset();
        amount-=removed;
        if (amount==0) break;
    }
    return true;
}

bool ItemContainers::transfer(std::string_view from,int fromSlot,std::string_view to,int toSlot,int amount,Transfer mode) {
    const auto left=containers_.find(from),right=containers_.find(to);
    if (left==containers_.end() || right==containers_.end() || (from==to && fromSlot==toSlot) ||
        fromSlot<1 || fromSlot>int(left->second.slots.size()) || toSlot<1 || toSlot>int(right->second.slots.size())) return false;
    auto& source=left->second.slots[fromSlot-1];
    auto& destination=right->second.slots[toSlot-1];
    if (!source || amount<0) return false;
    if (mode==Transfer::Split && (destination || amount<=0 || amount>=source->count)) return false;
    if (amount==0) amount=source->count;
    if (amount>source->count) return false;
    const auto capacity=limit(to,source->item);
    if (destination && (destination->item!=source->item || destination->quality!=source->quality)) {
        if (mode!=Transfer::Move || amount!=source->count || amount>capacity ||
            destination->count>limit(from,destination->item)) return false;
        std::swap(source,destination);
        return true;
    }
    if (mode==Transfer::Merge && !destination) return false;
    if (amount>capacity-(destination?destination->count:0)) return false;
    if (destination) destination->count+=amount;
    else destination=ContainerStack{source->item,amount,source->quality};
    source->count-=amount;
    if (!source->count) source.reset();
    return true;
}

const ContainerStack* ItemContainers::stack(std::string_view container,int slot) const {
    const auto found=containers_.find(container);
    if (found==containers_.end() || slot<1 || slot>int(found->second.slots.size())) return nullptr;
    const auto& stack=found->second.slots[slot-1];
    return stack?&*stack:nullptr;
}

bool ItemContainers::relocate(std::string_view from,int slot,std::string_view to) {
    const auto* source=stack(from,slot);
    if (!source || from==to || !add(to,source->item,source->count,source->quality)) return false;
    containers_.find(from)->second.slots[slot-1].reset();
    return true;
}

bool ItemContainers::splitHalf(std::string_view container,int slot) {
    const auto* source=stack(container,slot);
    if (!source || source->count<2) return false;
    const auto& slots=containers_.find(container)->second.slots;
    const auto empty=std::ranges::find_if(slots,[](const auto& entry){ return !entry; });
    return empty!=slots.end() &&
        transfer(container,slot,container,int(empty-slots.begin())+1,source->count/2,Transfer::Split);
}

bool ItemContainers::mergeStack(std::string_view container,int slot) {
    const auto* source=stack(container,slot);
    if (!source) return false;
    const auto& slots=containers_.find(container)->second.slots;
    const auto capacity=limit(container,source->item);
    bool changed=false;
    for (std::size_t i=0;i<slots.size();++i) {
        const auto& destination=slots[i];
        if (!destination || &*destination==source || destination->item!=source->item ||
            destination->quality!=source->quality || destination->count==capacity) continue;
        const auto amount=std::min(source->count,capacity-destination->count);
        const auto emptied=amount==source->count;
        if (transfer(container,slot,container,int(i)+1,amount,Transfer::Merge)) {
            changed=true;
            if (emptied) break;
        }
    }
    return changed;
}

Json ItemContainers::slots(std::string_view container) const {
    auto result=Json::array();
    const auto found=containers_.find(container);
    if (found==containers_.end()) return result;
    for (const auto& occupant:found->second.slots) {
        if (occupant) result.push_back({{"item",occupant->item},{"count",occupant->count},{"quality",occupant->quality}});
        else result.push_back(nullptr);
    }
    return result;
}

std::optional<int> ItemContainers::selected(std::string_view container) const {
    const auto found=containers_.find(container);
    return found==containers_.end()?std::nullopt:found->second.selected;
}

bool ItemContainers::select(std::string_view container,int slot) {
    const auto found=containers_.find(container);
    if (found==containers_.end() || slot<0 || slot>int(found->second.slots.size())) return false;
    found->second.selected=slot?std::optional{slot}:std::nullopt;
    return true;
}

bool ItemContainers::sort(std::string_view container) {
    const auto found=containers_.find(container);
    if (found==containers_.end()) return false;
    auto& slots=found->second.slots;
    std::ranges::stable_sort(slots,[](const auto& a,const auto& b) {
        if (!a || !b) return a.has_value() && !b.has_value();
        return std::tie(a->item,a->quality)<std::tie(b->item,b->quality);
    });
    found->second.selected.reset();
    return true;
}

Json ItemContainers::save() const {
    auto data=Json::object();
    for (const auto& [id,container]:containers_) {
        data[id]={{"slots",slots(id)}};
        if (container.selected) data[id]["selected"]=*container.selected;
    }
    return {{"version",1},{"containers",data}};
}

ItemContainers ItemContainers::restore(const ContainerCatalog& catalog,const Json& data) {
    ItemContainers inventory(catalog);
    if (!data.at("version").is_number_integer() || data.at("version")!=1 || !data.at("containers").is_object())
        throw std::runtime_error("Unsupported saved container inventory");
    for (const auto& [id,container]:data.at("containers").items()) {
        const auto found=inventory.containers_.find(id);
        if (found==inventory.containers_.end()) throw std::runtime_error("Unknown saved container: "+id);
        const auto& slots=container.at("slots");
        if (!slots.is_array() || slots.size()>found->second.slots.size())
            throw std::runtime_error("Saved slots do not fit container: "+id);
        for (std::size_t index=0;index<slots.size();++index) {
            const auto& stack=slots[index];
            if (stack.is_null()) continue;
            const auto item=stack.at("item").get<std::string>();
            found->second.slots[index]=ContainerStack{item,integer(stack.at("count"),1,inventory.limit(id,item)),
                                                        integer(stack.at("quality"),0,maxQuality)};
        }
        if (container.contains("selected"))
            inventory.select(id,integer(container.at("selected"),1,found->second.slots.size()));
    }
    return inventory;
}

}
