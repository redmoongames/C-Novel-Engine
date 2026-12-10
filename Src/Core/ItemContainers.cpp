#include "Core/ItemContainers.hpp"
#include "Core/AssetPackage.hpp"

#include "Core/Interface.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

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

int stackLimit(const ContainerDefinition& container,const ContainerItem& item) {
    if (!container.allowedTags.empty() && std::ranges::none_of(item.tags,[&](const auto& tag){
            return container.allowedTags.contains(tag);
        })) return 0;
    return std::min(container.stackLimit,item.stackLimit);
}

ContainerItem readItem(const Project& project,const std::string& id,const Json& data,const fs::path& directory={}) {
    if (!validId(id) || !data.is_object()) throw std::runtime_error("Invalid item: "+id);
    const auto asset=[&](const char* field) {
        const auto value=data.value(field,std::string{});
        if (value.empty()) return value;
        const fs::path relative(value);
        if (relative.has_root_path()) throw std::runtime_error("Item asset path must be relative: "+id);
        const auto path=(directory/relative).lexically_normal().generic_string();
        if (!fs::is_regular_file(project.asset(path)))
            throw std::runtime_error(std::string("Missing item ")+field+": "+id);
        return path;
    };
    ContainerItem item;
    item.name=data.value("name",id);
    item.description=data.value("description",std::string{});
    item.category=data.value("category",std::string{});
    item.useEvent=data.value("useEvent",std::string{});
    item.icon=asset("icon");
    item.worldSprite=asset("worldSprite");
    item.tags=tags(data.value("tags",Json::array()));
    item.stackLimit=integer(data.value("stackLimit",Json(1)),1,maxStack);
    item.quality=integer(data.value("quality",Json(0)),0,maxQuality);
    item.weight=data.value("weight",0.);
    if (!std::isfinite(item.weight) || item.weight<0.) throw std::runtime_error("Invalid item weight: "+id);
    return item;
}

ContainerDefinition readDefinition(const ContainerCatalog& catalog,const std::string& id,const Json& data) {
    if (!data.is_object()) throw std::runtime_error("Invalid container: "+id);
    ContainerDefinition definition{integer(data.at("capacity"),1,4096),
        integer(data.value("stackLimit",Json(maxStack)),1,maxStack),tags(data.value("allowedTags",Json::array()))};
    const auto initial=data.value("initialSlots",Json::array());
    if (!initial.is_array() || initial.size()>static_cast<std::size_t>(definition.capacity))
        throw std::runtime_error("Initial slots do not fit container: "+id);
    for (const auto& slot:initial) {
        if (slot.is_null()) {
            definition.initialSlots.emplace_back();
            continue;
        }
        const auto item=catalog.items.find(slot.at("item").get<std::string>());
        if (item==catalog.items.end()) throw std::runtime_error("Unknown item in initial slots: "+id);
        definition.initialSlots.emplace_back(ContainerStack{item->first,
            integer(slot.at("count"),1,stackLimit(definition,item->second)),
            integer(slot.value("quality",Json(item->second.quality)),0,maxQuality)});
    }
    return definition;
}

std::string encodeContainerKey(std::string_view id) {
    constexpr std::string_view digits="0123456789abcdef";
    std::string key;
    for (const unsigned char byte:id) {
        key+=digits[byte>>4];
        key+=digits[byte&15];
    }
    return key;
}

}

std::vector<std::string> itemAssetPaths(const Project& project) {
    std::vector<std::string> paths;
    const auto root=project.root();
    const auto assets=project.asset("Assets");
    if (!fs::is_directory(assets)) return paths;
    for (fs::recursive_directory_iterator item(assets,fs::directory_options::skip_permission_denied),end;item!=end;++item) {
        const auto& path=item->path();
        if (path.filename().string().starts_with('.')) {
            item.disable_recursion_pending();
            continue;
        }
        if (path.extension()==".item" && !item->is_symlink() && item->is_regular_file())
            paths.push_back(path.lexically_relative(root).generic_string());
    }
    std::ranges::sort(paths);
    return paths;
}

