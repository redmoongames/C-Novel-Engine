#pragma once

#include "Core/ItemContainers.hpp"
#include "World/Map2D.hpp"
#include <functional>

namespace cn {

struct WorldItem {
    WorldItemDefinition definition;
    SDL_FPoint position;
    std::string attraction;
    int layer = 0;
    SDL_FRect bounds() const;
};

MapSprite worldItemSprite(const WorldItem& item,const fs::path& image,std::string id={});

struct WorldMagnet {
    std::string id;
    InventoryMagnet definition;
    SDL_FPoint position;
};

class WorldItems {
public:
    using Items = std::map<std::string,WorldItem,std::less<>>;
    using Visibility = std::function<bool(std::string_view)>;
    void seed(const Items& authored);
    bool collect(std::string_view id,std::string_view target,ItemContainers& inventory);
    void drop(WorldItemDefinition item,SDL_FPoint position,int layer);
    bool step(float dt,const ContainerCatalog& catalog,ItemContainers& inventory,
              const std::vector<WorldMagnet>& magnets,const Visibility& visible);

    const Items& items() const { return items_; }
    bool spilled(std::string_view id) const { return spilled_.contains(id); }
    bool markSpilled(const std::string& id) { return spilled_.insert(id).second; }
    Json save() const;
    static WorldItems restore(const Json& data,const ContainerCatalog& catalog);
    static bool dynamic(std::string_view id) { return id.starts_with("@drop."); }

private:
    bool merge(const ContainerCatalog& catalog,const Visibility& visible);
    Items items_;
    std::set<std::string,std::less<>> spilled_;
    std::uint64_t nextDrop_ = 1;
    bool needsMerge_ = true;
};

}
