#include "Core/Construction.hpp"
#include "Core/Production.hpp"
#include "Core/ItemContainers.hpp"
#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Core/Interface.hpp"
#include "Core/MapInstance.hpp"
#include "Core/NovelView.hpp"
#include "Core/SmartTile.hpp"
#include "Studio/SceneEditing.hpp"
#include "Core/SceneAsset.hpp"
#include "Studio/MapPlacement.hpp"

#include <iomanip>
#include <random>
#include <sstream>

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

const Json* previousMapInstance(const Json& node,const Json* savedScene) {
    const auto* previous=savedScene?findNode(savedScene->at("objects"),node.at("id").get_ref<const std::string&>()):nullptr;
    if (!previous || !previous->contains("mapFile")) return nullptr;
    if (node.contains("mapAssetId") && previous->contains("mapAssetId"))
        return previous->at("mapAssetId")==node.at("mapAssetId")?previous:nullptr;
    return previous->at("mapFile")==node.at("mapFile")?previous:nullptr;
}

Json readMapInstance(const Project& project,const Json& scene,const std::string& id,const std::string& path,bool scoped) {
    Json reference={{"id",id},{"type","Map2D"},{"mapFile",path},{"mapObjectScope",scoped}};
    Json selected={{"id",scene.value("id",std::string{})},{"objects",Json::array({std::move(reference)})}};
    loadSceneMapFiles(project,selected);
    return selected;
}

void preserveLegacyMapOwner(const Project& project,Json& scene,const Json* savedScene) {
    constexpr auto field="legacyMapStateOwner";
    if (!savedScene || scene.contains(field)) return;
    if (savedScene->contains(field)) {
        scene[field]=savedScene->at(field);
        return;
    }

    // History retains the hydrated scene, while the actual saved file may include this compatibility field.
    const auto id=scene.value("id",std::string{});
    if (project.data.at("scenes").contains(id)) {
        const auto persisted=readJson(project.scenePath(id));
        if (persisted.contains(field)) {
            scene[field]=persisted.at(field);
            return;
        }
    }
    const auto* before=findSceneMap(savedScene->at("objects"));
    const auto* after=findSceneMap(scene.at("objects"));
    if (before && after && before->at("id")!=after->at("id")) scene[field]=before->at("id");
}

void mergeMapFolders(Json& scene,const Json& imported) {
    if (imported.contains("editorFolders"))
        for (const auto& [key,folder]:imported.at("editorFolders").items()) {
            auto& folders=scene["editorFolders"];
            if (folders.contains(key)) throw std::runtime_error("Папка выбранной карты уже существует в этой сцене: "+key);
            folders[key]=folder;
        }
}

bool hasPaintedTiles(const Json& node) {
    const auto children=node.find("children");
    return children!=node.end() && std::ranges::any_of(*children,[](const Json& child){
        return isTileObject(child);
    });
}

