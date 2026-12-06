#include "Studio/HierarchyEditing.hpp"
#include "World/Map2D.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>

namespace cn::studio {
namespace {

using ObjectIds=std::set<std::string,std::less<>>;

void collectCopies(const Json& nodes, const ObjectIds& requested, Json& copies) {
    for (const auto& node : nodes) {
        if (requested.contains(node.at("id").get_ref<const std::string&>())) copies.push_back(node);
        else if (node.contains("children")) collectCopies(node.at("children"),requested,copies);
    }
}

template<class Item, class Visit>
void visitObjects(Item& nodes, const Visit& visit) {
    for (auto& node : nodes) {
        visit(node);
        if (node.contains("children")) visitObjects(node.at("children"),visit);
    }
}

void collectIds(const Json& nodes, ObjectIds& ids) {
    visitObjects(nodes,[&](const Json& node){ ids.insert(node.at("id").get<std::string>()); });
}

bool linksToObject(std::string_view action) {
    return action=="start_novel" || action=="toggle_light" || action=="play_audio" ||
           action=="stop_audio" || action=="set_audio_enabled";
}

template<class Rewrite>
void rewriteObjectLinks(Json& node, const Rewrite& rewrite) {
    for (const auto* field : {"on_interaction","on_enter"}) {
        if (!node.contains(field)) continue;
        auto& actions=node.at(field);
        if (!actions.is_array()) continue;
        for (auto action=actions.begin();action!=actions.end();) {
            if (linksToObject(action->value("type",std::string{})) && action->contains("target")) {
                const auto target=rewrite(action->at("target").get<std::string>());
                if (target.empty()) {
                    action=actions.erase(action);
                    continue;
                }
                (*action)["target"]=target;
            }
            ++action;
        }
    }

    if (node.contains("novel") && node.at("novel").is_string()) {
        const auto target=rewrite(node.at("novel").get<std::string>());
        if (target.empty()) node.erase("novel");
        else node["novel"]=target;
    }
    const auto legacy=node.value("action",std::string{});
    const auto space=legacy.find(' ');
    if (space==std::string::npos || !linksToObject(legacy.substr(0,space))) return;
    const auto target=rewrite(legacy.substr(space+1));
    if (target.empty()) node.erase("action");
    else node["action"]=legacy.substr(0,space+1)+target;
}

std::string nextId(ObjectIds& used,const std::string& original) {
    const auto base=original+"-copy";
    if (used.insert(base).second) return base;
    for (std::size_t n=2;;++n) {
        const auto id=base+"-"+std::to_string(n);
        if (used.insert(id).second) return id;
    }
}

void keepTiledLightAliasesOnCopiedMaps(Json& nodes,bool insideMap=false) {
    for (auto& node : nodes) {
        const auto type=sceneObjectType(node);
        if (!insideMap) {
            if (type=="Light2D" || type=="Light") node.erase("source");
            if (node.contains("lightSource")) node.at("lightSource").erase("source");
        }
        if (node.contains("children")) keepTiledLightAliasesOnCopiedMaps(node.at("children"),insideMap || type=="Map2D");
    }
}

std::vector<std::string> regenerateIds(Json& copies,const Json& destination) {
    ObjectIds used{"scene"};
    collectIds(destination,used);
    std::map<std::string,std::string,std::less<>> replacements;
    visitObjects(copies,[&](Json& node){
        const auto original=node.at("id").get<std::string>();
        const auto id=nextId(used,original);
        if (!replacements.emplace(original,id).second)
            throw std::runtime_error("В копии обнаружен повторяющийся ID объекта");
        node["id"]=id;
    });
    visitObjects(copies,[&](Json& node){
        rewriteObjectLinks(node,[&](const std::string& target) {
            const auto mapped=replacements.find(target);
            return mapped==replacements.end()?target:mapped->second;
        });
    });
    keepTiledLightAliasesOnCopiedMaps(copies);
    std::vector<std::string> ids;
    for (const auto& node : copies) ids.push_back(node.at("id").get<std::string>());
    return ids;
}

void insertDuplicates(Json& nodes,std::map<std::string,Json,std::less<>>& duplicates) {
    for (std::size_t index=0;index<nodes.size();++index) {
        auto& node=nodes.at(index);
        const auto found=duplicates.find(node.at("id").get_ref<const std::string&>());
        if (found!=duplicates.end()) {
            ++index;
            nodes.insert(nodes.begin()+index,std::move(found->second));
        } else if (node.contains("children")) insertDuplicates(node.at("children"),duplicates);
    }
}

void removeObjects(Json& nodes,const ObjectIds& requested,ObjectIds& removed) {
    for (auto node=nodes.begin();node!=nodes.end();) {
        const auto id=node->at("id").get<std::string>();
        if (requested.contains(id)) {
            removed.insert(id);
            if (node->contains("children")) collectIds(node->at("children"),removed);
            node=nodes.erase(node);
        } else {
            if (node->contains("children")) removeObjects(node->at("children"),requested,removed);
            ++node;
        }
    }
}

void validatePastedActions(const Project& project,const Json& scene,const Json& pasted) {
    const auto& roots=scene.at("objects");
    const auto game=variableDefaults(project.data);
    const auto local=variableDefaults(scene);
    std::optional<Map2D> world;
    visitObjects(pasted,[&](const Json& node){
        for (const auto* field : {"on_interaction","on_enter"}) {
            if (!node.contains(field)) continue;
            for (const auto& action : readInteraction(project,node,game,local,field)) {
                using Kind=InteractionAction::Kind;
                if (action.kind==Kind::StartNovel) {
                    const auto* target=findNode(roots,action.target);
                    if (target && sceneObjectType(*target)=="VisualNovel") continue;
                } else if (action.kind==Kind::PlayAudio || action.kind==Kind::StopAudio ||
                           action.kind==Kind::SetAudioEnabled) {
                    const auto* target=findNode(roots,action.target);
                    const auto source=target?readAudioSource(*target):std::nullopt;
                    if (source && (action.kind!=Kind::PlayAudio || !source->asset.empty())) continue;
                } else if (action.kind==Kind::ToggleLight) {
                    if (!world) if (const auto* map=findMap2D(roots)) world=loadMap2D(project,*map);
                    if (world && std::ranges::any_of(world->lights,[&](const auto& light){ return light.id==action.target; }))
                        continue;
                } else continue;
                throw std::runtime_error("В выбранной сцене нет цели действия: "+action.target);
            }
        }
    });
}

void checkMaps(const Json& existing,const Json& copies) {
    int maps=0;
    visitObjects(copies,[&](const Json& node){ if (sceneObjectType(node)=="Map2D") ++maps; });
    if (maps>1 || (maps==1 && findMap2D(existing)))
        throw std::runtime_error("В текущем формате сцена может содержать одну Tile-Map");
}

}

Json copySceneObjects(const Document& document,const std::vector<std::string>& ids) {
    auto copies=Json::array();
    collectCopies(document.data.at("objects"),ObjectIds(ids.begin(),ids.end()),copies);
    return copies;
}

std::vector<std::string> duplicateSceneObjects(Document& document,const std::vector<std::string>& ids) {
    auto copies=copySceneObjects(document,ids);
    if (copies.empty()) return {};
    checkMaps(document.data.at("objects"),copies);
    std::vector<std::string> sources;
    for (const auto& node : copies) sources.push_back(node.at("id").get<std::string>());
    auto inserted=regenerateIds(copies,document.data.at("objects"));
    std::map<std::string,Json,std::less<>> duplicates;
    for (std::size_t i=0;i<sources.size();++i)
        duplicates.emplace(sources[i],std::move(copies.at(i)));
    document.change([&](Json& scene){ insertDuplicates(scene.at("objects"),duplicates); });
    return inserted;
}

std::vector<std::string> pasteSceneObjects(const Project& project, Document& document,const std::string& parent,Json objects) {
    if (!objects.is_array()) throw std::runtime_error("Некорректная копия объектов");
    if (objects.empty()) return {};
    checkMaps(document.data.at("objects"),objects);
    auto inserted=regenerateIds(objects,document.data.at("objects"));
    document.change([&](Json& scene){
        auto& roots=scene.at("objects");
        auto* destination=&roots;
        if (parent!="scene") {
            auto* node=findNode(roots,parent);
            if (!node) throw std::runtime_error("Родительский объект отсутствует в сцене");
            if (!node->contains("children")) (*node)["children"]=Json::array();
            destination=&node->at("children");
        }
        destination->insert(destination->end(),objects.begin(),objects.end());
        validatePastedActions(project,scene,objects);
    });
    return inserted;
}

void deleteSceneObjects(Document& document,const std::vector<std::string>& ids) {
    const ObjectIds requested(ids.begin(),ids.end());
    if (requested.empty()) return;
    document.change([&](Json& scene){
        ObjectIds removed;
        auto& nodes=scene.at("objects");
        removeObjects(nodes,requested,removed);
        if (removed.empty()) return;
        visitObjects(nodes,[&](Json& node){
            rewriteObjectLinks(node,[&](const std::string& target){ return removed.contains(target)?std::string{}:target; });
        });
    });
}

}
