#include "Core/Gameplay.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Core/MapInstance.hpp"
#include "Studio/SceneEditing.hpp"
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

using ObjectIdMap=std::map<std::string,std::string,std::less<>>;

std::vector<std::string> regenerateIds(Json& copies,const Json& destination,std::string_view sourceScene,
                                       std::string_view destinationScene,ObjectIdMap* imported=nullptr) {
    ObjectIds used{"scene"};
    collectIds(destination,used);
    ObjectIdMap replacements,maps;
    visitObjects(copies,[&](Json& node){
        const auto original=node.at("id").get<std::string>();
        if (original.empty()) throw std::runtime_error("У объекта отсутствует ID");
        const auto id=imported && used.insert(original).second?original:nextId(used,original);
        if (!replacements.emplace(original,id).second)
            throw std::runtime_error("В копии обнаружен повторяющийся ID объекта");
        if (sceneObjectType(node)=="Map2D") maps.emplace(original,id);
        node["id"]=id;
        node.erase(mapAssetDraftField);
        if (!imported) node.erase("storageAsset");
    });
    visitObjects(copies,[&](Json& node){
        rewriteObjectLinks(node,[&](const std::string& target,const char*) {
            const auto mapped=replacements.find(target);
            return mapped==replacements.end()?target:mapped->second;
        });
        if (!maps.empty()) rewriteMapSceneLinks(node,sourceScene,destinationScene,[&](const std::string& target) {
            const auto map=maps.find(target);
            return map==maps.end()?nullptr:&map->second;
        });
    });
    keepTiledLightAliasesOnCopiedMaps(copies);
    std::vector<std::string> ids;
    for (const auto& node : copies) ids.push_back(node.at("id").get<std::string>());
    if (imported) *imported=std::move(replacements);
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
    std::map<std::string,Map2D,std::less<>> worlds;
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
                    const auto* owner=sceneOwner(roots,node.at("id").get_ref<const std::string&>());
                    const auto* destination=sceneOwner(roots,action.target);
                    if (owner==destination && source && (action.kind!=Kind::PlayAudio || !source->asset.empty())) continue;
                } else if (action.kind==Kind::ToggleLight) {
                    const auto* map=sceneOwner(roots,node.at("id").get_ref<const std::string&>());
                    if (map && map->at("type")=="Map2D") {
                        const auto id=map->at("id").get<std::string>();
                        if (!worlds.contains(id)) worlds.emplace(id,loadSceneMap2D(project,roots,*map));
                        if (std::ranges::any_of(worlds.at(id).lights,[&](const auto& light){ return light.id==action.target; }))
                            continue;
                    }
                } else continue;
                throw std::runtime_error("В выбранной сцене нет цели действия: "+action.target);
            }
        }
    });
}

void validateInsertion(const Json& roots,const std::string& parent,const Json& nodes) {
    const auto* owner=parent=="scene"?nullptr:sceneOwner(roots,parent);
    const auto* target=parent=="scene"?nullptr:findNode(roots,parent);
    if (parent!="scene" && (!owner || !target || owner->at("type")!="Map2D" || target->at("type")=="VisualNovel"))
        throw std::runtime_error("Выберите Map 2D или объект внутри карты");
    for (const auto& node : nodes) {
        if (sceneObjectType(node)=="TileMap2D" || isTileObject(node))
            throw std::runtime_error("Создавайте слои и тайлы инструментами карты");
        if (target && isTileObject(*target))
            throw std::runtime_error("Tile 2D не может содержать другие объекты");
        if (sceneRoot(node) && parent!="scene")
            throw std::runtime_error("Map 2D и Canvas добавляются в корень сцены");
        if (!sceneRoot(node) && parent=="scene" && sceneObjectType(node)!="VisualNovel")
            throw std::runtime_error("Выберите Map 2D для вставки объектов");
        if (node.contains("children")) {
            const auto allowsMap=sceneObjectType(node)=="TopDownMechanic";
            for (const auto& child:node.at("children")) {
                if (sceneRoot(child) && !(allowsMap && sceneObjectType(child)=="Map2D"))
                    throw std::runtime_error("Корни сцены нельзя вкладывать в объекты");
                if (child.contains("children")) visitObjects(child.at("children"),[](const Json& nested){
                    if (sceneRoot(nested)) throw std::runtime_error("Корни сцены нельзя вкладывать в объекты");
                });
            }
        }
    }
}