std::pair<std::string,ContainerItem> parseItemAsset(const Project& project,const std::string& path,const Json& data) {
    if (!data.is_object() || !data.contains("schema") || !data.at("schema").is_number_integer() || data.at("schema")!=1)
        throw std::runtime_error("Unsupported Item schema");
    const auto id=data.at("id").get<std::string>();
    return {id,readItem(project,id,data,fs::path(path).parent_path())};
}

std::pair<std::string,ContainerItem> readItemAsset(const Project& project,const std::string& path) {
    try {
        return parseItemAsset(project,path,readJson(project.asset(path)));
    } catch (const std::exception& error) {
        throw std::runtime_error(path+": "+error.what());
    }
}

ContainerCatalog readContainerCatalog(const Project& project) {
    ContainerCatalog catalog;
    const auto items=project.data.value("items",Json::object());
    const auto containers=project.data.value("containers",Json::object());
    if (!items.is_object() || !containers.is_object()) throw std::runtime_error("items and containers must be objects");
    for (const auto& [id,data]:items.items()) catalog.items.emplace(id,readItem(project,id,data));
    for (const auto& path:itemAssetPaths(project)) {
        auto [id,item]=readItemAsset(project,path);
        if (!catalog.items.emplace(id,std::move(item)).second)
            throw std::runtime_error("Duplicate Item ID: "+id+" ("+path+")");
    }
    int total=0;
    for (const auto& [id,data]:containers.items()) {
        if (!validId(id)) throw std::runtime_error("Invalid container: "+id);
        auto definition=readDefinition(catalog,id,data);
        total+=definition.capacity;
        if (total>4096) throw std::runtime_error("Inventory supports up to 4096 project container slots");
        catalog.containers.emplace(id,std::move(definition));
    }
    return catalog;
}

void requireContainerWorldPackage(const Project& project) {
    requireAssetComponent(project,containerWorldPackage);
    const auto canvas=project.asset(containerWorldCanvas);
    if (!fs::is_regular_file(canvas))
        throw std::runtime_error("C-Novel / Container World package is missing transfer.ui");
    const auto document=uiDocument(canvas,UiRole::Rpg);
    if (document.version!=2 || !document.modal)
        throw std::runtime_error("Container World requires a modal version 2 transfer.ui Canvas");
}

bool hasContainerWorldPackage(const Project& project) {
    try { requireContainerWorldPackage(project); return true; }
    catch (const std::exception&) { return false; }
}

std::string objectContainerId(std::string_view scene,const Json& object) {
    if (!object.contains("container")) return {};
    const auto& definition=object.at("container");
    if (!definition.is_object()) throw std::runtime_error("Container must be an object");
    const auto shared=definition.value("target",std::string{});
    if (!shared.empty()) return shared;
    return "@container."+encodeContainerKey(scene)+"."+encodeContainerKey(object.at("id").get_ref<const std::string&>());
}

std::string worldContainerTarget(std::string_view scene,const Json& object) {
    const auto& access=object.at("containerWorld");
    if (!access.is_object()) throw std::runtime_error("Container World must be an object");
    const auto shared=access.value("target",std::string{});
    return shared.empty()?objectContainerId(scene,object):shared;
}

float worldContainerReach(const Json& object) {
    const auto reach=object.at("containerWorld").value("reach",20.f);
    if (!std::isfinite(reach) || reach<=0 || reach>4096)
        throw std::runtime_error("Container World reach must be in (0, 4096]");
    return reach;
}

namespace {

float worldNumber(const Json& data,const char* key,float fallback,float minimum,float maximum) {
    const auto value=data.value(key,fallback);
    if (!std::isfinite(value) || value<minimum || value>maximum)
        throw std::runtime_error(std::string("Invalid world item setting: ")+key);
    return value;
}

}

