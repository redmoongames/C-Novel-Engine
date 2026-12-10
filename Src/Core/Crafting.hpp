#pragma once

#include "Core/ItemContainers.hpp"

namespace cn {

struct CraftItem {
    std::string item;
    int count,quality;
};

struct CraftRecipe {
    std::string name, station, unlockVariable, energyVariable;
    int ticks, energy;
    std::vector<CraftItem> ingredients,tools,fuel;
    CraftItem output;
    Json reservation() const;
};

struct CraftStation {
    std::string input,output,fuel,automatic;
    int queueLimit;
    bool manual=false;
};

struct CraftingCatalog {
    std::map<std::string,CraftRecipe,std::less<>> recipes;
    std::map<std::string,CraftStation,std::less<>> stations;
};

CraftingCatalog readCraftingCatalog(const Json& manifest,const ContainerCatalog& items);

class Crafting {
public:
    explicit Crafting(const CraftingCatalog& catalog):catalog_(&catalog) {}

    bool canCraft(std::string_view recipe,const ItemContainers& inventory,const Json& game) const;
    bool start(std::string_view recipe,ItemContainers& inventory,Json& game);
    bool cancel(std::string_view station,int index,ItemContainers& inventory,Json& game);
    bool work(std::string_view station,int ticks,ItemContainers& inventory);
    bool step(ItemContainers& inventory,Json& game);
    Json queue(std::string_view station) const;
    Json output(std::string_view recipe) const;
    Json save() const;
    static Crafting restore(const CraftingCatalog& catalog,const Json& state);

private:
    struct Job { std::string recipe; int ticks; };
    std::optional<ItemContainers> reserve(std::string_view recipe,const ItemContainers& inventory,const Json& game) const;
    bool finish(std::string_view station,const Job& job,ItemContainers& inventory) const;
    bool advance(std::string_view station,int ticks,ItemContainers& inventory);
    const CraftingCatalog* catalog_;
    std::map<std::string,std::vector<Job>,std::less<>> queues_;
};

}
