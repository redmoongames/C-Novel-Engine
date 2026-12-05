#include "World/Map2D.hpp"
#include "Studio/MapPlacement.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

SDL_Color sample(SDL_Surface* surface, int x, int y) {
    SDL_Color result{};
    require(SDL_ReadSurfacePixel(surface, x, y, &result.r, &result.g, &result.b, &result.a), SDL_GetError());
    return result;
}
void importedAssets(const cn::fs::path& directory) {
    using cn::Json;
    cn::writeJson(directory/"project.cnproj",{{"name","Asset fixture"},{"schema",1},
        {"startup",{{"scene","map"}}},{"scenes",{{"map","map.scene"}}}});
    cn::writeJson(directory/"room.tmj",{
        {"width",8},{"height",8},{"tilewidth",16},{"tileheight",16},
        {"tilesets",Json::array({{{"firstgid",1},{"source","native.tsj"}}})},
        {"layers",Json::array({
            {{"name","floor"},{"type","tilelayer"},{"width",8},{"height",8},{"data",std::vector<int>(64,1)}},
            {{"name","collision"},{"type","objectgroup"},{"objects",Json::array({
                {{"id",7},{"x",32},{"y",48},{"width",32},{"height",16}},
                {{"id",8},{"type","wall"},{"x",0},{"y",0},{"width",16},{"height",16}}
            })}}
        })}
    });
    const auto atlas=Json{{"columns",2},{"tilecount",2},{"tilewidth",16},{"tileheight",16},{"image","atlas.png"}};
    cn::writeJson(directory/"native.tsj",atlas);
    cn::writeJson(directory/"imported.tsj",atlas);
    cn::writeJson(directory/"chair.furniture",{
        {"footprint",{2,1}},{"defaultView","front"},{"solid",true},
        {"views",{
            {"front",{{"image","front.png"},{"footprint",{2,1}},{"offset",{0,-20}},{"width",32},{"height",36}}},
            {"right",{{"image","side.png"},{"footprint",{1,2}},{"offset",{0,-12}},{"width",16},{"height",44},
                      {"spriteRegion",{0,0,16,44}},{"flipX",true}}}
        }}
    });
    auto node=Json{{"asset","room.tmj"},{"sceneCollisionIds",{7}},
        {"extraTilesets",Json::array({{{"source","imported.tsj"},{"firstgid",3}}})},
        {"tileEdits",{{"floor",{{"9",4}}}}},
        {"children",Json::array({{{"type","Furniture"},{"id","chair"},{"asset","chair.furniture"},{"x",32},{"y",48}}})}};
    const auto project=cn::Project::open(directory);
    auto map=cn::loadMap2D(project,node);
    require(map.atlases.size()==2 && map.back.front().cells[9]==4,"An imported atlas can be painted using its reserved GIDs");
    require(map.obstacles.size()==2,"Imported furniture must not duplicate its original collider");
    require(!cn::canWalk(map,{52,50,5,5}),"The front footprint must block two cells");
    require(map.furniture.at("chair").artwork.y==28,"The artwork can extend above its footprint");
    node["children"][0]["orientation"]="right";
    map=cn::loadMap2D(project,node);
    require(cn::canWalk(map,{52,50,5,5}) && !cn::canWalk(map,{38,69,5,5}),"Turning furniture must turn its collision");
    require(map.sprites.front().flipX && map.sprites.front().source->h==44,"A mirrored view must retain its authored crop");
    node["children"][0]["x"]=64;
    map=cn::loadMap2D(project,node);
    require(cn::canWalk(map,{38,69,5,5}) && !cn::canWalk(map,{70,69,5,5}),"Moving furniture must leave no collision behind");
    require(!cn::canWalk(map,{5,5,5,5}),"Imported furniture must not remove structural collision");
    const auto chair=cn::studio::movingObject(map,node["children"][0]);
    auto vacant=cn::loadMap2D(project,node,"chair");
    require(vacant.furniture.empty() && vacant.sprites.empty() && cn::canWalk(vacant,{70,69,5,5}),
            "The moving prop must be absent from the backdrop and candidate collision");
    auto candidate=cn::studio::movePosition(vacant,chair,81,49);
    require(candidate.problem.empty() && candidate.position.x==80 && candidate.position.y==48 &&
            candidate.footprint.w==16 && candidate.footprint.h==32, "A rotated prop must use its current footprint");
    require(!cn::studio::movePosition(vacant,chair,0,0).problem.empty(),"A floor prop must not land on a wall");
    require(!cn::studio::movePosition(vacant,chair,112,112).problem.empty(),"The whole footprint must fit");
    require(cn::studio::movePosition(vacant,chair,112,96).problem.empty(),"A footprint may touch the map edge");
    vacant.back.front().cells[1*8+4]=0;
    require(!cn::studio::movePosition(vacant,chair,64,16).problem.empty(),"Empty floor cells must block furniture");
    vacant.furniture.emplace("other",cn::MapFurniture{{96,16,16,16},{96,16,16,16},"floor"});
    require(!cn::studio::movePosition(vacant,chair,96,16).problem.empty(),"Furniture occupies its space even without a collider");
    require(cn::studio::movePosition(vacant,chair,80,16).problem.empty(),"Adjacent footprints may touch");
    require(!cn::studio::movePosition(vacant,chair,64,64).problem.empty(),"Spawn points must stay clear");

    for (const auto& [id, surface] : {std::pair{"rug","floor"},std::pair{"decal","wall"},std::pair{"lamp","ceiling"}}) {
        const auto definition=Json{{"placement",surface},{"solid",false},{"footprint",{1,1}},
            {"views",{{"front",{{"image","front.png"}}}}}};
        cn::writeJson(directory/(std::string(id)+".furniture"),definition);
        node["children"].push_back({{"type","Furniture"},{"id",id},{"asset",std::string(id)+".furniture"},
                                   {"x",std::string_view(id)=="decal"?0:64},{"y",std::string_view(id)=="decal"?0:48}});
    }
    map=cn::loadMap2D(project,node);
    using Kind=cn::FurnitureKind;
    using Plane=cn::MapSprite::Plane;
    require(map.furniture.at("chair").kind==Kind::FloorObject && map.furniture.at("rug").kind==Kind::FloorTexture &&
            map.furniture.at("decal").kind==Kind::WallTexture && map.furniture.at("lamp").kind==Kind::Ceiling,
            "The library and the map must agree on each catalog object's type");
    require(map.sprites[1].plane==Plane::Surface && map.sprites[2].plane==Plane::Surface && map.sprites[3].plane==Plane::Ceiling &&
            map.obstacles.size()==2,"Surface and ceiling assets must use their own drawing planes and add no collision");
    const auto place=[&](Kind kind,SDL_FPoint anchor) {
        const auto position=cn::studio::nearestFurniturePosition(map,kind,{1,1},anchor,true);
        return position && position->x==anchor.x && position->y==anchor.y;
    };
    require(place(Kind::FloorTexture,{64,48}) && !place(Kind::FloorObject,{64,48}),
            "A texture can sit below furniture, but two floor objects cannot occupy the same space");
    require(place(Kind::FloorObject,{96,48}) && !place(Kind::WallTexture,{96,48}),
            "Wall textures must stay anchored to a wall");
    const auto exposedWall=cn::loadMap2D(project,node,"decal");
    const auto wall=cn::studio::nearestFurniturePosition(exposedWall,Kind::WallTexture,{1,1},{64,48},true);
    require(wall && wall->x==0 && wall->y==0,"A wall texture can find a free wall anchor");
    const auto clear=cn::loadMap2D(project,node,"lamp");
    const auto ceiling=cn::studio::nearestFurniturePosition(clear,Kind::Ceiling,{1,1},{64,48},true);
    require(ceiling && ceiling->x==64 && ceiling->y==48,"A ceiling object can be placed above furniture");
    auto legacy=cn::readJson(directory/"rug.furniture");
    legacy["footprint"]={0.875,0.75};
    const auto legacySize=cn::furnitureCells(legacy,"front");
    require(legacySize.x==.875f && legacySize.y==.75f,"Imported assets retain fractional cell dimensions");
}
}