Json* mutableFolder(Json& scene,std::string_view id) {
    if (!scene.contains("editorFolders")) return nullptr;
    auto& folders=scene.at("editorFolders");
    if (const auto found=folders.find(std::string(id));found!=folders.end()) return &*found;
    return nullptr;
}

std::string hierarchyOwnerId(const Json& scene,std::string_view id) {
    if (const auto* folder=editorFolder(scene,id)) return folder->at("owner");
    const auto& nodes=scene.at("objects");
    if (const auto* owner=sceneOwner(nodes,id);owner && owner->at("type")=="Map2D") {
        const auto& items=mapItemRoot(nodes,*owner);
        if (jsonStringEquals(items.at("id"),id) || (items.contains("children") && findNode(items.at("children"),id))) return items.at("id");
        return owner->at("id");
    }
    return {};
}

void removeMembership(Json& scene,const ObjectIds& ids) {
    if (!scene.contains("editorFolders")) return;
    for (auto& folder : scene.at("editorFolders")) {
        auto& members=folder.at("members");
        for (auto item=members.begin();item!=members.end();)
            if (ids.contains(item->get_ref<const std::string&>())) item=members.erase(item);
            else ++item;
    }
}

Json* siblingList(Json& nodes,std::string_view id) {
    for (auto& node : nodes) {
        if (jsonStringEquals(node.at("id"),id)) return &nodes;
        if (node.contains("children"))
            if (auto* list=siblingList(node.at("children"),id)) return list;
    }
    return nullptr;
}

bool withinFolder(const Json& scene,std::string target,std::string_view source) {
    ObjectIds visited;
    while (const auto* folder=editorFolder(scene,target)) {
        if (target==source || !visited.insert(target).second) return true;
        target=folder->at("parent");
    }
    return false;
}


void validateFolderProjection(const Json& scene) {
    if (!scene.contains("editorFolders")) return;
    std::map<std::string,std::string,std::less<>> parents;
    const auto index=[&](auto& self,const Json& nodes,const std::string& parent)->void {
        for (const auto& node : nodes) {
            const auto id=node.at("id").get<std::string>();
            parents[id]=parent;
            if (node.contains("children")) self(self,node.at("children"),id);
        }
    };
    index(index,scene.at("objects"),"");
    for (const auto& [id,folder] : scene.at("editorFolders").items()) {
        parents[id]=folder.at("parent");
        for (const auto& member : folder.at("members")) parents[member.get<std::string>()]=id;
    }
    for (const auto& [id,folder] : scene.at("editorFolders").items()) {
        ObjectIds visited;
        auto at=parents.find(id);
        while (at!=parents.end()) {
            if (!visited.insert(at->first).second) throw std::runtime_error("Перемещение создаёт цикл в иерархии");
            at=parents.find(at->second);
        }
    }
}

void bindCopiedMaps(const Project& project,Json& scene,const std::vector<std::string>& inserted) {
    const auto bind=[&](auto& self,Json& node)->void {
        if (node.contains("mapFile")) assignNewMapFile(project,scene,node);
        if (node.contains("children")) for (auto& child:node.at("children")) self(self,child);
    };
    for (const auto& id:inserted)
        if (auto* object=findNode(scene.at("objects"),id)) bind(bind,*object);
}

}

std::string objectEditorName(const Json& object) {
    if (const auto alias=object.value("editorName",std::string{});!alias.empty()) return alias;
    return object.value("name",object.value("id",std::string{}));
}

