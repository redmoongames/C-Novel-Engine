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
    if (key!="sprite" && key!="collider" && key!="audioSource" && key!="lightSource" && key!="on_interaction" &&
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
            if (const auto* map=cn::findMap2D(data.at("objects"))) {
                const auto grid=cn::loadMap2D(project,*map);
                const auto at=cn::studio::snapToGrid(grid,*node,node->at("x"),node->at("y"));
                cn::studio::setObjectPosition(*node,at.x,at.y);
            }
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

void convertFurniture(const Project& project,Document& document,const std::string& idName) {
    if (project.locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    document.change([&](Json& data) {
        auto& objects=data.at("objects");
        auto* node=cn::findNode(objects,idName);
        const auto* map=cn::findMap2D(objects);
        if (!node || node->at("type")!="Furniture" || !map || !cn::findNode(map->at("children"),idName))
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

void placeFurnitureAsset(const Project& project, Document& document, const std::string& file, const std::string& id) {
    const auto asset=cn::readJson(project.asset(file));
    const auto orientation=cn::studio::furnitureOrientation(project,asset);
    const auto cells=cn::furnitureCells(asset,orientation);
    const auto kind=cn::furnitureKind(asset);
    document.change([&](Json& data) {
        auto& root=data.at("objects");
        const auto* map=cn::findMap2D(root);
        if (!map) throw std::runtime_error("Откройте редактируемую 2D-карту");
        auto* target=cn::findNode(root,map->at("id").get<std::string>());
        auto world=cn::loadMap2D(project,*map);
        cn::studio::applyPlacementVariables(world,cn::variableDefaults(project.data),cn::variableDefaults(data));
        const auto position=cn::studio::nearestFurniturePosition(world,kind,cells,world.spawn,false);
        if (!position) throw std::runtime_error("Рядом с точкой появления нет подходящего места для этого объекта");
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
    const auto* node=findMap2D(document.data.at("objects"));
    if (!node) throw std::runtime_error("Откройте сцену с картой Tiled");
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
    document.change([&](Json& data) {
        const auto* map=findMap2D(data.at("objects"));
        if (!map) return;
        auto* node=findNode(data.at("objects"),map->at("id").get<std::string>());
        const auto source=readJson(project.asset(node->at("asset")));
        const auto width=source.at("width").get<int>();
        if (x<0 || y<0 || x>=width || y>=source.at("height").get<int>()) return;
        const auto& layers=source.at("layers");
        const auto match=std::find_if(layers.begin(),layers.end(),[&](const auto& entry){
            return entry.value("name",std::string{})==layer && entry.value("type",std::string{})=="tilelayer";
        });
        if (match==layers.end()) throw std::runtime_error("Слой тайлов не найден");
        const auto index=y*width+x;
        if (layer=="walls" && (!gid || !match->at("data").at(index).get<std::uint32_t>()))
            throw std::runtime_error("Облицовка меняется только на существующей стене");
        (*node)["tileEdits"][layer][std::to_string(index)]=gid;
    });
}

}
