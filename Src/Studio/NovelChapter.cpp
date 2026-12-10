#include "Studio/NovelChapter.hpp"

#include "Core/AssetPackage.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Core/Prefab.hpp"
#include "Core/SceneAsset.hpp"
#include "Studio/ProjectSaveJournal.hpp"

namespace cn::studio {
namespace {

void replace(std::string& text,std::string_view token,std::string_view value) {
    std::size_t offset=0;
    while ((offset=text.find(token,offset))!=std::string::npos) {
        text.replace(offset,token.size(),value);
        offset+=value.size();
    }
}

std::string attributeValue(std::string value) {
    replace(value,"&","&amp;");
    replace(value,"\"","&quot;");
    replace(value,"<","&lt;");
    return value;
}

void addMenuStrings(ProjectSavePlan& transaction,const Project& project,const fs::path& package,bool standalone=false) {
    for (const auto* name:{"en.json","ru.json"}) {
        const auto location=project.asset(std::string("Assets/Locales/")+name);
        const bool present=fs::is_regular_file(location);
        const auto before=present?readText(location):std::string{};
        const auto original=present?Json::parse(before):Json::object();
        auto strings=original;
        for (const auto* folder:{"Locales","Menus","Chapter/Interactive","Chapter/Reading"}) {
            if (!standalone && folder==std::string_view("Menus")) continue;
            const auto source=package/folder/name;
            if (!fs::is_regular_file(source)) continue;
            const auto bundled=readJson(source);
            for (const auto& [key,value]:bundled.items())
                if (!strings.contains(key)) strings[key]=value;
        }
        if (strings==original) continue;
        if (present) transaction.revisions.emplace(location,before);
        else transaction.newFiles.insert(location);
        transaction.writes.emplace(location,strings.dump(2)+'\n');
    }
}

}

std::string createNovelChapter(Project& project,bool makeStartup,const std::string& profileId) {
    requireAssetComponent(project,visualNovelPackage);
    const auto previous=readText(project.manifest);
    if (Json::parse(previous)!=project.data) throw std::runtime_error("The project manifest changed on disk");

    auto candidate=project;
    auto& manifest=candidate.data;
    const auto variables=variableDefaults(manifest);
    const auto& scenes=manifest.at("scenes");
    const auto occupied=[&](const std::string& id){
        return scenes.contains(id) || scenes.contains(id+"_menu") || scenes.contains(id+"_ending") ||
               scenes.contains(id+"_portraits") || scenes.contains(id+"_phone") ||
               variables.contains(id+"_light_on") || fs::exists(fs::symlink_status(project.asset("Assets/Novels/"+id)));
    };
    std::string story="visual_novel";
    for (unsigned index=2;occupied(story);++index) story="visual_novel_"+std::to_string(index);
    const auto menu=story+"_menu",ending=story+"_ending",flag=story+"_light_on";
    const auto portraits=story+"_portraits",phone=story+"_phone";
    const auto folder="Assets/Novels/"+story;
    const auto package=visualNovelPackage.folder();
    const auto templateFolder=project.asset(package);
    const bool interactive=fs::is_regular_file(templateFolder/"Chapter/interactive.novel.in");
    const bool reading=fs::is_regular_file(templateFolder/"Chapter/reading.novel.in");
    const auto endingFlag=story+"_ending_seen";
    const bool screenSelection=fs::is_regular_file(templateFolder/"Chapter/menu-screens.ui.in");
    const auto sceneVersion=readJson(project.scenePath(project.startupScene())).at("schema");
    const auto scenario=folder+"/story.novel";
    const auto ui=folder+"/UI/";
    ProjectSavePlan transaction;
    transaction.revisions.emplace(project.manifest,previous);
    const auto asset=[&](const std::string& target,std::string source) {
        transaction.writes.emplace(project.asset(target),std::move(source));
    };
    const auto materialize=[&](const fs::path& file){
        auto source=readText(templateFolder/file);
        replace(source,"@package@",package);
        replace(source,"@story@",story);
        replace(source,"@menu@",menu);
        replace(source,"@ending@",ending);
        replace(source,"@portraits@",portraits);
        replace(source,"@phone@",phone);
        replace(source,"@light_flag@",flag);
        replace(source,"@ending_flag@",endingFlag);
        for (const auto& [token,key]:{std::pair{"@load_button@","saveMenu"},
                                       std::pair{"@settings_button@","settingsMenu"},
                                       std::pair{"@history_button@","historyMenu"}})
            replace(source,token,manifest.value(key,std::string{}).empty()?"data-cn-enabled=\"false\"":"");
        return source;
    };
    const auto view=[&](const char* file,const fs::path& source){
        auto markup=materialize(source);
        if (uiDocument(project.asset(ui+file),markup).version!=2)
            throw std::runtime_error("Visual Novel chapter requires a version 2 Canvas: "+source.string());
        asset(ui+file,std::move(markup));
    };
    const auto scene=[&](const std::string& id,const std::string& name,Json objects,bool saveNovel=false) {
        const auto path=folder+"/"+id+".scene";
        Json data={{"schema",1},{"id",id},{"name",name},{"objects",std::move(objects)}};
        if (saveNovel) data["saveNovel"]=true;
        if (saveNovel && interactive) data["variables"]={{"player_name",""}};
        if (sceneVersion==sceneSchemaVersion)
            data=upgradeSceneAsset(std::move(data));
        manifest["scenes"][id]=path;
        asset(path,data.dump(2)+'\n');
    };
    const auto canvas=[&](const char* id,const char* file){
        return Json{{"id",id},{"type","Interface"},{"name","Canvas"},{"asset",ui+file}};
    };
    const auto storyScene=[&](const std::string& id,const char* name,const char* layout,const std::string& cast={}) {
        auto storyCanvas=canvas("story-canvas",layout);
        storyCanvas["novelView"]=cast.empty()?Json::object():Json{{"cast",cast}};
        auto controller=Json{{"id","story"},{"type","VisualNovel"},{"name","Visual Novel"},{"asset",scenario},{"entry","start"},
                             {"viewCanvas","story-canvas"},{"mode","fullscreen"},{"autoplay",true}};
        if (!interactive) controller["packageComponent"]=visualNovelPackage.component;
        scene(id,name,Json::array({std::move(controller),std::move(storyCanvas)}),true);
    };
    const auto addScreen=[&](const std::string& id,const char* title,const char* prefabName,const char* layout) {
        const auto prefab=templateFolder/"Prefabs"/prefabName;
        const auto screen=readNovelScreenPrefab(project.root(),prefab,readJson(prefab));
        view(layout,project.asset(screen.layout).lexically_relative(templateFolder));
        std::string cast;
        if (!screen.cast.empty()) {
            const auto source=project.asset(screen.cast);
            if (!containsPath(templateFolder,source)) throw std::runtime_error("Chapter cast must be inside the installed package");
            cast=folder+"/"+source.lexically_relative(templateFolder).generic_string();
            asset(cast,readText(source));
        }
        storyScene(id,title,layout,cast);
    };
    scene(menu,"Novel · Main Menu",Json::array({canvas("main-menu","menu.ui")}));
    storyScene(story,"Novel · A Light in the Window","story.ui");
    if (screenSelection) {
        addScreen(portraits,"Novel · Side Portraits",reading?"reading-portraits-novel-screen.prefab":interactive?"interactive-portraits-screen.prefab":
                  "portraits-novel-screen.prefab","portraits.ui");
        addScreen(phone,"Novel · Phone Chat",reading?"reading-phone-novel-screen.prefab":
                  interactive?"interactive-phone-screen.prefab":"phone-novel-screen.prefab","phone.ui");
    }
    scene(ending,"Novel · Ending",Json::array({canvas("ending-screen","ending.ui")}));
    manifest["variables"][flag]=true;
    if (interactive) manifest["profileVariables"][endingFlag]=false;
    if (reading) {
        if (!manifest.value("novelTextStyles",Json::object()).contains("wine")) manifest["novelTextStyles"]["wine"]="#F2A4C5";
        manifest["novelEndings"][story+"_light_on"]="The light stayed on.";
        manifest["novelEndings"][story+"_light_out"]="The light went out.";
        if (!manifest.contains("trackNovelRoutes")) manifest["trackNovelRoutes"]=true;
    }
    if (makeStartup) {
        manifest["startup"]["scene"]=menu;
        if (manifest.value("packageName",std::string{}).empty()) manifest["packageName"]=profileId;
        for (const auto& [key,file]:{std::pair{"pauseMenu","pause.ui"},std::pair{"saveMenu","saves.ui"},
                                    std::pair{"settingsMenu","settings.ui"},std::pair{"historyMenu","history.ui"}})
            if (manifest.value(key,std::string{}).empty()) manifest[key]=ui+file;
    }

    auto source=materialize(reading?"Chapter/reading.novel.in":interactive?"Chapter/interactive.novel.in":"Chapter/story.novel.in");
    const auto path=project.asset(scenario);
    const auto program=compileProjectNovel(source,path,manifest);
    const auto local=interactive?Json{{"player_name",""}}:Json::object();
    validateNovel(program,candidate,NovelMode::Fullscreen,variableDefaults(manifest),local,"start");
    asset(scenario,std::move(source));
    view("story.ui",reading?"UI/reading-story.ui":interactive?"UI/interactive-story.ui":"UI/story.ui");
    view("menu.ui",screenSelection?"Chapter/menu-screens.ui.in":"Chapter/menu.ui.in");
    view("ending.ui",reading?"Chapter/reading-ending.ui.in":"Chapter/ending.ui.in");
    for (const auto* file:{"pause.ui","saves.ui"}) view(file,fs::path("UI")/file);
    view("settings.ui",reading?"UI/reading-settings.ui":"UI/settings.ui");
    view("history.ui",reading?"UI/reading-history.ui":"UI/history.ui");
    asset(ui+"menus.rcss",readText(templateFolder/"UI/menus.rcss"));
    addMenuStrings(transaction,project,templateFolder);
    transaction.writes.emplace(project.manifest,manifest.dump(2)+'\n');
    stageProjectSave(project,transaction);
    replayProjectSaveJournal(project);
    project.data=std::move(manifest);
    return menu;
}

InstalledNovelMenu installNovelMenu(Project& project,const NovelMenuPrefab& prefab,const NovelMenuTargets& targets,
                                    const std::string& profileId) {
    const auto previous=readText(project.manifest);
    if (Json::parse(previous)!=project.data) throw std::runtime_error("The project manifest changed on disk");
    auto manifest=project.data;
    const std::string field(prefab.projectField());
    if (!field.empty() && manifest.value(field,std::string{})!=targets.previousBinding)
        throw std::runtime_error("The project's menu binding changed. Reopen the command and try again.");
    if (field.empty()) {
        project.scenePath(targets.start);
        if (prefab.role=="ending") project.scenePath(targets.returnTo);
    }

    auto& scenes=manifest.at("scenes");
    const auto folder=std::string("Assets/UI/Novel-Menus/");
    const auto base="novel_"+prefab.role;
    auto id=base;
    for (unsigned index=2;scenes.contains(id) || fs::exists(fs::symlink_status(project.asset(folder+id)));++index)
        id=base+"_"+std::to_string(index);
    const auto directory=folder+id+'/';
    const auto layout=directory+"screen.ui";
    auto markup=readText(prefab.layout);
    if (field.empty()) {
        replace(markup,"@start@",attributeValue(targets.start));
        if (prefab.role=="ending") replace(markup,"@return@",attributeValue(targets.returnTo));
    }
    const auto ui=uiDocument(project.asset(layout),markup,UiRole::Rpg);
    if (ui.version!=2 || !ui.modal) throw std::runtime_error("Visual Novel menus require a modal version 2 .ui document");

    ProjectSavePlan transaction;
    const auto add=[&](const std::string& path,std::string contents) {
        const auto file=project.asset(path);
        transaction.newFiles.insert(file);
        transaction.writes.emplace(file,std::move(contents));
    };
    add(layout,std::move(markup));
    add(directory+prefab.style.filename().generic_string(),readText(prefab.style));
    if (field.empty()) {
        const auto scene=directory+"screen.scene";
        const auto name=prefab.role=="main"?"Novel · Main Menu":"Novel · Ending";
        const Json canvas={{"id","menu-canvas"},{"name","Canvas"},{"type","Interface"},{"asset",layout}};
        Json document={{"schema",1},{"id",id},{"name",name},{"objects",Json::array({canvas})}};
        if (readJson(project.scenePath(project.startupScene())).at("schema")==sceneSchemaVersion)
            document=upgradeSceneAsset(std::move(document));
        scenes[id]=scene;
        if (prefab.role=="main" && targets.makeStartup) manifest["startup"]["scene"]=id;
        add(scene,document.dump(2)+'\n');
    } else {
        manifest[field]=layout;
        if (field!="pauseMenu" && manifest.value("packageName",std::string{}).empty()) {
            if (profileId.empty()) throw std::runtime_error("A profile ID is required for this menu");
            manifest["packageName"]=profileId;
        }
    }
    addMenuStrings(transaction,project,project.asset(visualNovelPackage.folder()),true);
    transaction.revisions.emplace(project.manifest,previous);
    transaction.writes.emplace(project.manifest,manifest.dump(2)+'\n');
    transaction.publishLast=project.manifest;
    stageProjectSave(project,transaction);
    replayProjectSaveJournal(project);
    project.data=std::move(manifest);
    return {project.asset(layout),field.empty()?std::move(id):std::string{}};
}

}
