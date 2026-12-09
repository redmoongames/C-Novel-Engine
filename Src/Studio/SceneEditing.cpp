#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Core/SmartTile.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/MapPlacement.hpp"

namespace cn::studio {
namespace {
template<class Nodes,class Action>
void visitMapNodes(Nodes& nodes,const Action& action) {
    for (auto& node:nodes) {
        if (sceneObjectType(node)=="Map2D") action(node);
        if (node.contains("children")) visitMapNodes(node.at("children"),action);
    }
}

Json& tileChanges(Json& node) {
    return node.contains(mapAssetDraftField)?node.at(mapAssetDraftField):node;
}

bool isOwnedMapAsset(const Json& asset,const Json& node) {
    return asset.value("format",std::string{})==editableMapFormat && asset.value("editorOwner",std::string{})==node.at("id");
}

bool hasPaintedTiles(const Json& node) {
    const auto children=node.find("children");
    return children!=node.end() && std::ranges::any_of(*children,[](const Json& child){
        return isTileObject(child);
    });
}
}

void transferTileMapSource(Json& from,Json& to) {
    for (const auto* key:{"asset","roomLayout","tileEdits","extraTilesets","wallCells",mapAssetDraftField}) {
        const auto value=from.find(key);
        if (value==from.end()) continue;
        to[key]=std::move(*value);
        from.erase(value);
    }
}

void normalizeMapSource(Json& map) {
    auto& previous=mapTileSource(map);
    if (&previous==&map) return;
    transferTileMapSource(previous,map);
    previous["type"]="Group";
}

Json newEditableMapAsset(const std::string& owner) {
    constexpr int width=32,height=24,size=16;
    auto layers=Json::array();
    layers.push_back(makeTileLayer(owner+"/floor","floor",-30));
    layers.push_back(makeTileLayer(owner+"/walls","walls",-20,true));
    layers.push_back(makeTileLayer(owner+"/decor","decor",-10));
    layers.push_back(makeTileLayer(owner+"/overhead","overhead",10));
    Json node={{"id",owner},{"name","Map2D"},{"type","Map2D"},
               {"tileGrid",{{"width",width},{"height",height},{"tilewidth",size},{"tileheight",size}}},{"children",std::move(layers)}};
    return mapFileData(node,Json::object());
}

Json makeTileLayer(const std::string& id,const std::string& name,int order,bool collision) {
    return {{"id",id},{"name",name},{"type","Object"},
            {"tileLayer",{{"orderInLayers",order},{"collision",collision},{"role",name=="floor"?"floor":""}}},
            {"children",Json::array()}};
}

Json mapFileData(const Json& node,const Json& scene) {
    auto content=node;
    normalizeMapSource(content);
    if (content.contains("children")) normalizeTileObjects(content.at("children"));
    content.erase("mapFile");
    content.erase("storageAsset");
    mapTileSource(content).erase(mapAssetDraftField);
    Json file={{"format",editableMapFormat},{"schema",2},{"object",std::move(content)}};
    if (scene.contains("editorFolders"))
        for (const auto& [key,folder]:scene.at("editorFolders").items())
            if (folder.at("owner")==node.at("id")) file["editorFolders"][key]=folder;
    return file;
}

std::string nextMapFile(const Project& project,const Json& scene) {
    for (unsigned suffix=0;;++suffix) {
        const auto candidate="Assets/Map/Map2D"+(suffix?"-"+std::to_string(suffix):std::string{})+".map";
        if (!fs::exists(fs::symlink_status(project.asset(candidate))) &&
            std::ranges::none_of(scene.at("objects"),[&](const auto& node){ return node.value("mapFile","")==candidate; })) return candidate;
    }
}

void replaceMapFile(const Project& project,Document& document,const std::string& id,const std::string& path) {
    if (path.empty() || !containsPath(project.asset("Assets"),project.asset(path)))
        throw std::runtime_error("Выберите файл Map 2D внутри Assets");
    document.change([&](Json& data) {
        auto& root=data.at("objects");
        auto* map=findNode(root,id);
        if (!map || map->value("mapFile","")==path) return;
        if (std::ranges::any_of(root,[&](const auto& node){ return node.value("mapFile","")==path; }))
            throw std::runtime_error("Эта карта уже добавлена в сцену");
        Json selected={{"objects",Json::array({{{"id",id},{"type","Map2D"},{"mapFile",path}}})}};
        loadSceneMapFiles(project,selected);
        auto replacement=std::move(selected.at("objects").front());
        std::set<std::string> ids;
        const auto collect=[&](auto& self,const Json& items)->void {
            for (const auto& item:items) {
                if (!ids.insert(item.at("id").get<std::string>()).second)
                    throw std::runtime_error("Объекты выбранной карты уже существуют в этой сцене");
                if (item.contains("children")) self(self,item.at("children"));
            }
        };
        loadMap2D(project,replacement);
        *map=std::move(replacement);
        collect(collect,root);
        if (data.contains("editorFolders")) {
            auto& folders=data.at("editorFolders");
            for (auto it=folders.begin();it!=folders.end();) {
                if (it->at("owner")==id) it=folders.erase(it);
                else ++it;
            }
        }
        if (selected.contains("editorFolders"))
            for (const auto& [key,folder]:selected.at("editorFolders").items()) data["editorFolders"][key]=folder;
    });
}

void loadMapAssetDraft(const Project& project,Json& node) {
    auto& tileMap=mapTileSource(node);
    const auto asset=tileMap.value("asset",std::string{});
    if (tileMap.contains("roomLayout") || fs::path(asset).extension()!=".map") return;
    try {
        const auto file=project.asset(asset);
        if (!fs::is_regular_file(file)) return;
        const auto source=readJson(file);
        if (isOwnedMapAsset(source,node)) tileMap[mapAssetDraftField]=source.value("tileContent",Json::object());
    } catch (const std::exception&) {}
}

void loadMapAssetDrafts(const Project& project,Json& scene) {
    loadSceneMapFiles(project,scene,true);
    visitMapNodes(scene.at("objects"),[&](Json& node){ loadMapAssetDraft(project,node); });
}

bool needsMapAssetSave(const Project& project,const Json& node,const Json* scene) {
    if (node.contains("mapFile")) {
        try {
            auto stored=readMapFile(project,node.at("mapFile"));
            const auto prior=stored.at("object").at("id");
            stored["object"]["id"]=node.at("id");
            if (stored.contains("editorFolders")) for (auto& folder:stored.at("editorFolders")) {
                if (folder.at("owner")==prior) folder["owner"]=node.at("id");
                if (folder.at("parent")==prior) folder["parent"]=node.at("id");
            }
            const auto current=mapFileData(node,scene?*scene:Json::object());
            return stored.at("object")!=current.at("object") ||
                (scene && stored.value("editorFolders",Json::object())!=current.value("editorFolders",Json::object()));
        } catch (const std::exception&) {
            return node.contains("tileGrid") || mapTileSource(node).contains("asset");
        }
    }
    const auto& tileMap=mapTileSource(node);
    const auto draft=tileMap.find(mapAssetDraftField);
    if (draft==tileMap.end()) return false;
    const auto file=project.asset(tileMap.at("asset"));
    if (!fs::is_regular_file(file)) return true;
    const auto source=readJson(file);
    const auto saved=source.find("tileContent");
    return saved==source.end()||*saved!=*draft;
}

bool hasUnsavedMapAssets(const Project& project,const Json& scene) {
    bool pending=false;
    visitMapNodes(scene.at("objects"),[&](const Json& node){ pending=pending||needsMapAssetSave(project,node,&scene); });
    return pending;
}

void saveMapAsset(const Project& project,const Json& node) {
    const auto& tileMap=mapTileSource(node);
    const auto draft=tileMap.find(mapAssetDraftField);
    if (draft==tileMap.end()) return;
    const auto file=project.asset(tileMap.at("asset"));
    auto source=readJson(file);
    if (!isOwnedMapAsset(source,node)) throw std::runtime_error("Файл карты изменён или принадлежит другому объекту");
    if (source.contains("tileContent")&&source.at("tileContent")==*draft) return;
    source["tileContent"]=*draft;
    writeJson(file,source);
}

void saveSceneMapAssets(const Project& project,Json& scene) {
    std::set<std::string> storedMaps,folderOwners;
    visitMapNodes(scene.at("objects"),[&](const Json& node){
        if (!node.contains("mapFile")) return;
        const auto asset=node.at("mapFile").get<std::string>();
        if (!storedMaps.insert(asset).second) throw std::runtime_error("Несколько объектов используют один файл Map 2D");
        if (!containsPath(project.asset("Assets"),project.asset(asset))) throw std::runtime_error("Файл Map 2D должен находиться в Assets");
    });
    visitMapNodes(scene.at("objects"),[&](Json& node){
        saveMapAsset(project,node);
        mapTileSource(node).erase(mapAssetDraftField);
        if (!node.contains("mapFile")) return;
        const auto asset=node.at("mapFile").get<std::string>();
        if (node.contains("tileGrid") || mapTileSource(node).contains("asset")) {
            const auto path=project.asset(asset);
            const auto content=mapFileData(node,scene);
            if (!fs::is_regular_file(path) || readJson(path)!=content) writeJson(path,content);
        }
        folderOwners.insert(node.at("id").get<std::string>());
        node={{"id",node.at("id")},{"name",node.value("name","Map 2D")},{"type","Map2D"},{"mapFile",asset}};
    });
    if (scene.contains("editorFolders")) {
        auto& folders=scene.at("editorFolders");
        for (auto it=folders.begin();it!=folders.end();) {
            if (folderOwners.contains(it->at("owner").get<std::string>())) it=folders.erase(it);
            else ++it;
        }
        if (folders.empty()) scene.erase("editorFolders");
    }
}

void validateObjectAudio(const Project& project, const Json& node, const Json& scene) {
    const auto game=cn::variableDefaults(project.data),local=cn::variableDefaults(scene);
    if (const auto audio=cn::readAudioSource(node)) {
        if (!audio->asset.empty() && !fs::is_regular_file(project.asset(audio->asset)))
            throw std::runtime_error("Файл Audio Source не найден в проекте");
        if (audio->enabledWhen && !cn::variable(*audio->enabledWhen,game,local).is_boolean())
            throw std::runtime_error("Условие Audio Source должно ссылаться на логическую переменную");
    }
    cn::readInteraction(project,node,game,local);
}

void setObjectComponent(const Project& project, Document& document, const std::string& idName, const std::string& key, const Json& value) {
    if (project.locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    if (key!="sprite" && key!="collider" && key!="audioSource" && key!="lightSource" && key!="wall" && key!="on_interaction" &&
        key!="itemPickup" && key!="tileLayer" && key!="smartTile" && !isCombatComponent(key))
        throw std::runtime_error("Неизвестный компонент Object: "+key);
    document.change([&](Json& data) {
        auto* node=cn::findNode(data.at("objects"),idName);
        if (key=="smartTile") {
            if (!node || !isTileObject(*node)) throw std::runtime_error("Smart Tile 2D требует компонент Tile 2D");
            if (value.is_null()) node->erase(key);
            else {
                readSmartTile(value);
                (*node)[key]=value;
            }
            return;
        }
        if (!node || node->at("type")!="Object") throw std::runtime_error("Выберите Object на карте");
        if (isTileObject(*node)) throw std::runtime_error("Выберите объект без компонента Tile 2D");
        if (key=="tileLayer") {
            if (value.is_null()) {
                if (hasPaintedTiles(*node)) throw std::runtime_error("Сначала удалите тайлы с этого слоя");
            } else {
                tileLayerOrder(value);
                const auto* owner=sceneOwner(data.at("objects"),idName);
                if (!owner || sceneObjectType(*owner)!="Map2D") throw std::runtime_error("Tile Map 2D требует Object внутри Map 2D");
                auto& map=*findNode(data.at("objects"),owner->at("id").get_ref<const std::string&>());
                normalizeMapSource(map);
                if (!map.contains("mapFile")) map["mapFile"]=nextMapFile(project,data);
            }
        }
        if ((key=="lightSource" || key=="audioSource") && value.is_null() && node->contains(key)) {
            const auto usedBy=[&](const auto& visit,const Json& nodes) -> bool {
                for (const auto& entry : nodes) {
                    for (const auto* field : {"on_interaction","on_enter"})
                        for (const auto& action : entry.value(field,Json::array())) {
                            const auto type=action.value("type",std::string{});
                            const bool matches=key=="lightSource"?type=="toggle_light":
                                type=="play_audio" || type=="stop_audio" || type=="set_audio_enabled";
                            if (matches && action.value("target",entry.value("id",std::string{}))==idName) return true;
                        }
                    if (key=="lightSource" && entry.value("action",std::string{})=="toggle_light "+idName) return true;
                    if (entry.contains("children") && visit(visit,entry.at("children"))) return true;
                }
                return false;
            };
            if (usedBy(usedBy,data.at("objects")))
                throw std::runtime_error("Сначала удалите действия, которые используют этот компонент");
        }
        const bool firstSprite=key=="sprite" && !value.is_null() && !node->contains(key);
        if (value.is_null()) node->erase(key);
        else (*node)[key]=value;
        if (firstSprite && cn::studio::snapsToGrid(*node)) {
            if (const auto* map=cn::sceneOwner(data.at("objects"),idName); map && map->at("type")=="Map2D") {
                const auto grid=cn::loadMap2D(project,*map);
                const auto at=cn::studio::snapToGrid(grid,*node,node->at("x"),node->at("y"));
                cn::studio::setObjectPosition(*node,at.x,at.y);
            }
        }
        if (key=="wall" && !value.is_null()) {
            const auto* owner=sceneOwner(data.at("objects"),idName);
            if (!owner || owner->at("type")!="Map2D") throw std::runtime_error("Wall требует Map 2D");
            const auto map=loadMap2D(project,*owner,idName);
            const auto aligned=snapToGrid(map,*node,node->at("x"),node->at("y"));
            setObjectPosition(*node,aligned.x,aligned.y);
            (*node)["snapToGrid"]=true;
            loadMap2D(project,*owner);
        }
        if (key=="collider" && !value.is_null() && !value.is_boolean()) throw std::runtime_error("Collider 2D: ожидалось логическое значение");
        if (key=="sprite" && !value.is_null()) {
            cn::spritePlacement(value);
            const auto file=value.value("asset",std::string{});
            if (!file.empty()) {
                const auto asset=project.asset(file);
                const auto ext=asset.extension();
                if ((ext!=".png" && ext!=".PNG" && ext!=".furniture") || !fs::is_regular_file(asset))
                    throw std::runtime_error("Выберите PNG или .furniture внутри проекта");
            }
        }
        if (key=="lightSource" && !value.is_null()) cn::readObjectLight(*node);
        if (node->contains("itemPickup") && (key=="itemPickup" || key=="collider"))
            readItemPickup(*node,readItemCatalog(project));
        validateCombatComponents(project,*node);
        validateObjectAudio(project,*node,data);
    });
}

Json prefabFromObject(const Json& object) {
    if (object.value("type","")!="Object" || (object.contains("children") && !object.at("children").empty()))
        throw std::runtime_error("Для шаблона выберите один Object без дочерних объектов");
    auto attributes=object;
    for (const auto* key : {"id","x","y","editorName","prefab","children"}) attributes.erase(key);
    for (const auto* field : {"on_interaction","on_enter"})
        for (auto& action : attributes.value(field,Json::array()))
            if (!action.value("target",std::string{}).empty() && action.value("type","")!="load_scene")
                throw std::runtime_error("Уберите из шаблона действия со ссылками на конкретные объекты сцены");
    return {{"schema",1},{"object",std::move(attributes)}};
}

Json objectPrefab(const Project& project,const std::string& asset) {
    const auto file=project.asset(asset);
    if (file.extension()!=".prefab" || !fs::is_regular_file(file))
        throw std::runtime_error("Выберите .prefab внутри проекта");
    const auto definition=readJson(file);
    if (definition.value("schema",0)!=1) throw std::runtime_error("Неподдерживаемая версия Prefab");
    auto attributes=prefabFromObject(definition.at("object")).at("object");
    validateCombatComponents(project,attributes);
    if (attributes.contains("wall")) readWallComponent(attributes);
    for (const auto& value : {attributes,attributes.value("sprite",Json::object()),attributes.value("audioSource",Json::object())})
        for (const char* key : {"asset","overlayAsset","openAsset"}) {
            const auto path=value.value(key,std::string{});
            if (!path.empty() && !fs::is_regular_file(project.asset(path)))
                throw std::runtime_error("В Prefab отсутствует ассет: "+path);
        }
    return attributes;
}

namespace {
void applyPrefabChanges(Json& local,const Json& baseline,const Json& next) {
    if (local==baseline) { local=next; return; }
    if (!local.is_object() || !baseline.is_object() || !next.is_object()) return;
    for (const auto& [key,old] : baseline.items()) {
        auto field=local.find(key);
        if (field==local.end()) continue;
        const auto change=next.find(key);
        if (change!=next.end()) applyPrefabChanges(*field,old,*change);
        else if (*field==old) local.erase(field);
    }
    for (const auto& [key,value] : next.items())
        if (!baseline.contains(key) && !local.contains(key)) local[key]=value;
}
}

void refreshObjectPrefab(const Project& project,Document& document,const std::string& id) {
    document.change([&](Json& scene){
        auto* object=findNode(scene.at("objects"),id);
        if (!object || !object->contains("prefab")) throw std::runtime_error("У Object нет связанного Prefab");
        const auto source=object->at("prefab").at("asset").get<std::string>();
        const auto baseline=object->at("prefab").at("baseline");
        const auto next=objectPrefab(project,source);
        applyPrefabChanges(*object,baseline,next);
        if (!isTileLayerObject(*object) && hasPaintedTiles(*object))
            throw std::runtime_error("Сначала удалите тайлы с этого слоя");
        (*object)["prefab"]["baseline"]=next;
        const auto* map=sceneOwner(scene.at("objects"),id);
        if (!map || map->at("type")!="Map2D") throw std::runtime_error("Prefab требует Map 2D");
        const auto game=variableDefaults(project.data);
        const auto local=variableDefaults(scene);
        for (const auto* event : {"on_interaction","on_enter"}) readInteraction(project,*object,game,local,event);
        validateObjectAudio(project,*object,scene);
        loadMap2D(project,*map);
    });
}

void convertFurniture(const Project& project,Document& document,const std::string& idName) {
    if (project.locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    document.change([&](Json& data) {
        auto& objects=data.at("objects");
        auto* node=cn::findNode(objects,idName);
        const auto* map=cn::sceneOwner(objects,idName);
        if (!node || node->at("type")!="Furniture" || !map || map->at("type")!="Map2D" || !cn::findNode(map->at("children"),idName))
            throw std::runtime_error("Выберите объект Furniture на карте");
        const auto file=node->value("asset",std::string{});
        bool solid=!file.empty() || fs::path(map->at("asset").get<std::string>()).extension()!=".tmj";
        if (fs::path(file).extension()==".furniture")
            solid=cn::furnitureKind(cn::readJson(project.asset(file)))==cn::FurnitureKind::FloorObject;
        (*node)["collider"]=node->value("solid",solid);
        node->erase("solid");
        auto sprite=Json::object();
        for (const char* key : {"asset","orientation","width","height","spriteOffset","spriteRegion","overlayAsset",
                                "flipX","depthOffset","overhead","castsShadows"}) {
            if (!node->contains(key)) continue;
            sprite[key]=node->at(key);
            node->erase(key);
        }
        (*node)["sprite"]=std::move(sprite);
        (*node)["type"]="Object";
    });
}

std::string furnitureOrientation(const cn::Project& project,const Json& definition) {
    const auto orientation=definition.value("defaultView",std::string{"front"});
    const auto& view=definition.at("views").at(orientation);
    cn::furnitureCells(definition,orientation);
    if (!fs::is_regular_file(project.asset(view.at("image").get<std::string>())))
        throw std::runtime_error("Спрайт объекта не найден");
    return orientation;
}

void placeFurnitureAsset(const Project& project, Document& document, const std::string& file, const std::string& id,
                         std::optional<SDL_FPoint> anchor) {
    const auto asset=cn::readJson(project.asset(file));
    const auto orientation=cn::studio::furnitureOrientation(project,asset);
    const auto cells=cn::furnitureCells(asset,orientation);
    const auto kind=cn::furnitureKind(asset);
    const auto* map=editingMap(document);
    if (!map) throw std::runtime_error("Откройте редактируемую 2D-карту");
    const auto mapId=map->at("id").get<std::string>();
    document.change([&](Json& data) {
        auto& root=data.at("objects");
        auto* target=cn::findNode(root,mapId);
        auto world=cn::loadMap2D(project,*target);
        cn::studio::applyPlacementVariables(world,cn::variableDefaults(project.data),cn::variableDefaults(data));
        const auto position=anchor?anchor:cn::studio::nearestFurniturePosition(world,kind,cells,world.spawn,false);
        if (!position) throw std::runtime_error("Рядом с точкой появления нет подходящего места для этого объекта");
        if (anchor) {
            const auto checked=furniturePosition(world,kind,cells,*anchor);
            if (!checked.problem.empty()) throw std::runtime_error(std::string(checked.problem));
        }
        auto& children=(*target)["children"];
        auto group=std::find_if(children.begin(),children.end(),[](const auto& item){
            return item.value("id",std::string{})=="furniture" && item.value("type",std::string{})=="Group";
        });
        auto& destination=group==children.end()?children:(*group)["children"];
        destination.push_back({{"id",id},{"name",asset.at("name")},{"type","Object"},
                               {"sprite",{{"asset",file},{"orientation",orientation},{"placement",cn::spritePlacementName(kind)}}},
                               {"collider",kind==cn::FurnitureKind::FloorObject},{"snapToGrid",true},
                               {"x",position->x},{"y",position->y}});
    });
    document.selectObject(id);
}

bool attachTileset(const Project& project, Document& document, const std::string& asset) {
    const auto definition=project.asset(asset);
    if (definition.extension()!=".tsj" || !fs::is_regular_file(definition))
        throw std::runtime_error("Выберите файл атласа Tiled (.tsj)");
    const auto* node=editingMap(document);
    if (!node) throw std::runtime_error("Откройте сцену с картой Tiled");
    if (mapTileSource(*node).contains("roomLayout")) {
        const auto map=loadMap2D(project,*node);
        if (std::ranges::any_of(map.atlases,[&](const auto& atlas){return atlas.definition==definition;})) return false;
        throw std::runtime_error("Для комнат используйте тайлсеты совместимого набора");
    }
    const auto map=loadMap2D(project,*node);
    const auto hasLayers=[](const auto& self,const Json& nodes)->bool {
        return std::ranges::any_of(nodes,[&](const Json& node){
            return isTileLayerObject(node) || (node.contains("children") && self(self,node.at("children")));
        });
    };
    if (!map.tiled && (!node->contains("children") || !hasLayers(hasLayers,node->at("children"))))
        throw std::runtime_error("Добавьте слой тайлов к карте");
    const auto location=fs::canonical(definition);
    std::uint32_t first=1;
    for (const auto& atlas : map.atlases) {
        if (fs::weakly_canonical(atlas.definition)==location) return false;
        first=std::max(first,atlas.first+atlas.count);
    }
    const auto mapId=node->at("id").get<std::string>();
    document.change([&](Json& data) {
        auto* edited=findNode(data.at("objects"),mapId);
        tileChanges(mapTileSource(*edited))["extraTilesets"].push_back({{"source",asset},{"firstgid",first}});
        const auto updated=loadMap2D(project,*edited);
        const auto attached=std::ranges::find_if(updated.atlases,[first](const auto& atlas){ return atlas.first==first; });
        if (attached==updated.atlases.end() || !fs::is_regular_file(attached->image))
            throw std::runtime_error("В файле атласа отсутствует изображение или размеры тайлов");
    });
    return true;
}

void paintTile(const Project& project, Document& document, const std::string& layer, int x, int y, std::uint32_t gid) {
    const RoomCell cell{x,y};
    paintTiles(project,document,layer,std::span(&cell,1),gid);
}

void paintTiles(const Project& project,Document& document,const std::string& layer,
                std::span<const RoomCell> cells,std::uint32_t gid,const Json& smartTile) {
    const auto* map=editingMap(document);
    if (!map || cells.empty()) return;
    const auto& sourceNode=mapTileSource(*map);
    const auto mapId=map->at("id").get<std::string>();
    const auto atlasId=gid & 0x0fffffffu;
    if (const auto* selected=map->contains("children")?findNode(map->at("children"),layer):nullptr;
        selected && isTileLayerObject(*selected)) {
        const auto world=loadMap2D(project,*map);
        if (atlasId && std::ranges::none_of(world.atlases,[&](const auto& atlas){
                return atlasId>=atlas.first && atlasId-atlas.first<static_cast<std::uint32_t>(atlas.count);
            })) throw std::runtime_error("Тайла нет в наборах выбранной карты");
        if (gid && !smartTile.is_null()) readSmartTile(smartTile);
        std::set<std::pair<int,int>> changed;
        for (const auto cell:cells)
            if (cell.x>=0 && cell.y>=0 && cell.x<world.columns && cell.y<world.rows) changed.emplace(cell.x,cell.y);
        if (changed.empty()) return;
        document.change([&](Json& data) {
            auto& target=(*findNode(data.at("objects"),layer))["children"];
            if (!target.is_array()) target=Json::array();
            auto& tiles=target.get_ref<Json::array_t&>();
            const auto positionOf=[](const Json& tile) {
                return std::pair{tile.at("x").get<int>(),tile.at("y").get<int>()};
            };
            if (!gid) {
                std::erase_if(tiles,[&](const Json& node){
                    return isTileObject(node) && changed.contains(positionOf(node.at("tile")));
                });
                return;
            }
            for (auto& node:tiles) {
                if (!isTileObject(node)) continue;
                auto& tile=node.at("tile");
                if (!changed.erase(positionOf(tile))) continue;
                tile["gid"]=gid;
                if (!smartTile.is_null()) node["smartTile"]=smartTile;
            }
            for (const auto& [x,y]:changed) {
                const auto position=std::to_string(x)+","+std::to_string(y);
                tiles.push_back({{"id",layer+"/"+position},{"name","Tile "+position},{"type","Object"},
                                 {"tile",{{"x",x},{"y",y},{"gid",gid}}}});
                if (!smartTile.is_null()) tiles.back()["smartTile"]=smartTile;
            }
        });
        return;
    }
    if (sourceNode.contains("roomLayout")) {
        const auto world=loadMap2D(project,*map);
        const auto& room=*world.room;
        const bool walls=layer=="walls";
        if (!walls && layer!="floor") return;
        const auto bucket=walls?"wallTiles":"floorTiles";
        Json override;
        if (atlasId) {
            const auto tileset=std::ranges::find_if(world.atlases,[&](const auto& item){
                return atlasId>=item.first && atlasId-item.first<static_cast<std::uint32_t>(item.count);
            });
            if (tileset==world.atlases.end()) throw std::runtime_error("Тайла нет в наборе комнат");
            const auto root=project.asset(sourceNode.at("asset")).parent_path();
            override={{"tileset",tileset->definition.lexically_relative(root).generic_string()},{"index",atlasId-tileset->first}};
        }
        document.change([&](Json& data) {
            auto& target=mapTileSource(*findNode(data.at("objects"),mapId)).at("roomLayout");
            for (const auto [x,y]:cells) {
                std::string key;
                if (walls) {
                    const auto base=room.wallAt(x,y,world.columns);
                    if (!base) continue;
                    key=roomKey(*base)+","+std::to_string(base->y+roomTopPadding-y);
                } else {
                    const auto cell=room.atMapCell(x,y);
                    if (!room.plan.walkable(cell)) continue;
                    key=roomKey(cell);
                }
                if (atlasId) target[bucket][key]=override;
                else if (target.contains(bucket)) target[bucket].erase(key);
            }
        });
        return;
    }
    if (atlasId) {
        const auto world=loadMap2D(project,*map);
        if (std::ranges::none_of(world.atlases,[&](const auto& atlas){
                return atlasId>=atlas.first && atlasId-atlas.first<static_cast<std::uint32_t>(atlas.count);
            })) throw std::runtime_error("Тайла нет в наборах выбранной карты");
    }
    document.change([&](Json& data) {
        auto& node=mapTileSource(*findNode(data.at("objects"),mapId));
        const auto source=readJson(project.asset(node.at("asset")));
        const bool importedWalls=layer=="walls"&&source.value("format",std::string{})!=editableMapFormat;
        const auto width=source.at("width").get<int>();
        const auto height=source.at("height").get<int>();
        const auto inside=[&](RoomCell cell){ return cell.x>=0 && cell.y>=0 && cell.x<width && cell.y<height; };
        if (cells.size()==1 && !inside(cells.front())) return;
        const auto& layers=source.at("layers");
        const auto match=std::find_if(layers.begin(),layers.end(),[&](const auto& entry){
            return entry.value("name",std::string{})==layer && entry.value("type",std::string{})=="tilelayer";
        });
        if (match==layers.end()) throw std::runtime_error("Слой тайлов не найден");
        for (const auto cell:cells) {
            if (!inside(cell)) continue;
            const auto index=cell.y*width+cell.x;
            if (importedWalls && (!gid || !match->at("data").at(index).get<std::uint32_t>())) {
                if (cells.size()==1) throw std::runtime_error("Облицовка меняется только на существующей стене");
                continue;
            }
            tileChanges(node)["tileEdits"][layer][std::to_string(index)]=gid;
        }
    });
}

}
