#include "Core/GameScreen.hpp"

#include "Core/Interface.hpp"

#include <algorithm>
#include <cmath>

namespace cn {
namespace {

std::string layerLabel(std::size_t index) {
    return "Game Screen layer " + std::to_string(index+1);
}

const Json* findActiveObject(const Json& objects,std::string_view id) {
    for (const auto& object:objects) {
        if (!object.value("enabled",true)) continue;
        if (jsonStringEquals(object.at("id"),id)) return &object;
        if (object.contains("children"))
            if (const auto* found=findActiveObject(object.at("children"),id)) return found;
    }
    return nullptr;
}

bool isNovelView(const Json& objects,std::string_view id) {
    for (const auto& object:objects) {
        if (sceneObjectType(object)=="VisualNovel" && object.value("viewCanvas",std::string{})==id)
            return true;
        if (object.contains("children") && isNovelView(object.at("children"),id)) return true;
    }
    return false;
}

}

const ScreenLayer* GameScreen::camera() const {
    const auto found=std::ranges::find(layers,ScreenLayerKind::Camera,&ScreenLayer::kind);
    return found==layers.end()?nullptr:&*found;
}

const ScreenLayer* GameScreen::canvas(std::string_view id) const {
    const auto found=std::ranges::find_if(layers,[&](const auto& layer){
        return layer.kind==ScreenLayerKind::Canvas && layer.object==id;
    });
    return found==layers.end()?nullptr:&*found;
}

bool GameScreen::containsCanvas(std::string_view id) const { return canvas(id)!=nullptr; }
bool GameScreen::usesViewports() const {
    return std::ranges::any_of(layers,[](const auto& layer){ return layer.viewport || !layer.targetCamera.empty(); });
}

std::optional<GameScreen> readGameScreen(const Json& scene) {
    const auto screen=scene.find("gameScreen");
    if (screen==scene.end()) return std::nullopt;
    if (!screen->is_object() || !screen->contains("layers") || !screen->at("layers").is_array())
        throw std::runtime_error("Game Screen requires a layers array");
    GameScreen result;
    std::set<std::string,std::less<>> targets;
    for (const auto& entry:screen->at("layers")) {
        const auto label=layerLabel(result.layers.size());
        if (!entry.is_object() || !entry.contains("kind") || !entry.at("kind").is_string() ||
            !entry.contains("object") || !entry.at("object").is_string() || entry.at("object")=="")
            throw std::runtime_error(label+" requires a kind and a scene object ID");
        const auto& id=entry.at("object").get_ref<const std::string&>();
        const auto& kind=entry.at("kind").get_ref<const std::string&>();
        if (!targets.insert(id).second) throw std::runtime_error(label+" duplicates scene object "+id);
        if (kind=="camera") {
            ScreenLayer layer{ScreenLayerKind::Camera,id};
            if (entry.contains("viewport")) {
                const auto& rect=entry.at("viewport");
                if (!rect.is_array() || rect.size()!=4 || std::ranges::any_of(rect,[](const auto& value){ return !value.is_number(); }))
                    throw std::runtime_error(label+" has an invalid viewport: "+id);
                const auto bounds=rect.get<ScreenViewport>();
                const auto [x,y,width,height]=bounds;
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
                    x<0 || y<0 || width<=0 || height<=0 || x+width>1.f || y+height>1.f)
                    throw std::runtime_error(label+" requires normalized viewport bounds within the screen: "+id);
                layer.viewport=bounds;
            } else if (std::ranges::any_of(result.layers,[](const auto& item){
                return item.kind==ScreenLayerKind::Camera && !item.viewport;
            })) throw std::runtime_error(label+" adds a second camera without a viewport: "+id);
            if (entry.contains("targetCamera")) throw std::runtime_error(label+" cannot target another camera: "+id);
            result.layers.push_back(std::move(layer));
        } else if (kind=="canvas") {
            if (entry.contains("viewport")) throw std::runtime_error(label+" must target a camera to use its viewport: "+id);
            if (entry.contains("targetCamera") && !entry.at("targetCamera").is_string())
                throw std::runtime_error(label+" has an invalid target camera: "+id);
            result.layers.push_back({ScreenLayerKind::Canvas,id,{},entry.value("targetCamera",std::string{})});
        }
        else throw std::runtime_error(label+" has an unknown kind for "+id+": "+kind);
    }
    for (const auto& layer:result.layers) if (!layer.targetCamera.empty()) {
        const auto camera=std::ranges::find(result.layers,layer.targetCamera,&ScreenLayer::object);
        if (camera==result.layers.end() || camera->kind!=ScreenLayerKind::Camera)
            throw std::runtime_error("Game Screen Canvas "+layer.object+" targets a missing camera: "+layer.targetCamera);
    }
    return result;
}

