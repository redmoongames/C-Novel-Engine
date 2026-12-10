#include "Runtime/MapPropEdit.hpp"

#include "Core/Prefab.hpp"
#include "Runtime/CombatWorld.hpp"
#include "World/Navigation.hpp"

#include <algorithm>
#include <cmath>

namespace cn {
namespace {

SDL_FRect translated(SDL_FRect rect,SDL_FPoint delta) {
    rect.x+=delta.x;
    rect.y+=delta.y;
    return rect;
}

bool inside(const Map2D& map,SDL_FRect rect) {
    return rect.w>0 && rect.h>0 && rect.x>=0 && rect.y>=0 &&
        rect.x+rect.w<=map.columns*map.tileWidth && rect.y+rect.h<=map.rows*map.tileHeight;
}

bool overlaps(SDL_FRect a,SDL_FRect b) {
    return a.x<b.x+b.w && b.x<a.x+a.w && a.y<b.y+b.h && b.y<a.y+a.h;
}

MapPropArtwork prefabArtwork(const Project& project,const Map2D& map,const std::string& prefab,
                            const std::string& id,SDL_FPoint position) {
    auto node=objectPrefab(project,prefab);
    node["id"]=id;
    node["x"]=position.x;
    node["y"]=position.y;
    return readMapProp(project,map,node);
}

bool unused(const Map2D& map,const std::set<std::string,std::less<>>& sceneIds,std::string_view id) {
    return !id.empty() && !sceneIds.contains(id) && !map.props.contains(id);
}

}

MapPropEdit::MapPropEdit(const Project& project,Map2D* map,const std::set<std::string,std::less<>>& sceneIds,
                        SDL_FPoint player,CombatWorld* combat)
    :project_(project),map_(map),sceneIds_(sceneIds),player_(player),combat_(combat) {}

std::optional<SDL_FPoint> MapPropEdit::position(std::string_view id) const {
    if (pending_ && pending_->id==id) return pending_->destination;
    if (map_)
        if (const auto found=map_->props.find(id);found!=map_->props.end()) return found->second.position;
    return std::nullopt;
}

namespace {

const char* checkPlacement(const Map2D& map,SDL_FRect body,SDL_FPoint delta,SDL_FPoint player,
                           const CombatWorld* combat,std::optional<std::size_t> ignored) {
    const auto target=translated(body,delta);
    if (!inside(map,target)) return "outside_map";
    const auto hits=[&](const SDL_FRect& obstacle) {
        return overlaps(target,obstacle) || blocksMovement(body,delta,obstacle);
    };
    for (std::size_t i=0;i<map.obstacles.size();++i)
        if (i!=ignored && hits(map.obstacles[i])) return "blocked";
    for (const auto& obstacle : map.conditionalObstacles)
        if (obstacle.active && hits(obstacle.bounds)) return "blocked";
    for (const auto& door : map.doors)
        if (!door.open && hits(door.bounds)) return "blocked";
    if (hits(playerBody(map,player)) || (combat && combat->blocksProp(body,delta))) return "occupied";
    const auto coversSpawn=[&](SDL_FPoint point) {
        return overlaps(target,playerBody(map,point));
    };
    if (coversSpawn(map.spawn) || std::ranges::any_of(map.spawns,[&](const auto& spawn) {
        return coversSpawn(spawn.second);
    })) return "spawn_point";
    return nullptr;
}

}

const char* MapPropEdit::placement(SDL_FRect body,SDL_FPoint delta,std::optional<std::size_t> ignored) const {
    return checkPlacement(*map_,body,delta,player_,combat_,ignored);
}

const char* checkMapPropPlacement(const Map2D& map,SDL_FRect footprint,SDL_FPoint player,const CombatWorld* combat) {
    return checkPlacement(map,footprint,{},player,combat,{});
}

const char* MapPropEdit::move(std::string_view id,SDL_FPoint destination) {
    if (!map_) return "no_map";
    if (pending_) return "edit_pending";
    if (id.starts_with("@build.")) return "fixed_construction";
    const auto found=map_->props.find(id);
    if (found==map_->props.end()) return "unknown_object";
    const auto& prop=found->second;
    const SDL_FPoint delta{destination.x-prop.position.x,destination.y-prop.position.y};
    if (delta.x==0 && delta.y==0) return nullptr;
    if (const auto* error=placement(map_->obstacles.at(prop.obstacle),delta,prop.obstacle)) return error;
    pending_=Change{found->first,destination};
    return nullptr;
}

const char* MapPropEdit::spawn(std::string_view prefab,std::string_view id,SDL_FPoint destination) {
    if (!map_) return "no_map";
    if (pending_) return "edit_pending";
    if (id.starts_with("@build.") || !unused(*map_,sceneIds_,id)) return "id_in_use";
    if (!std::isfinite(destination.x) || !std::isfinite(destination.y)) return "outside_map";
    const std::string name(id),asset(prefab);
    std::optional<MapPropArtwork> artwork;
    try { artwork=prefabArtwork(project_,*map_,asset,name,destination); }
    catch (const std::exception&) { return "invalid_prefab"; }
    if (const auto* error=placement(artwork->furniture.footprint,{})) return error;
    pending_=Change{name,destination,asset,std::move(artwork)};
    return nullptr;
}

void MapPropEdit::remember(Json& entries) const {
    auto& object=entries[pending_->id];
    object["position"]={pending_->destination.x,pending_->destination.y};
    if (pending_->artwork) object["prefab"]=pending_->prefab;
}

void MapPropEdit::apply() {
    auto& edit=*pending_;
    if (edit.artwork) addMapProp(*map_,edit.id,edit.destination,std::move(*edit.artwork));
    else moveMapProp(*map_,edit.id,edit.destination);
    if (combat_) combat_->obstaclesChanged();
    pending_.reset();
}

void restoreMapProps(const Project& project,Map2D& map,const std::set<std::string,std::less<>>& sceneIds,
                     const Json& entries) {
    if (!entries.is_object()) throw std::runtime_error("Invalid saved map objects");
    // Install saved positions before checking footprints so one object can occupy another's old spot.
    for (const auto& [id,entry] : entries.items()) {
        const auto& position=entry.at("position");
        if (!position.is_array() || position.size()!=2 || !position.at(0).is_number() || !position.at(1).is_number())
            throw std::runtime_error("Invalid position for saved map object: "+id);
        const SDL_FPoint point{position.at(0),position.at(1)};
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            throw std::runtime_error("Invalid position for saved map object: "+id);
        if (entry.contains("prefab")) {
            if (!unused(map,sceneIds,id)) throw std::runtime_error("Duplicate saved prefab ID: "+id);
            addMapProp(map,id,point,prefabArtwork(project,map,entry.at("prefab"),id,point));
        } else {
            if (!map.props.contains(id)) throw std::runtime_error("Unknown saved map object: "+id);
            moveMapProp(map,id,point);
        }
    }
    for (const auto& [id,entry] : entries.items()) {
        const auto index=map.props.at(id).obstacle;
        const auto& target=map.obstacles.at(index);
        if (!inside(map,target)) throw std::runtime_error("Saved map object is outside the map: "+id);
        for (std::size_t other=0;other<map.obstacles.size();++other)
            if (other!=index && overlaps(target,map.obstacles[other]))
                throw std::runtime_error("Saved map object overlaps a solid obstacle: "+id);
    }
}

}