void setObjectEditorName(Json& object,std::string_view name) {
    constexpr std::string_view spaces=" \t\n\r";
    const auto first=name.find_first_not_of(spaces);
    if (first==std::string_view::npos) throw std::runtime_error("Введите название объекта");
    const auto normalized=name.substr(first,name.find_last_not_of(spaces)-first+1);
    if (normalized.find_first_of("\n\r\t")!=std::string_view::npos)
        throw std::runtime_error("Название объекта должно занимать одну строку");
    if (normalized==objectEditorName(object)) return;
    if (normalized==object.value("name",object.value("id",std::string{}))) object.erase("editorName");
    else object["editorName"]=std::string(normalized);
}

Json copySceneObjects(const Document& document,const std::vector<std::string>& ids) {
    auto copies=Json::array();
    collectCopies(document.data.at("objects"),ObjectIds(ids.begin(),ids.end()),copies);
    return copies;
}

std::vector<std::string> duplicateSceneObjects(const Project& project,Document& document,const std::vector<std::string>& ids) {
    auto copies=copySceneObjects(document,ids);
    if (copies.empty()) return {};
    for (const auto& copied:copies)
        if (isMechanicMap(document.data.at("objects"),copied.at("id").get_ref<const std::string&>()))
            throw std::runtime_error("Дублируйте Top Down Mechanic целиком");
    if (std::ranges::any_of(copies,[](const Json& node){ return sceneObjectType(node)=="TileMap2D" || isTileObject(node); }))
        throw std::runtime_error("Tile Map 2D копируется вместе с картой");
    std::vector<std::string> sources;
    for (const auto& node : copies) sources.push_back(node.at("id").get<std::string>());
    const auto sceneId=document.data.value("id",std::string{});
    auto inserted=regenerateIds(copies,document.data.at("objects"),sceneId,sceneId);
    std::map<std::string,Json,std::less<>> duplicates;
    for (std::size_t i=0;i<sources.size();++i)
        duplicates.emplace(sources[i],std::move(copies.at(i)));
    document.change([&](Json& scene){
        insertDuplicates(scene.at("objects"),duplicates);
        bindCopiedMaps(project,scene,inserted);
    });
    return inserted;
}

std::vector<std::string> pasteSceneObjects(const Project& project, Document& document,const std::string& parent,Json objects,
                                          std::string_view sourceScene) {
    if (!objects.is_array()) throw std::runtime_error("Некорректная копия объектов");
    if (objects.empty()) return {};
    normalizeTileObjects(objects);
    normalizeMechanicObjects(objects);
    const auto& nodes=document.data.at("objects");
    auto parentId=parent;
    if (parent!="scene" && std::ranges::none_of(objects,sceneRoot)) {
        if (const auto* mechanic=topDownMechanic(nodes,parent)) {
            if (const auto* items=mechanicMember(*mechanic,"MapItems");items && items->at("id")!=parent &&
                (!items->contains("children") || !findNode(items->at("children"),parent))) parentId=items->at("id");
        }
    }
    validateInsertion(nodes,parentId,objects);
    auto inserted=regenerateIds(objects,document.data.at("objects"),sourceScene,document.data.value("id",std::string{}));
    document.change([&](Json& scene){
        auto& roots=scene.at("objects");
        auto* destination=&roots;
        if (parentId!="scene") {
            auto* node=findNode(roots,parentId);
            if (!node) throw std::runtime_error("Родительский объект отсутствует в сцене");
            if (!node->contains("children")) (*node)["children"]=Json::array();
            destination=&node->at("children");
        }
        destination->insert(destination->end(),objects.begin(),objects.end());
        bindCopiedMaps(project,scene,inserted);
        validatePastedActions(project,scene,objects);
    });
    return inserted;
}