Json writeGameScreen(const GameScreen& screen) {
    auto layers=Json::array();
    for (const auto& layer:screen.layers) {
        Json entry={{"kind",layer.kind==ScreenLayerKind::Camera?"camera":"canvas"},{"object",layer.object}};
        if (layer.viewport) entry["viewport"]=*layer.viewport;
        if (!layer.targetCamera.empty()) entry["targetCamera"]=layer.targetCamera;
        layers.push_back(std::move(entry));
    }
    return {{"layers",std::move(layers)}};
}

void validateGameScreen(const Project& project,const Json& scene,const GameScreen& screen) {
    const auto& objects=scene.at("objects");
    for (std::size_t i=0;i<screen.layers.size();++i) {
        const auto& layer=screen.layers[i];
        const auto label=layerLabel(i)+" ("+layer.object+")";
        const auto* target=findNode(objects,layer.object);
        if (!target) throw std::runtime_error(label+" references a missing scene object");
        if (layer.kind==ScreenLayerKind::Camera) {
            if (!hasCameraComponent(*target)) throw std::runtime_error(label+" requires an object with Camera");
            const auto* owner=sceneOwner(objects,layer.object);
            if (owner && sceneObjectType(*owner)!="Map2D")
                throw std::runtime_error(label+" requires a camera in the scene or its 2D world");
            continue;
        }
        if (sceneObjectType(*target)!="Interface" || isNovelView(objects,layer.object))
            throw std::runtime_error(label+" requires a scene Canvas independent of the novel view");
        const auto path=project.asset(target->value("asset",std::string{}));
        if (path.extension()!=".ui") throw std::runtime_error(label+" requires a version 2 RPG Canvas");
        try {
            if (uiDocument(path,UiRole::Rpg).version!=2) throw std::runtime_error("Expected a version 2 RPG Canvas");
        } catch (const std::exception& error) {
            throw std::runtime_error(label+": "+error.what());
        }
    }
}

const Json* legacySceneCamera(const Json& objects,const Json* activeMap) {
    if (const auto* mechanic=activeMap?topDownMechanic(objects,activeMap->at("id").get_ref<const std::string&>()):nullptr)
        return mechanicMainCamera(objects,*mechanic,true);
    if (!activeMap)
        if (const auto* camera=maplessMechanicCamera(objects,true)) return camera;
    const Json* last=nullptr;
    const auto visit=[&](auto& self,const Json& nodes)->void {
        for (const auto& object:nodes) {
            if (!object.value("enabled",true)) continue;
            const auto type=sceneObjectType(object);
            if (type=="TopDownMechanic" || (type=="Map2D" && &object!=activeMap)) continue;
            if (hasCameraComponent(object)) last=&object;
            if (object.contains("children")) self(self,object.at("children"));
        }
    };
    visit(visit,objects);
    return last || activeMap?last:maplessMechanicCamera(objects);
}

const Json* activeScreenCamera(const Json& objects,const Json* activeMap,std::string_view id) {
    const auto* target=findActiveObject(objects,id);
    if (!target) return nullptr;
    const auto* owner=sceneOwner(objects,id);
    return !owner || owner==activeMap?target:nullptr;
}

GameScreen inheritedGameScreen(const Project& project,const Json& scene,const Json* activeMap) {
    GameScreen result;
    const auto& objects=scene.at("objects");
    if (const auto* camera=legacySceneCamera(objects,activeMap))
        result.layers.push_back({ScreenLayerKind::Camera,camera->at("id")});
    std::vector<std::pair<int,ScreenLayer>> canvases;
    for (const auto& object:objects) {
        const auto& id=object.at("id").get_ref<const std::string&>();
        if (sceneObjectType(object)!="Interface" || isNovelView(objects,id)) continue;
        const auto file=project.asset(object.value("asset",std::string{}));
        if (file.extension()!=".ui" || !fs::is_regular_file(file)) continue;
        auto layout=uiDocument(file);
        if (layout.version!=2 || layout.role!=UiRole::Rpg) continue;
        applyCanvasSettings(layout,object.value("canvas",Json::object()));
        canvases.emplace_back(layout.order,ScreenLayer{ScreenLayerKind::Canvas,id});
    }
    std::ranges::stable_sort(canvases,{},&decltype(canvases)::value_type::first);
    for (auto& [order,layer]:canvases) result.layers.push_back(std::move(layer));
    return result;
}

}
