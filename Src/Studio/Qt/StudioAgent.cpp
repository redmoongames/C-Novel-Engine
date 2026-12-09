#include "Studio/Qt/StudioWindow.hpp"

#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/Workspace.hpp"

#include <QApplication>

namespace cn::studio::qt {

Json StudioWindow::agentState(bool running) const {
    auto tabs=Json::array();
    std::size_t openCount=0;
    for (const auto& [id,entry] : documents_) {
        const bool open=workspace_->layout().groupWith("scene:"+id);
        openCount+=open;
        tabs.push_back({{"id",id},{"path",entry.document.path.string()},
                        {"dirty",entry.document.dirty()},{"open",open},{"selection",entry.document.selected}});
    }
    return {{"schema",1},{"version",QCoreApplication::applicationVersion().toStdString()},{"running",running},
            {"pid",QCoreApplication::applicationPid()},{"project",project_->manifest.string()},
            {"scene",sceneId_},{"selection",document_?document_->selected:""},{"documents",tabs},
            {"selectedObjects",document_?Json(document_->selection()):Json::array()},
            {"gameRunning",player_.state()!=QProcess::NotRunning},{"gamePaused",previewPaused_},{"gamePID",player_.processId()},
            {"buildRunning",builder_.state()!=QProcess::NotRunning},
            {"tabsCount",openCount},{"docks",workspace_->layout().save()}};
}

void StudioWindow::pollAgent() {
    if (!project_ || QApplication::activeModalWidget()) return;
    const auto directory=project_->root()/".cnovels"/"QtAgent";
    const auto status=directory/"studio.json";
    const auto state=agentState();
    if (state!=lastAgentState_ || !fs::exists(status)) {
        writeJson(status,state);
        lastAgentState_=state;
    }
    const auto requests=directory/"Requests";
    if (!fs::is_directory(requests)) return;
    for (const auto& file : fs::directory_iterator(requests)) {
        if (!file.is_regular_file() || file.path().extension()!=".json" || file.path().filename().string().starts_with(".")) continue;
        Json reply;
        try { reply=agentRequest(readJson(file.path()),file.path().stem().string()); }
        catch (const std::exception& error) { reply={{"ok",false},{"error",error.what()}}; }
        const auto updated=agentState();
        if (updated!=lastAgentState_) {
            writeJson(status,updated);
            lastAgentState_=updated;
        }
        writeJson(directory/"Responses"/file.path().filename(),reply);
        std::error_code error;
        fs::remove(file.path(),error);
    }
}

Json StudioWindow::agentRequest(const Json& request,const std::string& token) {
    const auto action=request.at("action").get<std::string>();
    const auto id=request.value("node",std::string{});
    const auto scene=request.value("scene",std::string{});
    const auto value=request.value("value",std::string{});
    if (action=="open-panel") {
        if (id!="hierarchy" && id!="inspector" && id!="assets" && id!="console" && id!="tiles" && id!="asset-store")
            throw std::runtime_error("Unknown Studio panel");
        openPanel(id);
    } else if (action=="reset-layout") resetWorkspace();
    else if (action=="snapshot") {
        const auto image=project_->root()/".cnovels"/"QtAgent"/"Frames"/(token+".png");
        fs::create_directories(image.parent_path());
        if (!grab().save(QString::fromStdU16String(image.u16string()))) throw std::runtime_error("Cannot write Studio screenshot");
        return {{"ok",true},{"path",image.string()},{"state",agentState()}};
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
    else {
        if (!scene.empty()) openScene(scene);
        if (!document_) throw std::runtime_error("No open scene");
        if (action=="open") return {{"ok",true},{"state",agentState()}};
        if (action=="add") {
            const auto node=addSceneNode(request.value("type",std::string{"Group"}),value);
            return {{"ok",true},{"node",node},{"state",agentState()}};
        }
        if (action=="document") return {{"ok",true},{"document",document_->data},{"state",agentState()}};
        if (action=="delete") {
            if (id.empty() || !findNode(document_->data.at("objects"),id))
                throw std::runtime_error("Specify an existing scene object with --node");
            const auto confirmation=request.value("confirm",std::string{});
            auto result=deleteObjects({id},&confirmation);
            result["state"]=agentState();
            return result;
        }
        if (action=="save") saveScene();
        else if (action=="play") {
            if (player_.state()!=QProcess::NotRunning) throw std::runtime_error("Stop the running Player first");
            playScene();
        } else if (action=="undo" || action=="redo") {
            editSceneHistory(action=="redo");
        } else {
            if (id!="scene" && !findNode(document_->data.at("objects"),id))
                throw std::runtime_error("Unknown object: "+id);
            if (action=="select") selectObject(id);
            else if (action=="move") {
                const auto point=Json::parse(value);
                if (!point.is_array() || point.size()!=2) throw std::runtime_error("Use [x,y] for the position");
                if (moveSceneObject(*project_,*document_,id,point.at(0),point.at(1))) refreshMap();
            } else if (action=="set-object-component") {
                const auto component=Json::parse(value);
                setObjectComponent(*project_,*document_,id,component.at("component"),component.at("value"));
                refreshMap();
            } else if (action=="rename") {
                renameSceneObject(id,QString::fromStdString(value));
            } else if (action=="enabled") {
                if (id=="scene" || (value!="true" && value!="false"))
                    throw std::runtime_error("Specify an object and a valid value");
                document_->change([&](Json& data) {
                    auto& node=*findNode(data.at("objects"),id);
                    node["enabled"]=value=="true";
                });
                refreshMap();
            } else throw std::runtime_error("Unknown Studio command: "+action);
        }
    }
    return {{"ok",true},{"state",agentState()}};
}

}
