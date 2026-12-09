#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/StudioTheme.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/SceneSave.hpp"

#include <QApplication>
#include <QLockFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <SDL3/SDL.h>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
using cn::Json;
using cn::Project;
namespace fs=cn::fs;

constexpr int interrupted=73;
constexpr auto targetMap="Assets/Maps/recovery-source.map";
constexpr auto referringMap="Assets/Maps/recovery-referring.map";

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

fs::path recoveryDraft(const Project& project,const std::string& id) {
    return project.root()/".cnovels/QtRecovery"/(id+".json");
}

void interruptSave(const Project& project) {
    auto lockPath=cn::studio::sceneSaveJournal(project);
    lockPath.replace_extension(".lock");
    QLockFile lock(QString::fromStdU16String(lockPath.u16string()));
    lock.setStaleLockTime(0);
    require(lock.tryLock(),"The writer must acquire the project save lock");
    std::map<std::string,Json,std::less<>> scenes;
    for (const auto& [id,file]:project.data.at("scenes").items()) scenes.emplace(id,project.readScene(id));
    const auto plan=cn::studio::planSceneDeletion(project,"interactions",{"room"},
        [&](const std::string& id) -> const Json& { return scenes.at(id); });
    require(plan.scenes.size()==2,"Deleting the map must affect both scenes");
    cn::studio::SceneSaveFiles files;
    const cn::JsonWriter collect=[&](const fs::path& path,const Json& value){ files.emplace(path,value.dump(2)+'\n'); };
    for (const auto& [id,scene]:plan.scenes) {
        auto serialized=scene;
        cn::studio::saveSceneMapAssets(project,serialized,collect);
        collect(project.scenePath(id),serialized);
    }
    cn::studio::stageSceneSave(project,files,{recoveryDraft(project,"interactions"),recoveryDraft(project,"mansion")});
    cn::studio::finishSceneSave(project,[&](const fs::path& file,std::string_view contents){
        cn::writeDurableText(file,contents);
        if (file==project.scenePath("interactions")) std::_Exit(interrupted);
    });
    throw std::runtime_error("The test process must exit between the two scene writes");
}

void recoveryWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=Project::create(fs::path(directory.path().toStdU16String()),"Interrupted Scene Save",starter);
    const auto source=project.scenePath("interactions");
    const auto dependent=project.scenePath("mansion");
    cn::writeJson(project.asset(targetMap),cn::studio::newEditableMapAsset("room"));
    auto other=cn::studio::newEditableMapAsset("other-map");
    other["object"]["children"].push_back({{"id","arrival"},{"type","Trigger"},
        {"on_enter",Json::array({{{"type","load_scene"},{"target","interactions"},{"map","room"}}})}});
    cn::writeJson(project.asset(referringMap),other);
    cn::writeJson(source,{{"schema",1},{"id","interactions"},{"name","Original room"},{"defaultMap","room"},
        {"objects",Json::array({
            {{"id","room"},{"type","Map2D"},{"mapFile",targetMap}},
            {{"id","hud"},{"type","Interface"},{"asset","Assets/UI/hud.ui"}}
        })}});
    cn::writeJson(dependent,{{"schema",1},{"id","mansion"},{"name","Referring scene"},
        {"backgroundScene","interactions"},{"backgroundMap","room"},
        {"objects",Json::array({{{"id","other-map"},{"type","Map2D"},{"mapFile",referringMap}}})}});
    const auto before=cn::readText(dependent);
    cn::writeJson(recoveryDraft(project,"interactions"),{{"base",cn::readText(source)},{"scene",project.readScene("interactions")}});
    cn::writeJson(recoveryDraft(project,"mansion"),{{"base",before},{"scene",project.readScene("mansion")}});
    require(project.validate().empty(),"Both scenes must be valid before saving");

    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
        {"--interrupt",QString::fromStdU16String(project.manifest.u16string())});
    require(writer.waitForStarted(3000) && writer.waitForFinished(5000),"The interrupted writer must finish");
    if (writer.exitStatus()!=QProcess::NormalExit || writer.exitCode()!=interrupted)
        throw std::runtime_error("Writer did not reach the interruption point: "+writer.readAllStandardError().toStdString());
    require(!cn::findNode(cn::readJson(source).at("objects"),"room") && cn::readText(dependent)==before &&
            fs::is_regular_file(cn::studio::sceneSaveJournal(project)),
            "The first scene must reach disk while the second scene is still at its old revision");
    require(!project.validate().empty(),"The interrupted save must leave a real dangling map reference on disk");

    auto external=cn::readJson(dependent);
    external["name"]="External revision";
    cn::writeJson(dependent,external);
    {
        cn::studio::qt::StudioWindow studio;
        bool rejected=false;
        try { studio.openProject(project.manifest,"interactions"); }
        catch (const std::exception&) { rejected=true; }
        require(rejected && cn::readJson(dependent)==external && fs::exists(cn::studio::sceneSaveJournal(project)),
                "Recovery must preserve an external file change and keep the pending journal");
    }
    cn::writeText(dependent,before);

    cn::studio::qt::StudioWindow restarted;
    restarted.openProject(project.manifest,"interactions");
    const auto saved=project.readScene("mansion");
    const auto* arrival=cn::findNode(saved.at("objects"),"arrival");
    require(!saved.contains("backgroundMap") && !saved.contains("backgroundScene") &&
            arrival && arrival->at("on_enter").empty(),
            "Studio startup must replay the referring scene and its map asset");
    require(project.validate().empty() && fs::is_regular_file(project.asset(targetMap)) &&
            !fs::exists(recoveryDraft(project,"interactions")) && !fs::exists(recoveryDraft(project,"mansion")) &&
            !fs::exists(cn::studio::sceneSaveJournal(project)),
            "Recovery must leave a valid project, retain the original map asset and clear saved drafts");

    auto* tree=restarted.findChild<QTreeWidget*>("sceneHierarchy");
    require(tree,"Studio must open the recovered scene hierarchy");
    bool canvas=false;
    for (QTreeWidgetItemIterator item(tree);*item;++item) {
        const auto id=(*item)->data(0,Qt::UserRole).toString();
        require(id!="room","Studio must load the committed scene instead of its pre-save draft");
        canvas=canvas || id=="hud";
    }
    require(canvas && !cn::studio::finishSceneSave(project),"Canvas must survive and a second replay must be a no-op");
}

}

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {
        if (argc==3 && std::string_view(argv[1])=="--interrupt") interruptSave(Project::open(argv[2]));
        if (argc!=2 || !SDL_Init(0)) return 1;
        cn::studio::qt::applyStudioTheme(app);
        recoveryWorkflow(argv[1]);
        SDL_Quit();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
