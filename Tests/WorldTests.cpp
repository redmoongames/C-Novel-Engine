#include "Core/SceneAsset.hpp"
#include "World/Map2D.hpp"
#include "World/Navigation.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void sharedMapInstances(const cn::fs::path& directory) {
    using cn::Json;
    cn::fs::remove_all(directory);
    const auto manifest=directory/"project.cnproj";
    cn::writeJson(manifest,{{"schema",1},{"name","Shared Map Instances"},{"startup",{{"scene","first"}}},
        {"scenes",{{"first","Assets/first.scene"},{"second","Assets/second.scene"}}}});
    const auto project=cn::Project::open(manifest);
    const auto asset="Assets/shared.map";
    auto resource=cn::studio::newEditableMapAsset("resource-root");
    resource["object"]["name"]="Shared map";
    resource["object"]["editorName"]="Legacy alias";
    resource["editorFolders"]["map-folder"]={{"owner","resource-root"},{"parent","resource-root"},
        {"name","Layers"},{"members",{"resource-root/floor"}}};
    cn::writeJson(project.asset(asset),resource);
    const auto writeScene=[&](const std::string& id,const std::string& instance){
        cn::writeJson(project.scenePath(id),{{"schema",1},{"id",id},{"name",id},{"objects",Json::array({
            {{"id",instance},{"type","Map2D"},{"name","Old scene label"},{"mapFile",asset}}
        })}});
    };
    writeScene("first","first-instance");
    writeScene("second","second-instance");
    auto referring=cn::readJson(project.scenePath("first"));
    referring["backgroundScene"]="second";
    referring["backgroundMap"]="second-instance";
    cn::writeJson(project.scenePath("first"),referring);
    const auto load=[&](Json& data){ cn::loadSceneMapFiles(project,data); };
    cn::Document first(project.scenePath("first"),load),second(project.scenePath("second"),load);
    require(first.data.at("objects").front().at("name")=="Shared map" &&
            first.data.at("editorFolders").at("map-folder").at("owner")=="first-instance",
            "Legacy map references must retain their original defaults and folder ownership");
    const auto save=[&](cn::Document& document){
        document.save([&](Json& data){ cn::studio::saveSceneMapAssets(project,data,cn::writeJson,&document.savedData()); });
    };
    second.change([](Json& data){
        auto& map=data.at("objects").front();
        map["name"]="Second instance";
        map["tileGrid"]["width"]=36;
    });
    save(second);
    first.change([](Json& data){
        auto& map=data.at("objects").front();
        map["name"]="First instance";
        map["enabled"]=false;
        map.erase("editorName");
    });
    const auto savedMap=cn::readText(project.asset(asset));
    save(first);
    require(cn::readText(project.asset(asset))==savedMap,"Saving a stale instance must leave the edited shared resource intact");
    const auto stored=cn::readMapFile(project,asset);
    require(stored.at("object").at("id")=="resource-root" && stored.at("object").at("name")=="Shared map" &&
            stored.at("object").at("tileGrid").at("width")==36 && stored.at("editorFolders")==resource.at("editorFolders"),
            "Editing the shared map must retain its resource metadata and folder IDs");
    const auto a=project.readScene("first").at("objects").front();
    const auto b=project.readScene("second").at("objects").front();
    require(a.at("id")=="first-instance" && a.at("name")=="First instance" && !a.at("enabled").get<bool>() && !a.contains("editorName") &&
            b.at("id")=="second-instance" && b.at("name")=="Second instance" && b.value("enabled",true) &&
            a.at("tileGrid")==b.at("tileGrid") && project.validate().empty(),
            "Two scenes must reload independent instance properties on the same map data");

    first.change([](Json& data){ data.at("objects").front().at("tileGrid")["width"]=30; });
    const auto savedScene=cn::readText(first.path);
    bool conflict=false;
    try { save(first); } catch (const std::exception& error) {
        conflict=std::string_view(error.what()).find(asset)!=std::string_view::npos;
    }
    require(conflict && cn::readText(first.path)==savedScene && cn::readText(project.asset(asset))==savedMap,
            "Editing a stale shared map must report the conflict and preserve both files");

    const auto relocated="Assets/Chapters/renamed.map";
    cn::fs::create_directories(project.asset(relocated).parent_path());
    cn::fs::rename(project.asset(asset),project.asset(relocated));
    cn::writeJson(project.asset(asset),cn::studio::newEditableMapAsset("different-resource"));
    const auto reloaded=project.readScene("first");
    const auto& map=reloaded.at("objects").front();
    require(map.at("mapFile")==relocated && map.at("mapAssetId")==resource.at("assetId") &&
            map.at("id")=="first-instance" && reloaded.at("backgroundMap")=="second-instance" && project.validate().empty(),
            "A renamed map must resolve by asset ID, even when a different map has claimed its original path");
    cn::Document rebound(project.scenePath("second"),load);
    rebound.change([](Json& data){ data.at("objects").front()["editorName"]="Renamed instance"; });
    save(rebound);
    const auto binding=cn::readJson(rebound.path).at("objects").front();
    require(binding.at("mapFile")==relocated && binding.at("mapAssetId")==resource.at("assetId"),
            "Saving a relocated resource must refresh the path and retain its ID");

    cn::fs::copy_file(project.asset(relocated),project.asset("Assets/duplicate.map"));
    const auto issues=project.validate();
    const auto duplicate=std::ranges::find_if(issues,[](const Json& issue){ return issue.value("code","")=="asset.duplicate_id"; });
    require(duplicate!=issues.end() && duplicate->at("related")==Json::array({relocated,"Assets/duplicate.map"}),
            "The asset catalog must identify both conflicting resources");
}

