#include "Core/Combat.hpp"
#include "Core/Inventory.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/MapPlacement.hpp"

namespace cn::studio {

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
        key!="itemPickup" && !isCombatComponent(key))
        throw std::runtime_error("Неизвестный компонент Object: "+key);
    document.change([&](Json& data) {
        auto* node=cn::findNode(data.at("objects"),idName);
        if (!node || node->at("type")!="Object") throw std::runtime_error("Выберите Object на карте");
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
    if (node->contains("roomLayout")) {
        const auto map=loadMap2D(project,*node);
        if (std::ranges::any_of(map.atlases,[&](const auto& atlas){return atlas.definition==definition;})) return false;
        throw std::runtime_error("Для комнат используйте тайлсеты совместимого набора");
    }
    const auto map=loadMap2D(project,*node);
    if (!map.tiled) throw std::runtime_error("Выберите карту Tiled");
    const auto location=fs::canonical(definition);
    std::uint32_t first=1;
    for (const auto& atlas : map.atlases) {
        if (fs::weakly_canonical(atlas.definition)==location) return false;
        first=std::max(first,atlas.first+atlas.count);
    }
    const auto mapId=node->at("id").get<std::string>();
    document.change([&](Json& data) {
        auto* edited=findNode(data.at("objects"),mapId);
        (*edited)["extraTilesets"].push_back({{"source",asset},{"firstgid",first}});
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
                std::span<const RoomCell> cells,std::uint32_t gid) {
    const auto* map=editingMap(document);
    if (!map || cells.empty()) return;
    const auto mapId=map->at("id").get<std::string>();
    const auto atlasId=gid & 0x0fffffffu;
    if (map->contains("roomLayout")) {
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
            const auto root=project.asset(map->at("asset")).parent_path();
            override={{"tileset",tileset->definition.lexically_relative(root).generic_string()},{"index",atlasId-tileset->first}};
        }
        document.change([&](Json& data) {
            auto& target=(*findNode(data.at("objects"),mapId))["roomLayout"];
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
        auto* node=findNode(data.at("objects"),mapId);
        const auto source=readJson(project.asset(node->at("asset")));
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
            if (layer=="walls" && (!gid || !match->at("data").at(index).get<std::uint32_t>())) {
                if (cells.size()==1) throw std::runtime_error("Облицовка меняется только на существующей стене");
                continue;
            }
            (*node)["tileEdits"][layer][std::to_string(index)]=gid;
        }
    });
}

}
