#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/StudioTheme.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/ProjectSaveJournal.hpp"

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
constexpr auto texture="Assets/Transactions/original.bin";
constexpr auto movedTexture="Assets/Transactions/renamed.bin";
constexpr auto obsolete="Assets/Transactions/obsolete.bin";
constexpr auto editedUi="Assets/Transactions/main.ui";
constexpr auto style="chapter.rcss";
const std::string originalBytes{"\0\xff\xde",3};

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

fs::path recoveryDraft(const Project& project,const std::string& id) {
    return project.root()/".cnovels/QtRecovery"/(id+".json");
}

void interruptSave(const Project& project) {
    auto lockPath=cn::studio::projectSaveJournalPath(project);
    lockPath.replace_extension(".lock");
    QLockFile lock(QString::fromStdU16String(lockPath.u16string()));
    lock.setStaleLockTime(0);
    require(lock.tryLock(),"The writer must acquire the project save lock");
    std::map<std::string,Json,std::less<>> scenes;
    for (const auto& [id,file]:project.data.at("scenes").items()) scenes.emplace(id,project.readScene(id));
    const auto plan=cn::studio::planSceneDeletion(project,"interactions",{"room"},
        [&](const std::string& id) -> const Json& { return scenes.at(id); });
    require(plan.scenes.size()==2,"Deleting the map must affect both scenes");
    cn::studio::ProjectFileContents files;
    const cn::JsonWriter collect=[&](const fs::path& path,const Json& value){ files.emplace(path,value.dump(2)+'\n'); };
    for (const auto& [id,scene]:plan.scenes) {
        auto serialized=scene;
        cn::studio::saveSceneMapAssets(project,serialized,collect);
        collect(project.scenePath(id),serialized);
    }
    cn::studio::stageLegacySceneSave(project,files,{recoveryDraft(project,"interactions"),recoveryDraft(project,"mansion")});
    cn::studio::replayProjectSaveJournal(project,[&](const fs::path& file,std::string_view contents){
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
            fs::is_regular_file(cn::studio::projectSaveJournalPath(project)),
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
        require(rejected && cn::readJson(dependent)==external && fs::exists(cn::studio::projectSaveJournalPath(project)),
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
            !fs::exists(cn::studio::projectSaveJournalPath(project)),
            "Recovery must leave a valid project, retain the original map asset and clear saved drafts");

    auto* tree=restarted.findChild<QTreeWidget*>("sceneHierarchy");
    require(tree,"Studio must open the recovered scene hierarchy");
    bool canvas=false;
    for (QTreeWidgetItemIterator item(tree);*item;++item) {
        const auto id=(*item)->data(0,Qt::UserRole).toString();
        require(id!="room","Studio must load the committed scene instead of its pre-save draft");
        canvas=canvas || id=="hud";
    }
    require(canvas && !cn::studio::replayProjectSaveJournal(project),"Canvas must survive and a second replay must be a no-op");
}

void interruptProjectSave(const Project& project) {
    auto lockPath=cn::studio::projectSaveJournalPath(project);
    lockPath.replace_extension(".lock");
    QLockFile lock(QString::fromStdU16String(lockPath.u16string()));
    lock.setStaleLockTime(0);
    require(lock.tryLock(),"The writer must acquire the project save lock");

    auto manifest=project.data;
    manifest["name"]="Recovered Project Save";
    cn::studio::ProjectSavePlan save;
    save.writes.emplace(project.manifest,manifest.dump(2)+'\n');
    save.writes.emplace(project.asset(editedUi),"<rml><body>Published UI</body></rml>");
    save.writes.emplace(project.asset(style),"body { color: white; }\n");
    save.revisions.emplace(project.asset(style),"body { color: black; }\n");
    save.moves.push_back({project.asset(texture),project.asset(movedTexture)});
    save.deletes.push_back(project.asset(obsolete));
    save.drafts.push_back(recoveryDraft(project,"interactions"));
    cn::studio::stageProjectSave(project,save);
    cn::studio::replayProjectSaveJournal(project,[&](const fs::path& file,std::string_view contents){
        cn::writeDurableText(file,contents);
        if (file==project.asset(editedUi)) std::_Exit(interrupted);
    });
    throw std::runtime_error("The project writer must exit after publishing the first document");
}

void projectCommitWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=Project::create(fs::path(directory.path().toStdU16String()),"Interrupted Project Save",starter);
    cn::writeText(project.asset(texture),originalBytes);
    cn::writeText(project.asset(obsolete),originalBytes);
    cn::writeText(project.asset(editedUi),"<rml><body>Original UI</body></rml>");
    cn::writeText(project.asset(style),"body { color: black; }\n");
    const auto initialDraft=Json{{"base","Staged draft"},{"scene",Json::object()}}.dump();
    cn::writeText(recoveryDraft(project,"interactions"),initialDraft);
    const auto manifest=cn::readText(project.manifest);
    const auto journal=cn::studio::projectSaveJournalPath(project);

    cn::studio::ProjectSavePlan invalid;
    invalid.moves.push_back({project.asset(texture),project.root()/".cnovels"/"private.bin"});
    bool rejected=false;
    try { cn::studio::stageProjectSave(project,invalid); }
    catch (const std::exception&) { rejected=true; }
    require(rejected && !fs::exists(journal) && cn::readText(project.asset(texture))==originalBytes,
            "An out-of-scope file operation must fail before staging");

    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
        {"--interrupt-project",QString::fromStdU16String(project.manifest.u16string())});
    require(writer.waitForStarted(3000) && writer.waitForFinished(5000),"The interrupted project writer must finish");
    if (writer.exitStatus()!=QProcess::NormalExit || writer.exitCode()!=interrupted)
        throw std::runtime_error("Project writer did not reach the interruption point: "+writer.readAllStandardError().toStdString());
    require(cn::readJson(journal).at("schema")==2 &&
            !fs::exists(project.asset(texture)) && cn::readText(project.asset(movedTexture))==originalBytes &&
            !fs::exists(project.asset(obsolete)) && cn::readText(project.manifest)==manifest &&
            cn::readText(project.asset(editedUi)).find("Published UI")!=std::string::npos,
            "The move, deletion and first write must reach disk before the manifest");

    cn::writeText(project.asset(movedTexture),"External asset revision");
    rejected=false;
    try { cn::studio::replayProjectSaveJournal(project); }
    catch (const std::exception&) { rejected=true; }
    require(rejected && fs::exists(journal) && cn::readText(project.asset(movedTexture))=="External asset revision" &&
            cn::readText(project.manifest)==manifest && cn::readText(project.asset(style))=="body { color: black; }\n",
            "A moved asset changed outside Studio must block all remaining writes");

    cn::writeText(project.asset(movedTexture),originalBytes);
    const auto newerDraft=Json{{"base","Newer draft"},{"scene",Json::object()}}.dump();
    cn::writeText(recoveryDraft(project,"interactions"),newerDraft);
    cn::studio::qt::StudioWindow restarted;
    restarted.openProject(project.manifest,"interactions");
    require(Project::open(project.manifest).name()=="Recovered Project Save" &&
            cn::readText(project.asset(style))=="body { color: white; }\n" &&
            cn::readText(project.asset(movedTexture))==originalBytes && !fs::exists(project.asset(obsolete)) &&
            cn::readText(recoveryDraft(project,"interactions"))==newerDraft && !fs::exists(journal) &&
            !cn::studio::replayProjectSaveJournal(project),
            "Startup must finish the group, keep a newer draft, and make replay idempotent");
}

void packageCommitWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary package update project must be available");
    const auto project=Project::create(fs::path(directory.path().toStdU16String()),"Package Update Journal",starter);
    const auto metadata=project.asset("Assets/Asset-Store/Test/Package/package.json");
    const auto asset=metadata.parent_path()/"z-image.png";
    cn::writeText(metadata,R"({"version":"0.1.0"})");
    cn::studio::ProjectSavePlan update;
    update.revisions.emplace(metadata,cn::readText(metadata));
    update.writes.emplace(metadata,R"({"version":"0.2.0"})");
    update.writes.emplace(asset,originalBytes);
    update.newFiles.insert(asset);
    update.publishLast=metadata;
    cn::studio::stageProjectSave(project,update);
    cn::writeText(asset,"Author file");
    bool rejected=false;
    try { cn::studio::replayProjectSaveJournal(project); }
    catch (const std::exception&) { rejected=true; }
    require(rejected && cn::readText(asset)=="Author file" && cn::readJson(metadata).at("version")=="0.1.0",
            "Recovery must preserve files created after staging an update");
    fs::remove(asset);
    bool interruptedWrite=false;
    try {
        cn::studio::replayProjectSaveJournal(project,[&](const fs::path& path,std::string_view contents){
            require(path==asset,"The version must be published after the binary additions");
            cn::writeDurableText(path,contents);
            throw std::runtime_error("Simulated interruption");
        });
    } catch (const std::exception&) { interruptedWrite=true; }
    require(interruptedWrite && cn::readText(asset)==originalBytes && cn::readJson(metadata).at("version")=="0.1.0",
            "An interruption must leave the preceding package version visible");
    require(cn::studio::replayProjectSaveJournal(project) && cn::readText(asset)==originalBytes &&
            cn::readJson(metadata).at("version")=="0.2.0" && !cn::studio::replayProjectSaveJournal(project),
            "Retry must resume the update without replacing the added binary");
}

}

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {
        if (argc==3 && std::string_view(argv[1])=="--interrupt") interruptSave(Project::open(argv[2]));
        if (argc==3 && std::string_view(argv[1])=="--interrupt-project") interruptProjectSave(Project::open(argv[2]));
        if (argc!=2 || !SDL_Init(0)) return 1;
        cn::studio::qt::applyStudioTheme(app);
        recoveryWorkflow(argv[1]);
        projectCommitWorkflow(argv[1]);
        packageCommitWorkflow(argv[1]);
        SDL_Quit();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