void sharedMapInOneScene(const cn::fs::path& directory) {
    using cn::Json;
    cn::fs::remove_all(directory);
    cn::writeJson(directory/"project.cnproj",{{"schema",1},{"name","Two instances"},
        {"startup",{{"scene","room"}}},{"scenes",{{"room","Assets/room.scene"},{"other","Assets/other.scene"}}}});
    const auto project=cn::Project::open(directory);
    constexpr auto path="Assets/shared.map";
    auto resource=cn::studio::newEditableMapAsset("shared-root");
    resource["object"]["children"].push_back({{"id","source"},{"type","Object"},{"audioSource",{{"enabled",false}}}});
    resource["object"]["children"].push_back({{"id","switch"},{"type","Trigger"},
        {"on_interaction",Json::array({{{"type","set_audio_enabled"},{"target","source"},{"value",true}}})}});
    const auto portal=[](const char* id,const char* scene,const char* map) {
        return Json{{"id",id},{"type","Trigger"},
            {"on_interaction",Json::array({{{"type","load_scene"},{"target",scene},{"map",map}}})}};
    };
    resource["object"]["children"].push_back(portal("return","room","shared-root"));
    resource["object"]["children"].push_back(portal("exit","other","east"));
    resource["editorFolders"]["controls"]={{"owner","shared-root"},{"parent","shared-root"},
        {"name","Controls"},{"members",{"source","switch"}}};
    cn::writeJson(project.asset(path),resource);
    cn::writeJson(project.scenePath("room"),{{"schema",1},{"id","room"},{"name","Room"},
        {"objects",Json::array({{{"id","west"},{"type","Map2D"},{"mapFile",path}}})}});
    cn::writeJson(project.scenePath("other"),{{"schema",1},{"id","other"},
        {"objects",Json::array({cn::studio::newEditableMapAsset("east").at("object")})}});
    cn::Document doc(project.scenePath("room"),[&](Json& data){ cn::loadSceneMapFiles(project,data); });
    cn::studio::addMapInstance(project,doc,"east",path);
    require(doc.undo() && doc.data.at("objects").size()==1 && doc.redo(),"Adding an instance must support Undo and Redo");
    doc.change([](Json& scene){
        auto& west=scene.at("objects").at(0);
        auto& east=scene.at("objects").at(1);
        west["name"]="West";
        west["gridWidth"]=1;
        west["spawnPoints"]={{"entry",{32,48}}};
        east["name"]="East";
        east["gridWidth"]=4;
        east["spawnPoints"]={{"entry",{96,112}}};
        east.at("children").push_back({{"id","new-editor-id"},{"type","Object"}});
    });
    doc.save([&](Json& data){ cn::studio::saveSceneMapAssets(project,data,cn::writeJson,&doc.savedData()); });
    const auto disk=cn::readJson(doc.path);
    const auto scene=project.readScene("room");
    const auto& west=scene.at("objects").at(0);
    const auto& east=scene.at("objects").at(1);
    const auto westMap=cn::loadMap2D(project,west),eastMap=cn::loadMap2D(project,east);
    require(disk.at("objects").at(0).at("mapFile")==disk.at("objects").at(1).at("mapFile") &&
            west.at("name")=="West" && east.at("name")=="East" && westMap.gridWidth==1 && eastMap.gridWidth==4 &&
            westMap.spawns.at("entry").x==32 && eastMap.spawns.at("entry").x==96 && project.validate().empty(),
            "Two references in one scene must keep their own instance properties and spawn coordinates");
    const auto* westSwitch=cn::findNode(west.at("children"),"switch");
    const auto* eastSwitch=cn::findNode(east.at("children"),"@map:4:east:switch");
    require(westSwitch && eastSwitch && westSwitch->at("on_interaction").front().at("target")=="source" &&
            eastSwitch->at("on_interaction").front().at("target")=="@map:4:east:source" &&
            scene.at("editorFolders").at("@map:4:east:controls").at("members").at(0)=="@map:4:east:source",
            "Instance-local actions and editor folders must resolve their own objects");
    const auto stored=cn::readMapFile(project,path);
    const auto* storedSwitch=cn::findNode(stored.at("object").at("children"),"switch");
    require(cn::findNode(east.at("children"),"new-editor-id") && !cn::findNode(west.at("children"),"new-editor-id") &&
            west.at("children").size()==east.at("children").size() &&
            storedSwitch && storedSwitch->at("on_interaction").front().at("target")=="source",
            "An object added through the second instance must be shared without changing its scene ID or storing instance links");
    cn::Document drafts(project.scenePath("room"),[&](Json& data){ cn::loadSceneMapFiles(project,data); });
    drafts.change([](Json& scene){
        scene.at("objects").at(0).at("tileGrid")["width"]=30;
        scene.at("objects").at(1).at("tileGrid")["width"]=40;
    });
    bool conflict=false;
    try { drafts.save([&](Json& data){ cn::studio::saveSceneMapAssets(project,data,cn::writeJson,&drafts.savedData()); }); }
    catch (const std::exception& error) { conflict=std::string_view(error.what()).find(path)!=std::string_view::npos; }
    require(conflict && cn::readMapFile(project,path)==stored && cn::readJson(doc.path)==disk,
            "Conflicting edits to the same resource must be rejected before either file is written");

    auto legacy=disk;
    legacy["defaultMap"]="east";
    legacy.at("objects").at(0).erase("mapObjectScope");
    auto& eastReference=legacy.at("objects").at(1);
    eastReference.erase("mapObjectScope");
    const auto sourceAlias="@map:4:east:display-source";
    eastReference["mapObjectAliases"]["source"]=sourceAlias;
    eastReference["mapObjectAliases"]["controls"]="east-controls";
    const auto aliases=eastReference.at("mapObjectAliases");
    cn::writeJson(doc.path,legacy);
    const auto load=[&](Json& data){ cn::loadSceneMapFiles(project,data); };
    const auto save=[&](cn::Document& document) {
        document.save([&](Json& data){ cn::studio::saveSceneMapAssets(project,data,cn::writeJson,&document.savedData()); });
    };
    cn::Document reordered(doc.path,load);
    reordered.change([&](Json& sceneDraft){
        auto& maps=sceneDraft.at("objects");
        std::swap(maps.at(0),maps.at(1));
        (*cn::findNode(maps.at(0).at("children"),sourceAlias))["x"]=88;
    });
    save(reordered);
    const auto reorderedDisk=cn::readJson(doc.path);
    const auto& reorderedMaps=reorderedDisk.at("objects");
    require(reorderedDisk.at("legacyMapStateOwner")=="west" && reorderedDisk.at("defaultMap")=="east" &&
            reorderedMaps.at(0).at("mapObjectScope")==true && reorderedMaps.at(0).at("mapObjectAliases")==aliases &&
            reorderedMaps.at(1).at("mapObjectScope")==false,
            "Reordering legacy map instances must pin both scopes, aliases and the original save-state owner");
    const auto reloaded=project.readScene("room");
    const auto& maps=reloaded.at("objects");
    const auto& reloadedEast=maps.at(0).at("children");
    const auto& reloadedWest=maps.at(1).at("children");
    require(cn::findNode(reloadedEast,sourceAlias)->at("x")==88 &&
            cn::findNode(reloadedEast,"@map:4:east:switch")->at("on_interaction").front().at("target")==sourceAlias &&
            cn::findNode(reloadedWest,"source")->at("x")==88 &&
            reloaded.at("editorFolders").at("east-controls").at("members").front()==sourceAlias &&
            cn::findNode(cn::readMapFile(project,path).at("object").at("children"),"source")!=nullptr,
            "Saving projected aliases must preserve the shared local object IDs, links and editor folders");
    reordered.change([](Json& sceneDraft){ sceneDraft["name"]="Saved again"; });
    save(reordered);
    require(cn::readJson(doc.path).at("legacyMapStateOwner")=="west",
            "A second save from the same document must keep the original legacy owner");

    cn::Document authoring(doc.path,load);
    constexpr auto replacement="Assets/replacement.map";
    cn::writeJson(project.asset(replacement),cn::studio::newEditableMapAsset("replacement-resource"));
    cn::studio::addMapInstance(project,authoring,"third",replacement);
    authoring.change([&](Json& sceneDraft){ cn::studio::bindMapFile(project,sceneDraft,"west",replacement); });
    require(cn::findNode(authoring.data.at("objects"),"west")->at("mapObjectScope")==false,
            "Replacing an explicitly unscoped map with an already used asset must retain its scope");

    const auto duplicateId=cn::studio::duplicateSceneObjects(project,authoring,{"east"}).front();
    const auto* duplicateMap=cn::findNode(authoring.data.at("objects"),duplicateId);
    const auto duplicateAssetId=duplicateMap->at("mapAssetId");
    const auto duplicateFile=duplicateMap->at("mapFile").get<std::string>();
    require(duplicateAssetId!=resource.at("assetId") && duplicateMap->at("mapObjectScope")==false,
            "Duplicating a map must allocate an independent resource ID with an explicit scope");
    const auto checkPortals=[&](const Json& children,const std::string& sceneId,const std::string& mapId) {
        const auto& self=cn::findNode(children,"@map:4:east:return-copy")->at("on_interaction").front();
        const auto& external=cn::findNode(children,"@map:4:east:exit-copy")->at("on_interaction").front();
        require(self.at("target")==sceneId && self.at("map")==mapId &&
                external.at("target")=="other" && external.at("map")=="east",
                "A copied map must target its new instance while keeping external scene transitions intact");
    };
    checkPortals(duplicateMap->at("children"),"room",duplicateId);
    save(authoring);
    const auto finalScene=cn::readJson(doc.path);
    const auto* savedDuplicate=cn::findNode(finalScene.at("objects"),duplicateId);
    require(savedDuplicate->at("mapAssetId")==duplicateAssetId &&
            cn::readMapFile(project,duplicateFile).at("assetId")==duplicateAssetId &&
            !savedDuplicate->contains(cn::studio::mapFileDraftField) && project.validate().empty(),
            "The independent map must retain its allocated ID when saving and reopening");

    cn::Document pasted(project.scenePath("other"),load);
    auto clipboard=cn::studio::copySceneObjects(authoring,{"east"});
    const auto pastedId=cn::studio::pasteSceneObjects(project,pasted,"scene",std::move(clipboard),"room").front();
    checkPortals(cn::findNode(pasted.data.at("objects"),pastedId)->at("children"),"other",pastedId);
}

