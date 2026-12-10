#include "World/WorldItems.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace cn {
namespace {

float distance(SDL_FPoint a,SDL_FPoint b) {
    return std::hypot(a.x-b.x,a.y-b.y);
}

bool canAttract(const WorldMagnet& magnet,const WorldItem& item,const ContainerCatalog& catalog,
                const ItemContainers& inventory) {
    const auto& definition=magnet.definition;
    const auto& stack=item.definition.stack;
    const auto& tags=catalog.items.at(stack.item).tags;
    return (definition.allowedTags.empty() || std::ranges::any_of(tags,[&](const auto& tag) {
        return definition.allowedTags.contains(tag);
    })) && inventory.canAdd(definition.target,stack.item,1,stack.quality);
}

}

SDL_FRect WorldItem::bounds() const {
    const auto size=definition.size;
    return {position.x-size/2.f,position.y-size/2.f,size,size};
}

MapSprite worldItemSprite(const WorldItem& item,const fs::path& image,std::string id) {
    MapSprite sprite{item.bounds(),image,item.position.y,{},false,std::move(id),item.layer};
    sprite.fallback=SDL_Color{221,174,90,255};
    return sprite;
}

void WorldItems::seed(const Items& authored) {
    for (const auto& [id,item]:authored) items_.try_emplace(id,item);
    needsMerge_=true;
}

bool WorldItems::collect(std::string_view id,std::string_view target,ItemContainers& inventory) {
    const auto found=items_.find(id);
    if (found==items_.end()) return false;
    auto& item=found->second;
    const auto count=inventory.addUpTo(target,item.definition.stack);
    if (count==0) return false;
    item.definition.stack.count-=count;
    item.attraction.clear();
    needsMerge_=true;
    if (dynamic(id) && item.definition.stack.count==0) items_.erase(found);
    return true;
}

void WorldItems::drop(WorldItemDefinition item,SDL_FPoint position,int layer) {
    auto id="@drop."+std::to_string(nextDrop_++);
    while (items_.contains(id)) id="@drop."+std::to_string(nextDrop_++);
    items_.emplace(std::move(id),WorldItem{std::move(item),position,{},layer});
    needsMerge_=true;
}

bool WorldItems::merge(const ContainerCatalog& catalog,const Visibility& visible) {
    bool changed=false;
    for (auto current=items_.begin();current!=items_.end();++current) {
        auto& item=current->second;
        auto& stack=item.definition.stack;
        if (stack.count==0 || item.definition.carry || item.definition.mergeRadius==0 ||
            !item.attraction.empty() || !visible(current->first)) continue;
        const int limit=catalog.items.at(stack.item).stackLimit;
        if (stack.count==limit) continue;
        std::vector<std::pair<float,WorldItem*>> nearby;
        for (auto other=std::next(current);other!=items_.end();++other) {
            auto& candidate=other->second;
            const auto& source=candidate.definition.stack;
            if (source.count==0 || source.item!=stack.item || source.quality!=stack.quality || candidate.definition.carry ||
                candidate.definition.mergeRadius==0 || !candidate.attraction.empty() || !visible(other->first)) continue;
            const auto separation=distance(item.position,candidate.position);
            if (separation<=std::min(item.definition.mergeRadius,candidate.definition.mergeRadius))
                nearby.emplace_back(separation,&candidate);
        }
        std::ranges::stable_sort(nearby,{},&decltype(nearby)::value_type::first);
        for (const auto& [separation,candidate]:nearby) {
            auto& source=candidate->definition.stack;
            const auto amount=std::min(source.count,limit-stack.count);
            stack.count+=amount;
            source.count-=amount;
            changed=true;
            if (stack.count==limit) break;
        }
    }
    std::erase_if(items_,[](const auto& entry) {
        return dynamic(entry.first) && entry.second.definition.stack.count==0;
    });
    return changed;
}

