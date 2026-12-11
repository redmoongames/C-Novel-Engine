#include "Studio/Qt/StudioWindow.hpp"
#include "AgentCommands.hpp"

#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/ProjectSaveJournal.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/AssetFileHistory.hpp"
#include "Studio/Qt/BuildPanel.hpp"
#include "Studio/Qt/GameView.hpp"
#include "Studio/Qt/Workspace.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QLockFile>
#include <QTemporaryDir>
#include <QUuid>

#include "Core/ProjectPreparation.hpp"

#include <regex>

namespace cn::studio::qt {
namespace {

const Json& protocol() {
    static const auto spec=Json::parse(agentCommandSpec);
    return spec;
}

}

std::string StudioWindow::sceneRevision(const Document& document) const {
    const auto& project=*project_;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::fromStdString(document.data.dump()));
    hash.addData(QByteArray::fromStdString(readText(document.path)));
    std::set<fs::path> maps;
    const auto collect=[&](auto& self,const Json& nodes)->void {
        for (const auto& node:nodes) {
            if (node.contains("mapFile")) maps.insert(project.asset(node.at("mapFile")));
            if (sceneObjectType(node)=="Map2D") {
                const auto asset=mapTileSource(node).value("asset",std::string{});
                if (fs::path(asset).extension()==".map") maps.insert(project.asset(asset));
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    collect(collect,document.data.at("objects"));
    for (const auto& map:maps) {
        hash.addData(QByteArray::fromStdString(Json(map.generic_string()).dump()));
        if (fs::is_regular_file(map)) hash.addData(QByteArray::fromStdString(readText(map)));
    }
    return hash.result().toHex().toStdString();
}

namespace {

std::string textRevision(const std::string& draft,const std::string& disk) {
    const auto bytes=QByteArray::fromStdString(Json::array({draft,disk}).dump());
    return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString();
}

}

Json StudioWindow::agentState(bool running) const {
    auto tabs=Json::array();
    std::size_t openCount=0;
    for (const auto& [id,entry] : documents_) {
        const bool open=workspace_->layout().groupWith("scene:"+id);
        openCount+=open;
        tabs.push_back({{"id",id},{"path",entry.document.path.string()},
                        {"dirty",entry.document.dirty()},{"open",open},{"selection",entry.document.selected}});
    }
    return {{"schema",protocol().at("protocol")},{"version",QCoreApplication::applicationVersion().toStdString()},{"running",running},
            {"session",agentSession_},{"phase",!running?"closed":QApplication::activeModalWidget()?"busy":"ready"},
            {"pid",QCoreApplication::applicationPid()},{"project",project_->manifest.string()},
            {"scene",sceneId_},{"selection",document_?document_->selected:""},{"documents",tabs},
            {"selectedObjects",document_?Json(document_->selection()):Json::array()},
            {"gameRunning",player_.state()!=QProcess::NotRunning},{"gamePaused",previewPaused_},{"gamePID",player_.processId()},
            {"preview",agentPreview_},
            {"buildRunning",buildPanel_->busy()},
            {"tabsCount",openCount},{"docks",workspace_->layout().save()}};
}

void StudioWindow::closeAgentSession() {
    if (!projectSessionLock_) return;
    auto state=agentState(false);
    state["heartbeatMs"]=QDateTime::currentMSecsSinceEpoch();
    writeJson(project_->root()/".cnovels"/"QtAgent"/"studio.json",state);
    projectSessionLock_.reset();
    agentSession_.clear();
    lastAgentState_=nullptr;
}

void StudioWindow::pollAgent() {
    if (!projectSessionLock_) return;
    const auto agentRoot=project_->root()/".cnovels"/"QtAgent";
    const auto status=agentRoot/"studio.json";
    const auto publish=[&] {
        const auto now=QDateTime::currentMSecsSinceEpoch();
        auto state=agentState();
        if (state==lastAgentState_ && now-agentHeartbeat_<1000 && fs::exists(status)) return;
        lastAgentState_=state;
        state["heartbeatMs"]=now;
        writeJson(status,state);
        agentHeartbeat_=now;
    };
    publish();
    const auto directory=agentRoot/"Sessions"/agentSession_;
    const auto requests=directory/"Requests";
    if (!fs::is_directory(requests)) return;
    fs::create_directories(directory/"Processing");
    for (const auto& file : fs::directory_iterator(requests)) {
        if (!file.is_regular_file() || file.path().extension()!=".json" || file.path().filename().string().starts_with(".")) continue;
        const auto name=file.path().filename();
        const auto response=directory/"Responses"/name;
        const auto processing=directory/"Processing"/name;
        std::error_code error;
        if (fs::exists(response)) {
            fs::remove(file.path(),error);
            continue;
        }
        if (fs::exists(processing)) continue;
        fs::rename(file.path(),processing,error);
        if (error) continue;
        Json reply;
        try {
            if (QApplication::activeModalWidget())
                reply={{"ok",false},{"code","studio.busy"},{"error","Studio is waiting for a dialog"}};
            else reply=agentRequest(readJson(processing),file.path().stem().string());
        } catch (const PreviewValidationError& failure) {
            reply={{"ok",false},{"code","project.validation"},{"error",failure.what()},{"issues",failure.issues}};
        } catch (const std::exception& failure) {
            reply={{"ok",false},{"code","command.failed"},{"error",failure.what()}};
        }
        reply["session"]=agentSession_;
        reply["requestId"]=name.stem().string();
        reply["requestState"]="completed";
        writeJson(response,reply);
        fs::remove(processing,error);
        publish();
    }
}

Json StudioWindow::agentRequest(const Json& request,const std::string& token) {
    const auto action=request.at("action").get<std::string>();
    const auto& available=protocol().at("commands");
    if (!available.contains(action) || available.at(action).value("local",false))
        return {{"ok",false},{"code","command.unknown"},{"error","Unknown Studio command: "+action}};
    const auto id=request.value("node",std::string{});
    const auto scene=request.value("scene",std::string{});
    const auto value=request.value("value",std::string{});
    if (action=="open-panel") {
        if (id!="hierarchy" && id!="inspector" && id!="assets" && id!="console" && id!="tiles" && id!="asset-store")
            throw std::runtime_error("Unknown Studio panel");
        openPanel(id);
    } else if (action=="reset-layout") resetWorkspace();
    else if (action=="snapshot") {
        const auto image=project_->root()/".cnovels"/"QtAgent"/"Sessions"/agentSession_/"Frames"/(token+".png");
        fs::create_directories(image.parent_path());
        if (!grab().save(QString::fromStdU16String(image.u16string()))) throw std::runtime_error("Cannot write Studio screenshot");
        return {{"ok",true},{"path",image.string()},{"state",agentState()}};
    } else if (action=="inspect-ui") {
        const auto data=request.value("data",Json::object());
        if (data.contains("captureId")) return gameView_->uiInspection(data.at("captureId").get<std::uint64_t>());
        if (player_.state()==QProcess::NotRunning)
            return {{"ok",false},{"code","player.offline"},{"error","Start Play Preview to inspect the UI"}};
        std::optional<QPointF> point;
        if (data.contains("point")) {
            const auto xy=data.at("point").get<std::array<double,2>>();
            point=QPointF(xy[0],xy[1]);
        }
        return {{"ok",true},{"ready",false},{"captureId",gameView_->requestUiInspection(point)}};
    } else if (action=="select-tab" || action=="close-tab" || action=="move-tab") {
        const auto& layout=workspace_->layout();
        if (!layout.groupWith(id)) throw std::runtime_error("Choose an open tab");
        if (action=="select-tab") workspace_->activate(id);
        else if (action=="close-tab") {
            if (const auto doc=documents_.find(id.starts_with("scene:")?id.substr(6):std::string{});doc!=documents_.end() && doc->second.document.dirty())
                throw std::runtime_error("Save or close the modified scene in Studio");
            if (const auto asset=assetEditors_.find(id);asset!=assetEditors_.end() && asset->second->dirty())
                throw std::runtime_error("Save or close the modified asset in Studio");
            for (const auto& tab : tabsClosingWithUiAssets({id})) {
                const auto asset=assetEditors_.find(tab);
                if (asset!=assetEditors_.end() && asset->second->dirty())
                    throw std::runtime_error("Save or close the modified interface in Studio");
            }
            closeTabs({id});
        } else {
            const bool center=value=="center";
            const auto group=center?layout.editorGroup():
                layout.groupWith(value=="left"?"hierarchy":value=="right"?"inspector":value=="bottom"?"assets":"");
            if (!group) throw std::runtime_error("Choose an available dock group");
            workspace_->move(id,group,DropZone::Center,0);
        }
    } else if (action=="stop") stopPreview();
    else if (action=="pause" || action=="resume") {
        if (player_.state()==QProcess::NotRunning || previewStopping_)
            return {{"ok",false},{"code","player.offline"},{"error","The preview is not running"}};
        setPreviewPaused(action=="pause");
    }
    else if (action=="validate") {
        QTemporaryDir directory;
        if (!directory.isValid()) throw std::runtime_error(directory.errorString().toStdString());
        const auto snapshot=capturePlaytest(fs::path(directory.path().toStdU16String())/"Project");
        auto result=prepareProject(snapshot);
        result["source"]="draft";
        result["revision"]=playtestRevision(snapshot,result);
        return result;
    } else if (action=="asset" || action=="edit-asset" || action=="create-asset" || action=="move-asset" || action=="create-folder" ||
               action=="create-scene" || action=="references" || action=="asset-undo" || action=="asset-redo")
        return agentProjectRequest(action,request);
    else if (action=="import-ui")
        return importUiPackage(request.at("data"),request.value("plan",false),request.value("confirm",std::string{}),
                               scene,request.value("revision",std::string{}));
    else {
        auto target=scene.empty()?sceneId_:scene;
        if (target.empty() && action=="save" && request.value("data",Json::object()).value("scope",std::string{})=="project")
            target=project_->startupScene();
        return agentSceneRequest(request,target,id,value);
    }
    return {{"ok",true},{"state",agentState()}};
}

Json StudioWindow::agentSceneRequest(const Json& request,const std::string& scene,const std::string& id,const std::string& value) {
    const auto action=request.at("action").get<std::string>();
    if (scene.empty()) throw std::runtime_error("Specify a scene with --scene");
    const auto existing=documents_.find(scene);
    if (action=="document") {
        auto saved=existing==documents_.end()?std::optional{readSceneDocument(scene)}:std::nullopt;
        auto& document=saved?*saved:existing->second.document;
        auto result=Json{{"ok",true},{"source",saved && !saved->dirty()?"disk":"draft"},{"scene",scene},
                         {"revision",sceneRevision(document)},{"undoOperation",document.historyOperation(false)},
                         {"redoOperation",document.historyOperation(true)},{"state",agentState()}};
        if (id.empty()) result["document"]=document.data;
        else if (const auto* node=findNode(document.data.at("objects"),id)) result["node"]=*node;
        else if (const auto* folder=editorFolder(document.data,id)) result["node"]=*folder;
        else throw std::runtime_error("Unknown scene target: "+id);
        return result;
    }
    if (action=="open" || action=="select") {
        openScene(scene);
        if (action=="select") {
            if (id!="scene" && !findNode(document_->data.at("objects"),id) && !editorFolder(document_->data,id))
                throw std::runtime_error("Unknown scene target: "+id);
            selectObject(id);
        }
        return {{"ok",true},{"state",agentState()}};
    }
    loadSceneTab(scene);
    auto& document=documents_.at(scene).document;
    const auto expected=request.value("revision",std::string{});
    const auto before=sceneRevision(document);
    if (!expected.empty() && expected!=before)
        return {{"ok",false},{"code","document.conflict"},{"error","The scene or its resources changed"},{"revision",before}};
    if (action!="play" && readText(document.path)!=document.baseRevision())
        return {{"ok",false},{"code","document.external_change"},{"error","The scene file changed on disk"},{"revision",before}};
    auto result=Json::object();
    if (action=="save") {
        auto scenes=scenesToSave({scene});
        std::vector<std::string> assets;
        if (request.value("data",Json::object()).value("scope",std::string{})=="project") {
            scenes.clear();
            for (const auto& [key,entry]:documents_) if (sceneNeedsSave(entry.document)) scenes.insert(key);
            scenes=scenesToSave(std::move(scenes));
            for (const auto& [key,editor]:assetEditors_) if (editor->dirty()) assets.push_back(key);
        }
        auto revisions=Json::object();
        std::set<std::string> files;
        const auto track=[&](const fs::path& path) { files.insert(path.lexically_relative(project_->root()).generic_string()); };
        for (const auto& entry:scenes) {
            const auto& target=documents_.at(entry).document;
            revisions[entry]=sceneRevision(target);
            if (sceneNeedsSave(target)) {
                auto sceneData=target.data;
                const JsonWriter collect=[&](const fs::path& path,const Json&){ track(path); };
                saveSceneAssets(sceneData,collect,&target.savedData());
                if (saveMapReferences(entry,sceneData,target,collect)) track(target.path);
            }
        }
        for (const auto& entry:assets) {
            const auto* editor=assetEditors_.at(entry);
            revisions[entry]=textRevision(editor->source(),readText(editor->path));
            track(editor->path);
        }
        const auto confirmation=QCryptographicHash::hash(QByteArray::fromStdString(revisions.dump()),QCryptographicHash::Sha256).toHex().toStdString();
        result={{"affectedScenes",scenes},{"affectedAssets",assets},{"affectedFiles",files},
                {"revisions",revisions},{"confirmation",confirmation}};
        const auto token=request.value("confirm",std::string{});
        if (!token.empty() && token!=confirmation)
            return {{"ok",false},{"code","document.conflict"},{"error","The save plan changed"},{"plan",result}};
        if (!request.value("plan",false)) saveProjectDocuments(scenes,assets);
        result["applied"]=!request.value("plan",false);
    } else if (action=="play") {
        if (player_.state()!=QProcess::NotRunning) throw std::runtime_error("Stop the running Player first");
        const auto options=request.value("data",Json::object());
        launchPreview(scene,options.value("novel",std::string{}),false,options.value("entry",std::string{}));
        result["preview"]=agentPreview_;
    } else if (action=="undo" || action=="redo") {
        const auto redo=action=="redo";
        const auto operation=document.historyOperation(redo);
        const auto requested=request.value("operation",std::uint64_t{0});
        if (requested && requested!=operation)
            return {{"ok",false},{"code","history.conflict"},{"error","The requested operation is no longer next in history"},{"operation",operation}};
        editSceneHistory(redo,scene);
        result["applied"]=operation!=0;
        result["operation"]=operation;
    } else if (action=="replace-map") {
        const auto asset=request.at("data").at("path").get<std::string>();
        const auto confirmation=request.value("confirm",std::string{});
        result=applySceneObjectEdit([&](const ReadScene& readScene,const ReadReferenceIndex& references){
            return planMapFileEdit(*project_,scene,id,asset,readScene,references);
        },true,&confirmation,scene);
    } else if (action=="delete") {
        if (editorFolder(document.data,id)) {
            const auto token=request.value("confirm",std::string{});
            if (!token.empty() && token!=before)
                return {{"ok",false},{"code","document.conflict"},{"error","The folder plan changed"},{"revision",before}};
            if (!token.empty()) {
                deleteEditorFolder(document,id);
                refreshLinkedScenes({scene},scene);
            }
            result={{"applied",!token.empty()},{"confirmation",before},{"references",Json::array()},{"affectedScenes",{scene}}};
        } else {
            if (!findNode(document.data.at("objects"),id)) throw std::runtime_error("Specify an existing scene object with --node");
            const auto confirmation=request.value("confirm",std::string{});
            result=deleteObjects({id},&confirmation,scene);
        }
    } else if (action=="batch") {
        const auto batch=request.contains("data")?request.at("data"):Json::parse(value);
        const auto operations=batch.is_object()?batch.at("operations"):batch;
        if (!operations.is_array() || operations.empty() || operations.size()>100)
            throw std::runtime_error("Batch requires between 1 and 100 operations");
        auto revisions=batch.is_object()?batch.value("revisions",Json::object()):Json::object();
        if (!expected.empty()) revisions[scene]=expected;
        ProjectEditSession::StagedScenes stages;
        auto results=Json::array();
        for (const auto& operation:operations) {
            if (operation.at("action")=="batch") throw std::runtime_error("Nested batches are unavailable");
            const auto target=operation.value("scene",scene);
            auto candidate=stages.find(target);
            if (candidate==stages.end()) {
                loadSceneTab(target);
                const auto& original=documents_.at(target).document;
                const auto revision=sceneRevision(original);
                if (!revisions.contains(target))
                    return {{"ok",false},{"code","document.revision_required"},{"error","Supply a revision for every scene in the batch"},{"scene",target}};
                if (revisions.at(target)!=revision || readText(original.path)!=original.baseRevision())
                    return {{"ok",false},{"code","document.conflict"},{"error","A scene or its resources changed"},{"scene",target},{"revision",revision}};
                candidate=stages.emplace(target,original.fork()).first;
            }
            results.push_back(editSession_.changeScene(*project_,candidate->second,operation));
        }
        const auto conflicts=editSession_.sharedMapConflicts(*project_,stages);
        if (!conflicts.empty())
            return {{"ok",false},{"code","document.shared_map_conflict"},{"error","Two drafts edit the same map asset"},{"conflicts",conflicts}};
        const auto group=editSession_.apply(stages,scene);
        result={{"results",std::move(results)},{"applied",static_cast<bool>(group)}};
        if (group) {
            trackLinkedHistory(group);
            refreshLinkedScenes(group->ids,scene);
            result["operation"]=group->operation;
            result["affectedScenes"]=group->ids;
        }
    } else {
        if ((action=="set-object-component" || action=="set-game-screen") && expected.empty())
            return {{"ok",false},{"code","document.revision_required"},{"error","Supply --revision from agent document"}};
        Json command={{"action",action},{"node",id}};
        if (action=="add") {
            command["value"]=request.value("data",Json{{"type",request.value("type",std::string{"Group"})},{"name",value}});
            command["id"]=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            if (command.at("value").contains("id")) command["id"]=command.at("value").at("id");
        } else if (request.contains("data")) command["value"]=request.at("data");
        else if (action=="rename") command["value"]=QString::fromStdString(value).trimmed().toStdString();
        else if (!value.empty()) command["value"]=Json::parse(value);
        ProjectEditSession::StagedScenes stages;
        auto& next=stages.emplace(scene,document.fork()).first->second;
        result=editSession_.changeScene(*project_,next,command);
        const auto conflicts=editSession_.sharedMapConflicts(*project_,stages);
        if (!conflicts.empty())
            return {{"ok",false},{"code","document.shared_map_conflict"},{"error","Two drafts edit the same map asset"},{"conflicts",conflicts}};
        const auto group=editSession_.apply(stages,scene);
        if (group) {
            result["operation"]=group->operation;
            refreshLinkedScenes({scene},scene);
        }
    }
    if (!result.contains("ok")) result["ok"]=true;
    result["revision"]=sceneRevision(document);
    result["state"]=agentState();
    return result;
}

Json StudioWindow::agentProjectRequest(const std::string& action,const Json& request) {
    const auto options=request.value("data",Json::object());
    const auto root=project_->root();
    const auto asset=[&](const std::string& path) {
        const auto result=project_->asset(path);
        const auto assets=project_->asset("Assets");
        if (result==assets || !containsPath(assets,result)) throw std::runtime_error("Choose a path inside Assets");
        return result;
    };
    if (action=="create-scene") {
        const auto id=options.at("id").get<std::string>();
        static const std::regex valid("[A-Za-z0-9_][A-Za-z0-9_-]*");
        if (!std::regex_match(id,valid)) throw std::runtime_error("Use letters, digits, underscores or hyphens for the scene ID");
        const auto name=options.value("name",id);
        const auto file="Assets/Scenes/"+id+".scene";
        const auto path=asset(file);
        const auto lock=lockSave();
        finishPendingProjectSave();
        const auto manifest=readText(project_->manifest);
        if (Json::parse(manifest)!=project_->data)
            return {{"ok",false},{"code","document.external_change"},{"error","The project manifest changed on disk"}};
        auto config=project_->data;
        if (config.at("scenes").contains(id) || fs::exists(fs::symlink_status(path)))
            throw std::runtime_error("The scene already exists");
        config["scenes"][id]=file;
        ProjectSavePlan transaction;
        transaction.revisions.emplace(project_->manifest,manifest);
        transaction.writes.emplace(project_->manifest,config.dump(2)+'\n');
        const auto version=readJson(project_->scenePath(project_->startupScene())).at("schema");
        const Json scene={{"schema",version},{"id",id},{"name",name},{"objects",Json::array()}};
        transaction.writes.emplace(path,scene.dump(2)+'\n');
        stageProjectSave(*project_,transaction);
        replayProjectSaveJournal(*project_);
        project_->data=std::move(config);
        rebuildSceneMenu();
        return {{"ok",true},{"scene",id},{"path",file}};
    }
    if (action=="asset-undo" || action=="asset-redo") {
        const auto lock=lockSave();
        finishPendingProjectSave();
        const auto applied=action=="asset-undo"?assetHistory_->undo():assetHistory_->redo();
        if (applied) {
            project_->indexMapAssets();
            assetFilesChanged();
        }
        return {{"ok",true},{"applied",applied}};
    }
    if (action=="references" || action=="move-asset") {
        std::map<std::string,Document,std::less<>> closed;
        const auto index=projectReferenceIndex(*project_,{
            [&](const std::string& id)->const Json& {
                if (const auto found=documents_.find(id);found!=documents_.end()) return found->second.document.data;
                if (const auto found=closed.find(id);found!=closed.end()) return found->second.data;
                return closed.emplace(id,readSceneDocument(id)).first->second.data;
            },[&](const fs::path& path)->std::optional<std::string> {
                const auto tab="asset:"+path.lexically_relative(root).generic_string();
                if (const auto found=assetEditors_.find(tab);found!=assetEditors_.end() && found->second->dirty())
                    return found->second->source();
                return std::nullopt;
            }});
        if (action=="references") {
            const auto kind=options.value("kind",std::string{"assets"});
            const auto target=options.at("target").get<std::string>();
            return {{"ok",true},{"references",index.at(kind).value(target,Json::array())}};
        }
        const auto from=asset(options.at("from"));
        const auto to=asset(options.at("to"));
        const auto relative=from.lexically_relative(root).generic_string();
        const auto destination=to.lexically_relative(root).generic_string();
        if (!fs::is_regular_file(from) || from.extension()!=to.extension() || !fs::is_directory(to.parent_path()))
            throw std::runtime_error("Choose an existing file and a destination of the same type");
        if (assetEditors_.contains("asset:"+relative)) throw std::runtime_error("Close the source asset tab before moving it");
        const auto references=index.at("assets").value(relative,Json::array());
        const auto map=from.extension()==".map"?readJson(from):Json{};
        const auto stableMap=isMapFile(map) && !map.value("assetId",std::string{}).empty();
        const auto allScenes=std::ranges::all_of(references,[&](const Json& reference) {
            return std::ranges::any_of(project_->data.at("scenes"),[&](const Json& file){ return file==reference.at("file"); });
        });
        const auto stableBindings=[&](auto& self,const Json& nodes)->bool {
            for (const auto& node:nodes) {
                if (node.value("mapFile",std::string{})==relative &&
                    node.value("mapAssetId",std::string{})!=map.at("assetId")) return false;
                if (node.contains("children") && !self(self,node.at("children"))) return false;
            }
            return true;
        };
        const auto bindingsSafe=stableMap && allScenes && std::ranges::all_of(project_->data.at("scenes"),[&](const Json& file) {
            return stableBindings(stableBindings,readJson(project_->asset(file)).at("objects"));
        });
        const auto listed=project_->data.value("includeAssets",Json::array());
        const auto directlyIncluded=std::ranges::any_of(listed,[&](const Json& path){ return path==relative; });
        const auto extension=from.extension();
        const auto relativeDependencies=extension==".ui" || extension==".rml" || extension==".rcss" ||
            extension==".tmj" || extension==".tsj";
        const auto safe=(references.empty() || bindingsSafe) && !directlyIncluded &&
                         (from.parent_path()==to.parent_path() || !relativeDependencies);
        auto result=Json{{"ok",true},{"applied",false},{"references",references},{"canMove",safe},{"from",relative},{"to",destination}};
        QFile source(QString::fromStdU16String(from.u16string()));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!source.open(QIODevice::ReadOnly) || !hash.addData(&source)) throw std::runtime_error("Cannot read the asset");
        source.close();
        hash.addData(QByteArray::fromStdString(result.dump()));
        const auto confirmation=hash.result().toHex().toStdString();
        result["confirmation"]=confirmation;
        const auto token=request.value("confirm",std::string{});
        if (token.empty()) return result;
        if (token!=confirmation || !safe)
            return {{"ok",false},{"code","asset.move_conflict"},{"error","The move plan changed or needs reference updates"},{"plan",result}};
        const auto lock=lockSave();
        finishPendingProjectSave();
        const auto moved=assetHistory_->move(from,to);
        if (moved) {
            project_->indexMapAssets();
            assetFilesChanged();
        }
        result["applied"]=moved;
        return result;
    }
    const auto path=asset(options.at("path"));
    const auto relative=path.lexically_relative(root).generic_string();
    const auto tab="asset:"+relative;
    if (action=="create-folder" || action=="create-asset") {
        const auto lock=lockSave();
        if (action=="create-folder") assetHistory_->createFolder(path.parent_path(),path.filename());
        else assetHistory_->createFile(path.parent_path(),path.filename(),options.at("text").get<std::string>());
        assetFilesChanged();
        return {{"ok",true},{"path",relative}};
    }
    const auto extension=path.extension();
    if (extension!=".novel" && extension!=".lua" && extension!=".ui" && extension!=".rml" &&
        extension!=".rcss" && extension!=".prefab" && extension!=".blueprint")
        throw std::runtime_error("Choose an editable text asset");
    const auto disk=readText(path);
    const auto opened=assetEditors_.find(tab);
    const auto draft=opened==assetEditors_.end()?disk:opened->second->source();
    const auto revision=textRevision(draft,disk);
    if (action=="asset")
        return {{"ok",true},{"path",relative},{"text",draft},{"source",opened==assetEditors_.end()?"disk":"draft"},{"revision",revision}};
    if (request.value("revision",std::string{})!=revision)
        return {{"ok",false},{"code","asset.conflict"},{"error","Supply the current revision from agent asset"},{"revision",revision}};
    loadAssetTab(tab);
    auto* editor=assetEditors_.at(tab);
    if (editor->baseSource()!=disk)
        return {{"ok",false},{"code","document.external_change"},{"error","The asset changed on disk"}};
    editor->replaceSource(options.at("text").get<std::string>());
    return {{"ok",true},{"path",relative},{"revision",textRevision(editor->source(),disk)},{"dirty",editor->dirty()}};
}

}