SDL_Color sample(SDL_Surface* surface, int x, int y) {
    SDL_Color result{};
    require(SDL_ReadSurfacePixel(surface, x, y, &result.r, &result.g, &result.b, &result.a), SDL_GetError());
    return result;
}

void tileLayerDrawing(const cn::fs::path& directory,SDL_Renderer* renderer,SDL_Surface* canvas) {
    // Two one-pixel tiles, red and green, make it possible to sample the rendered stack.
    const unsigned char atlas[]{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,
        8,2,0,0,0,123,64,232,221,0,0,0,15,73,68,65,84,120,156,99,248,207,192,192,
        240,159,1,0,7,255,1,255,1,127,137,167,0,0,0,0,73,69,78,68,174,66,96,130};
    cn::writeText(directory/"ordered-tiles.png",{reinterpret_cast<const char*>(atlas),sizeof(atlas)});
    cn::writeJson(directory/"ordered-tiles.tsj",{{"columns",2},{"tilecount",2},{"tilewidth",1},{"tileheight",1},
        {"image","ordered-tiles.png"}});
    const auto project=cn::Project::open(directory);
    cn::writeJson(directory/"offset-tile.tsj",{{"columns",1},{"tilecount",1},{"tilewidth",2},{"tileheight",1},
        {"image","ordered-tiles.png"},{"tileoffset",{{"x",0},{"y",-1}}}});
    cn::writeJson(directory/"offset-tile.tmj",{{"width",2},{"height",2},{"tilewidth",1},{"tileheight",1},
        {"tilesets",cn::Json::array({{{"firstgid",1},{"source","offset-tile.tsj"}}})},
        {"layers",cn::Json::array({{{"name","floor"},{"type","tilelayer"},{"width",2},{"height",2},{"data",{0,0,1,0}}}})}});
    const auto offsetMap=cn::loadMap2D(project,{{"asset","offset-tile.tmj"}});
    cn::MapRenderer offsetRenderer;
    offsetRenderer.draw(renderer,offsetMap,{.origin={1,0},.width=1,.height=1,.showImplicitPlayer=false},{0,0},{0,1},false);
    SDL_RenderPresent(renderer);
    require(sample(canvas,0,0).g==255,"Tileset artwork outside its source cell must remain visible after camera culling");
    auto node=cn::studio::newEditableMapAsset("order-test").at("object");
    node["extraTilesets"]=cn::Json::array({{{"firstgid",1},{"source","ordered-tiles.tsj"}}});
    const auto layer=[](const char* id,int order,unsigned gid) {
        auto value=cn::studio::makeTileLayer(id,id,order);
        value["children"].push_back({{"id",std::string(id)+"/tile"},{"type","Tile2D"},{"tile",{{"x",0},{"y",0},{"gid",gid}}}});
        return value;
    };
    node["children"]=cn::Json::array({layer("green",0,2),
        {{"id","room-group"},{"type","Group"},{"children",cn::Json::array({layer("red",-10,1)})}}});
    auto* red=cn::findNode(node.at("children"),"red");
    cn::MapRenderer world;
    const auto paint=[&](bool showPlayer){
        const auto map=cn::loadMap2D(project,node);
        world.draw(renderer,map,{.origin={0,0},.width=160,.height=96,.showImplicitPlayer=showPlayer},{8,12},{0,1},false);
        SDL_RenderPresent(renderer);
        return sample(canvas,8,8);
    };
    require(paint(false).g==255,"A higher order must draw on top even when the lower layer is later in the hierarchy");
    (*red)["tileLayer"]["orderInLayers"]=0;
    require(paint(false).r==255,"Layers of equal order must draw in hierarchy order");
    require(paint(true).r==111,"A zero-order tile layer must draw behind the player");
    (*red)["tileLayer"]["orderInLayers"]=10;
    require(paint(true).r==255,"A positive-order tile layer must draw over the player");

    auto smart=layer("smart",0,1);
    auto& cells=smart.at("children");
    const auto rule=[](const char* right,const char* result,cn::Json frames) {
        return cn::Json{{"neighbors",{"any","any","any","any",right,"any","any","any"}},
                        {"output",result},{"frames",std::move(frames)},{"fps",4}};
    };
    cells.front()["type"]="Object";
    cells.front()["smartTile"]={{"group","walls"},{"rules",cn::Json::array({
        rule("same","animation",{2,1}),rule("empty","fixed",{1}),rule("any","random",{1,2})})}};
    cells.push_back({{"id","neighbor"},{"type","Object"},{"tile",{{"x",1},{"y",0},{"gid",2}}},
                     {"smartTile",{{"group","walls"}}}});
    node["children"]=cn::Json::array({smart});
    auto resolved=cn::loadMap2D(project,node);
    const auto& base=resolved.back.front();
    require(resolved.animatedTiles && base.cells[0]==1 && base.displayedTile(0,0)==2 && base.displayedTile(0,250)==1,
            "The first matching rule uses an ordered animation without overwriting the authored GID");
    world.draw(renderer,resolved,{.origin={0,0},.width=160,.height=96,.showImplicitPlayer=false,.tileTimeMs=0},
               {},{0,1},false);
    SDL_RenderPresent(renderer);
    require(sample(canvas,8,8).g==255,"The shared renderer must draw the selected animation frame");
    const auto hidden=cn::loadMap2D(project,node,{},{"neighbor"});
    require(!hidden.animatedTiles && hidden.back.front().displayedTile(0,0)==1,
            "A hidden neighbor is empty when evaluating rules in Studio");
    auto& neighbor=node["children"][0]["children"][1];
    neighbor["smartTile"]["group"]="water";
    const auto variant=cn::loadMap2D(project,node);
    const auto& random=variant.back.front();
    require(!variant.animatedTiles && random.appearances.contains(0) && random.displayedTile(0,0)==random.displayedTile(0,900),
            "An unmatched neighbor group must fall through to a stable per-cell variant");
    node["children"][0]["children"][0]["smartTile"]["enabled"]=false;
    const auto disabled=cn::loadMap2D(project,node);
    require(disabled.back.front().appearances.empty() && disabled.back.front().displayedTile(0,0)==1,
            "Disabling Smart Tile 2D restores the original texture");
}