std::string importSceneComponent(const Project& project,Document& document,Json object,const Json& folders) {
    if (!sceneRoot(object)) throw std::runtime_error("Файл должен содержать Map 2D или Canvas");
    auto objects=Json::array({std::move(object)});
    normalizeTileObjects(objects);
    normalizeMechanicObjects(objects);
    validateInsertion(document.data.at("objects"),"scene",objects);
    ObjectIdMap ids;
    const auto id=regenerateIds(objects,document.data.at("objects"),{}, {},&ids).front();
    auto& imported=objects.front();
    if (sceneObjectType(imported)=="Map2D") loadMapAssetDraft(project,imported);
    document.change([&](Json& data){
        data.at("objects").push_back(std::move(imported));
        if (folders.empty()) return;
        if (!folders.is_object() || sceneObjectType(data.at("objects").back())!="Map2D")
            throw std::runtime_error("Некорректные папки компонента");
        ObjectIds used{"scene"};
        collectIds(data.at("objects"),used);
        if (const auto existing=data.find("editorFolders");existing!=data.end())
            for (const auto& [key,folder]:existing->items()) used.insert(key);
        ObjectIdMap folderIds;
        for (const auto& [key,folder]:folders.items()) folderIds.emplace(key,nextId(used,key));
        for (const auto& [key,folder]:folders.items()) {
            auto restored=folder;
            const auto parent=folder.at("parent").get<std::string>();
            const auto otherFolder=folderIds.find(parent);
            restored["owner"]=id;
            restored["parent"]=otherFolder==folderIds.end()?ids.at(parent):otherFolder->second;
            for (auto& member:restored.at("members")) member=ids.at(member.get_ref<const std::string&>());
            data["editorFolders"][folderIds.at(key)]=std::move(restored);
        }
        validateFolderProjection(data);
    });
    return id;
}

const Json* editorFolder(const Json& scene,std::string_view id) {
    if (!scene.contains("editorFolders")) return nullptr;
    const auto& folders=scene.at("editorFolders");
    if (const auto found=folders.find(std::string(id));found!=folders.end()) return &*found;
    return nullptr;
}

void createEditorFolder(Document& document,const std::string& id,const std::string& parent,
                        const std::string& name,const std::vector<std::string>& members) {
    document.change([&](Json& scene){
        const auto owner=hierarchyOwnerId(scene,parent);
        if (owner.empty()) throw std::runtime_error("Выберите Map 2D или папку внутри неё");
        auto copies=copySceneObjects(document,members);
        Json memberIds=Json::array();
        ObjectIds moved;
        for (const auto& item : copies) {
            const auto member=item.at("id").get<std::string>();
            if (member==parent || sceneRoot(item) ||
                hierarchyOwnerId(scene,member)!=owner ||
                (item.contains("children") && findNode(item.at("children"),parent)))
                throw std::runtime_error("Папка и её содержимое должны принадлежать одной карте");
            memberIds.push_back(member);
            moved.insert(member);
        }
        removeMembership(scene,moved);
        Json folder={{"owner",owner},{"parent",parent},{"members",std::move(memberIds)},{"name",name}};
        scene["editorFolders"][id]=std::move(folder);
        validateFolderProjection(scene);
    });
}

void deleteEditorFolder(Document& document,const std::string& id) {
    document.change([&](Json& scene){
        const auto* folder=editorFolder(scene,id);
        if (!folder) return;
        const auto parent=folder->at("parent").get<std::string>();
        auto& folders=scene.at("editorFolders");
        for (auto& child : folders)
            if (child.at("parent")==id) child["parent"]=parent;
        if (auto* parentFolder=mutableFolder(scene,parent)) {
            const auto& members=folder->at("members");
            auto& list=parentFolder->at("members");
            list.insert(list.end(),members.begin(),members.end());
        }
        folders.erase(id);
        if (folders.empty()) scene.erase("editorFolders");
    });
}

