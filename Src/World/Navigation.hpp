#pragma once

#include "World/Map2D.hpp"

#include <span>
#include <functional>

namespace cn {

SDL_FRect actorBody(SDL_FPoint feet,float footprint);
SDL_FRect playerBody(const Map2D& map,SDL_FPoint feet);
bool blocksMovement(SDL_FRect body,SDL_FPoint delta,SDL_FRect obstacle);
bool canStand(const Map2D& map,SDL_FPoint feet,float footprint);
bool clearRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint to,float footprint);
std::vector<SDL_FPoint> findRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint goal,float footprint,
                                 std::span<const SDL_FRect> blockers={});
std::vector<SDL_FPoint> findRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint goal,
                                 const std::function<bool(SDL_FPoint,SDL_FPoint)>& reachable);

bool clearPlayerRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint to);

}