void wallReceivers(const cn::fs::path& directory) {
    using cn::Json;
    std::vector<std::uint32_t> wall(32);
    wall[1]=0x80000002u;
    for (int row=2; row<=4; ++row) wall[row*4+1]=1;
    wall[4*4+2]=1;
    wall[2*4+2]=1;
    cn::writeJson(directory/"wall-test.tmj",{
        {"width",4},{"height",8},{"tilewidth",16},{"tileheight",16},
        {"tilesets",Json::array({{{"firstgid",1},{"source","wall-test.tsj"}}})},
        {"layers",Json::array({
            {{"name","floor"},{"type","tilelayer"},{"width",4},{"height",8},{"data",std::vector<int>(32,1)}},
            {{"name","walls"},{"type","tilelayer"},{"width",4},{"height",8},{"data",wall}}
        })}
    });
    cn::writeJson(directory/"wall-test.tsj",{
        {"columns",2},{"tilecount",2},{"tilewidth",16},{"tileheight",16},{"image","atlas.png"},
        {"tiles",Json::array({{{"id",1},{"properties",Json::array({{{"name","receivesWallLight"},{"type","bool"},{"value",false}}})}}})}
    });
    const auto project=cn::Project::open(directory);
    const auto map=cn::loadMap2D(project,{{"asset","wall-test.tmj"}});
    const auto expanded=cn::loadMap2D(project,{{"asset","wall-test.tmj"},{"mapSize",{{"width",6},{"height",9}}}});
    require(expanded.columns==6 && expanded.rows==9 && expanded.back.at(1).cells[4*6+2]==1 &&
        expanded.back.front().cells[8*6+5]==0,"Resizing Tiled content must preserve tile coordinates and clear the new cells");
    bool rejected=false;
    try { cn::loadMap2D(project,{{"asset","wall-test.tmj"},{"mapSize",{{"width",3},{"height",8}}}}); }
    catch (const std::exception&) { rejected=true; }
    require(rejected,"Shrinking must protect authored tile content at the edge");
    const auto receiver=[&](float x,float y) -> const cn::WallLightReceiver* {
        for (const auto& face : map.wallReceivers)
            if (face.surface.x==x && face.surface.y==y) return &face;
        return nullptr;
    };
    const auto* base=receiver(16,64);
    const auto* middle=receiver(16,48);
    const auto* top=receiver(16,32);
    require(base && middle && top && base->floorSample.y==81 &&
            middle->floorSample.y==81 && top->floorSample.y==81,
            "All wall courses must sample the floor at the foot of the facade");
    require(base->farEdge==middle->nearEdge && middle->farEdge==top->nearEdge && top->farEdge>0,
            "Wall projection must fade continuously across tile seams");
    require(!receiver(16,0),"A flipped cutaway tile must stop the wall projection");
    require(receiver(32,32) && receiver(32,32)->floorSample.y==49,
            "An empty cell must separate the facades above and below it");
}

void grid48(const cn::Project& project) {
    using cn::Json;
    cn::writeJson(project.asset("grid-48.tmj"),{
        {"width",8},{"height",8},{"tilewidth",48},{"tileheight",48},{"tilesets",Json::array()},
        {"layers",Json::array({
            {{"name","collision"},{"type","objectgroup"},{"objects",Json::array({
                {{"id",1},{"type","wall"},{"x",144},{"y",96},{"width",48},{"height",48}}
            })}},
            {{"name","spawns"},{"type","objectgroup"},{"objects",Json::array({
                {{"id",2},{"name","start"},{"x",72},{"y",120}}
            })}}
        })}
    });
    cn::writeJson(project.asset("grid-48.map"),{{"width",8},{"height",8},{"tileSize",48},
        {"walls",Json::array({{3,2,1,1}})}});
    for (const auto* asset:{"grid-48.tmj","grid-48.map"}) {
        Json map={{"id","grid"},{"type","Map2D"},{"asset",asset},{"spawnPoints",{{"start",{72,120}}}},
            {"children",Json::array({{{"id","box"},{"type","Object"},{"x",240},{"y",48},
                                       {"width",48},{"height",48},{"collider",true}}})}};
        auto mechanic=cn::studio::makeTopDownMechanic("mechanic",std::move(map),48);
        auto& player=mechanic.at("children")[1];
        player["useMapSpawn"]=true;
        player["sprite"]={{"width",48},{"height",48}};
        player["player"]["footWidth"]=12;
        player["player"]["footHeight"]=10;
        auto scene=Json::array({std::move(mechanic)});
        const auto check=[&] {
            const auto world=cn::loadSceneMap2D(project,scene,*cn::findSceneMap(scene,"grid"));
            const auto box=world.furniture.at("box").footprint;
            require(world.tileWidth==48 && world.tileHeight==48 && world.playerSize.x==48 && world.playerSize.y==48 &&
                    world.spawn.x==72 && world.spawn.y==120 && box.x==240 && box.w==48 && box.h==48,
                    "A 48 px world preserves authored object, player and spawn geometry");
            require(!cn::canWalk(world,cn::playerBody(world,{168,120})) &&
                    !cn::canWalk(world,cn::playerBody(world,{264,72})) &&
                    !cn::clearRoute(world,world.spawn,{216,120},12) &&
                    !cn::findRoute(world,world.spawn,{216,120},12).empty(),
                    "Collision and navigation use the same dimensions on a 48 px grid");
        };
        check();
        scene.front().erase("tileSize");
        check();
    }
}

void stateSpriteAlignment(const cn::Project& project) {
    using cn::Json;
    Json grave={{"id","grave"},{"type","Object"},{"x",200},{"y",300},{"collider",true},
        {"states",Json::array({
            {{"id","broken"},{"sprite",{{"asset","atlas.png"},{"width",160},{"height",180}}}},
            {{"id","repaired"},{"sprite",{{"asset","atlas.png"},{"width",213},{"height",240}}}}
        })}};
    Json map={{"id","map"},{"type","Map2D"},{"asset","grid-48.map"},{"children",Json::array({grave})}};
    const auto broken=cn::loadMap2D(project,map);
    map["children"][0]["state"]="repaired";
    const auto repaired=cn::loadMap2D(project,map);
    const auto before=broken.sprites.front().bounds,after=repaired.sprites.front().bounds;
    require(before.x==200 && before.y==300 && after.x==173.5f && after.y==240 &&
            before.x+before.w/2==after.x+after.w/2 && before.y+before.h==after.y+after.h,
            "Different state artwork shares the original bottom-center");
    require(broken.obstacles.front().w==repaired.obstacles.front().w &&
            broken.obstacles.front().h==repaired.obstacles.front().h,
            "State artwork dimensions do not move or resize its collision body");
    map["children"][0]["width"]=34;
    map["children"][0]["height"]=18;
    const auto explicitBody=cn::loadMap2D(project,map).furniture.at("grave").footprint;
    require(explicitBody.x==200 && explicitBody.y==300 && explicitBody.w==34 && explicitBody.h==18,
            "An authored state object's bounds define its collider independently of sprite dimensions");
    auto& sprite=grave["states"][1]["sprite"];
    sprite["anchorX"]=100;
    sprite["anchorY"]=116;
    sprite["offsetX"]=4;
    sprite["offsetY"]=-2;
    const auto preview=cn::previewObjectState(project,grave,"repaired",48).front().bounds;
    require(preview.x==184 && preview.y==362,"Explicit anchor and offsets use world pixels");
}