void moveSceneHierarchy(Document& document,const std::vector<std::string>& ids,const std::string& target,HierarchyDrop drop) {
    if (ids.empty()) return;
    document.change([&](Json& scene){
        auto& nodes=scene.at("objects");
        const auto owner=hierarchyOwnerId(scene,target);
        if (owner.empty()) throw std::runtime_error("Выберите объект в той же Map 2D");
        const auto projectionFolder=[&](const std::string& id)->std::string {
            if (!scene.contains("editorFolders")) return {};
            for (const auto& [folder,entry] : scene.at("editorFolders").items())
                if (std::ranges::any_of(entry.at("members"),[&](const Json& member){ return member==id; })) return folder;
            return {};
        };
        const auto container=drop==HierarchyDrop::Inside?target:projectionFolder(target);
        const auto* destinationFolder=editorFolder(scene,container);
        if (const auto* movingFolder=editorFolder(scene,ids.front())) {
            if (ids.size()!=1 || drop!=HierarchyDrop::Inside || movingFolder->at("owner")!=owner ||
                withinFolder(scene,target,ids.front()))
                throw std::runtime_error("Папку можно вложить в другой узел той же карты");
            if (const auto* object=findNode(nodes,target)) {
                if (std::ranges::any_of(movingFolder->at("members"),[&](const Json& member){
                        const auto* item=findNode(nodes,member.get_ref<const std::string&>());
                        return member==target || (item && item->contains("children") && findNode(item->at("children"),target));
                    })) throw std::runtime_error("Нельзя переместить папку в её содержимое");
            }
            (*mutableFolder(scene,ids.front()))["parent"]=target;
            validateFolderProjection(scene);
            return;
        }

        if (std::ranges::any_of(ids,[&](const auto& id){ return editorFolder(scene,id)!=nullptr; }))
            throw std::runtime_error("Переместите папку отдельной операцией");
        auto sources=copySceneObjects(document,ids);
        if (sources.empty()) return;
        const auto* destination=findNode(nodes,target);
        if (destination && isTileObject(*destination))
            throw std::runtime_error("Перемещайте тайлы инструментами карты");
        ObjectIds moving;
        for (const auto& node : sources) {
            const auto id=node.at("id").get<std::string>();
            const auto type=sceneObjectType(node);
            if (hierarchyOwnerId(scene,id)!=owner || sceneRoot(node) || type=="TileMap2D" ||
                isTileObject(node) || id==target ||
                (node.contains("children") && findNode(node.at("children"),target)))
                throw std::runtime_error("Перемещение допустимо внутри одного корня, вне собственного поддерева");
            moving.insert(id);
        }
        if (destinationFolder) {
            ObjectIds visited;
            for (auto folder=destinationFolder;folder;) {
                const auto parent=folder->at("parent").get<std::string>();
                if (!visited.insert(parent).second || moving.contains(parent) || std::ranges::any_of(sources,[&](const Json& node){
                    return node.contains("children") && findNode(node.at("children"),parent);
                })) throw std::runtime_error("Папка находится внутри перемещаемого объекта");
                folder=editorFolder(scene,parent);
            }
            removeMembership(scene,moving);
            auto& members=mutableFolder(scene,container)->at("members");
            auto position=members.end();
            if (drop!=HierarchyDrop::Inside) {
                position=std::ranges::find_if(members,[&](const Json& member){ return member==target; });
                if (drop==HierarchyDrop::After) ++position;
            }
            Json moved=Json::array();
            for (const auto& node : sources) moved.push_back(node.at("id"));
            members.insert(position,moved.begin(),moved.end());
            validateFolderProjection(scene);
            return;
        }

        if (!destination || destination->at("type")=="VisualNovel" ||
            (drop!=HierarchyDrop::Inside && sceneRoot(*destination)))
            throw std::runtime_error("Выберите допустимого родителя");
        removeMembership(scene,moving);
        ObjectIds removed;
        removeObjects(nodes,moving,removed);
        if (drop==HierarchyDrop::Inside) {
            auto* next=findNode(nodes,target);
            if (!next->contains("children")) (*next)["children"]=Json::array();
            auto& children=next->at("children");
            children.insert(children.end(),sources.begin(),sources.end());
        } else {
            auto* list=siblingList(nodes,target);
            auto at=std::ranges::find_if(*list,[&](const Json& node){ return node.at("id")==target; });
            if (drop==HierarchyDrop::After) ++at;
            list->insert(at,sources.begin(),sources.end());
        }
        validateFolderProjection(scene);
    });
}

