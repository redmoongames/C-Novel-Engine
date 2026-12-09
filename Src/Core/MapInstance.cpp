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
    std::set<std::string,std::less<>> projected{rootId};
    const auto record=[&](const std::string& id) {
        const auto mapped=projectId(id);
        if (id.empty() || mapped.empty() || !ids.emplace(id,mapped).second || !projected.insert(mapped).second)
            throw std::runtime_error("Duplicate or empty Map 2D object ID: "+id);
    };
    const auto indexObjects=[&](auto& self,const Json& node)->void {
        if (node.contains("children")) for (const auto& child:node.at("children")) {
            record(child.at("id").get_ref<const std::string&>());
            self(self,child);
        }
    };
    indexObjects(indexObjects,object);
    const auto folders=resource.find("editorFolders");
    if (folders!=resource.end()) for (const auto& [id,folder]:folders->items())
        if (folder.at("owner")==oldRoot) record(id);

    const auto translate=[&](const std::string& id) {
        const auto found=ids.find(id);
        return found==ids.end()?id:found->second;
    };
    const auto apply=[&](auto& self,Json& node)->void {
        node["id"]=ids.at(node.at("id").get_ref<const std::string&>());
        rewriteObjectLinks(node,[&](const std::string& target,const char*){ return translate(target); });
        for (const auto* field:{"on_interaction","on_enter"}) {
            const auto actions=node.find(field);
            if (actions==node.end() || !actions->is_array()) continue;
            for (auto& action:*actions)
                if (action.is_object() && action.value("type","")=="load_scene" && !sceneId.empty() &&
                    action.value("target","")==sceneId && action.value("map","")==oldRoot) action["map"]=rootId;
        }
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

void instantiateMapObjects(Json& resource,const Json& instance,std::string_view sceneId,bool scoped) {
    const auto id=instance.at("id").get<std::string>();
    const auto prefix=objectPrefix(id);
    const auto aliases=instance.value("mapObjectAliases",Json::object());
    if (!aliases.is_object()) throw std::runtime_error("Invalid Map 2D object aliases on "+id);
    for (const auto& alias:aliases)
        if (!alias.is_string()) throw std::runtime_error("Invalid Map 2D object aliases on "+id);
    projectMapObjects(resource,id,sceneId,[&](const std::string& local) {
        return scoped?aliases.value(local,prefix+local):local;
    });
}

Json storeMapObjects(Json& resource,const std::string& resourceId,std::string_view sceneId,bool scoped) {
    auto aliases=Json::object();
    if (!scoped && resource.at("object").at("id")==resourceId) return aliases;
    const auto prefix=objectPrefix(resource.at("object").at("id").get_ref<const std::string&>());
    projectMapObjects(resource,resourceId,sceneId,[&](const std::string& id) {
        if (!scoped) return id;
        if (id.starts_with(prefix)) return id.substr(prefix.size());
        // An editor-created object keeps its scene ID in the authoring instance.
        const auto local="@new:"+prefix+id;
        aliases[local]=id;
        return local;
    });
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