void spriteAnchorGeometry(const cn::Project& project) {
    using cn::Json;
    Json object={{"id","panel"},{"type","Object"},{"x",200},{"y",300},{"collider",true},
        {"colliderBounds",{-8,-6,16,8}},{"reach",18},
        {"on_interaction",Json::array({{{"type","set_state"},{"target","panel"},{"state","active"}}})},
        {"sprite",{{"asset","atlas.png"},{"width",64},{"height",96},{"anchorX",20},{"anchorY",72},
                   {"offsetX",2},{"offsetY",-3},{"depthOffset",5}}}};
    Json map={{"id","map"},{"type","Map2D"},{"asset","grid-48.map"},{"children",Json::array({object})}};
    const auto legacy=cn::loadMap2D(project,map);
    auto& authored=map["children"][0];
    authored["sprite"]["anchorAtPosition"]=true;
    auto scene=cn::upgradeSceneAsset({{"schema",1},{"id","anchor-test"},{"objects",Json::array({map})}});
    require(scene.at("schema")==2 && scene.at("objects")[0].at("children")[0].at("components").at("sprite").at("anchorAtPosition")==true,
            "The anchor belongs to the Sprite component in scene v2");
    cn::decodeSceneAsset(scene);
    require(cn::encodeSceneAsset(scene).at("objects")[0].at("children")[0].at("components").at("sprite").at("anchorAtPosition")==true,
            "The anchor survives saving a v2 scene in Studio");
    const auto anchored=cn::loadMap2D(project,scene.at("objects")[0]);
    const auto sameRect=[](SDL_FRect a,SDL_FRect b) { return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h; };
    const auto& original=legacy.sprites.front();
    const auto& sprite=anchored.sprites.front();
    require(sameRect(original.bounds,{202,297,64,96}) && original.depth==398,
            "Legacy sprites keep top-left artwork and artwork-based depth");
    require(sameRect(sprite.bounds,{182,225,64,96}) && sprite.depth==305 &&
            sprite.rotationCenter.x==18 && sprite.rotationCenter.y==75,
            "Anchored sprites use object position for placement, depth and rotation");
    const auto footprint=anchored.furniture.at("panel").footprint;
    require(sameRect(footprint,{192,294,16,8}) && sameRect(footprint,legacy.furniture.at("panel").footprint) &&
            !cn::canWalk(anchored,{199,298,2,2}) && cn::canWalk(anchored,{185,230,2,2}),
            "Moving artwork leaves the collision body at the authored offset");
    const auto& interaction=anchored.authoredInteractionAreas.front();
    require(sameRect(interaction.bounds,footprint) && interaction.reach==18,
            "The interaction overlay uses the same footprint and reach as the action");

    authored["states"]=Json::array({
        {{"id","idle"}},
        {{"id","active"},{"sprite",{{"asset","atlas.png"},{"width",80},{"height",108},{"offsetY",4},{"depthOffset",5}}}}
    });
    authored["state"]="active";
    const auto active=cn::loadMap2D(project,map);
    const auto preview=cn::previewObjectState(project,authored,"active",48).front();
    require(sameRect(active.sprites.front().bounds,{160,196,80,108}) &&
            sameRect(preview.bounds,active.sprites.front().bounds) && preview.depth==305 &&
            sameRect(active.furniture.at("panel").footprint,footprint),
            "State artwork inherits the anchored origin and uses its own default bottom center");
}

void mapGeometryOverlay() {
    std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurface(128,96,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
    require(bool(surface),"The map overlay test requires a surface");
    std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer);
    require(bool(renderer),"The map overlay test requires a renderer");
    SDL_SetRenderDrawColor(renderer.get(),0,0,0,255);
    SDL_RenderClear(renderer.get());

    cn::Map2D map;
    map.obstacles.push_back({18,20,12,10});
    map.conditionalObstacles.push_back({{28,35,12,10},{cn::VariableRef::Scope::Game,"enabled"},true,true});
    map.conditionalObstacles.push_back({{53,35,12,10},{cn::VariableRef::Scope::Game,"disabled"},true,false});
    cn::MapDoor door{};
    door.bounds={38,20,12,10};
    map.doors.push_back(door);
    door.bounds.x=58;
    door.open=true;
    map.doors.push_back(door);
    map.spawns.emplace("return",SDL_FPoint{60,50});
    const cn::MapInteractionArea areas[]{{{50,55,10,8},5.f},{{20,55,10,8},0.f}};
    cn::drawMapGeometry(renderer.get(),map,{{10,10},128,96,2.f},{65,17},areas);
    SDL_RenderPresent(renderer.get());

    const auto pixel=[&](int x,int y) {
        SDL_Color color{};
        require(SDL_ReadSurfacePixel(surface.get(),x,y,&color.r,&color.g,&color.b,&color.a),
                "Could not read the overlay pixel");
        return color;
    };
    require(pixel(16,24).r>160 && pixel(56,24).r>160 && pixel(36,54).r>160 &&
            pixel(96,24).r==0 && pixel(86,54).r==0,
            "Visible outlines follow the camera and show active obstacles and closed doors");
    require(pixel(89,80).r>100 && pixel(20,91).r>150 && pixel(102,16).g>160 && pixel(100,80).b>160,
            "The overlay distinguishes interaction ranges, entry zones, the player footprint and named spawn points");
}