namespace {

std::string defaultMapId(const Json& scene) {
    const auto configured=scene.value("defaultMap",std::string{});
    if (!configured.empty()) return configured;
    const auto* map=findSceneMap(scene.at("objects"));
    return map?map->at("id").get<std::string>():std::string{};
}

void removeObjectReferences(Json& scene,const std::string& sceneId,const ObjectIds& removed,Json* references) {
    if (removed.empty()) return;
    visitObjects(scene.at("objects"),[&](Json& node){
        rewriteObjectLinks(node,[&](const std::string& target,const char* field){
            if (!removed.contains(target)) return target;
            if (references)
                references->push_back({{"scene",sceneId},{"object",node.at("id")},{"field",field},{"target",target},
                                       {"effect","remove_link"},{"replacement",""}});
            return std::string{};
        });
    });
}

void removeScreenReferences(Json& scene,const std::string& sceneId,const ObjectIds& removed,Json& references) {
    auto screen=scene.find("gameScreen");
    if (screen==scene.end() || !screen->is_object() || !screen->contains("layers") || !screen->at("layers").is_array()) return;
    auto& layers=screen->at("layers");
    for (auto layer=layers.begin();layer!=layers.end();) {
        const auto target=layer->is_object()?layer->value("object",Json{}):Json{};
        if (!target.is_string() || !removed.contains(target.get_ref<const std::string&>())) {
            const auto camera=layer->is_object()?layer->value("targetCamera",Json{}):Json{};
            if (camera.is_string() && removed.contains(camera.get_ref<const std::string&>())) {
                layer->erase("targetCamera");
                references.push_back({{"scene",sceneId},{"object","scene"},{"field","gameScreen.layers.targetCamera"},
                                      {"target",camera},{"effect","remove_reference"}});
            }
            ++layer;
            continue;
        }
        references.push_back({{"scene",sceneId},{"object","scene"},{"field","gameScreen.layers"},
                              {"target",target},{"effect","remove_reference"}});
        layer=layers.erase(layer);
    }
}

template<class Update>
void updateReferencesAcrossScenes(const Project& project,const std::string& sceneId,Json& scene,
                                  const ReadScene& readScene,SceneObjectEdit& plan,const Update& update) {
    update(scene,sceneId);
    for (const auto& [id,file]:project.data.at("scenes").items()) {
        if (id==sceneId) continue;
        const auto& source=readScene(id);
        auto updated=source;
        update(updated,id);
        if (updated!=source) plan.scenes.emplace(id,std::move(updated));
    }
}

void updateMapReferences(Json& scene,const std::string& sceneId,const std::string& targetScene,
                         const ObjectIds& maps,const std::string& oldDefault,const std::string& newDefault,Json& references) {
    const auto report=[&](const std::string& object,const std::string& field,const std::string& target,
                          const char* effect,const std::string& replacement={}) {
        references.push_back({{"scene",sceneId},{"object",object},{"field",field},{"target",target},
                              {"effect",effect},{"replacement",replacement}});
    };
    if (scene.value("backgroundScene",std::string{})==targetScene) {
        const auto configured=scene.value("backgroundMap",std::string{});
        const auto& map=configured.empty()?oldDefault:configured;
        if (maps.contains(map))
            for (const auto* field:{"backgroundScene","backgroundMap","backgroundSpawn"})
                if (scene.erase(field)) report("scene",field,map,"clear");
    }

    visitObjects(scene.at("objects"),[&](Json& node){
        const auto id=node.at("id").get<std::string>();
        for (const auto* field:{"on_interaction","on_enter"}) {
            const auto list=node.find(field);
            if (list==node.end() || !list->is_array()) continue;
            std::size_t index=0;
            for (auto action=list->begin();action!=list->end();++index) {
                if (!action->is_object() || action->value("type","")!="load_scene" || action->value("target","")!=targetScene) {
                    ++action;
                    continue;
                }
                const auto map=action->value("map",std::string{});
                const auto path=std::string(field)+"["+std::to_string(index)+"]";
                if (maps.contains(map) || (map.empty() && maps.contains(oldDefault) && !action->value("spawn","").empty())) {
                    report(id,path,map.empty()?oldDefault:map,"remove_transition");
                    action=list->erase(action);
                } else {
                    if (map.empty() && maps.contains(oldDefault))
                        report(id,path,oldDefault,"use_default_map",newDefault);
                    ++action;
                }
            }
        }
    });
}

void reportAssetMapLinks(Json& references,const ReadReferenceIndex& readReferences,const std::string& targetScene,
                         const std::string& defaultMap,const char* effect,const std::string& replacement) {
    if (!readReferences || defaultMap.empty()) return;
    const auto index=readReferences();
    const auto& scenes=index.at("scenes");
    const auto links=scenes.find(targetScene);
    if (links==scenes.end()) return;
    for (const auto& link:*links) {
        const auto& file=link.at("file").get_ref<const std::string&>();
        const auto extension=fs::path(file).extension();
        if ((extension!=".ui" && extension!=".rml" && extension!=".novel") ||
            !link.value("map",std::string{}).empty()) continue;
        auto reference=Json{{"scene",targetScene},{"object",""},{"field",link.at("field")},{"file",file},
                            {"target",defaultMap},{"effect",effect},{"replacement",replacement}};
        if (link.contains("line")) reference["line"]=link.at("line");
        references.push_back(std::move(reference));
    }
}

}