bool WorldItems::step(float dt,const ContainerCatalog& catalog,ItemContainers& inventory,
                      const std::vector<WorldMagnet>& magnets,const Visibility& visible) {
    bool changed=needsMerge_ && merge(catalog,visible);
    needsMerge_=false;
    struct Contact {
        float time;
        std::string_view item;
        const WorldMagnet* magnet;
    };
    std::vector<Contact> contacts;
    for (auto& [id,item]:items_) {
        if (item.definition.stack.count==0 || item.definition.carry || !visible(id)) continue;
        const WorldMagnet* target=nullptr;
        auto nearest=std::numeric_limits<float>::max();
        for (const auto& magnet:magnets) {
            const auto separation=distance(item.position,magnet.position);
            if (separation>magnet.definition.radius || !canAttract(magnet,item,catalog,inventory)) continue;
            if (magnet.id==item.attraction || separation<nearest) {
                target=&magnet;
                nearest=separation;
                if (magnet.id==item.attraction) break;
            }
        }
        if (!target) {
            if (!item.attraction.empty()) needsMerge_=true;
            item.attraction.clear();
            continue;
        }
        item.attraction=target->id;
        const auto travel=std::max(0.f,nearest-target->definition.contactRadius);
        const auto step=std::min(dt*target->definition.speed,travel);
        if (nearest>0.f && step>0.f) {
            const auto fraction=step/nearest;
            item.position.x+=(target->position.x-item.position.x)*fraction;
            item.position.y+=(target->position.y-item.position.y)*fraction;
        }
        if (travel<=step) contacts.push_back({travel/target->definition.speed,id,target});
    }
    // Contacts share the live inventory. The first accepted transfer owns the last free unit.
    std::ranges::sort(contacts,[](const auto& left,const auto& right) {
        return std::tie(left.time,left.item)<std::tie(right.time,right.item);
    });
    for (const auto& contact:contacts)
        changed=collect(contact.item,contact.magnet->definition.target,inventory) || changed;
    for (auto& [id,item]:items_) {
        if (item.attraction.empty()) continue;
        const auto target=std::ranges::find(magnets,item.attraction,&WorldMagnet::id);
        if (target!=magnets.end() && canAttract(*target,item,catalog,inventory)) continue;
        item.attraction.clear();
        needsMerge_=true;
    }
    return changed;
}

Json WorldItems::save() const {
    auto items=Json::object();
    for (const auto& [id,item]:items_) {
        const auto& spec=item.definition;
        items[id]={{"item",spec.stack.item},{"count",spec.stack.count},{"quality",spec.stack.quality},
                   {"position",{item.position.x,item.position.y}},{"size",spec.size},{"reach",spec.reach},
                   {"mergeRadius",spec.mergeRadius},{"pickup",spec.carry?"carry":"bag"},{"layer",item.layer}};
        if (!item.attraction.empty()) items[id]["attraction"]=item.attraction;
    }
    if (items.empty() && spilled_.empty()) return {};
    return {{"items",std::move(items)},{"nextDrop",nextDrop_},{"spilled",spilled_}};
}

WorldItems WorldItems::restore(const Json& data,const ContainerCatalog& catalog) {
    WorldItems result;
    if (data.is_null()) return result;
    const auto& items=data.at("items");
    if (!items.is_object()) throw std::runtime_error("Invalid saved world items");
    result.nextDrop_=data.at("nextDrop").get<std::uint64_t>();
    if (!result.nextDrop_) throw std::runtime_error("Invalid world drop sequence");
    result.spilled_=data.at("spilled").get<decltype(result.spilled_)>();
    for (const auto& [id,entry]:items.items()) {
        const auto count=entry.at("count");
        if (!count.is_number_integer() || count<0 || (dynamic(id) && count==0))
            throw std::runtime_error("Invalid saved Item World quantity");
        auto settings=entry;
        if (count==0) settings["count"]=1;
        auto definition=readWorldItem({{"itemWorld",std::move(settings)}},catalog);
        definition.stack.count=count.get<int>();
        const auto& position=entry.at("position");
        if (!position.is_array() || position.size()!=2) throw std::runtime_error("Invalid saved Item World position");
        const auto x=position.at(0).get<float>(),y=position.at(1).get<float>();
        if (!std::isfinite(x) || !std::isfinite(y)) throw std::runtime_error("Invalid saved Item World position");
        result.items_.emplace(id,WorldItem{std::move(definition),{x,y},entry.value("attraction",std::string{}),
            entry.at("layer").get<int>()});
    }
    return result;
}

}