int main(int argc, char** argv) {
    try {
        const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(160, 96, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
        require(bool(surface), SDL_GetError());
        const std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
            SDL_CreateSoftwareRenderer(surface.get()), SDL_DestroyRenderer);
        require(bool(renderer), SDL_GetError());

        cn::Map2D map;
        map.columns = 10;
        map.rows = 6;
        map.floor = {255,255,255,255};
        map.ambient = {25,25,25,255};
        map.lighting = true;
        map.doors.push_back({"door", {70,30,8,36}, {}, {}, false});
        require(!cn::canWalk(map,{71,39,8,8}),"A closed door must block movement");
        for (const int width : {2,3,4}) {
            const auto horizontal = cn::doorBounds({{"widthCells",width},{"x",17},{"y",31}},16,16);
            require(horizontal.x==16 && horizontal.y==32 && horizontal.w==16*width && horizontal.h==32,
                    "Door dimensions must snap to map tiles");
            const auto vertical = cn::doorBounds({{"widthCells",width},{"axis","vertical"}},16,16);
            require(vertical.w==32 && vertical.h==16*width,"Door opening must rotate with the wall");
        }
        cn::Json windowLight={{"id","window"},{"type","Light2D"},{"shape","window"},{"x",30},{"y",20},{"shadow_origin_y",15}};
        const auto before=cn::readMapLight(windowLight);
        cn::studio::setObjectPosition(windowLight,60.,75.);
        const auto after=cn::readMapLight(windowLight);
        require(after.emitter.center.x==before.emitter.center.x+30 &&
                std::abs(after.emitter.center.y-before.emitter.center.y-55)<.001f &&
                after.emitter.shadowOrigin.y==before.emitter.shadowOrigin.y+55,
                "Moving a window light must preserve the offset of its beam and shadow origin");
        map.lights.push_back(cn::readMapLight({{"id","lamp"},{"x",48},{"y",48},{"radius",75},{"color","#FF7040"},{"softness",0}}));
        cn::MapRenderer world;
        const auto frame = [&] {
            world.draw(renderer.get(),map,{{0,0},160,96},{12,84},{1,0});
            SDL_RenderPresent(renderer.get());
        };
        frame();
        const auto closed = sample(surface.get(),88,48);
        const auto warm = sample(surface.get(),56,48);
        require(warm.r > warm.g && warm.g > warm.b, "Light should tint the map");
        map.doors.front().open = true;
        require(cn::canWalk(map,{71,39,8,8}),"An open door must allow movement");
        frame();
        require(sample(surface.get(),88,48).r > closed.r + 25, "Opening a door should let light reach behind it");
        map.lights.front().enabled = false;
        frame();
        require(sample(surface.get(),56,48).r <= 26, "Disabling a light should leave only the ambient value");
        map.drawPlayer=false;
        map.placeholders.push_back({{100,10,10,10},8,"prop"});
        world.draw(renderer.get(),map,{{0,0},160,96,1.f,cn::allLayers},{12,84},{1,0},false);
        SDL_RenderPresent(renderer.get());
        require(sample(surface.get(),105,15).r==142,"An included authored layer must draw");
        world.draw(renderer.get(),map,{{0,0},160,96,1.f,cn::layerBit(0)},{12,84},{1,0},false);
        SDL_RenderPresent(renderer.get());
        require(sample(surface.get(),105,15).r==255,"The camera culling mask must hide an excluded authored layer");
        world.draw(renderer.get(),map,{{0,0},160,96,1.f,cn::allLayers,"prop"},{12,84},{1,0},false);
        SDL_RenderPresent(renderer.get());
        require(sample(surface.get(),105,15).r==255,"Suppressing a selected prop must leave its backdrop visible");
        map.doors.front().open=false;
        map.doors.front().layer=8;
        require(!cn::canWalk(map,{71,39,8,8}),"Render masks must leave gameplay collision intact");
        require(argc==3,"Expected starter and scratch project paths");
        importedAssets(argv[2]);
        const auto project=cn::Project::open(argv[1]);
        const auto scene=cn::readJson(project.scenePath("interactions"));
        const auto* mapNode=cn::findMap2D(scene.at("objects"));
        auto room=cn::loadMap2D(project,*mapNode);
        const auto* player=cn::findNode(mapNode->at("children"),"player");
        const auto movingPlayer=cn::studio::movingObject(room,*player);
        const auto occupied=cn::studio::playerCellBounds(room,room.spawn);
        require(occupied.x==192 && occupied.y==128 && occupied.w==16 && occupied.h==16,
                "Player selection must occupy exactly the cell containing the spawn");
        require(room.playerFootprint.x==8 && room.playerFootprint.y==8,
                "Editor occupancy must preserve the authored walking hitbox");
        auto roomWithoutPlayer=cn::loadMap2D(project,*mapNode,"player");
        const auto sameCell=cn::studio::movePosition(roomWithoutPlayer,movingPlayer,198,130);
        require(sameCell.problem.empty() && sameCell.position.x==196 && sameCell.position.y==139,
                "A drop in the current cell must preserve a legacy spawn offset");
        const auto nextCell=cn::studio::movePosition(roomWithoutPlayer,movingPlayer,172,140);
        require(nextCell.problem.empty() && nextCell.position.x==168 && nextCell.position.y==136 &&
                nextCell.footprint.x==160 && nextCell.footprint.y==128 && nextCell.footprint.w==16 && nextCell.footprint.h==16,
                "The moving player must snap to the center of the target cell");
        require(!cn::studio::movePosition(roomWithoutPlayer,movingPlayer,-1,140).problem.empty(),
                "The editor must reject a player drop outside the map");
        const SDL_FRect insideOpening{238,132,8,8};
        const SDL_FRect intactWall{238,67,8,8};
        require(!cn::canWalk(room,insideOpening),"The configured medical door must block the passage while closed");
        room.doors.front().open=true;
        require(cn::canWalk(room,insideOpening),"An authored door must cut the original wall collision");
        require(!cn::canWalk(room,intactWall),"Only the wall inside the configured opening may be removed");
        const auto* door=cn::findNode(mapNode->at("children"),"medical-door");
        const auto movingDoor=cn::studio::movingObject(room,*door);
        const auto roomWithoutDoor=cn::loadMap2D(project,*mapNode,"medical-door");
        require(!cn::canWalk(roomWithoutDoor,insideOpening),"The wall behind a moving door must be restored in the preview");
        require(cn::studio::movePosition(roomWithoutDoor,movingDoor,224,64).problem.empty(),"A door can cut a different part of a wall");
        require(!cn::studio::movePosition(roomWithoutDoor,movingDoor,128,64).problem.empty(),"A wall door cannot float on open floor");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
