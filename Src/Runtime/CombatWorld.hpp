#pragma once

#include "World/Map2D.hpp"

namespace cn {

using ScriptSources=std::map<fs::path,std::string>;

class CombatWorld {
public:
    CombatWorld(const Project& project,Map2D& map,const Json& nodes,Json& progress,
                const ScriptSources& sources={},int playerHealth=5,int maxHealth=5,
                std::optional<std::uint32_t> seed={});
    ~CombatWorld();

    bool active() const;
    bool engaged() const;
    bool cleared() const;
    int lives() const;
    void heal(int hearts);
    void setMaxHealth(int health);
    bool playerCanMove(SDL_FPoint from,SDL_FPoint to) const;
    bool blocksProp(SDL_FRect body,SDL_FPoint delta) const;
    void obstaclesChanged();
    std::optional<SDL_FPoint> defeatedPosition(std::string_view id) const;
    std::optional<SDL_FPoint> actorPosition(std::string_view id) const;
    bool step(float dt,SDL_FPoint player,Json& variables);
    bool strike(SDL_FPoint player,SDL_Point facing,int damage=1);
    void submitSprites(std::vector<MapSprite>& output) const;
    void drawEffects(SDL_Renderer* renderer,SDL_FPoint origin) const;
    Json state() const;

private:
    struct State;
    std::unique_ptr<State> world_;
};

}