WorldItemDefinition readWorldItem(const Json& object,const ContainerCatalog& catalog) {
    const auto& data=object.at("itemWorld");
    const auto id=data.at("item").get<std::string>();
    const auto item=catalog.items.find(id);
    if (item==catalog.items.end()) throw std::runtime_error("Unknown Item World item: "+id);
    const auto pickup=data.value("pickup",std::string{"bag"});
    if (pickup!="bag" && pickup!="carry") throw std::runtime_error("Item World pickup must be bag or carry");
    const auto carry=pickup=="carry";
    return {{id,integer(data.value("count",Json(1)),1,carry?1:item->second.stackLimit),
        integer(data.value("quality",Json(item->second.quality)),0,maxQuality)},
        worldNumber(data,"reach",20.f,1.f,4096.f),worldNumber(data,"size",16.f,1.f,512.f),
        worldNumber(data,"mergeRadius",12.f,0.f,256.f),carry};
}

InventoryMagnet readInventoryMagnet(std::string_view scene,const Json& object) {
    const auto& data=object.at("inventoryMagnet");
    const auto target=data.value("target",std::string{});
    const auto radius=worldNumber(data,"radius",64.f,1.f,4096.f);
    return {target.empty()?objectContainerId(scene,object):target,radius,
        worldNumber(data,"contactRadius",std::min(6.f,radius),1.f,radius),
        worldNumber(data,"speed",160.f,1.f,4096.f),tags(data.value("allowedTags",Json::array()))};
}

CarryDefinition readCarry(const Json& object) {
    const auto& data=object.at("carry");
    return {data.at("target").get<std::string>(),worldNumber(data,"speedFactor",.75f,.05f,1.f)};
}