void mechanicComponents(const cn::Project& project) {
    using cn::Json;
    auto mechanic=cn::studio::makeTopDownMechanic("mechanic",{{"id","components-map"},{"type","Map2D"},
        {"tileGrid",{{"width",12},{"height",9},{"tilewidth",16},{"tileheight",16}}}},16);
    auto& player=mechanic.at("children")[1];
    player["movement"]={{"speed",143}};
    player["sprite"]={{"asset","atlas.png"},{"width",30},{"height",32}};
    auto& items=mechanic.at("children")[3];
    items["children"].push_back({{"id","nested-camera"},{"type","Object"},{"camera",{{"width",640},{"height",360}}}});
    mechanic["mainCamera"]="nested-camera";
    const auto* camera=cn::mechanicMainCamera(mechanic,true);
    require(camera && camera->at("id")=="nested-camera" && cn::componentSettings(*camera,"camera").at("width")==640,
            "The main camera may be an object nested in Map Items");
    items["enabled"]=false;
    require(!cn::mechanicMainCamera(mechanic,true) && cn::mechanicMainCamera(mechanic),
            "A camera under an inactive parent remains assigned but does not run");
    const auto world=[&]{
        const auto roots=Json::array({mechanic});
        return cn::loadSceneMap2D(project,roots,*cn::findSceneMap(roots,"components-map"));
    };
    const auto moving=world();
    require(moving.playerObjectId=="mechanic/player" && moving.drawPlayer && moving.playerSpeed==143.f &&
        moving.playerImage==project.asset("atlas.png") && moving.playerSize.x==30.f && moving.sprites.empty(),
        "Player, Sprite and Movement supply the controllable actor without duplicating its sprite");
    player["movement"]["enabled"]=false;
    require(world().playerSpeed==0.f,"Disabling Movement stops the controllable player");
    player.erase("sprite");
    require(!world().drawPlayer,"Removing Sprite removes the player artwork");

    auto followScene=Json::array({mechanic,{{"id","outside"},{"type","Object"},{"x",150},{"y",100}}});
    auto& followChildren=followScene.front().at("children");
    auto& defaultCamera=followChildren[0];
    auto& targetGroup=followChildren[3];
    require(cn::cameraFollowTarget(followScene,defaultCamera)==&followChildren[1],
            "The default camera follows the explicit player");
    targetGroup["children"].push_back({{"id","target"},{"type","Object"},{"x",85},{"y",64}});
    const auto& target=targetGroup.at("children").back();
    defaultCamera["followObject"]["target"]="target";
    require(!cn::cameraFollowTarget(followScene,defaultCamera),"An inactive ancestor disables its follow target");
    targetGroup["enabled"]=true;
    require(cn::cameraFollowTarget(followScene,defaultCamera)==&target &&
            cn::cameraTargetPosition(moving,target).x==85.f &&
            !cn::canFollowObject(followScene,defaultCamera,followScene.back()) &&
            !cn::canFollowObject(followScene,defaultCamera,defaultCamera),
            "A positioned object in the same mechanic can be followed");
    defaultCamera["followObject"]["enabled"]=false;
    require(!cn::cameraFollowTarget(followScene,defaultCamera) && !cn::cameraFollowsLegacyPlayer(defaultCamera),
            "Disabling Follow Object leaves the camera fixed");

    auto legacy=Json::array({{{"id","old"},{"type","TopDownMechanic"},{"tileSize",16},{"children",Json::array({
        {{"id","cam-old"},{"type","Camera"},{"width",640},{"follow",true}},
        {{"id","player-old"},{"type","Player"},{"asset","atlas.png"},{"speed",123},{"orientation","left"}},
        {{"id","items-old"},{"type","MapItems"},{"children",Json::array()}}
    })}}});
    cn::normalizeMechanicObjects(legacy);
    const auto& migrated=legacy.front();
    const auto& members=migrated.at("children");
    require(migrated.at("mainCamera")=="cam-old" && members[0].at("type")=="Object" &&
        members[0].at("camera").at("width")==640 && members[1].at("movement").at("speed")==123 &&
        members[1].at("sprite").at("asset")=="atlas.png" && members[1].at("player").at("orientation")=="left" &&
        members[2].contains("mapItems") && cn::cameraFollowTarget(legacy,members[0])==&members[1],
        "Old mechanic scenes migrate their roles and the legacy player-follow setting");
}
void wallLights(const cn::fs::path& directory, SDL_Renderer* renderer, SDL_Surface* canvas) {
    using cn::Json;
    constexpr int columns = 10, rows = 12, tileWidth = 16, tileHeight = 8, floorRow = 9;
    constexpr int lightX = 52, floorY = floorRow * tileHeight;
    // A white pixel for each tile lets the assertions read the rendered light directly.
    const unsigned char atlas[]{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,2,0,0,0,123,64,232,221,
        0,0,0,11,73,68,65,84,120,156,99,248,15,6,0,20,242,5,251,164,13,124,94,0,0,0,0,73,69,78,68,174,66,96,130};
    cn::writeText(directory/"wall-light.png", {reinterpret_cast<const char*>(atlas), sizeof(atlas)});
    cn::writeJson(directory/"wall-light.tsj", {{"columns",2},{"tilecount",2},{"tilewidth",1},
        {"tileheight",1},{"image","wall-light.png"},
        {"tiles",Json::array({{{"id",1},{"properties",Json::array({
            {{"name","receivesWallLight"},{"type","bool"},{"value",false}}})}}})}});
    const auto project = cn::Project::open(directory);
    cn::MapRenderer world;
    auto frame = [&](cn::Map2D& map, cn::MapLight light) {
        map.lights.assign(1, std::move(light));
        world.draw(renderer, map, {{0,0},160,96}, {}, {0,1});
        SDL_RenderPresent(renderer);
    };
    const auto point = [&](float y, bool shadows = false) {
        return cn::readMapLight({{"id","lamp"},{"x",lightX},{"y",y},{"radius",80},
            {"softness",4},{"color","#FF0000"},{"castsShadows",shadows}});
    };
    for (const int height : {1, 2, 3, 5}) for (const int caps : {0, 1, 2, 3}) {
        const int facadeTop = floorRow - height;
        const int wallTop = facadeTop - caps;
        std::vector<std::uint32_t> wall(columns * rows);
        for (int row = wallTop; row < floorRow; ++row)
            std::fill_n(wall.begin() + row * columns, columns, row < facadeTop ? 0x80000002u : 1u);
        cn::writeJson(directory/"wall-light.tmj", {{"width",columns},{"height",rows},
            {"tilewidth",tileWidth},{"tileheight",tileHeight},
            {"tilesets",Json::array({{{"firstgid",1},{"source","wall-light.tsj"}}})},
            {"layers",Json::array({
                {{"name","floor"},{"type","tilelayer"},{"width",columns},{"height",rows},
                 {"data",std::vector<int>(columns * rows,1)}},
                {{"name","walls"},{"type","tilelayer"},{"width",columns},{"height",rows},{"data",wall}},
                {{"name","collision"},{"type","objectgroup"},{"objects",Json::array({
                    {{"id",1},{"type","wall"},{"x",0},{"y",wallTop*tileHeight},
                     {"width",columns*tileWidth},{"height",(height+caps)*tileHeight}}})}}
            })}});
        auto map = cn::loadMap2D(project, {{"asset","wall-light.tmj"},{"ambient","#191919"}});
        map.drawPlayer = false;
        const int behindWall = wallTop * tileHeight - 4;
        frame(map, point(floorY - 1));
        const auto low = sample(canvas, lightX, floorY + 4).r;
        require(low > 170 && sample(canvas, lightX, floorY - 2).r > 110,
                "A mounted lamp must illuminate the floor and the facade from its foot");
        require(sample(canvas, lightX, behindWall).r == 25,
                "A wall-mounted lamp must stay on the room side even with shadows disabled");
        frame(map, point(facadeTop * tileHeight + 1));
        const auto high = sample(canvas, lightX, floorY + 4).r;
        require(high > 55 && high + 28 < low,
                "Raising a lamp within the same facade must reduce its floor brightness");
        frame(map, point(behindWall, true));
        require(sample(canvas, lightX, behindWall).r > 170 && sample(canvas, lightX, floorY - 2).r == 25 &&
                sample(canvas, lightX, floorY + 4).r == 25,
                "The room behind a wall must be lit independently of the visible facade");
        for (int row = wallTop; row < facadeTop; ++row) {
            const auto y = row * tileHeight + 4;
            const auto window = cn::readObjectLight({{"id","window"},{"x",lightX},{"y",y-1},
                {"lightSource",{{"offsetY",1},{"shape","window"},{"radius",80},{"castsShadows",false}}}});
            frame(map, window);
            require(sample(canvas, lightX, floorY + 4).r == 25 && sample(canvas, lightX, behindWall).r == 25,
                    "A window emitter anchored in any cutaway course must be dark despite its beam offset");
        }
        const auto object=Json{{"id","wall-object"},{"type","Object"},{"x",0},{"y",wallTop*tileHeight},
            {"wall",{{"columns",columns},{"faceRows",height},{"capRows",caps}}}};
        auto mapAsset=cn::readJson(directory/"wall-light.tmj");
        mapAsset.at("layers").at(1).at("data")=std::vector<int>(columns*rows,0);
        mapAsset.at("layers").erase(2);
        cn::writeJson(directory/"component-wall.tmj",mapAsset);
        auto component=cn::loadMap2D(project,{{"asset","component-wall.tmj"},{"ambient","#191919"},{"children",Json::array({object})}});
        component.drawPlayer=false;
        frame(component,point(floorY-1));
        require(sample(canvas,lightX,floorY+4).r==low &&
                cn::wallFace(component,lightX/tileWidth,floorRow-1)==true,
                "The Wall component must project the same floor light as an imported facade");
        if (caps) {
            frame(component,point(wallTop*tileHeight+3));
            require(sample(canvas,lightX,floorY+4).r==25 && cn::wallFace(component,lightX/tileWidth,wallTop)==false,
                    "Wall caps must extinguish emitters and reject wall fixtures");
        }
        if (height == 2 && caps == 1) {
            auto lamp = point(floorY - 1);
            lamp.translate({0.f,-float(tileHeight)});
            frame(map, lamp);
            require(sample(canvas, lightX, floorY + 4).r + 25 < low,
                    "Moving a mounted light in a preview must update its projection");
            map.back.front().cells[floorRow * columns + lightX / tileWidth] = 0;
            frame(map, point(floorY - 1));
            require(sample(canvas, lightX, floorY + tileHeight + 2).r == 25,
                    "A lamp must not jump over a missing floor tile to a more distant room");
        }
    }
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

    auto spriteScene=node;
    auto& sprite=spriteScene["children"][0];
    sprite["type"]="Object";
    sprite["sprite"]={{"asset",sprite.at("asset")},{"orientation",sprite.at("orientation")}};
    sprite.erase("asset");
    sprite.erase("orientation");
    sprite["collider"]=true;
    sprite["lightSource"]={{"offsetX",8},{"offsetY",-12},{"radius",40},{"intensity",.7}};
    const auto withSprite=cn::loadMap2D(project,spriteScene);
    require(withSprite.sprites.front().bounds.y==36 && !cn::canWalk(withSprite,{70,69,5,5}),
            "Converting furniture to Sprite must preserve the art offset and the rotated collider");
    require(withSprite.lights.size()==1 && withSprite.lights.front().id=="chair" &&
            withSprite.lights.front().emitter.center.x==72 && withSprite.lights.front().emitter.center.y==36,
            "A Sprite light must use local offsets and the owning object ID");
    auto safeLightTest=spriteScene;
    safeLightTest["children"][0]["lightSource"].update(Json{
        {"combatSafe",true},{"safeWidth",20},{"safeHeight",8},{"safeOffsetX",30},
        {"enabledWhen",{{"scope","game"},{"name","restored"}}}
    });
    auto safeWorld=cn::loadMap2D(project,safeLightTest);
    cn::applyLightConditions(safeWorld,{{"restored",false}},Json::object());
    require(!cn::combatSafeAt(safeWorld,{102,36}),"A dark restoration area must provide no protection");
    cn::applyLightConditions(safeWorld,{{"restored",true}},Json::object());
    require(cn::combatSafeAt(safeWorld,{102,36}) && !cn::combatSafeAt(safeWorld,{72,36}) &&
            safeWorld.lights.front().emitter.center.x==72,
            "A restored area must use its own bounds and leave the emitter position intact");
    const auto withoutSprite=cn::loadMap2D(project,spriteScene,"chair");
    require(withoutSprite.lights.empty() && withoutSprite.sprites.empty() && cn::canWalk(withoutSprite,{70,69,5,5}),
            "The drag backdrop must omit the Sprite, light and collision together");
    const auto spritePath=directory/"sprite-test.scene";
    cn::writeJson(spritePath,spriteScene);
    cn::Document doc(spritePath);
    doc.change([](Json& scene){ cn::studio::setObjectPosition(scene["children"][0],80.,48.); });
    const auto movedSprite=cn::loadMap2D(project,doc.data);
    require(movedSprite.sprites.front().bounds.x==80 && movedSprite.lights.front().emitter.center.x==88 &&
            cn::canWalk(movedSprite,{70,69,5,5}) && !cn::canWalk(movedSprite,{86,69,5,5}),
            "A move must update the Sprite position, light and collider consistently");
    require(doc.undo() && doc.data==spriteScene && doc.redo(),"Sprite moves must support undo and redo");
    doc.save();
    const auto savedSprite=cn::loadMap2D(project,cn::readJson(spritePath));
    require(savedSprite.lights.front().emitter.center.x==88 && !cn::canWalk(savedSprite,{86,69,5,5}),
            "Player's disk loader must reconstruct the same light and collision as Studio");
    sprite["health"]={{"max",2}};
    require(cn::canWalk(cn::loadMap2D(project,spriteScene),{70,69,5,5}),
            "A live actor's collision is owned by CombatWorld, not left at its authored spawn point");
    sprite["health"]["enabled"]=false;
    require(!cn::canWalk(cn::loadMap2D(project,spriteScene),{70,69,5,5}),
            "A disabled Health component must preserve static furniture collision");
    sprite.erase("health");
    sprite["collider"]=false;
    const auto noCollider=cn::loadMap2D(project,spriteScene);
    require(cn::canWalk(noCollider,{70,69,5,5}) && noCollider.lights.size()==1,
            "Removing collision must preserve other Object components");
    const auto movingWithSnap=cn::studio::movingObject(withSprite,sprite);
    require(cn::studio::snapsToGrid(sprite) && movingWithSnap.snap==cn::studio::MoveObject::Snap::TileOrigin,
            "An Object with Sprite must snap to tiles by default");
    const auto tile=cn::studio::movePosition(withoutSprite,movingWithSnap,81.25,49.5);
    require(tile.problem.empty() && tile.position.x==80 && tile.position.y==48,"Snap uses the tile grid");
    sprite["snapToGrid"]=false;
    const auto free=cn::studio::movePosition(withoutSprite,cn::studio::movingObject(withSprite,sprite),81.25,49.5);
    require(free.problem.empty() && free.position.x==81.25f && free.position.y==49.5f,
            "Disabled snap preserves subpixel Sprite coordinates");
    sprite.erase("sprite");
    const auto plainObject=cn::loadMap2D(project,spriteScene);
    require(plainObject.sprites.empty() && plainObject.lights.size()==1 &&
            plainObject.lights.front().emitter.center.x==72,
            "An Object without a Sprite can still emit light");
    sprite.erase("snapToGrid");
    sprite["x"]=64.375;
    sprite["y"]=48.75;
    sprite["lightSource"]["shadow_origin_y"]=-5.5;
    const auto lightMap=cn::loadMap2D(project,spriteScene);
    const auto& source=lightMap.lights.front().emitter;
    require(!cn::studio::snapsToGrid(sprite) && source.center.x==72.375f &&
            source.center.y==36.75f && source.shadowOrigin.y==43.25f,
            "A Light Source keeps fractional world placement and its local shadow origin");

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
    auto open=clear;
    open.back.front().cells[12]=0;
    require(cn::studio::nearestFurniturePosition(open,Kind::Ceiling,{1,1},{64,16},true)->y==16,
            "Ceiling overlays may cover an empty cell");
    const auto typed=Json{{"type","Object"},{"id","typed"},{"x",96},{"y",48},{"collider",true},
                          {"sprite",{{"asset","front.png"},{"placement","ceiling-overlay"}}}};
    node["children"].push_back(typed);
    const auto typedMap=cn::loadMap2D(project,node);
    const auto& overlay=typedMap.sprites.back();
    require(overlay.cover && overlay.plane==Plane::Ceiling && overlay.coveredOpacity==.5f &&
            cn::canWalk(typedMap,{100,51,4,4}),"Ceiling sprites must cover the actor without blocking walking");
    auto& role=node["children"].back()["sprite"]["placement"];
    role="floor-decor";
    const auto decor=cn::loadMap2D(project,node);
    require(cn::canWalk(decor,{100,51,4,4}) && decor.sprites.back().plane==Plane::Surface,
            "Typed Floor Decor must ignore a pre-existing collider and draw below actors");
    role="wall-decor";
    const auto wallDecor=cn::loadMap2D(project,node);
    require(wallDecor.furniture.at("typed").surface=="wall" && cn::canWalk(wallDecor,{100,51,4,4}),
            "Typed Wall Decor must use a wall anchor and remain walkable");
    role="furniture";
    node["children"].back()["collider"]=false;
    require(!cn::canWalk(cn::loadMap2D(project,node),{100,51,4,4}),
            "Typed Furniture must block walking even if the old collider flag was off");

    auto legacy=cn::readJson(directory/"rug.furniture");
    legacy["footprint"]={0.875,0.75};
    const auto legacySize=cn::furnitureCells(legacy,"front");
    require(legacySize.x==.875f && legacySize.y==.75f,"Imported assets retain fractional cell dimensions");
}
}