Json takeObject(Json& nodes,std::string_view id) {
    for (auto object=nodes.begin();object!=nodes.end();++object) {
        if (jsonStringEquals(object->at("id"),id)) {
            auto result=std::move(*object);
            nodes.erase(object);
            return result;
        }
        if (object->contains("children")) {
            auto result=takeObject(object->at("children"),id);
            if (!result.is_null()) return result;
        }
    }
    return {};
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

std::string newMapAssetId() {
    std::random_device random;
    std::uniform_int_distribution<std::uint32_t> bits;
    std::ostringstream id;
    id << std::hex << std::setfill('0');
    for (int part=0;part<4;++part) id << std::setw(8) << bits(random);
    return id.str();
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
    auto file=mapFileData(node,Json::object());
    file["assetId"]=newMapAssetId();
    return file;
}

Json makeTopDownMechanic(const std::string& id,Json map,int tileSize) {
    readTileSize(tileSize);
    Json player={{"id",id+"/player"},{"name","Player"},{"type","Object"},{"player",{{"orientation","front"}}},
                 {"sprite",Json::object()},{"movement",{{"speed",86}}},
                 {"x",4*tileSize+tileSize/2},{"y",4*tileSize+tileSize/2}};
    if (mapTileSource(map).contains("roomLayout")) player["useMapSpawn"]=true;
    map.erase("tileSize");
    const Json camera={{"id",id+"/camera"},{"name","Camera"},{"type","Object"},
                       {"camera",{{"width",480},{"height",270}}},{"editorIcon","camera"},
                       {"followObject",{{"target",player.at("id")}}}};
    Json items={{"id",id+"/items"},{"name","Map Items"},{"type","Object"},{"mapItems",Json::object()},
                {"children",Json::array()}};
    return {{"id",id},{"name","Top Down Mechanic"},{"type","TopDownMechanic"},{"tileSize",tileSize},
            {"mainCamera",camera.at("id")},
            {"children",Json::array({camera,std::move(player),std::move(map),std::move(items)})}};
}

Json makeTileLayer(const std::string& id,const std::string& name,int order,bool collision) {
    return {{"id",id},{"name",name},{"type","Object"},
            {"tileLayer",{{"orderInLayers",order},{"collision",collision},{"role",name=="floor"?"floor":""}}},
            {"children",Json::array()}};
}

Json mapFileData(const Json& node,const Json& scene,const Json* stored,Json* aliases) {
    auto content=node;
    normalizeMapSource(content);
    if (content.contains("children")) normalizeTileObjects(content.at("children"));
    content.erase("mapFile");
    content.erase("mapAssetId");
    content.erase("mapObjectScope");
    content.erase("mapObjectAliases");
    content.erase(mapFileDraftField);
    content.erase("storageAsset");
    mapTileSource(content).erase(mapAssetDraftField);
    if (stored) {
        const auto& original=stored->at("object");
        const auto properties=mapInstanceProperties(content);
        for (const auto& [key,value]:properties.items()) content.erase(key);
        content.update(mapInstanceProperties(original));
    }
    Json file={{"format",editableMapFormat},{"schema",2},{"object",std::move(content)}};
    if (stored && stored->contains("assetId")) file["assetId"]=stored->at("assetId");
    if (scene.contains("editorFolders"))
        for (const auto& [key,folder]:scene.at("editorFolders").items())
            if (folder.at("owner")==node.at("id")) file["editorFolders"][key]=folder;
    const auto& resourceId=(stored?stored->at("object"):node).at("id").get_ref<const std::string&>();
    auto kept=storeMapObjects(file,resourceId,scene.value("id",std::string{}),node.value("mapObjectScope",false),
                              node.value("mapObjectAliases",Json::object()));
    if (aliases) *aliases=std::move(kept);
    return file;
}

std::string nextMapFile(const Project& project,const Json& scene) {
    std::set<std::string> used;
    if (scene.contains("objects")) visitMapNodes(scene.at("objects"),[&](const Json& node){
        if (node.contains("mapFile")) used.insert(node.at("mapFile").get<std::string>());
    });
    for (unsigned suffix=0;;++suffix) {
        const auto candidate="Assets/Map/Map2D"+(suffix?"-"+std::to_string(suffix):std::string{})+".map";
        if (!fs::exists(fs::symlink_status(project.asset(candidate))) && !used.contains(candidate)) return candidate;
    }
}

void assignNewMapFile(const Project& project,const Json& scene,Json& map) {
    map["mapFile"]=nextMapFile(project,scene);
    map["mapAssetId"]=newMapAssetId();
    map["mapObjectScope"]=false;
    map[mapFileDraftField]=true;
    map.erase("mapObjectAliases");
}

std::string bindMapFile(const Project& project,Json& scene,const std::string& target,const std::string& path) {
    if (path.empty() || !containsPath(project.asset("Assets"),project.asset(path)))
        throw std::runtime_error("Выберите файл Map 2D внутри Assets");
    auto& roots=scene.at("objects");
    auto* node=findNode(roots,target);
    if (!node) throw std::runtime_error("Объект исчез из открытой сцены");
    const auto type=sceneObjectType(*node);
    if (type!="Map2D" && type!="TopDownMechanic") throw std::runtime_error("Выберите Map 2D или Top Down Mechanic");
    auto id=target;
    auto* map=node;
    if (type=="TopDownMechanic") {
        const auto* current=mechanicMember(*node,"Map2D");
        map=current?findNode(node->at("children"),current->at("id").get_ref<const std::string&>()):nullptr;
        if (map) id=map->at("id").get<std::string>();
        else {
            const auto base=target+"/map";
            id=base;
            for (unsigned suffix=2;findNode(roots,id);++suffix) id=base+"-"+std::to_string(suffix);
        }
    }

    const auto file=fs::weakly_canonical(project.asset(path));
    const auto binding=file.lexically_relative(project.root()).generic_string();
    if (map && map->value("mapFile","")==binding) return {};
    bool scoped=false;
    if (map && map->contains("mapObjectScope")) scoped=map->at("mapObjectScope").get<bool>();
    else visitMapNodes(roots,[&](const Json& other){
        if (&other!=map && other.contains("mapFile")) scoped=scoped || fs::weakly_canonical(project.asset(other.at("mapFile")))==file;
    });
    auto selected=readMapInstance(project,scene,id,binding,scoped);
    auto replacement=std::move(selected.at("objects").front());
    if (map) {
        // Keep instance properties when switching its source asset.
        const auto enabled=map->value("enabled",true);
        replacement.update(mapInstanceProperties(*map));
        if (replacement.value("enabled",true)!=enabled) replacement["enabled"]=enabled;
        *map=std::move(replacement);
    } else node->at("children").push_back(std::move(replacement));

    std::set<std::string> ids;
    const auto collect=[&](auto& self,const Json& items)->void {
        for (const auto& item:items) {
            if (!ids.insert(item.at("id").get<std::string>()).second)
                throw std::runtime_error("Объекты выбранной карты уже существуют в этой сцене");
            if (item.contains("children")) self(self,item.at("children"));
        }
    };
    collect(collect,roots);
    if (scene.contains("editorFolders")) {
        auto& folders=scene.at("editorFolders");
        for (auto it=folders.begin();it!=folders.end();) {
            if (it->at("owner")==id) it=folders.erase(it);
            else ++it;
        }
        if (folders.empty()) scene.erase("editorFolders");
    }
    mergeMapFolders(scene,selected);
    return id;
}

void addMapInstance(const Project& project,Document& document,const std::string& id,const std::string& path) {
    if (!containsPath(project.asset("Assets"),project.asset(path)))
        throw std::runtime_error("Выберите файл Map 2D внутри Assets");
    document.change([&](Json& scene) {
        if (id.empty() || id=="scene" || findNode(scene.at("objects"),id))
            throw std::runtime_error("ID экземпляра Map 2D уже используется: "+id);
        auto selected=readMapInstance(project,scene,id,path,true);
        auto& map=selected.at("objects").front();
        loadMapAssetDraft(project,map);
        scene.at("objects").push_back(std::move(map));
        mergeMapFolders(scene,selected);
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

bool needsMapAssetSave(const Project& project,const Json& node,const Json* scene,const Json* savedScene) {
    if (node.contains("mapFile")) {
        try {
            const auto resource=readMapResource(project,node);
            const auto& stored=resource.data;
            const auto current=mapFileData(node,scene?*scene:Json::object(),&stored);
            if (const auto* previous=previousMapInstance(node,savedScene))
                return current!=mapFileData(*previous,scene?*savedScene:Json::object(),&stored);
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

bool hasUnsavedMapAssets(const Project& project,const Json& scene,const Json* savedScene) {
    bool pending=false;
    visitMapNodes(scene.at("objects"),[&](const Json& node){ pending=pending||needsMapAssetSave(project,node,&scene,savedScene); });
    return pending;
}

void saveMapAsset(const Project& project,const Json& node,const JsonWriter& write) {
    const auto& tileMap=mapTileSource(node);
    const auto draft=tileMap.find(mapAssetDraftField);
    if (draft==tileMap.end()) return;
    const auto file=project.asset(tileMap.at("asset"));
    auto source=readJson(file);
    if (!isOwnedMapAsset(source,node)) throw std::runtime_error("Файл карты изменён или принадлежит другому объекту");
    if (source.contains("tileContent")&&source.at("tileContent")==*draft) return;
    source["tileContent"]=*draft;
    write(file,source);
}

void saveSceneMapAssets(const Project& project,Json& scene,const JsonWriter& write,const Json* savedScene) {
    preserveLegacyMapOwner(project,scene,savedScene);
    std::set<std::string> folderOwners;
    std::map<fs::path,Json> writes;
    const JsonWriter collect=[&](const fs::path& path,const Json& data) {
        const auto [entry,added]=writes.try_emplace(fs::weakly_canonical(path),data);
        if (!added && entry->second!=data) throw std::runtime_error("Экземпляры сохраняют разные правки карты: "+path.string());
    };
    visitMapNodes(scene.at("objects"),[&](Json& node){
        saveMapAsset(project,node,collect);
        mapTileSource(node).erase(mapAssetDraftField);
        if (!node.contains("mapFile")) return;
        auto asset=node.at("mapFile").get<std::string>();
        if (!containsPath(project.asset("Assets"),project.asset(asset))) throw std::runtime_error("Файл Map 2D должен находиться в Assets");
        if (!node.contains("tileGrid") && !mapTileSource(node).contains("asset")) return;
        auto assetId=node.value("mapAssetId",std::string{});
        const auto scoped=node.value("mapObjectScope",false);
        auto aliases=node.value("mapObjectAliases",Json::object());
        const auto* previous=previousMapInstance(node,savedScene);
        const bool present=fs::exists(project.asset(asset));
        const bool newFile=node.value(mapFileDraftField,false) && !previous && !present;
        if (!newFile && (!assetId.empty() || present)) {
            const auto resource=readMapResource(project,node);
            asset=resource.path;
            const auto& stored=resource.data;
            assetId=stored.value("assetId",std::string{});
            const auto content=mapFileData(node,scene,&stored,&aliases);
            const auto onDisk=mapFileData(stored.at("object"),stored,&stored);
            const auto baseline=previous?mapFileData(*previous,*savedScene,&stored):onDisk;
            if (baseline!=content && onDisk!=content) {
                if (onDisk!=baseline) throw std::runtime_error("Файл карты изменился на диске: "+asset);
                collect(project.asset(asset),content);
            }
        } else {
            auto resource=mapFileData(node,scene,nullptr,&aliases);
            if (!assetId.empty()) resource["assetId"]=assetId;
            collect(project.asset(asset),resource);
        }
        folderOwners.insert(node.at("id").get<std::string>());
        auto properties=mapInstanceProperties(node);
        node={{"id",node.at("id")},{"name",node.value("name","Map 2D")},{"type","Map2D"},{"mapFile",asset}};
        node["mapInstance"]=std::move(properties);
        if (!assetId.empty()) node["mapAssetId"]=assetId;
        node["mapObjectScope"]=scoped;
        if (!aliases.empty()) node["mapObjectAliases"]=std::move(aliases);
    });
    for (const auto& [path,data]:writes) write(path,data);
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
        key!="itemPickup" && key!="tileLayer" && key!="smartTile" && key!="camera" && key!="player" && key!="movement" &&
        key!="mapItems" && key!="followObject" && key!="crtScanlines" && key!="novelView" && key!="container" && key!="containerWorld" && key!="itemWorld" &&
        key!="inventoryMagnet" && key!="carry" && key!="resourceNode" && key!="craftStation" && key!="buildDesk" && key!="buildZone" && !isCombatComponent(key))
        throw std::runtime_error("Неизвестный компонент Object: "+key);
    document.change([&](Json& data) {
        auto* node=cn::findNode(data.at("objects"),idName);
        if (node && data.at("schema")==sceneSchemaVersion && !value.is_null() &&
            !componentSupportsObject(key,sceneObjectKind(*node)))
            throw std::runtime_error("Компонент недоступен для этого типа объекта: "+key);
        if (key=="smartTile") {
            if (!node || !isTileObject(*node)) throw std::runtime_error("Smart Tile 2D требует компонент Tile 2D");
            if (value.is_null()) node->erase(key);
            else {
                readSmartTile(value);
                (*node)[key]=value;
            }
            return;
        }
        if (key=="novelView") {
            if (!node || sceneObjectType(*node)!="Interface") throw std::runtime_error("Novel View requires a Canvas");
            if (value.is_null()) node->erase(key);
            else {
                (*node)[key]=value;
                textNovelView(project.asset(node->at("asset")));
                readNovelView(project,*node);
            }
            return;
        }
        if (node && key=="script" && data.at("schema")==sceneSchemaVersion && node->at("type")!="Object") {
            if (value.is_null()) node->erase(key);
            else {
                if (!value.is_object() || scriptMode(value)!=ScriptMode::Gameplay)
                    throw std::runtime_error("Для этого типа объекта доступен игровой скрипт");
                (*node)["kind"]=sceneObjectKindName(sceneObjectKind(*node));
                (*node)[key]=value;
                validateCombatComponents(project,*node);
            }
            return;
        }
        if (!node || (node->at("type")!="Object" &&
            !((key=="followObject" || key=="crtScanlines") && hasCameraComponent(*node))))
            throw std::runtime_error("Выберите Object на карте");
        if (isTileObject(*node)) throw std::runtime_error("Выберите объект без компонента Tile 2D");
        if (key=="buildZone" || key=="buildDesk") {
            if (value.is_null()) node->erase(key);
            else {
                requireConstructionPackage(project);
                (*node)[key]=value;
                if (key=="buildZone") {
                    const auto catalog=readContainerCatalog(project);
                    const auto zone=readBuildZone(*node,catalog);
                    const auto crafting=readCraftingCatalog(project.data,catalog);
                    for (const auto& file:zone.blueprints)
                        validateZoneBlueprint(zone,readBlueprint(project,file,catalog,crafting));
                } else {
                    const auto desk=readBuildDesk(*node);
                    const auto& roots=data.at("objects");
                    const auto* zone=findNode(roots,desk.zone);
                    if (!zone || !zone->contains("buildZone") || sceneOwner(roots,idName)!=sceneOwner(roots,desk.zone))
                        throw std::runtime_error("Выберите Build Zone на этой карте");
                }
            }
            return;
        }
        if (key=="resourceNode" || key=="craftStation") {
            if (value.is_null()) node->erase(key);
            else (*node)[key]=value;
            const auto containers=readContainerCatalog(project);
            validateProductionComponents(*node,containers,readCraftingCatalog(project.data,containers),variableDefaults(project.data));
            return;
        }
        if (key=="container" || key=="containerWorld" || key=="itemWorld" || key=="inventoryMagnet" || key=="carry") {
            if (value.is_null()) node->erase(key);
            else (*node)[key]=value;
            if (node->contains("container") || node->contains("containerWorld") || node->contains("itemWorld") ||
                node->contains("inventoryMagnet") || node->contains("carry")) {
                auto catalog=readContainerCatalog(project);
                auto componentNode=*node;
                componentNode.erase("children");
                addSceneContainers(project,{{"id",data.at("id")},{"objects",Json::array({std::move(componentNode)})}},catalog);
            }
            return;
        }
        if (key=="crtScanlines") {
            if (value.is_null()) node->erase(key);
            else {
                (*node)[key]=value;
                readCrtScanlines(*node);
            }
            return;
        }
        if (key=="camera" || key=="player" || key=="movement" || key=="mapItems" || key=="followObject") {
            if (!value.is_null() && !value.is_object()) throw std::runtime_error("Ожидались настройки компонента");
            if (value.is_null()) {
                node->erase(key);
                if (key=="camera") {
                    node->erase("followObject");
                    node->erase("crtScanlines");
                    if (auto screen=data.find("gameScreen");screen!=data.end() && screen->is_object() &&
                        screen->contains("layers") && screen->at("layers").is_array()) {
                        auto& layers=screen->at("layers");
                        for (auto layer=layers.begin();layer!=layers.end();) {
                            if (layer->is_object() && layer->value("object",Json{})==idName) layer=layers.erase(layer);
                            else {
                                if (layer->is_object() && layer->value("targetCamera",Json{})==idName) layer->erase("targetCamera");
                                ++layer;
                            }
                        }
                    }
                    for (auto& root:data.at("objects"))
                        if (sceneObjectType(root)=="TopDownMechanic" && root.contains("mainCamera") && root.at("mainCamera")==idName)
                            root["mainCamera"]="";
                } else if (key=="followObject" && hasCameraComponent(*node)) {
                    if (node->contains("camera")) (*node)["camera"]["follow"]=false;
                    else (*node)["follow"]=false;
                }
            } else {
                if (key=="followObject") {
                    const auto id=value.value("target",std::string{});
                    const auto& roots=data.at("objects");
                    const auto* target=findNode(roots,id);
                    if (!hasCameraComponent(*node) || (!id.empty() && (!target || !canFollowObject(roots,*node,*target))))
                        throw std::runtime_error("Выберите объект в области этой камеры");
                }
                (*node)[key]=value;
                if (key=="player") {
                    if (!node->at("player").contains("orientation")) (*node)["player"]["orientation"]="front";
                    if (!node->contains("sprite")) (*node)["sprite"]=Json::object();
                    const auto asset=node->at("sprite").value("asset",std::string{});
                    const auto ext=fs::path(asset).extension();
                    if (!asset.empty() && ext!=".png" && ext!=".PNG")
                        throw std::runtime_error("Для спрайта игрока выберите PNG");
                    if (!node->contains("movement")) (*node)["movement"]={{"speed",86}};
                }
            }
            return;
        }
        if (key=="tileLayer") {
            auto& roots=data.at("objects");
            const auto* owner=sceneOwner(roots,idName);
            if (!owner || sceneObjectType(*owner)!="Map2D") throw std::runtime_error("Tile Map 2D требует Object внутри Map 2D");
            if (value.is_null()) {
                if (hasPaintedTiles(*node)) throw std::runtime_error("Сначала удалите тайлы с этого слоя");
            } else {
                tileLayerOrder(value);
                auto& map=*findNode(roots,owner->at("id").get_ref<const std::string&>());
                normalizeMapSource(map);
                if (!map.contains("mapFile")) assignNewMapFile(project,data,map);
            }
            const auto& items=mapItemRoot(roots,*owner);
            if (&items!=owner) {
                const bool onMap=owner->contains("children") && findNode(owner->at("children"),idName);
                if (onMap==value.is_null()) {
                    const auto destination=(value.is_null()?items:*owner).at("id").get<std::string>();
                    auto moved=takeObject(roots,idName);
                    if (value.is_null()) moved.erase(key);
                    else moved[key]=value;
                    (*findNode(roots,destination))["children"].push_back(std::move(moved));
                    if (data.contains("editorFolders")) for (auto& folder:data.at("editorFolders")) {
                        auto& members=folder.at("members").get_ref<Json::array_t&>();
                        std::erase(members,idName);
                    }
                    return;
                }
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
                const auto grid=cn::loadSceneMap2D(project,data.at("objects"),*map);
                const auto at=cn::studio::snapToGrid(grid,*node,node->at("x"),node->at("y"));
                cn::studio::setObjectPosition(*node,at.x,at.y);
            }
        }
        if (key=="wall" && !value.is_null()) {
            const auto* owner=sceneOwner(data.at("objects"),idName);
            if (!owner || owner->at("type")!="Map2D") throw std::runtime_error("Wall требует Map 2D");
            const auto map=loadSceneMap2D(project,data.at("objects"),*owner,idName);
            const auto aligned=snapToGrid(map,*node,node->at("x"),node->at("y"));
            setObjectPosition(*node,aligned.x,aligned.y);
            (*node)["snapToGrid"]=true;
            loadSceneMap2D(project,data.at("objects"),*owner);
        }
        if (key=="collider" && !value.is_null() && !value.is_boolean()) throw std::runtime_error("Collider 2D: ожидалось логическое значение");
        if (key=="sprite" && !value.is_null()) {
            cn::spritePlacement(value);
            const auto file=value.value("asset",std::string{});
            if (!file.empty()) {
                const auto asset=project.asset(file);
                const auto ext=asset.extension();
                if ((ext!=".png" && ext!=".PNG" && (ext!=".furniture" || sceneObjectType(*node)=="Player")) ||
                    !fs::is_regular_file(asset))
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
        loadSceneMap2D(project,scene.at("objects"),*map);
    });
}

void convertFurniture(const Project& project,Document& document,const std::string& idName) {
    if (project.locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    document.change([&](Json& data) {
        auto& objects=data.at("objects");
        auto* node=cn::findNode(objects,idName);
        const auto* map=cn::sceneOwner(objects,idName);
        if (!node || node->at("type")!="Furniture" || !map || map->at("type")!="Map2D")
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
        auto world=cn::loadSceneMap2D(project,root,*target);
        cn::studio::applyPlacementVariables(world,cn::variableDefaults(project.data),cn::variableDefaults(data));
        const auto position=anchor?anchor:cn::studio::nearestFurniturePosition(world,kind,cells,world.spawn,false);
        if (!position) throw std::runtime_error("Рядом с точкой появления нет подходящего места для этого объекта");
        if (anchor) {
            const auto checked=furniturePosition(world,kind,cells,*anchor);
            if (!checked.problem.empty()) throw std::runtime_error(std::string(checked.problem));
        }
        const auto targetId=mapItemRoot(root,*target).at("id").get<std::string>();
        auto& children=(*findNode(root,targetId))["children"];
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
        const auto map=loadSceneMap2D(project,document.data.at("objects"),*node);
        if (std::ranges::any_of(map.atlases,[&](const auto& atlas){return atlas.definition==definition;})) return false;
        throw std::runtime_error("Для комнат используйте тайлсеты совместимого набора");
    }
    const auto map=loadSceneMap2D(project,document.data.at("objects"),*node);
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
        const auto updated=loadSceneMap2D(project,data.at("objects"),*edited);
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
        const auto world=loadSceneMap2D(project,document.data.at("objects"),*map);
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
        const auto world=loadSceneMap2D(project,document.data.at("objects"),*map);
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
        const auto world=loadSceneMap2D(project,document.data.at("objects"),*map);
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