void addSceneContainers(const Project& project,const Json& scene,ContainerCatalog& catalog) {
    const auto& sceneId=scene.at("id").get_ref<const std::string&>();
    bool checkedPackage=false;
    const auto checkShared=[&](const std::string& key) {
        if (!validId(key) || !catalog.containers.contains(key))
            throw std::runtime_error("Unknown project Container: "+key);
    };
    const auto visit=[&](const auto& self,const Json& nodes) -> void {
        for (const auto& node:nodes) {
            if (node.contains("container") || node.contains("containerWorld") || node.contains("itemWorld") ||
                node.contains("inventoryMagnet") || node.contains("carry")) {
                const auto& id=node.at("id").get_ref<const std::string&>();
                try {
                    if (!checkedPackage && (node.contains("container") || node.contains("containerWorld"))) {
                        requireContainerWorldPackage(project);
                        checkedPackage=true;
                    }
                    if (node.contains("container")) {
                        const auto key=objectContainerId(sceneId,node);
                        const auto& definition=node.at("container");
                        if (definition.value("target",std::string{}).empty()) {
                            if (!catalog.containers.emplace(key,readDefinition(catalog,id,definition)).second)
                                throw std::runtime_error("Duplicate owned Container");
                        } else checkShared(key);
                        if (definition.value("dropOnDefeat",false) &&
                            (!key.starts_with('@') || !node.contains("health") || !node.at("health").value("enabled",true)))
                            throw std::runtime_error("Drop on defeat requires an owned Container and active Health");
                    }
                    if (node.contains("containerWorld")) {
                        (void)worldContainerReach(node);
                        const auto target=worldContainerTarget(sceneId,node);
                        if (target.empty()) throw std::runtime_error("Container World requires an owned or project Container");
                        if (!node.at("containerWorld").value("target",std::string{}).empty()) checkShared(target);
                        (void)node.at("containerWorld").value("acceptCarry",false);
                    }
                    if (node.contains("itemWorld")) {
                        (void)readWorldItem(node,catalog);
                        if (id.starts_with("@drop.")) throw std::runtime_error("Reserved Item World ID");
                        if (node.value("collider",false) || node.contains("itemPickup"))
                            throw std::runtime_error("Item World requires a non-solid Object with one pickup component");
                    }
                    if (node.contains("inventoryMagnet")) {
                        const auto magnet=readInventoryMagnet(sceneId,node);
                        if (node.at("inventoryMagnet").value("target",std::string{}).empty()) {
                            if (magnet.target.empty()) throw std::runtime_error("Inventory Magnet requires a Container");
                        } else checkShared(magnet.target);
                    }
                    if (node.contains("carry")) {
                        if (sceneObjectType(node)!="Player") throw std::runtime_error("Carry requires a Player");
                        const auto carry=readCarry(node);
                        checkShared(carry.target);
                        const auto& hands=catalog.containers.at(carry.target);
                        if (hands.capacity!=1 || hands.stackLimit!=1 || objectContainerId(sceneId,node)==carry.target)
                            throw std::runtime_error("Carry requires its own single-slot project Container");
                    }
                } catch (const std::exception& error) {
                    throw std::runtime_error(id+": "+error.what());
                }
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    visit(visit,scene.at("objects"));
}

ContainerCatalog readWorldContainerCatalog(const Project& project) {
    auto catalog=readContainerCatalog(project);
    if (fs::is_regular_file(project.asset(containerWorldPackage.manifest())))
        for (const auto& [id,file]:project.data.at("scenes").items()) addSceneContainers(project,project.readScene(id),catalog);
    return catalog;
}

ItemContainers::ItemContainers(const ContainerCatalog& catalog):catalog_(&catalog) {
    for (const auto& [id,definition]:catalog.containers) {
        auto& slots=containers_[id].slots;
        slots=definition.initialSlots;
        slots.resize(definition.capacity);
    }
}

int ItemContainers::limit(std::string_view container,std::string_view item) const {
    const auto destination=catalog_->containers.find(container);
    const auto definition=catalog_->items.find(item);
    if (destination==catalog_->containers.end() || definition==catalog_->items.end()) return 0;
    return stackLimit(destination->second,definition->second);
}

int ItemContainers::spaceFor(std::string_view container,std::string_view item,int amount,int quality) const {
    const auto capacity=limit(container,item);
    if (capacity==0 || amount<=0 || quality<0 || quality>maxQuality) return 0;
    int available=0;
    for (const auto& stack:containers_.find(container)->second.slots) {
        if (!stack) available+=capacity;
        else if (stack->item==item && stack->quality==quality) available+=capacity-stack->count;
        if (available>=amount) return amount;
    }
    return available;
}

bool ItemContainers::canAdd(std::string_view container,std::string_view item,int amount,std::optional<int> quality) const {
    const auto definition=catalog_->items.find(item);
    return definition!=catalog_->items.end() && amount>0 &&
        spaceFor(container,item,amount,quality.value_or(definition->second.quality))==amount;
}

bool ItemContainers::add(std::string_view container,std::string_view item,int amount,std::optional<int> quality) {
    if (!canAdd(container,item,amount,quality)) return false;
    put(container,item,amount,quality.value_or(catalog_->items.find(item)->second.quality));
    return true;
}

int ItemContainers::addUpTo(std::string_view container,const ContainerStack& stack) {
    const auto accepted=spaceFor(container,stack.item,stack.count,stack.quality);
    if (accepted>0) put(container,stack.item,accepted,stack.quality);
    return accepted;
}

void ItemContainers::put(std::string_view container,std::string_view item,int amount,int quality) {
    const auto capacity=limit(container,item);
    auto& slots=containers_.find(container)->second.slots;
    for (auto& stack:slots) {
        if (!stack || stack->item!=item || stack->quality!=quality) continue;
        const auto added=std::min(amount,capacity-stack->count);
        stack->count+=added;
        amount-=added;
        if (amount==0) return;
    }
    for (auto& stack:slots) {
        if (stack) continue;
        const auto added=std::min(amount,capacity);
        stack=ContainerStack{std::string(item),added,quality};
        amount-=added;
        if (amount==0) return;
    }
}

std::optional<ContainerStack> ItemContainers::takeSlot(std::string_view container,int slot) {
    const auto found=containers_.find(container);
    if (found==containers_.end() || slot<1 || slot>int(found->second.slots.size())) return {};
    return std::exchange(found->second.slots[slot-1],std::nullopt);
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
        std::ranges::fill(found->second.slots,std::nullopt);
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
