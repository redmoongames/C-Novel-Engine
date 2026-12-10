#pragma once

#include "Core/Project.hpp"

#include <map>
#include <set>

namespace cn {

struct ContainerItem {
    std::string name, description, icon, worldSprite, category, useEvent;
    std::set<std::string,std::less<>> tags;
    int stackLimit=1, quality=0;
    double weight=0.;
};

struct ContainerStack {
    std::string item;
    int count, quality;
};

struct ContainerDefinition {
    int capacity, stackLimit;
    std::set<std::string,std::less<>> allowedTags;
    std::vector<std::optional<ContainerStack>> initialSlots;
};

struct ContainerCatalog {
    std::map<std::string,ContainerItem,std::less<>> items;
    std::map<std::string,ContainerDefinition,std::less<>> containers;
};

std::vector<std::string> itemAssetPaths(const Project& project);
std::pair<std::string,ContainerItem> parseItemAsset(const Project& project,const std::string& path,const Json& data);
std::pair<std::string,ContainerItem> readItemAsset(const Project& project,const std::string& path);
ContainerCatalog readContainerCatalog(const Project& project);

inline constexpr auto containerWorldCanvas = "Assets/Asset-Store/C-Novel/Container-World/transfer.ui";

void requireContainerWorldPackage(const Project& project);
bool hasContainerWorldPackage(const Project& project);
std::string objectContainerId(std::string_view scene,const Json& object);
std::string worldContainerTarget(std::string_view scene,const Json& object);
float worldContainerReach(const Json& object);
void addSceneContainers(const Project& project,const Json& scene,ContainerCatalog& catalog);
ContainerCatalog readWorldContainerCatalog(const Project& project);

struct WorldItemDefinition {
    ContainerStack stack;
    float reach = 20.f, size = 16.f, mergeRadius = 12.f;
    bool carry = false;
};

struct InventoryMagnet {
    std::string target;
    float radius = 64.f, contactRadius = 6.f, speed = 160.f;
    std::set<std::string,std::less<>> allowedTags;
};

struct CarryDefinition {
    std::string target;
    float speedFactor = .75f;
};

WorldItemDefinition readWorldItem(const Json& object,const ContainerCatalog& catalog);
InventoryMagnet readInventoryMagnet(std::string_view scene,const Json& object);
CarryDefinition readCarry(const Json& object);

class ItemContainers {
public:
    enum class Transfer { Move, Split, Merge };
    explicit ItemContainers(const ContainerCatalog& catalog);

    bool canAdd(std::string_view container,std::string_view item,int count,std::optional<int> quality={}) const;
    bool add(std::string_view container,std::string_view item,int count,std::optional<int> quality={});
    int addUpTo(std::string_view container,const ContainerStack& stack);
    std::optional<ContainerStack> takeSlot(std::string_view container,int slot);
    bool remove(std::string_view container,std::string_view item,int count,std::optional<int> quality={});
    int count(std::string_view container,std::string_view item,std::optional<int> quality={}) const;
    bool transfer(std::string_view from,int fromSlot,std::string_view to,int toSlot,int count=0,
                  Transfer mode=Transfer::Move);
    const ContainerStack* stack(std::string_view container,int slot) const;
    bool relocate(std::string_view from,int slot,std::string_view to);
    bool splitHalf(std::string_view container,int slot);
    bool mergeStack(std::string_view container,int slot);
    Json slots(std::string_view container) const;
    std::optional<int> selected(std::string_view container) const;
    bool select(std::string_view container,int slot);
    bool sort(std::string_view container);

    Json save() const;
    static ItemContainers restore(const ContainerCatalog& catalog,const Json& data);

private:
    using Stack=std::optional<ContainerStack>;
    struct Container {
        std::vector<Stack> slots;
        std::optional<int> selected;
    };
    int limit(std::string_view container,std::string_view item) const;
    int spaceFor(std::string_view container,std::string_view item,int amount,int quality) const;
    void put(std::string_view container,std::string_view item,int amount,int quality);
    std::map<std::string,Container,std::less<>> containers_;
    const ContainerCatalog* catalog_;
};

}