SceneObjectEdit planSceneDeletion(const Project& project,const std::string& sceneId,const std::vector<std::string>& ids,
                                  const ReadScene& readScene,const ReadReferenceIndex& readReferences) {
    SceneObjectEdit plan;
    const ObjectIds requested(ids.begin(),ids.end());
    if (requested.empty()) return plan;
    const auto& original=readScene(sceneId);
    auto scene=original;
    auto& nodes=scene.at("objects");
    visitObjects(nodes,[&](Json& node){
        if (sceneObjectType(node)!="Map2D" || requested.contains(node.at("id").get_ref<const std::string&>())) return;
        auto& source=mapTileSource(node);
        if (&source!=&node && requested.contains(source.at("id").get_ref<const std::string&>()))
            transferTileMapSource(source,node);
    });
    ObjectIds removed;
    removeObjects(nodes,requested,removed);
    if (removed.empty()) return plan;

    removeScreenReferences(scene,sceneId,removed,plan.references);

    ObjectIds maps;
    visitObjects(original.at("objects"),[&](const Json& node){
        const auto& id=node.at("id").get_ref<const std::string&>();
        if (sceneObjectType(node)=="Map2D" && removed.contains(id)) maps.insert(id);
    });
    plan.changesMap=!maps.empty();
    const auto oldDefault=defaultMapId(original);
    const auto configured=scene.value("defaultMap",std::string{});
    if (removed.contains(configured)) {
        scene.erase("defaultMap");
        plan.references.push_back({{"scene",sceneId},{"object","scene"},{"field","defaultMap"},{"target",configured},
                                   {"effect","use_default_map"},{"replacement",defaultMapId(scene)}});
    }
    removeMembership(scene,removed);
    if (scene.contains("editorFolders")) {
        auto& folders=scene.at("editorFolders");
        for (auto it=folders.begin();it!=folders.end();) {
            if (removed.contains(it->at("owner").get<std::string>())) it=folders.erase(it);
            else {
                if (removed.contains(it->at("parent").get<std::string>())) (*it)["parent"]=it->at("owner");
                ++it;
            }
        }
        if (folders.empty()) scene.erase("editorFolders");
    }
    removeObjectReferences(scene,sceneId,removed,maps.empty()?nullptr:&plan.references);

    if (!maps.empty()) {
        const auto newDefault=defaultMapId(scene);
        updateReferencesAcrossScenes(project,sceneId,scene,readScene,plan,[&](Json& source,const std::string& id){
            updateMapReferences(source,id,sceneId,maps,oldDefault,newDefault,plan.references);
        });
        if (maps.contains(oldDefault))
            reportAssetMapLinks(plan.references,readReferences,sceneId,oldDefault,"use_default_map",newDefault);
    }
    plan.scenes.emplace(sceneId,std::move(scene));
    return plan;
}

