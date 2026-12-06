#include "Core/Combat.hpp"
#include "Studio/InspectorEditing.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Core/Inventory.hpp"

#include "Core/Interface.hpp"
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
    const auto type=sceneObjectType(node);
    const auto oldX=node.value("x",type=="Camera"?node.value("width",480.)/2.:0.);
    const auto oldY=node.value("y",type=="Camera"?node.value("height",270.)/2.:0.);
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
    if (!map || map->at("type")!="Map2D" || !map->contains("children") || !findNode(map->at("children"),id)) return;
    const auto visible=loadMap2D(project,*map);
    const auto object=movingObject(visible,node);
    auto backdrop=loadMap2D(project,*map,id);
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
    if (edit.value.is_null() && (edit.field=="enabledWhen" || edit.field=="openWhen"))
        node.erase(edit.field);
    else node[edit.field]=edit.value;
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
                    if (const auto* owner=sceneOwner(data.at("objects"),id)) loadMap2D(project,*owner);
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
                if (asset.extension()!=".ui" || uiDocument(asset,UiRole::Rpg).version!=2)
                    throw std::runtime_error("Настройки экземпляра требуют .ui версии 2");
                if (edit.field=="reset") node->erase("canvas");
                else setProperty((*node)["canvas"],edit);
                continue;
            }
            auto& target=edit.section.empty()?*node:node->at(edit.section);
            setProperty(target,edit);
            if (edit.section=="wall") {
                readWallComponent(*node);
                if (const auto* owner=sceneOwner(data.at("objects"),id)) loadMap2D(project,*owner);
            }
            if (edit.section=="itemPickup") readItemPickup(*node,readItemCatalog(project));
            if (isCombatComponent(edit.section)) {
                validateCombatComponents(project,*node);
                if (edit.section=="spawner" && edit.field=="asset" && !edit.value.get_ref<const std::string&>().empty())
                    combatPrefab(project,edit.value);
            }
            if (edit.section.empty()) {
                const auto type=sceneObjectType(*node);
                if (type=="Interface" && edit.field=="asset" && !edit.value.get_ref<const std::string&>().empty())
                    interfaceElements(project.asset(edit.value),UiRole::Rpg);
                if (type=="VisualNovel" && (edit.field=="layout" || edit.field=="mode")) {
                    const auto layout=node->value("layout",std::string{});
                    if (!layout.empty()) interfaceElements(project.asset(layout),novelUiRole(node->value("mode",std::string{"modal"})));
                }
            }
            if (edit.field=="asset" && (edit.section=="sprite" || sceneObjectType(*node)=="Furniture")) {
                const auto asset=edit.value.get<std::string>();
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
            } else if (edit.field=="asset" && sceneObjectType(*node)=="Map2D") {
                if (edit.value.get<std::string>().empty()) throw std::runtime_error("Выберите файл карты");
                loadMap2D(project,*node);
            }
        }
    });
}

}
