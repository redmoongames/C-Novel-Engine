#include "Core/Production.hpp"
#include "Core/Combat.hpp"
#include "Core/GameScreen.hpp"
#include "Studio/InspectorEditing.hpp"
#include "Core/NovelView.hpp"
#include "Core/SmartTile.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Core/Inventory.hpp"
#include "Core/MapInstance.hpp"

#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"

#include <algorithm>
#include <cmath>

namespace cn::studio {
namespace {
bool pathField(const std::string& field) {
    return field=="asset" || field=="layout" || field=="openAsset";
}

void checkAsset(const Project& project,const Json& value) {
    const auto path=value.get<std::string>();
    if (!path.empty() && !fs::is_regular_file(project.asset(path)))
        throw std::runtime_error("Файл ассета не найден в проекте");
}

void applyPosition(Json& node,const Map2D* map,const InspectorEdit& edit) {
    const auto& camera=componentSettings(node,"camera");
    const auto oldX=node.value("x",hasCameraComponent(node)?camera.value("width",480.)/2.:0.);
    const auto oldY=node.value("y",hasCameraComponent(node)?camera.value("height",270.)/2.:0.);
    const auto x=edit.field=="x"?std::optional<double>{edit.value.get<double>()}:std::nullopt;
    const auto y=edit.field=="y"?std::optional<double>{edit.value.get<double>()}:std::nullopt;
    if ((x && !std::isfinite(*x)) || (y && !std::isfinite(*y))) throw std::runtime_error("Некорректная позиция");
    const auto oldSnap=snapsToGrid(node);
    if (edit.field=="snapToGrid") {
        const auto snap=edit.value.get<bool>();
        if (snap==oldSnap) return;
        node["snapToGrid"]=snap;
        if (!snap || !map) return;
    }
    if (map && snapsToGrid(node)) {
        const auto snapped=snapToGrid(*map,node,x.value_or(oldX),y.value_or(oldY));
        const auto changedSnap=edit.field=="snapToGrid";
        setObjectPosition(node,x || changedSnap?std::optional<double>{snapped.x}:std::nullopt,
                               y || changedSnap?std::optional<double>{snapped.y}:std::nullopt);
    } else setObjectPosition(node,x,y);
}

void validateSpritePlacement(const Project& project,Json& node,const Json& scene,bool findSpace) {
    if (!node.value("enabled",true) || !node.contains("sprite")) return;
    const auto kind=spritePlacement(node.at("sprite"));
    if (!kind || !node.contains("x") || !node.contains("y")) return;
    const auto id=node.at("id").get<std::string>();
    const auto* map=sceneOwner(scene.at("objects"),id);
    if (!map || map->at("type")!="Map2D") return;
    const auto visible=loadSceneMap2D(project,scene.at("objects"),*map);
    const auto object=movingObject(visible,node);
    auto backdrop=loadSceneMap2D(project,scene.at("objects"),*map,id);
    applyPlacementVariables(backdrop,variableDefaults(project.data),variableDefaults(scene));
    const auto candidate=movePosition(backdrop,object,object.origin.x,object.origin.y);
    if (candidate.problem.empty()) {
        setObjectPosition(node,candidate.position.x,candidate.position.y);
        return;
    }
    if (findSpace) {
        const SDL_FPoint cells{object.footprint.w/backdrop.tileWidth,object.footprint.h/backdrop.tileHeight};
        if (const auto position=nearestFurniturePosition(backdrop,*kind,cells,object.origin,false)) {
            setObjectPosition(node,position->x,position->y);
            return;
        }
    }
    throw std::runtime_error(std::string(candidate.problem));
}

void setProperty(Json& node,const InspectorEdit& edit) {
    if (edit.value.is_null() && (edit.field=="enabledWhen" || edit.field=="openWhen" || edit.field=="colliderBounds"))
        node.erase(edit.field);
    else node[edit.field]=edit.value;
}

void resizeMechanicMap(const Project& project,Json& roots,const Json& mechanic,const InspectorEdit& edit) {
    const auto* child=mechanicMember(mechanic,"Map2D");
    if (!child) throw std::runtime_error("Сначала подключите карту");
    auto& map=*findNode(roots,child->at("id").get_ref<const std::string&>());
    auto current=mapGridSize(project,map);
    const double cells=edit.value.get<double>();
    auto& source=mapTileSource(map);
    const int limit=source.contains("roomLayout")?roomPlanLimit:maxMapCellsPerAxis;
    if (!std::isfinite(cells) || cells!=std::trunc(cells) || cells<1 || cells>limit)
        throw std::runtime_error("Размер карты должен быть целым числом клеток");
    auto& axis=edit.field=="mapWidth"?current.columns:current.rows;
    if (axis==int(cells)) return;
    axis=int(cells);
    if (source.contains("roomLayout")) {
        auto& layout=source.at("roomLayout");
        const auto plan=readRoomPlan(layout);
        const auto fits=[&](RoomCell cell){ return cell.x<current.columns && cell.y<current.rows; };
        if (!std::ranges::all_of(plan.masonry,fits) || !std::ranges::all_of(plan.openings,fits))
            throw std::runtime_error("Новые границы карты обрезают проём или преграду");
        std::vector<std::string> floor(std::size_t(current.columns)*current.rows);
        for (int y=0;y<plan.rows;++y) for (int x=0;x<plan.columns;++x) {
            const auto zone=plan.zone({x,y});
            if (zone.empty()) continue;
            if (!fits({x,y})) throw std::runtime_error("Новые границы карты обрезают пол комнаты");
            floor[y*current.columns+x]=zone;
        }
        layout["columns"]=current.columns;
        layout["rows"]=current.rows;
        layout["floor"]=std::move(floor);
    } else map["mapSize"]={{"width",current.columns},{"height",current.rows}};
    loadSceneMap2D(project,roots,map);
}
}

void editInspector(const Project& project,Document& document,const Map2D* map,
                   const std::vector<std::string>& ids,const InspectorEdit& edit) {
    if (ids.empty()) return;
    if (edit.section=="editor") {
        auto& flags=edit.field=="hidden"?document.editorHidden:document.editorLocked;
        for (const auto& id : ids) {
            if (edit.value.get<bool>()) flags.insert(id);
            else flags.erase(id);
        }
        return;
    }
    if (edit.section=="convert") { convertFurniture(project,document,ids.front()); return; }
    if (edit.section=="component") {
        if (ids.size()!=1) throw std::runtime_error("Выберите один объект");
        setObjectComponent(project,document,ids.front(),edit.field,edit.value);
        return;
    }
    if (edit.section=="container" || edit.section=="containerWorld" || edit.section=="itemWorld" ||
        edit.section=="inventoryMagnet" || edit.section=="carry" ||
        edit.section=="resourceNode" || edit.section=="craftStation" || edit.section=="buildZone" || edit.section=="buildDesk") {
        if (ids.size()!=1) throw std::runtime_error("Выберите один объект");
        const auto* node=findNode(document.data.at("objects"),ids.front());
        if (!node) throw std::runtime_error("Объект исчез из открытой сцены");
        auto settings=node->at(edit.section);
        if (edit.field=="capacity" || edit.field=="stackLimit" || edit.field=="count" || edit.field=="quality" ||
            edit.field=="hits" || edit.field=="energy" || edit.field=="workTicks") settings[edit.field]=edit.value.get<int>();
        else if (edit.section=="container" && edit.field=="target" && edit.value=="") {
            settings["target"]="";
            if (!settings.contains("capacity")) settings["capacity"]=8;
        }
        else settings[edit.field]=edit.value;
        setObjectComponent(project,document,ids.front(),edit.section,settings);
        return;
    }
    if (pathField(edit.field)) checkAsset(project,edit.value);
    const auto game=variableDefaults(project.data);
    document.change([&](Json& data) {
        for (const auto& id : ids) {
            auto* node=id=="scene"?&data:findNode(data.at("objects"),id);
            if (!node && editorFolder(data,id) && edit.section.empty() && edit.field=="name") {
                const auto name=edit.value.get<std::string>();
                if (!name.empty()) data.at("editorFolders").at(id)["name"]=name;
                continue;
            }
            if (!node) throw std::runtime_error("Объект исчез из открытой сцены");
            if (id=="scene" && edit.section=="gameScreen") {
                if (edit.value.is_null()) data.erase("gameScreen");
                else {
                    data["gameScreen"]=edit.value;
                    validateGameScreen(project,data,*readGameScreen(data));
                }
                continue;
            }
            if (id=="scene" && edit.section=="music") {
                data["music"][edit.field]=edit.value;
                readSceneMusic(data);
                continue;
            }
            if (id=="scene" && edit.section.empty() && edit.field=="defaultMap") {
                const auto& map=edit.value.get_ref<const std::string&>();
                if (map.empty()) data.erase("defaultMap");
                else if (findMap2D(data.at("objects"),map)) data["defaultMap"]=map;
                else throw std::runtime_error("Выберите активную Map 2D из этой сцены");
                continue;
            }
            if (id!="scene" && edit.section.empty() && edit.field=="name") {
                setObjectEditorName(*node,edit.value.get_ref<const std::string&>());
                continue;
            }
            if (edit.section=="transform") {
                applyPosition(*node,map,edit);
                validateSpritePlacement(project,*node,data,false);
                if (node->contains("wall"))
                    if (const auto* owner=sceneOwner(data.at("objects"),id)) loadSceneMap2D(project,data.at("objects"),*owner);
                continue;
            }
            if (edit.section=="actions") {
                setProperty(*node,edit);
                readInteraction(project,*node,game,variableDefaults(data),edit.field.c_str());
                continue;
            }
            if (edit.section=="canvas") {
                if (sceneObjectType(*node)!="Interface") throw std::runtime_error("Выберите Canvas");
                const auto asset=project.asset(node->at("asset"));
                if (asset.extension()!=".ui" || uiDocument(asset).version!=2)
                    throw std::runtime_error("Настройки экземпляра требуют .ui версии 2");
                if (edit.field=="reset") node->erase("canvas");
                else {
                    setProperty((*node)["canvas"],edit);
                    auto layout=uiDocument(asset);
                    applyCanvasSettings(layout,node->at("canvas"));
                }
                continue;
            }
            const auto type=sceneObjectType(*node);
            if (edit.section=="states") {
                if (!edit.value.is_object()) throw std::runtime_error("Состояния должны быть объектом JSON");
                node->erase("states");
                node->erase("state");
                const auto scene=variableDefaults(data);
                if (edit.value.contains("states")) {
                    (*node)["states"]=edit.value.at("states");
                    if (edit.value.contains("state")) (*node)["state"]=edit.value.at("state");
                    readInitialObjectState(*node,&game,&scene);
                }
                if (const auto* owner=sceneOwner(data.at("objects"),id);owner && sceneObjectType(*owner)=="Map2D")
                    loadSceneMap2D(project,data.at("objects"),*owner,{}, {},&scene);
                continue;
            }
            if (type=="Map2D" && edit.section.empty() && edit.field=="spawnPoints")
                validateMapSpawnPoints(edit.value);
            if (type=="TopDownMechanic" && edit.section.empty() && edit.field=="mainCamera") {
                const auto& cameraId=edit.value.get_ref<const std::string&>();
                const auto& roots=data.at("objects");
                if (!cameraId.empty()) {
                    const auto* camera=findNode(roots,cameraId);
                    if (!camera || !canUseMechanicMainCamera(roots,*node,*camera))
                        throw std::runtime_error("Выберите камеру в области сцены или внутри этой Top Down Mechanic");
                }
                (*node)["mainCamera"]=cameraId;
                continue;
            }
            if (edit.section=="followObject" && edit.field=="target") {
                const auto& id=edit.value.get_ref<const std::string&>();
                const auto& roots=data.at("objects");
                const auto* target=findNode(roots,id);
                if (!hasCameraComponent(*node) || (!id.empty() && (!target || !canFollowObject(roots,*node,*target))))
                    throw std::runtime_error("Выберите объект в области этой камеры");
            }
            if (type=="TopDownMechanic" && edit.section.empty() && (edit.field=="mapWidth" || edit.field=="mapHeight")) {
                resizeMechanicMap(project,data.at("objects"),*node,edit);
                continue;
            }
            if ((type=="TopDownMechanic" || type=="Map2D") && edit.section.empty() && edit.field=="tileSize") {
                const auto* child=type=="TopDownMechanic"?mechanicMember(*node,"Map2D"):node;
                const auto forced=[&](const Json& value) {
                    if (value.is_null()) {
                        if (!child) return MapTilePixels{16,16};
                        if (child!=node) return mapTilePixels(project,*child);
                        auto source=*child;
                        source.erase("tileSize");
                        return mapTilePixels(project,source);
                    }
                    const auto size=readTileSize(value);
                    return MapTilePixels{size,size};
                };
                const auto previous=forced(node->value("tileSize",Json(nullptr)));
                const auto next=forced(edit.value);
                if (edit.value.is_null()) node->erase("tileSize");
                else (*node)["tileSize"]=next.width;
                const auto resizePositions=[&](auto& self,Json& object)->void {
                    if (sceneObjectType(object)=="Map2D") return;
                    for (const auto* axis:{"x","y","shadow_origin_y"})
                        if (object.contains(axis)) {
                            const bool horizontal=std::string_view(axis)=="x";
                            const auto scale=horizontal?double(next.width)/previous.width:double(next.height)/previous.height;
                            if (scale!=1.) {
                                Json& coordinate=object.at(axis);
                                coordinate=coordinate.get<double>()*scale;
                            }
                        }
                    if (object.contains("children"))
                        for (auto& child:object.at("children")) self(self,child);
                };
                if (type=="TopDownMechanic")
                    for (auto& member:node->at("children")) resizePositions(resizePositions,member);
                if (child) loadSceneMap2D(project,data.at("objects"),*child);
                continue;
            }
            const bool mapSource=edit.section.empty() && edit.field=="asset" && (type=="Map2D" || type=="TileMap2D");
            if (mapSource) {
                if (edit.value.get<std::string>().empty()) throw std::runtime_error("Выберите файл карты");
                const auto* owner=sceneOwner(data.at("objects"),id);
                if (!owner || sceneObjectType(*owner)!="Map2D") throw std::runtime_error("Выберите Map 2D");
                auto& map=*findNode(data.at("objects"),owner->at("id").get_ref<const std::string&>());
                auto& source=mapTileSource(map);
                if (source.value("asset",std::string{})==edit.value) continue;
                source["asset"]=edit.value;
                source.erase(mapAssetDraftField);
                loadMapAssetDraft(project,map);
                loadSceneMap2D(project,data.at("objects"),map);
                continue;
            }
            auto& target=edit.section.empty()?*node:node->at(edit.section);
            if (edit.section=="movement" && edit.field=="speed") {
                const auto speed=edit.value.get<double>();
                if (!(speed>=1. && speed<=500.)) throw std::runtime_error("Скорость движения должна быть от 1 до 500 px/с");
            }
            if (edit.section=="camera" && (edit.field=="width" || edit.field=="height")) {
                const auto size=edit.value.get<double>();
                if (!(size>=64. && size<=4096.) || size!=std::trunc(size))
                    throw std::runtime_error("Размер камеры должен быть целым числом от 64 до 4096 px");
            }
            if (edit.section=="tile" && edit.field=="gid") {
                const auto gid=readTileGid(edit.value);
                if (!isTileObject(*node) || !map || std::ranges::none_of(map->atlases,[gid](const auto& atlas){
                        return gid>=atlas.first && gid-atlas.first<std::uint32_t(atlas.count);
                    })) throw std::runtime_error("Тайла нет в наборах выбранной карты");
                target["gid"]=gid|(target.at("gid").get<std::uint32_t>()&~tileGidMask);
            } else if (edit.section=="tileLayer" && edit.field=="orderInLayers") {
                const auto order=edit.value.get<double>();
                if (!std::isfinite(order) || order!=std::trunc(order) || order < -maxTileLayerOrder || order > maxTileLayerOrder)
                    throw std::runtime_error("Order In Layers должен быть целым числом от -100000 до 100000");
                target["orderInLayers"]=static_cast<int>(order);
                target.erase("foreground");
            } else setProperty(target,edit);
            if (edit.section=="novelView") readNovelView(project,*node);
            if (edit.section=="crtScanlines") {
                const auto scanlines=readCrtScanlines(*node);
                if (edit.field=="pitch") {
                    target["thickness"]=scanlines->thickness;
                    target["offset"]=scanlines->offset;
                }
                if (edit.field=="pitch" || edit.field=="thickness") target["softness"]=scanlines->softness;
            }
            if (sceneObjectType(*node)=="Map2D" && edit.field=="enabled" && edit.value==false &&
                data.value("defaultMap",std::string{})==id) data.erase("defaultMap");
            if (type=="TopDownMechanic" && edit.section.empty() && edit.field=="enabled" && edit.value==false) {
                const auto* child=mechanicMember(*node,"Map2D");
                if (child && child->at("id")==data.value("defaultMap",std::string{})) data.erase("defaultMap");
            }
            if (edit.section=="wall") {
                readWallComponent(*node);
                if (const auto* owner=sceneOwner(data.at("objects"),id)) loadSceneMap2D(project,data.at("objects"),*owner);
            }
            if (edit.section=="itemPickup") readItemPickup(*node,readItemCatalog(project));
            if (isCombatComponent(edit.section)) {
                validateCombatComponents(project,*node);
                if (edit.section=="spawner" && edit.field=="asset" && !edit.value.get_ref<const std::string&>().empty())
                    combatPrefab(project,edit.value);
            }
            if (edit.section.empty()) {
                if (type=="Interface" && edit.field=="asset" && !edit.value.get_ref<const std::string&>().empty()) {
                    const auto file=project.asset(edit.value);
                    if (file.extension()!=".ui" || uiDocument(file).version==1) interfaceElements(file,UiRole::Rpg);
                    if (node->contains("novelView")) textNovelView(file);
                    for (const auto& owner:data.at("objects"))
                        if (owner.value("viewCanvas",std::string{})==id) textNovelView(file);
                }
                if (type=="VisualNovel" && (edit.field=="viewCanvas" || edit.field=="asset")) {
                    if (const auto* canvas=novelViewCanvas(data.at("objects"),*node)) {
                        if (!isTextNovel(readText(project.asset(node->at("asset")))))
                            throw std::runtime_error("Canvas сцены требует текстовый сценарий");
                        textNovelView(project.asset(canvas->at("asset")));
                    }
                }
                if (type=="VisualNovel" && (edit.field=="layout" || edit.field=="mode")) {
                    const auto layout=node->value("layout",std::string{});
                    const auto mode=node->value("mode",std::string{"modal"});
                    novelMode(mode);
                    if (!layout.empty()) {
                        const auto asset=node->value("asset",std::string{});
                        if (!asset.empty() && isTextNovel(readText(project.asset(asset)))) textNovelView(project.asset(layout));
                        else interfaceElements(project.asset(layout),novelUiRole(mode));
                    }
                }
            }
            if (edit.field=="asset" && (edit.section=="sprite" || sceneObjectType(*node)=="Furniture")) {
                const auto asset=edit.value.get<std::string>();
                if (edit.section=="sprite" && type=="Player" && !asset.empty() && fs::path(asset).extension()!=".png" &&
                    fs::path(asset).extension()!=".PNG") throw std::runtime_error("Для спрайта игрока выберите PNG");
                if (!asset.empty() && fs::path(asset).extension()==".furniture")
                    target["orientation"]=furnitureOrientation(project,readJson(project.asset(asset)));
            }
            if (edit.section=="sprite") {
                const auto file=target.value("asset",std::string{});
                const auto extension=fs::path(file).extension();
                if (!file.empty() && extension!=".png" && extension!=".PNG" && extension!=".furniture")
                    throw std::runtime_error("Выберите PNG или .furniture");
                if (edit.field=="placement" || edit.field=="orientation" || edit.field=="asset" ||
                    edit.field=="width" || edit.field=="height")
                    validateSpritePlacement(project,*node,data,edit.field=="placement");
            } else if (edit.section=="audioSource") validateObjectAudio(project,*node,data);
            else if (edit.section=="lightSource") readObjectLight(*node);
            else if (sceneObjectType(*node)=="Light2D" || sceneObjectType(*node)=="Light") readMapLight(*node);
            else if (edit.field=="openWhen" && !edit.value.is_null()) {
                if (!variable(readVariableRef(edit.value),game,variableDefaults(data)).is_boolean())
                    throw std::runtime_error("Дверь должна ссылаться на логическую переменную");
            }
        }
    });
}

}