void streamedTiles(const cn::fs::path& directory) {
    cn::fs::create_directories(directory);
    cn::writeJson(directory/"project.cnproj",{{"schema",1},{"name","Streamed tiles"},
        {"startup",{{"scene","map"}}},{"scenes",{{"map","map.scene"}}}});
    const auto project=cn::Project::open(directory/"project.cnproj");
    cn::writeJson(directory/"plain.map",{{"width",448},{"height",16},{"tileSize",48},{"walls",cn::Json::array()}});
    std::vector<std::uint32_t> cells(256,0);
    cells.front()=1;
    cn::writeJson(directory/"chunk.json",cells);
    auto chunks=cn::Json::array();
    for (int x=0;x<27;++x) chunks.push_back({{"x",x},{"y",0},{"asset","chunk.json"}});
    const auto map=cn::loadMap2D(project,{{"id","map"},{"type","Map2D"},{"asset","plain.map"},
        {"chunkLayers",cn::Json::array({{{"name","decoration"},{"chunkSize",16},{"chunks",chunks}}})}});
    const auto& layer=map.back.front();
    require(layer.streamed && layer.cells.empty() && layer.streamed->cache.empty(),
            "Streamed cells must not be loaded with the map");
    for (int chunk=0;chunk<27;++chunk)
        require(layer.displayedTile(std::size_t(chunk)*16,0)==1,"Streamed chunk must preserve GIDs");
    require(layer.displayedTile(433,0)==0 && layer.streamed->cache.size()==24 &&
            layer.streamed->cache.front().cell==std::pair{26,0},"Chunk cache must be bounded and ignore missing chunks");
    require(layer.displayedTile(0,0)==1 && layer.streamed->cache.front().cell==std::pair{0,0},
            "Previously evicted tile chunk must reload");
}

