#include "Studio/ProjectEditSession.hpp"

#include "Core/Gameplay.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Core/SmartTile.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/InspectorEditing.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"
#include "Core/SceneAsset.hpp"

namespace cn::studio {
namespace {

Json add(const Project& project,Document& document,const Json& command,const std::string* canvasSource=nullptr) {
    const auto id=command.at("id").get<std::string>();
    auto options=command.value("value",Json::object());
    const auto type=options.value("type",std::string{"Object"});
    auto name=options.value("name",type);
    const auto& roots=document.data.at("objects");
    if (id.empty() || id=="scene" || findNode(roots,id) || editorFolder(document.data,id))
        throw std::runtime_error("The new ID is empty, reserved or already in use");
    if (type!="Object" && type!="Group" && type!="VisualNovel" && type!="Interface" && type!="Map2D")
        throw std::runtime_error("Choose Object, Group, VisualNovel, Interface or Map2D");
    if (type=="Map2D") {
        addMapInstance(project,document,id,options.at("asset"));
        if (options.contains("name")) editInspector(project,document,nullptr,{id},{"","name",name});
        return {{"node",id}};
    }

    const auto* map=findSceneMap(roots,options.value("map",document.data.value("defaultMap",std::string{})));
    if (!map && options.contains("map")) throw std::runtime_error("Unknown Map 2D");
    const auto parent=options.value("parent",map && (type=="Object" || type=="Group")?
                                     mapItemRoot(roots,*map).at("id").get<std::string>():"scene");
    const auto* folder=editorFolder(document.data,parent);
    if (parent!="scene" && !folder && !findNode(roots,parent))
        throw std::runtime_error("Unknown parent");
    const auto container=folder?folder->at("owner").get<std::string>():parent;
    if (parent!="scene") {
        const auto* owner=sceneOwner(roots,container);
        if (owner && sceneObjectType(*owner)=="Map2D") {
            if (options.contains("map") && owner!=map) throw std::runtime_error("The parent belongs to another Map 2D");
            map=owner;
        }
    }
    if (type=="Group") {
        createEditorFolder(document,id,parent,name,{});
        return {{"node",id}};
    }

    Json node=Json::object();
    if (options.contains("prefab")) {
        if (type!="Object") throw std::runtime_error("Prefab requires an Object");
        const auto path=options.at("prefab").get<std::string>();
        node=objectPrefab(project,path);
        if (!options.contains("name")) name=node.value("name",type);
        node["prefab"]={{"asset",path},{"baseline",node}};
    }
    node["id"]=id;
    node["name"]=name.empty()?type:name;
    node["type"]=type;
    const bool versionTwo=document.data.at("schema")==sceneSchemaVersion;
    if (versionTwo && options.contains("kind")) node["kind"]=options.at("kind");
    if (type=="VisualNovel" || type=="Interface") {
        if (parent!="scene") throw std::runtime_error("Canvas and VisualNovel belong at scene level");
        const auto asset=options.at("asset").get<std::string>();
        const auto path=project.asset(asset);
        if (type=="VisualNovel") {
            const auto story=readText(path);
            if (isTextNovel(story)) compileProjectNovel(story,path,project.data);
            else readLegacyNovel(story);
            for (const auto* key:{"entry","mode","autoplay","viewCanvas"})
                if (options.contains(key)) node[key]=options.at(key);
        } else if (canvasSource) uiDocument(path,*canvasSource);
        else uiDocument(path);
        node["asset"]=asset;
    } else if (node.value("kind",std::string{})!=sceneObjectKindName(SceneObjectKind::SceneObject)) {
        node["x"]=0.;
        node["y"]=0.;
        if (map && parent!="scene") {
            const auto world=loadSceneMap2D(project,roots,*map);
            node["snapToGrid"]=true;
            const auto point=snapToGrid(world,node,world.spawn.x,world.spawn.y);
            node["x"]=point.x;
            node["y"]=point.y;
        }
    }
    if (versionTwo) encodeSceneAsset({{"schema",sceneSchemaVersion},{"objects",Json::array({node})}});
    document.change([&](Json& data) {
        auto& objects=data.at("objects");
        if (parent=="scene") objects.push_back(node);
        else {
            auto* target=findNode(objects,container);
            if (!target) throw std::runtime_error("The parent folder has no object owner");
            (*target)["children"].push_back(node);
            if (folder) data.at("editorFolders").at(parent).at("members").push_back(id);
        }
    });
    return {{"node",id}};
}

}

void ProjectEditSession::addCanvas(const Project& project,Document& document,const std::string& id,
                                  const std::string& name,const std::string& asset,const std::string& source) {
    add(project,document,{{"id",id},{"value",{{"type","Interface"},{"name",name},{"asset",asset}}}},&source);
}

Document& ProjectEditSession::attach(const std::string& id,Document document) {
    const auto [entry,added]=scenes_.try_emplace(id,std::move(document));
    if (!added) throw std::logic_error("The scene is already attached");
    return entry->second;
}

Json ProjectEditSession::sharedMapConflicts(const Project& project,const StagedScenes& stages) const {
    std::map<fs::path,std::string> changed;
    auto conflicts=Json::array();
    const auto visit=[&](const std::string& id,const Document& document,bool staged) {
        if (!document.dirty()) return;
        auto scene=document.data;
        saveSceneMapAssets(project,scene,[&](const fs::path& path,const Json&) {
            const auto file=fs::weakly_canonical(path);
            const auto it=changed.find(file);
            if (it!=changed.end() && it->second!=id)
                conflicts.push_back({{"path",file.lexically_relative(project.root()).generic_string()},
                                     {"scenes",{it->second,id}}});
            else if (staged) changed.emplace(file,id);
        },&document.savedData());
    };
    for (const auto& [id,stage]:stages) visit(id,stage,true);
    if (!changed.empty())
        for (const auto& [id,document]:scenes_)
            if (!stages.contains(id)) visit(id,document,false);
    return conflicts;
}

Document::HistoryGroup ProjectEditSession::apply(StagedScenes& stages,const std::string& origin) {
    std::vector<std::pair<Document*,Document::PreparedEdit>> edits;
    auto group=std::make_shared<Document::LinkedScenes>();
    group->origin=origin;
    for (auto& [id,stage]:stages) {
        auto& current=scenes_.at(id);
        auto edit=current.prepareReplace(std::move(stage.data));
        if (!edit) continue;
        current.reserveHistoryStep(false);
        edits.emplace_back(&current,std::move(*edit));
        group->ids.push_back(id);
    }
    if (edits.empty()) return {};
    for (auto& [current,edit]:edits) current->applyReplace(std::move(edit),group);
    return group;
}

Json ProjectEditSession::changeScene(const Project& project,Document& document,const Json& command) {
    const auto action=command.at("action").get<std::string>();
    const auto value=command.value("value",Json{});
    const auto id=command.value("node",std::string{});
    if (action=="add") return add(project,document,command);
    if (action=="set-game-screen") {
        editInspector(project,document,nullptr,{"scene"},{"gameScreen","",command.at("value")});
        return Json::object();
    }
    if (action=="set-variable") {
        auto reference=value;
        if (!reference.contains("scope")) reference["scope"]="scene";
        const auto target=readVariableRef(reference);
        if (target.scope!=VariableRef::Scope::Scene)
            throw std::runtime_error("Use scene scope for live scene variables");
        document.change([&](Json& data) {
            data["variables"][target.name]=value.at("value");
            variableDefaults(data);
        });
        return Json::object();
    }

    const auto* node=findNode(document.data.at("objects"),id);
    const auto* folder=editorFolder(document.data,id);
    if ((!node && !folder) || (folder && action!="rename"))
        throw std::runtime_error("Unknown object for this operation: "+id);
    if (document.editorLocked.contains(id)) throw std::runtime_error("The editor object is locked: "+id);
    if (action=="rename") editInspector(project,document,nullptr,{id},{"","name",value});
    else if (action=="enabled") editInspector(project,document,nullptr,{id},{"","enabled",value.get<bool>()});
    else if (action=="move") {
        if (!value.is_array() || value.size()!=2) throw std::runtime_error("Use [x,y] for the position");
        const auto moved=moveSceneObject(project,document,id,value.at(0),value.at(1));
        const auto& result=*findNode(document.data.at("objects"),id);
        return {{"changed",moved},{"position",{result.value("x",0.),result.value("y",0.)}}};
    } else if (action=="set-object-component") setObjectComponent(project,document,id,value.at("component"),value.at("value"));
    else if (action=="convert-object") editInspector(project,document,nullptr,{id},{"convert","",nullptr});
    else if (action=="set-snap-to-grid") editInspector(project,document,nullptr,{id},{"","snapToGrid",value.get<bool>()});
    else if (action=="set-interaction") {
        const auto field=value.is_object()?value.value("field",std::string{"on_interaction"}):"on_interaction";
        if (field!="on_interaction" && field!="on_enter") throw std::runtime_error("Unknown interaction event");
        editInspector(project,document,nullptr,{id},{"actions",field,value.is_object()?value.at("actions"):value});
    } else if (action=="paint-tiles") {
        if (!value.at("cells").is_array() || value.at("cells").empty() || value.at("cells").size()>4096)
            throw std::runtime_error("Provide between 1 and 4096 tile cells");
        std::vector<RoomCell> cells;
        for (const auto& cell:value.at("cells")) {
            if (!cell.is_array() || cell.size()!=2 || !cell.at(0).is_number_integer() || !cell.at(1).is_number_integer())
                throw std::runtime_error("A tile cell must contain integer column and row");
            const auto x=cell.at(0).get<double>(), y=cell.at(1).get<double>();
            if (x<0 || x>=4096 || y<0 || y>=4096) throw std::runtime_error("Tile cell is outside the grid range");
            cells.emplace_back(static_cast<int>(x),static_cast<int>(y));
        }
        const auto& gid=value.at("gid");
        const auto tile=gid.is_number_integer() && gid==0?0:readTileGid(gid);
        paintTiles(project,document,id,cells,tile);
    } else if (action=="bind-door") {
        if (sceneObjectType(*node)!="Door2D") throw std::runtime_error("Choose a Door 2D");
        editInspector(project,document,nullptr,{id},{"","openWhen",value});
    } else if (action=="set-field") {
        const auto component=value.at("component").get<std::string>();
        const auto field=value.at("field").get<std::string>();
        if (component!="camera" && component!="movement" && component!="followObject")
            throw std::runtime_error("Choose camera, movement or followObject");
        if ((component=="camera" && field!="width" && field!="height" && field!="follow") ||
            (component=="movement" && field!="speed") || (component=="followObject" && field!="target"))
            throw std::runtime_error("Unknown field for component");
        if (field=="follow") value.at("value").get<bool>();
        editInspector(project,document,nullptr,{id},{component,field,value.at("value")});
    } else throw std::runtime_error("Unknown scene command: "+action);
    return Json::object();
}

}
