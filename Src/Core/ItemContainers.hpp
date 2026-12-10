#pragma once

#include "Core/Project.hpp"

#include <map>
#include <set>

namespace cn {

struct ContainerItem {
    std::string name, description, icon, category, useEvent;
    std::set<std::string,std::less<>> tags;
    int stackLimit=1, quality=0;
    double weight=0.;
};

struct ContainerDefinition {
    int capacity, stackLimit;
    std::set<std::string,std::less<>> allowedTags;
};

struct ContainerCatalog {
    std::map<std::string,ContainerItem,std::less<>> items;
    std::map<std::string,ContainerDefinition,std::less<>> containers;
};

ContainerCatalog readContainerCatalog(const Project& project);

struct ContainerStack {
    std::string item;
    int count, quality;
};

class ItemContainers {
public:
    enum class Transfer { Move, Split, Merge };
    explicit ItemContainers(const ContainerCatalog& catalog);

    bool canAdd(std::string_view container,std::string_view item,int count,std::optional<int> quality={}) const;
    bool add(std::string_view container,std::string_view item,int count,std::optional<int> quality={});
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
    std::map<std::string,Container,std::less<>> containers_;
    const ContainerCatalog* catalog_;
};

}
