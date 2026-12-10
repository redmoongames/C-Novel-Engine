#pragma once

#include "World/Map2D.hpp"

namespace cn {

class CombatWorld;

const char* checkMapPropPlacement(const Map2D& map,SDL_FRect footprint,SDL_FPoint player,const CombatWorld* combat=nullptr);

class MapPropEdit {
public:
    MapPropEdit(const Project& project,Map2D* map,const std::set<std::string,std::less<>>& sceneIds,
                SDL_FPoint player,CombatWorld* combat);

    std::optional<SDL_FPoint> position(std::string_view id) const;
    std::optional<SDL_FPoint> playerPosition() const { return map_?std::optional{player_}:std::nullopt; }
    const char* move(std::string_view id,SDL_FPoint destination);
    const char* spawn(std::string_view prefab,std::string_view id,SDL_FPoint destination);
    bool changed() const { return pending_.has_value(); }
    void remember(Json& entries) const;
    void apply();

private:
    struct Change {
        std::string id;
        SDL_FPoint destination;
        std::string prefab;
        std::optional<MapPropArtwork> artwork;
    };

    const char* placement(SDL_FRect body,SDL_FPoint delta,std::optional<std::size_t> ignored={}) const;

    const Project& project_;
    Map2D* map_;
    const std::set<std::string,std::less<>>& sceneIds_;
    SDL_FPoint player_;
    CombatWorld* combat_;
    std::optional<Change> pending_;
};

void restoreMapProps(const Project& project,Map2D& map,const std::set<std::string,std::less<>>& sceneIds,
                     const Json& entries);

}