int main(int argc, char** argv) {
    try {
        sharedMapInstances(cn::fs::path(argv[2])/"MapInstances");
        sharedMapInOneScene(cn::fs::path(argv[2])/"MapInstancesInOneScene");
        streamedTiles(cn::fs::path(argv[2])/"StreamedTiles");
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
        auto& lamp=map.lights.front();
        lamp.enabledWhen=cn::VariableRef{cn::VariableRef::Scope::Game,"power"};
        cn::studio::applyPlacementVariables(map,{{"power",true}},cn::Json::object());
        require(!lamp.active() && !lamp.enabled,"A matching condition must not override a disabled light");
        lamp.enabled=true;
        cn::studio::applyPlacementVariables(map,{{"power",false}},cn::Json::object());
        require(!lamp.active() && lamp.enabled,"A failed condition must not change the enabled setting");
        cn::applyLightConditions(map,{{"power",true}},cn::Json::object());
        require(lamp.active(),"A condition becoming true must reactivate an enabled light");
        lamp.enabled=false;
        map.lights.push_back(cn::readMapLight({{"id","spot"},{"shape","spot"},{"angle",0},{"x",36},{"y",48},
            {"radius",105},{"edge_softness",0},{"castsShadows",false}}));
        frame();
        const auto hardBeam=sample(surface.get(),120,48).r;
        map.lights.back().emitter.edgeSoftness=100;
        frame();
        const auto softBeam=sample(surface.get(),120,48).r;
        require(hardBeam>softBeam+40 && softBeam>map.ambient.r,
                "A spotlight must use its authored falloff independently of the default flashlight");
        map.lights.pop_back();
        map.drawPlayer=false;
        map.wallReceivers.push_back({{32,20,16,16},{32,130,16,1},cn::WallSide::South,.7f,.5f});
        frame();
        const auto unlitWall=sample(surface.get(),40,28);
        require(unlitWall.r==map.ambient.r,"A wall must receive ambient light only once");
        map.lights.push_back(cn::readMapLight({{"id","offscreen"},{"x",40},{"y",134},{"radius",12},
            {"color","#FF0000"},{"intensity",1.f},{"softness",0}}));
        frame();
        require(sample(surface.get(),40,28).r>unlitWall.r+20 && sample(surface.get(),50,28).r==map.ambient.r,
                "A visible facade must sample direct light even if its foot is below the view");
        map.lights.pop_back();
        map.wallReceivers.clear();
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
        tileLayerDrawing(argv[2],renderer.get(),surface.get());
        wallReceivers(argv[2]);
        grid48(cn::Project::open(argv[2]));
        stateSpriteAlignment(cn::Project::open(argv[2]));
        spriteAnchorGeometry(cn::Project::open(argv[2]));
        mapGeometryOverlay();
        mechanicComponents(cn::Project::open(argv[2]));
        wallLights(argv[2], renderer.get(), surface.get());
        const unsigned char png[]={
            137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,
            0,0,0,13,73,68,65,84,120,156,99,248,207,192,240,31,0,5,0,1,255,137,153,61,29,0,0,0,0,73,69,78,
            68,174,66,96,130};
        const auto overlayArt=cn::fs::path(argv[2])/"test-overlay.png";
        cn::writeText(overlayArt,{reinterpret_cast<const char*>(png),sizeof(png)});
        cn::Map2D ceiling;
        ceiling.columns=10;
        ceiling.rows=6;
        ceiling.floor={0,0,0,255};
        ceiling.sprites.push_back({{48,32,32,32},overlayArt,0,{},false,"beam",0,cn::MapSprite::Plane::Ceiling,
                                   SDL_FRect{48,32,32,32},.5f});
        ceiling.sprites.push_back({{96,32,16,16},overlayArt,0,{},false,"uncovered",0,cn::MapSprite::Plane::Ceiling});
        world.draw(renderer.get(),ceiling,{{0,0},160,96},{12,84},{1,0},false);
        SDL_RenderPresent(renderer.get());
        const auto opaque=sample(surface.get(),52,38);
        world.draw(renderer.get(),ceiling,{{0,0},160,96},{64,48},{1,0},false);
        SDL_RenderPresent(renderer.get());
        const auto faded=sample(surface.get(),52,38);
        require(opaque.r==255 && faded.r>100 && faded.r<150 && sample(surface.get(),99,36).r==255,
                "Ceiling overlays must fade under the player without changing shared textures");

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
