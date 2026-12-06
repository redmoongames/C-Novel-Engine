#pragma once

#include "Core/Project.hpp"

#include <array>
#include <map>
#include <set>

namespace cn {

enum class ItemEffect { Lamp, Flashlight, Heal, Speed };

struct ItemDefinition {
    std::string name, description, icon;
    ItemEffect effect;
    std::string shortcut;
    int stackLimit=1;
    int carryLimit=1;
    int hearts=0;
    float seconds=0;
};

struct ItemCatalog {
    fs::path layout;
    std::map<std::string,ItemDefinition,std::less<>> items;
    const ItemDefinition& item(std::string_view id) const;
};

struct ItemPickup {
    std::string item;
    int count=1;
    float reach=20.f;
    bool enabled=true;
};

ItemCatalog readItemCatalog(const Project& project);
ItemPickup readItemPickup(const Json& object,const ItemCatalog& catalog);

struct ItemStack {
    std::string item;
    int count=0;
};

class Inventory {
public:
    static constexpr int carried=4, head=4, hand=5, slotCount=6;

    const ItemStack& slot(int index) const { return slots_.at(index); }
    bool lightsOn() const { return lightsOn_; }
    void toggleLights() { lightsOn_=!lightsOn_; }
    bool picked(std::string_view scene,std::string_view id) const;
    const std::set<std::string,std::less<>>& pickups(std::string_view scene) const;
    bool grant(const ItemCatalog& catalog,std::string_view item,int count=1);
    bool collect(const ItemCatalog& catalog,const ItemPickup& pickup,std::string_view scene,std::string_view id);
    bool canMove(const ItemCatalog& catalog,int from,int to) const;
    bool move(const ItemCatalog& catalog,int from,int to);
    bool selectLight(const ItemCatalog& catalog,std::optional<ItemEffect> light);
    void consume(int index);
    Json save() const;
    static Inventory restore(const ItemCatalog& catalog,const Json& data);

private:
    static bool accepts(const ItemCatalog& catalog,int slot,const ItemStack& stack);
    std::array<ItemStack,slotCount> slots_{};
    std::map<std::string,std::set<std::string,std::less<>>,std::less<>> picked_;
    bool lightsOn_=true;
};

}
