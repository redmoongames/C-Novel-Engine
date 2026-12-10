#include "Core/MapInstance.hpp"

#include "Core/Gameplay.hpp"

#include <cmath>
#include <map>
#include <stdexcept>

namespace cn {
namespace {

std::string objectPrefix(std::string_view instance) {
    return "@map:"+std::to_string(instance.size())+":"+std::string(instance)+":";
}

void projectMapObjects(Json& resource,const std::string& rootId,std::string_view sceneId,
                       const std::function<std::string(const std::string&)>& projectId) {
    auto& object=resource.at("object");
    const auto oldRoot=object.at("id").get<std::string>();
    std::map<std::string,std::string,std::less<>> ids{{oldRoot,rootId}};
    std::map<std::string,std::string,std::less<>> projected{{rootId,"Map2D"}};
    const auto record=[&](const std::string& id,const std::string& type) {
        const auto mapped=projectId(id);
        if (id.empty() || mapped.empty()) throw std::runtime_error("Empty Map 2D object ID on "+type);
        if (const auto older=ids.find(id);older!=ids.end())
            throw std::runtime_error("Duplicate Map 2D object ID: "+id+" ("+projected.at(older->second)+" and "+type+")");
        const auto [used,added]=projected.emplace(mapped,type);
        if (!added) throw std::runtime_error("Duplicate Map 2D object ID: "+id+" ("+used->second+" and "+type+")");
        ids.emplace(id,mapped);
    };
    const auto indexObjects=[&](auto& self,const Json& node)->void {
        if (node.contains("children")) for (const auto& child:node.at("children")) {
            const auto type=sceneObjectType(child);
            record(child.at("id").get_ref<const std::string&>(),type=="Interface"?"Canvas":type);
            self(self,child);
        }
    };
    indexObjects(indexObjects,object);
    const auto folders=resource.find("editorFolders");
    if (folders!=resource.end()) for (const auto& [id,folder]:folders->items())
        if (folder.at("owner")==oldRoot) record(id,"EditorFolder");

    const auto translate=[&](const std::string& id) {
        const auto found=ids.find(id);
        return found==ids.end()?id:found->second;
    };
    const auto apply=[&](auto& self,Json& node)->void {
        node["id"]=ids.at(node.at("id").get_ref<const std::string&>());
        rewriteObjectLinks(node,[&](const std::string& target,const char*){ return translate(target); });
        rewriteMapSceneLinks(node,sceneId,sceneId,[&](const std::string& map) {
            return map==oldRoot?&rootId:nullptr;
        });
        if (node.contains("children")) for (auto& child:node.at("children")) self(self,child);
    };
    apply(apply,object);
    if (folders==resource.end()) return;
    auto updated=Json::object();
    for (auto& [id,folder]:folders->items()) if (folder.at("owner")==oldRoot) {
        folder["owner"]=rootId;
        folder["parent"]=translate(folder.at("parent").get_ref<const std::string&>());
        for (auto& member:folder.at("members")) member=translate(member.get_ref<const std::string&>());
        updated[ids.at(id)]=std::move(folder);
    }
    if (updated.empty()) resource.erase("editorFolders");
    else *folders=std::move(updated);
}

}

void rewriteMapSceneLinks(Json& node,std::string_view sourceScene,std::string_view destinationScene,
                          const std::function<const std::string*(const std::string&)>& replacement) {
    if (sourceScene.empty()) return;
    const auto apply=[&](Json& actions) {
        if (!actions.is_array()) return;
        for (auto& action:actions) {
            if (!action.is_object() || action.value("type","")!="load_scene" ||
                action.value("target","")!=sourceScene || !action.contains("map")) continue;
            if (const auto* target=replacement(action.at("map").get_ref<const std::string&>())) {
                action["map"]=*target;
                action["target"]=destinationScene;
            }
        }
    };
    for (const auto* field:{"on_interaction","on_enter"}) {
        const auto actions=node.find(field);
        if (actions!=node.end()) apply(*actions);
    }
    if (const auto states=node.find("states");states!=node.end() && states->is_array())
        for (auto& state:*states)
            if (state.contains("interaction")) apply(state.at("interaction"));
}

Json instantiateMapObjects(Json& resource,const Json& instance,std::string_view sceneId,bool scoped) {
    const auto id=instance.at("id").get<std::string>();
    const auto prefix=objectPrefix(id);
    auto aliases=instance.value("mapObjectAliases",Json::object());
    if (!aliases.is_object()) throw std::runtime_error("Invalid Map 2D object aliases on "+id);
    for (const auto& alias:aliases)
        if (!alias.is_string()) throw std::runtime_error("Invalid Map 2D object aliases on "+id);
    auto activeAliases=Json::object();
    projectMapObjects(resource,id,sceneId,[&](const std::string& local) {
        if (!scoped) return local;
        const auto alias=aliases.find(local);
        if (alias==aliases.end()) return prefix+local;
        activeAliases[local]=*alias;
        return alias->get<std::string>();
    });
    if (!scoped) return aliases;
    return activeAliases;
}

Json storeMapObjects(Json& resource,const std::string& resourceId,std::string_view sceneId,bool scoped,const Json& instanceAliases) {
    auto aliases=Json::object();
    if (!scoped && resource.at("object").at("id")==resourceId) return instanceAliases;
    std::map<std::string,std::string,std::less<>> localIds;
    if (scoped)
        for (const auto& [local,id]:instanceAliases.items())
            localIds.emplace(id.get<std::string>(),local);
    const auto prefix=objectPrefix(resource.at("object").at("id").get_ref<const std::string&>());
    projectMapObjects(resource,resourceId,sceneId,[&](const std::string& id) {
        if (!scoped) return id;
        if (const auto alias=localIds.find(id);alias!=localIds.end()) {
            aliases[alias->second]=id;
            return alias->second;
        }
        if (id.starts_with(prefix)) return id.substr(prefix.size());
        // An editor-created object keeps its scene ID in the authoring instance.
        const auto local="@new:"+prefix+id;
        aliases[local]=id;
        return local;
    });
    if (!scoped) return instanceAliases;
    return aliases;
}

void validateMapSpawnPoints(const Json& points) {
    if (!points.is_object()) throw std::runtime_error("Map 2D spawnPoints must be an object");
    for (const auto& [name,point]:points.items())
        if (name.empty() || !point.is_array() || point.size()!=2 || !point.at(0).is_number() || !point.at(1).is_number() ||
            !std::isfinite(point.at(0).get<float>()) || !std::isfinite(point.at(1).get<float>()))
            throw std::runtime_error("Invalid Map 2D spawn point: "+name);
}

}
