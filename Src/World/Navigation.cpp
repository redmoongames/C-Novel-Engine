#include "World/Navigation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
#include <unordered_map>

namespace cn {

SDL_FRect actorBody(SDL_FPoint feet,float footprint) {
    return {feet.x-footprint/2.f,feet.y-footprint,footprint,footprint};
}

SDL_FRect playerBody(const Map2D& map,SDL_FPoint feet) {
    const auto foot=map.playerFootprint;
    return {feet.x-foot.x/2.f,feet.y-foot.y*map.playerFootAnchorY,foot.x,foot.y};
}

bool blocksMovement(SDL_FRect body,SDL_FPoint delta,SDL_FRect obstacle) {
    if (obstacle.w<=0.f || obstacle.h<=0.f) return false;
    constexpr float tolerance=.001f;
    const SDL_FRect expanded{obstacle.x-body.w+tolerance,obstacle.y-body.h+tolerance,
                             obstacle.w+body.w-2*tolerance,obstacle.h+body.h-2*tolerance};
    const SDL_FPoint start{body.x,body.y};
    const SDL_FPoint end{body.x+delta.x,body.y+delta.y};
    if (std::max(start.x,end.x)<expanded.x || std::min(start.x,end.x)>expanded.x+expanded.w ||
        std::max(start.y,end.y)<expanded.y || std::min(start.y,end.y)>expanded.y+expanded.h) return false;
    if ((delta.x!=0.f || delta.y!=0.f) && SDL_PointInRectFloat(&start,&expanded)) {
        // An overlapping authored or restored position may separate without getting stuck.
        const auto dx=start.x-(expanded.x+expanded.w/2.f);
        const auto dy=start.y-(expanded.y+expanded.h/2.f);
        if (dx*delta.x+dy*delta.y>=0.f) return false;
    }
    float x1=start.x,y1=start.y,x2=end.x,y2=end.y;
    return SDL_GetRectAndLineIntersectionFloat(&expanded,&x1,&y1,&x2,&y2);
}

bool canStand(const Map2D& map,SDL_FPoint feet,float footprint) {
    return canWalk(map,actorBody(feet,footprint));
}

bool clearRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint to,float footprint) {
    const auto length=std::hypot(to.x-from.x,to.y-from.y);
    const auto count=std::max(1,int(std::ceil(length/2.f)));
    for (int step=1;step<=count;++step) {
        const auto t=float(step)/float(count);
        if (!canStand(map,{std::lerp(from.x,to.x,t),std::lerp(from.y,to.y,t)},footprint)) return false;
    }
    return true;
}

bool clearPlayerRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint to) {
    const auto length=std::hypot(to.x-from.x,to.y-from.y);
    const auto count=std::max(1,int(std::ceil(length/2.f)));
    auto previous=from;
    for (int step=1;step<=count;++step) {
        const auto t=float(step)/float(count);
        const SDL_FPoint point{std::lerp(from.x,to.x,t),std::lerp(from.y,to.y,t)};
        if (!canWalk(map,playerBody(map,{point.x,previous.y})) || !canWalk(map,playerBody(map,point))) return false;
        previous=point;
    }
    return true;
}

std::vector<SDL_FPoint> findRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint goal,float footprint,
                                 std::span<const SDL_FRect> blockers) {
    const auto clearBody=[&](SDL_FPoint a,SDL_FPoint b) {
        const auto body=actorBody(a,footprint);
        const SDL_FPoint delta{b.x-a.x,b.y-a.y};
        return std::ranges::none_of(blockers,[&](auto obstacle){return blocksMovement(body,delta,obstacle);});
    };
    const auto reachable=[&](SDL_FPoint a,SDL_FPoint b) {
        return clearBody(a,b) && clearRoute(map,a,b,footprint);
    };
    return findRoute(map,from,goal,reachable);
}

std::vector<SDL_FPoint> findRoute(const Map2D& map,SDL_FPoint from,SDL_FPoint goal,
                                 const std::function<bool(SDL_FPoint,SDL_FPoint)>& reachable) {
    if (!std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(goal.x) || !std::isfinite(goal.y) ||
        !reachable(goal,goal)) return {};
    if (reachable(from,goal)) return {goal};
    const auto width=map.columns*2,height=map.rows*2;
    if (width<=0 || height<=0) return {};
    const auto cellWidth=map.tileWidth/2.f,cellHeight=map.tileHeight/2.f;
    const auto index=[&](SDL_FPoint p){ return int(p.y/cellHeight)*width+int(p.x/cellWidth); };
    const auto position=[&](int i){ return SDL_FPoint{(i%width+.5f)*cellWidth,(i/width+.5f)*cellHeight}; };
    const auto destination=index(goal);
    const auto distance=[&](int i){ return std::abs(i%width-destination%width)+std::abs(i/width-destination/width); };
    struct Step { int cost,parent; };
    std::unordered_map<int,Step> visited;
    using Entry=std::array<int,3>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> frontier;
    const auto start=index(from);
    // Seed neighboring cells reachable from the exact authored position.
    for (int y=std::max(0,start/width-1);y<=std::min(height-1,start/width+1);++y)
        for (int x=std::max(0,start%width-1);x<=std::min(width-1,start%width+1);++x) {
            const auto next=y*width+x;
            if (!reachable(from,position(next))) continue;
            const auto cost=next==start?0:1;
            visited.emplace(next,Step{cost,-1});
            frontier.push({cost+distance(next),cost,next});
        }
    constexpr SDL_Point directions[]={{1,0},{-1,0},{0,1},{0,-1}};
    for (int count=0;!frontier.empty() && count<1600;++count) {
        const auto [heuristic,cost,cell]=frontier.top();
        frontier.pop();
        if (visited.at(cell).cost!=cost) continue;
        if (distance(cell)<=1 && reachable(position(cell),goal)) {
            std::vector<SDL_FPoint> route{goal};
            for (auto node=cell;node!=-1;node=visited.at(node).parent) route.push_back(position(node));
            std::ranges::reverse(route);
            return route;
        }
        for (const auto delta : directions) {
            const auto x=cell%width+delta.x,y=cell/width+delta.y;
            if (x<0 || y<0 || x>=width || y>=height) continue;
            const auto next=y*width+x,nextCost=cost+1;
            const auto previous=visited.find(next);
            if (previous!=visited.end() && previous->second.cost<=nextCost) continue;
            if (!reachable(position(cell),position(next))) continue;
            visited.insert_or_assign(next,Step{nextCost,cell});
            frontier.push({nextCost+distance(next),nextCost,next});
        }
    }
    return {};
}

}