SceneObjectEdit planMapFileEdit(const Project& project,const std::string& sceneId,const std::string& target,
                                const std::string& path,const ReadScene& readScene,const ReadReferenceIndex& readReferences) {
    SceneObjectEdit plan;
    const auto& original=readScene(sceneId);
    auto scene=original;
    const auto mapId=bindMapFile(project,scene,target,path);
    if (mapId.empty()) return plan;
    const auto& roots=scene.at("objects");
    const auto& map=*findNode(roots,mapId);
    const auto world=loadSceneMap2D(project,roots,map);
    plan.changesMap=true;

    if (const auto* oldMap=findNode(original.at("objects"),mapId)) {
        ObjectIds removed;
        if (oldMap->contains("children")) collectIds(oldMap->at("children"),removed);
        if (map.contains("children"))
            visitObjects(map.at("children"),[&](const Json& object){ removed.erase(object.at("id").get<std::string>()); });
        removeObjectReferences(scene,sceneId,removed,&plan.references);
        removeScreenReferences(scene,sceneId,removed,plan.references);
        if (const auto* mechanic=topDownMechanic(roots,mapId);
            mechanic && mechanic->contains("mainCamera") && mechanic->at("mainCamera")!="" && !mechanicMainCamera(roots,*mechanic)) {
            const auto& id=mechanic->at("id").get_ref<const std::string&>();
            plan.references.push_back({{"scene",sceneId},{"object",id},{"field","mainCamera"},
                {"target",mechanic->at("mainCamera")},{"effect","remove_link"},{"replacement",""}});
            (*findNode(scene.at("objects"),id))["mainCamera"]="";
        }

        const auto defaultMap=defaultMapId(scene);
        updateReferencesAcrossScenes(project,sceneId,scene,readScene,plan,[&](Json& source,const std::string& id){
            const auto retarget=[&](Json& link,const std::string& object,const std::string& fieldPath,const char* field){
                const auto spawn=link.value(field,std::string{});
                if (!spawn.empty() && !world.spawns.contains(spawn)) {
                    plan.references.push_back({{"scene",id},{"object",object},{"field",fieldPath},{"target",spawn},
                                               {"effect","use_map_spawn"},{"replacement",""}});
                    link.erase(field);
                } else {
                    plan.references.push_back({{"scene",id},{"object",object},{"field",fieldPath},{"target",mapId},
                                               {"effect","use_replacement_map"},{"replacement",path}});
                }
            };
            const auto usesMap=[&](const std::string& value){ return (value.empty()?defaultMap:value)==mapId; };
            if (source.value("backgroundScene",std::string{})==sceneId && usesMap(source.value("backgroundMap",std::string{})))
                retarget(source,"scene","backgroundSpawn","backgroundSpawn");
            visitObjects(source.at("objects"),[&](Json& object){
                for (const auto* field:{"on_interaction","on_enter"}) {
                    const auto list=object.find(field);
                    if (list==object.end() || !list->is_array()) continue;
                    for (std::size_t i=0;i<list->size();++i) {
                        auto& action=list->at(i);
                        if (action.is_object() && action.value("type","")=="load_scene" && action.value("target","")==sceneId &&
                            usesMap(action.value("map",std::string{})))
                            retarget(action,object.at("id"),std::string(field)+"["+std::to_string(i)+"].spawn","spawn");
                    }
                }
            });
        });
        if (mapId==defaultMap)
            reportAssetMapLinks(plan.references,readReferences,sceneId,mapId,"use_replacement_map",path);
    }
    plan.scenes.emplace(sceneId,std::move(scene));
    return plan;
}

std::vector<PreparedSceneEdit> prepareSceneEdits(SceneObjectEdit& plan,
                                                const std::function<Document&(const std::string&)>& document) {
    std::vector<PreparedSceneEdit> edits;
    edits.reserve(plan.scenes.size());
    for (auto& [id,data]:plan.scenes) {
        auto& current=document(id);
        if (readText(current.path)!=current.baseRevision())
            throw std::runtime_error("Scene changed before applying the edit: "+id);
        if (auto edit=current.prepareReplace(std::move(data))) edits.push_back({id,std::move(*edit)});
    }
    for (const auto& edit:edits) document(edit.id).reserveHistoryStep(false);
    return edits;
}

}
