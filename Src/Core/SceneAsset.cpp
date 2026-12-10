#include "Core/SceneAsset.hpp"

#include <algorithm>

namespace cn {
namespace {

struct ComponentRule {
    std::string_view name;
    bool world;
};

constexpr ComponentRule components[]={
    {"script",false},{"audioSource",false},{"on_interaction",false},{"novelView",false},
    {"sprite",true},{"animation",true},{"collider",true},{"lightSource",true},
    {"camera",true},{"followObject",true},{"crtScanlines",true},{"player",true},
    {"movement",true},{"wall",true},{"tileLayer",true},{"tile",true},{"smartTile",true},
    {"health",true},{"attack",true},{"navigationAgent",true},{"loot",true},{"spawner",true},
    {"itemPickup",true},{"door",true},{"shadowCaster",true},{"trigger",true},{"interaction2D",true},{"mapItems",true},
    {"routine",true},{"portable",true},{"container",true},{"containerWorld",true},{"itemWorld",true},{"inventoryMagnet",true},{"carry",true},{"resourceNode",true},{"craftStation",true},{"buildZone",true},{"buildDesk",true},
};

SceneObjectKind parseKind(const Json& value) {
    for (const auto kind:{SceneObjectKind::SceneObject,SceneObjectKind::WorldObject,SceneObjectKind::CanvasObject,SceneObjectKind::Map2D})
        if (jsonStringEquals(value,sceneObjectKindName(kind))) return kind;
    throw std::runtime_error("Unknown scene object kind: "+value.dump());
}

std::string_view defaultType(SceneObjectKind kind) {
    if (kind==SceneObjectKind::CanvasObject) return "Interface";
    if (kind==SceneObjectKind::Map2D) return "Map2D";
    return "Object";
}

bool worldChildren(const Json& object,bool inherited) {
    const auto type=object.value("type",std::string{});
    return inherited || type=="Map2D" || type=="TopDownMechanic";
}

void checkKind(const Json& node,SceneObjectKind kind) {
    const auto type=node.value("type",std::string(defaultType(kind)));
    if ((type=="Interface")!=(kind==SceneObjectKind::CanvasObject) || (type=="Map2D")!=(kind==SceneObjectKind::Map2D))
        throw std::runtime_error("Object kind and role disagree on "+node.value("id",std::string{}));
}

void decodeObjects(Json& objects) {
    if (!objects.is_array()) throw std::runtime_error("Scene objects must be an array");
    for (auto& object:objects) {
        const auto id=object.value("id",std::string{});
        if (!object.contains("kind")) throw std::runtime_error("Missing scene object kind on "+id);
        const auto kind=parseKind(object.at("kind"));
        checkKind(object,kind);
        if (!object.contains("type")) object["type"]=defaultType(kind);
        for (const auto& rule:components) if (object.contains(rule.name))
            throw std::runtime_error("Put scene component "+std::string(rule.name)+" in components on "+id);
        if (auto part=object.find("components");part!=object.end()) {
            if (!part->is_object()) throw std::runtime_error("Scene components must be an object on "+id);
            auto fields=std::move(*part);
            object.erase(part);
            for (auto& [key,value]:fields.items()) {
                if (std::ranges::find(components,key,&ComponentRule::name)==std::end(components))
                    throw std::runtime_error("Unknown scene component "+key+" on "+id);
                if (object.contains(key)) throw std::runtime_error("Duplicate scene component "+key+" on "+id);
                if (!componentSupportsObject(key,kind)) throw std::runtime_error("Component "+key+" is unavailable on "+id);
                object[key]=std::move(value);
            }
        }
        if (object.contains("children")) decodeObjects(object.at("children"));
    }
}

void encodeObjects(Json& objects,bool inheritedWorld,bool upgrading) {
    if (!objects.is_array()) throw std::runtime_error("Scene objects must be an array");
    for (auto& object:objects) {
        const auto id=object.value("id",std::string{});
        if (object.contains("components") || (upgrading && object.contains("kind")))
            throw std::runtime_error("Reserved v2 object field on "+id);
        const auto kind=sceneObjectKind(object,inheritedWorld);
        checkKind(object,kind);
        const auto childrenInWorld=worldChildren(object,inheritedWorld);
        if (object.contains("children")) encodeObjects(object.at("children"),childrenInWorld,upgrading);
        object["kind"]=sceneObjectKindName(kind);
        if (object.value("type",std::string{})==defaultType(kind)) object.erase("type");
        auto fields=Json::object();
        for (const auto& rule:components) if (auto field=object.find(rule.name);field!=object.end()) {
            if (!componentSupportsObject(rule.name,kind))
                throw std::runtime_error("Component "+std::string(rule.name)+" is unavailable on "+id);
            fields[std::string(rule.name)]=std::move(*field);
            object.erase(field);
        }
        if (!fields.empty()) object["components"]=std::move(fields);
    }
}

}

std::string_view sceneObjectKindName(SceneObjectKind kind) {
    switch (kind) {
        case SceneObjectKind::SceneObject: return "sceneObject";
        case SceneObjectKind::WorldObject: return "worldObject";
        case SceneObjectKind::CanvasObject: return "canvasObject";
        case SceneObjectKind::Map2D: return "map2d";
    }
    throw std::logic_error("Unknown scene object kind");
}

SceneObjectKind sceneObjectKind(const Json& object,bool worldContext) {
    if (const auto kind=object.find("kind");kind!=object.end()) return parseKind(*kind);
    const auto type=object.value("type",std::string{});
    if (type=="Interface") return SceneObjectKind::CanvasObject;
    if (type=="Map2D") return SceneObjectKind::Map2D;
    if (type=="TopDownMechanic" || type=="VisualNovel" || type=="Group") return SceneObjectKind::SceneObject;
    if (worldContext || object.contains("x") || object.contains("y") || type=="Camera" || type=="Player" ||
        type=="Furniture" || type=="Trigger" || type=="Door2D" || type=="Light" || type=="Light2D" ||
        type=="ShadowCaster2D" || type=="Interaction2D" || type=="TileMap2D" ||
        std::ranges::any_of(components,[&](const auto& rule){ return rule.world && object.contains(rule.name); }))
        return SceneObjectKind::WorldObject;
    return SceneObjectKind::SceneObject;
}

bool componentSupportsObject(std::string_view component,SceneObjectKind kind) {
    if (component=="novelView") return kind==SceneObjectKind::CanvasObject;
    const auto rule=std::ranges::find(components,component,&ComponentRule::name);
    return rule==std::end(components) || !rule->world || kind==SceneObjectKind::WorldObject || kind==SceneObjectKind::Map2D;
}

void decodeSceneAsset(Json& scene) {
    const auto version=scene.at("schema");
    if (version==1) return;
    if (version!=sceneSchemaVersion) throw std::runtime_error("Unsupported scene schema: "+version.dump());
    decodeObjects(scene.at("objects"));
}

Json encodeSceneAsset(Json scene) {
    if (scene.at("schema")==sceneSchemaVersion) encodeObjects(scene.at("objects"),false,false);
    return scene;
}

Json upgradeSceneAsset(Json scene) {
    if (scene.at("schema")==sceneSchemaVersion) {
        auto decoded=scene;
        decodeSceneAsset(decoded);
        return scene;
    }
    if (scene.at("schema")!=1) throw std::runtime_error("Unsupported scene schema: "+scene.at("schema").dump());
    encodeObjects(scene.at("objects"),false,true);
    scene["schema"]=sceneSchemaVersion;
    return scene;
}

}
