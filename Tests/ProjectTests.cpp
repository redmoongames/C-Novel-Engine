#include "Core/Project.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/ProjectCatalog.hpp"
#include "Core/Interface.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Inventory.hpp"
#include "Core/ItemContainers.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void checkInventory() {
    using namespace cn;
    ItemCatalog items;
    items.items.emplace("lamp",ItemDefinition{"Lamp","","",ItemEffect::Lamp});
    items.items.emplace("flashlight",ItemDefinition{"Flashlight","","",ItemEffect::Flashlight});
    ItemDefinition meal{"Meal","","",ItemEffect::Heal};
    meal.stackLimit=meal.carryLimit=3;
    items.items.emplace("meal",meal);
    Inventory bag;
    require(bag.collect(items,{"lamp"},"room","first") && bag.collect(items,{"flashlight"},"room","second"),
            "Equipment should be placed in free carried slots");
    require(!bag.move(items,0,Inventory::head) && bag.move(items,0,Inventory::hand) &&
            bag.move(items,1,Inventory::head),"A lamp needs the hand while a flashlight can use the head");
    require(!bag.move(items,Inventory::hand,Inventory::head),
            "A swap must check the equipment rules in both directions");
    require(bag.collect(items,{"meal",2},"room","food") &&
            bag.collect(items,{"meal"},"other","food"),"Stacks should combine while pickup IDs are scoped to scenes");
    const auto full=bag.save();
    require(!bag.collect(items,{"meal"},"room","extra") && bag.save()==full,
            "A rejected pickup must change neither the stack nor the collected items");
    bag.consume(0);
    bag.toggleLights();
    const auto restored=Inventory::restore(items,bag.save());
    require(restored.save()==bag.save() && restored.picked("room","food") && restored.slot(0).count==2 &&
            !restored.lightsOn(),"Save and restore must retain equipment, consumables, pickups and light mode");
    auto invalid=bag.save();
    invalid["slots"][Inventory::head]={{"item","lamp"},{"count",1}};
    bool refused=false;
    try { Inventory::restore(items,invalid); }
    catch (const std::exception&) { refused=true; }
    require(refused,"A saved lamp in the head slot must be rejected");
}

void checkDocumentHistory(const cn::fs::path& directory) {
    using namespace cn;
    const auto leftFile=directory/"history-left.json";
    const auto rightFile=directory/"history-right.json";
    const Json initial={{"objects",Json::array()},{"map/tiles~sheet",{1,2,3,4,5,6}}};
    writeJson(leftFile,initial);
    writeJson(rightFile,initial);
    Document left(leftFile), right(rightFile);
    left.change([](Json& scene) {
        auto& tiles=scene.at("map/tiles~sheet");
        tiles.erase(tiles.begin()+1,tiles.begin()+3);
        scene["edited"]=true;
    });
    auto normalized=left.data;
    normalized["savedMapScope"]=false;
    left.rebaseCurrent(normalized);
    require(left.undo() && left.data==initial,"Undo must restore the splice and the pre-save representation");
    require(left.redo() && left.data==normalized,"Redo must restore the saved representation");

    auto linked=std::make_shared<Document::LinkedScenes>();
    linked->ids={"left","right"};
    auto nextLeft=left.data, nextRight=right.data;
    nextLeft["linked"]=true;
    nextRight["linked"]=true;
    left.replace(std::move(nextLeft),linked);
    right.replace(std::move(nextRight),linked);
    for (int step=0;step<128;++step) right.change([&](Json& scene){ scene["counter"]=step; });
    for (int step=0;step<128;++step) require(right.undo(),"Recent operations must remain available");
    require(!left.undo() && !right.undo() && left.data.at("linked")==true && right.data.at("linked")==true,
            "Eviction must discard the whole linked operation and preserve the applied result");

    Document branchLeft(leftFile), branchRight(rightFile);
    linked=std::make_shared<Document::LinkedScenes>();
    linked->ids={"left","right"};
    auto linkedEdit=initial;
    linkedEdit["linked"]=true;
    branchLeft.replace(linkedEdit,linked);
    branchRight.replace(linkedEdit,linked);
    require(branchLeft.undo() && branchRight.undo(),"Both documents should undo the original change");
    branchLeft.change([](Json& scene){ scene["next"]=true; });
    require(!branchRight.redo() && branchRight.data==initial,
            "A divergent branch must expire the whole linked Redo");
}

void checkContainers() {
    using namespace cn;
    ContainerCatalog catalog;
    catalog.items["wood"]={.name="Wood",.tags={"material"},.stackLimit=4,.quality=2};
    catalog.items["kit"]={.name="Kit",.stackLimit=1};
    catalog.containers["bag"]={3,4,{}};
    catalog.containers["chest"]={2,2,{"material"}};
    ItemContainers inventory(catalog);
    require(inventory.add("bag","wood",5) && inventory.slots("bag")[0].at("count")==4,
            "An item fills matching stacks before allocating a slot");
    const auto full=inventory.save();
    require(!inventory.add("bag","wood",8) && inventory.save()==full,
            "An addition without capacity leaves all slots intact");
    require(inventory.add("bag","wood",1,3) && inventory.count("bag","wood",2)==5,
            "Quality distinguishes stacks of the same item");
    require(inventory.transfer("bag",1,"chest",1,2,ItemContainers::Transfer::Split) &&
            inventory.transfer("bag",2,"bag",1,0,ItemContainers::Transfer::Merge),
            "Split and merge enforce item, quality and container limits");
    require(inventory.add("bag","kit",1) && !inventory.transfer("bag",2,"chest",2) &&
            inventory.select("bag",2),"Container tags restrict transfers and selection is stored by slot");
    const auto saved=inventory.save();
    auto restored=ItemContainers::restore(catalog,saved);
    require(restored.save()==saved && restored.selected("bag")==2 && restored.count("chest","wood")==2,
            "Container inventory round-trips the slot order, stacks and selected slot");
    require(!restored.remove("chest","wood",3) && restored.save()==saved,
            "A removal is atomic when the requested quantity is missing");
    require(restored.remove("bag","kit",1) && restored.splitHalf("bag",1) && restored.mergeStack("bag",2) &&
            restored.stack("bag",1)->count==3 && !restored.relocate("bag",1,"chest"),
            "Context actions split, merge and reject transfers with insufficient capacity");
    require(restored.remove("chest","wood",2) && restored.relocate("bag",1,"chest") &&
            !restored.stack("bag",1) && restored.stack("chest",2)->count==1 &&
            restored.stack("chest",2)->quality==2,
            "Moving a stack to a container follows its slot limit and preserves its quality");
}
}

int main(int argc,char** argv) {
    try {
        require(argc==4,"Expected sample project, scratch and starter paths");
        checkInventory();
        checkContainers();
        const auto starter=cn::Project::open(argv[1]);
        require(starter.validate().empty(),"Starter must validate");
        const auto scratch=cn::fs::absolute(argv[2]);
        cn::fs::create_directories(scratch);
        const auto minimal=cn::Project::create(scratch,"Minimal Project",argv[3]);
        require(minimal.validate().empty() && minimal.startupScene()=="startup" &&
                minimal.data.at("scenes").size()==1 &&
                minimal.scenePath("startup")==minimal.asset("Assets/Scenes/startup.scene") &&
                std::distance(cn::fs::directory_iterator(minimal.asset("Assets/Scenes")),cn::fs::directory_iterator{})==1,
                "A new project must contain only the startup.scene file");
        require(!minimal.data.at("startup").contains("source") && cn::fs::is_directory(minimal.asset("Assets/Scripts")),
                "A new project must use the built-in Player and have a Lua scripts directory");
        const auto startup=minimal.scenePath("startup");
        const auto originalStartup=cn::readJson(startup);
        const cn::Json stateMarker={{"id","state-art"},{"type","Object"},{"x",18},{"y",42},{"state","repaired"},
            {"states",cn::Json::array({
                {{"id","broken"},{"label","Repair"}},
                {{"id","repaired"},{"sprite",{{"width",213},{"anchorX",100.5},{"offsetY",-2}}}}
            })}};
        cn::Document stateDocument(startup);
        stateDocument.change([&](cn::Json& data){ data.at("objects").push_back(stateMarker); });
        stateDocument.save();
        const auto stateScene=minimal.readScene("startup");
        const auto& reloaded=*cn::findNode(stateScene.at("objects"),"state-art");
        const auto active=cn::applyObjectState(reloaded,cn::readInitialObjectState(reloaded));
        require(reloaded==stateMarker && active.at("x")==18 && active.at("y")==42 &&
                active.at("sprite").at("anchorX")==100.5 && cn::applyObjectState(reloaded,"broken").at("label")=="Repair",
                "State, anchor, offset and interaction label survive document save and reload");
        cn::writeJson(startup,originalStartup);
        auto gridScene=originalStartup;
        auto& mechanic=gridScene.at("objects").emplace_back(cn::Json{
            {"id","grid-test"},{"type","TopDownMechanic"},{"children",cn::Json::array()}});
        for (const int size:{8,16,24,32,48,64,128}) {
            mechanic["tileSize"]=size;
            cn::writeJson(startup,gridScene);
            require(minimal.validate().empty(),"Top Down Mechanic accepts integer tile sizes between 8 and 128");
        }
        for (const cn::Json& size:{cn::Json(7),cn::Json(129),cn::Json(48.5),cn::Json(nullptr),cn::Json(4294967344ULL)}) {
            mechanic["tileSize"]=size;
            cn::writeJson(startup,gridScene);
            require(!minimal.validate().empty(),"Top Down Mechanic rejects invalid tile sizes without truncation");
        }
        mechanic.erase("tileSize");
        cn::writeJson(startup,gridScene);
        require(minimal.validate().empty(),"Top Down Mechanic can inherit the map's tile dimensions");
        cn::writeJson(startup,originalStartup);
        auto missingCustomEntry=minimal;
        missingCustomEntry.data["startup"]["source"]="missing.cpp";
        require(!missingCustomEntry.validate().empty(),"An explicitly configured native entry must still be validated");
        const auto project=cn::Project::create(scratch,"Story",starter.root());
        const auto folder=cn::fs::path(u"Отдельная папка");
        const auto named=cn::Project::create(project.root(),"Глава: Тест / II",folder,starter.root());
        require(named.root().filename()==folder && cn::Project::open(named.root()).name()=="Глава: Тест / II",
                "Project titles and Unicode directory names must be independent");
        bool duplicateRejected=false;
        try { cn::Project::create(project.root(),"Different title",folder,starter.root()); }
        catch (const std::exception&) { duplicateRejected=true; }
        require(duplicateRejected && cn::Project::open(named.root()).name()==named.name(),
                "Project creation must not overwrite an existing destination");
        require(!cn::Project::validFolderName("../Outside")&&!cn::Project::validFolderName("..")&&
                cn::Project::validFolderName(folder),"A project folder must be a single path component");
        const auto directoryName = cn::defaultProjectsDirectory().filename();
        require(directoryName == "C-Novel-Projects", "Expected the common projects directory name");
        const auto projectsDirectory = project.root() / "User Documents" / directoryName;
        cn::ensureProjectsDirectory(projectsDirectory);
        require(cn::fs::is_directory(projectsDirectory), "Expected an automatically created projects directory");
        const auto marker = projectsDirectory / "existing.json";
        cn::writeJson(marker, {{"keep", true}});
        cn::ensureProjectsDirectory(projectsDirectory);
        require(cn::readJson(marker).at("keep") == true, "Preparing the projects directory must preserve existing files");
        bool blocked = false;
        try {
            cn::ensureProjectsDirectory(marker);
        } catch (const cn::fs::filesystem_error&) {
            blocked = true;
        }
        require(blocked && cn::readJson(marker).at("keep") == true, "A file at the requested directory path must be preserved");
        const auto earlier = cn::Project::create(projectsDirectory,"Earlier",starter.root());
        const auto latest = cn::Project::create(projectsDirectory,"Latest",starter.root());
        const auto external = cn::Project::create(project.root(),"External",starter.root());
        auto hidden = earlier.data;
        hidden["name"] = "Hidden staging project";
        cn::writeJson(projectsDirectory / ".staging" / "project.cnproj", hidden);
        cn::writeText(projectsDirectory / "Broken" / "project.cnproj", "{");
        const auto now = cn::fs::file_time_type::clock::now();
        cn::fs::last_write_time(earlier.manifest,now+std::chrono::hours(1));
        cn::fs::last_write_time(latest.scenePath("start"),now+std::chrono::hours(2));
        const auto localOnly = cn::projectCatalog(projectsDirectory,{});
        require(localOnly.recent.empty() && localOnly.local.size()==2,"A fresh start should find visible, valid projects");
        require(localOnly.local[0].manifest==latest.manifest,"A changed scene should rank above an older project");
        const auto alias = earlier.root() / ".." / earlier.root().filename() / "project.cnproj";
        const auto merged = cn::projectCatalog(projectsDirectory,{external.manifest,earlier.manifest,alias,projectsDirectory / "Stale.cnproj"});
        require(merged.recent.size()==1 && merged.recent[0].manifest==external.manifest,
                "The recent section should list the external project once");
        require(merged.local.size()==2 && merged.local[0].manifest==latest.manifest && merged.local[1].manifest==earlier.manifest,
                "Opening or adding an alias for a local project must keep it visible in the projects folder section");
        const auto unavailable = cn::projectCatalog(projectsDirectory / "Missing",{external.manifest});
        require(unavailable.local.empty() && unavailable.recent.size()==1,
                "Recent projects should remain available if the projects folder cannot be scanned");
        const auto metadata=cn::objectMetadata({{"tags",{"Interactable"}},{"layers",{{"8","Props"},{"31","Foreground"}}}});
        require(metadata.layers[0]=="Default" && metadata.layers[8]=="Props" && metadata.layers[31]=="Foreground",
                "Project layers must have stable Unity-style slots");
        const auto layerMask=cn::layerBit(31)|cn::layerBit(8);
        require(cn::readLayerMask({{"cullingMask",layerMask}},"cullingMask")==layerMask &&
                cn::readLayerMask(cn::Json::object(),"cullingMask")==cn::allLayers,
                "The full 32-bit mask and legacy default must round trip");
        const auto nodes=cn::Json::array({
            {{"id","active"},{"tag","Interactable"},{"layer",8}},
            {{"id","disabled"},{"enabled",false},{"children",cn::Json::array({{{"id","child"},{"tag","Interactable"}}})}}
        });
        const auto matches=cn::findObjectsWithTag(nodes,"Interactable");
        require(matches.size()==1 && matches.front()->at("id")=="active" && cn::objectLayer(*matches.front())==8,
                "Tags must find active objects and skip disabled hierarchies");
        require(cn::objectTag(cn::Json::object())=="Untagged" && cn::objectLayer(cn::Json::object())==0,
                "Legacy objects must receive intact tag and layer defaults");
        require(project.startupScene()=="start","Expected menu entry");
        require(project.validate().empty(),"New project must validate");
        const auto interactionPath=project.scenePath("interactions");
        const auto interactionScene=cn::readJson(interactionPath);
        auto missingTargetScene=interactionScene;
        auto* radio=cn::findNode(missingTargetScene.at("objects"),"radio");
        radio->at("on_interaction")=cn::Json::array({{{"type","load_scene"},{"target","missing-destination"}}});
        cn::writeJson(interactionPath,missingTargetScene);
        const auto transitionIssues=project.validate();
        require(transitionIssues.size()==1 &&
                transitionIssues.front().at("path")==project.data.at("scenes").at("interactions") &&
                transitionIssues.front().at("message").get<std::string>().find(
                    "Unknown interaction target missing-destination on radio (on_interaction)")!=std::string::npos,
                "Project validation must identify the scene, object and event of a missing transition");
        cn::writeJson(interactionPath,interactionScene);
        checkDocumentHistory(project.root()/".cnovels");
        cn::Document doc(project.scenePath("mansion"));
        doc.change([](cn::Json& data) {data["name"]="Edited";});
        require(doc.dirty(),"Changing a scene should mark it dirty");
        require(doc.undo() && !doc.dirty(),"Undo should restore the saved scene");
        require(doc.redo() && doc.dirty(),"Redo should restore the edit");
        doc.save();
        require(!doc.dirty() && cn::readJson(doc.path).at("name")=="Edited","Expected the saved edit");
        auto data=cn::readJson(doc.path);
        data["name"]="External edit";
        cn::writeJson(doc.path,data);
        doc.change([](cn::Json& scene){scene["name"]="Unsaved";});
        bool conflict=false;
        try {doc.save();} catch (const std::exception&) {conflict=true;}
        require(conflict,"Concurrent edits should be detected");
        bool escape=false;
        try {project.asset("../outside.scene");} catch (const std::exception&) {escape=true;}
        require(escape,"Path traversal must fail");
        const auto cells = cn::wallCells({{"width",3},{"height",2},{"walls",{{0,0,3,1}}}},
                                         {{"1",false},{"4",true}});
        require(cells==std::vector<std::uint8_t>({1,0,1,0,1,0}),"Scene wall edits must override the map");
        cn::Json sprite={{"id","telephone"},{"type","Object"},{"audioSource",{{"asset","Assets/SFX/tap.wav"}}},
                         {"on_interaction",cn::Json::array({{{"type","play_audio"}}})}};
        const auto spriteActions=cn::readInteraction(sprite,cn::Json::object(),cn::Json::object());
        require(spriteActions.size()==1 && spriteActions.front().kind==cn::InteractionAction::Kind::PlayAudio &&
                spriteActions.front().target=="telephone","A legacy Play Audio action should address its own Object");
        const auto defaults=cn::readAudioSource(sprite);
        require(defaults && defaults->enabled && !defaults->loop && !defaults->playOnAwake,
                "An existing Audio Source must default to manual playback once");
        sprite["on_interaction"].push_back({{"type","set_audio_enabled"},{"target","telephone"},{"value",false}});
        const auto disable=cn::readInteraction(sprite,cn::Json::object(),cn::Json::object()).back();
        require(disable.kind==cn::InteractionAction::Kind::SetAudioEnabled && disable.value==false,
                "Interaction must be able to disable its own Audio Source");
        sprite.erase("audioSource");
        bool missingAudio=false;
        try { cn::readInteraction(sprite,cn::Json::object(),cn::Json::object()); }
        catch (const std::exception&) { missingAudio=true; }
        require(missingAudio,"Play Audio must require a configured Audio Source");
        const auto ui=project.asset("Assets/UI/main-menu.rml");
        require(!cn::interfaceButtons(ui).empty(),"Starter menu must expose button IDs");
        cn::setInterfaceAction(ui,"new-game","on_click","command game.start mansion");
        require(cn::interfaceAction(ui,"new-game","on_click")=="command game.start mansion","Button action must round trip");
        auto elements=cn::interfaceElements(ui);
        std::size_t index=0;
        while (index<elements.size() && elements[index].id!="new-game") ++index;
        require(index<elements.size(),"Shared RML loader must parse menu button");
        auto element=elements[index];
        element.bounds={21,42,128,25};
        element.text="Start <Game> & Play";
        cn::setInterfaceElement(ui,index,element);
        const auto updated=cn::interfaceElements(ui).at(index);
        require(updated.bounds==element.bounds && updated.text==element.text,"Visual edits must round trip with XML escaping");
        require(updated.click=="command game.start mansion","Editing an element must preserve its button action");
        const auto nestedLayout=project.asset("Assets/UI/nested-menu.rml");
        cn::writeText(nestedLayout,R"(<rml><body><div x="30" y="40">
          <button id="button" x="12" y="8" space="parent" onclick="quit">
            <p id="caption" x="2" y="5" space="parent" align="center">Play</p>
            <p id="old" x="90" y="94">Old absolute label</p>
          </button>
        </div></body></rml>)");
        const auto nested=cn::interfaceElements(nestedLayout);
        require(nested.size()==4 && nested[1].parent==0 && nested[2].parent==1 && nested[1].bounds[0]==42 &&
                nested[2].bounds[0]==44 && nested[2].bounds[1]==53 && nested[3].bounds[0]==90 && nested[3].bounds[1]==94,
                "Relative coordinates must follow every parent while old absolute coordinates remain valid");
        require(nested[1].text.empty() && nested[2].text=="Play" && nested[2].alignment==cn::TextAlignment::Center && nested[1].click=="quit",
                "A nested caption must render once without changing the owning button action");
        auto caption=nested[2];
        caption.bounds[0]=46;
        cn::setInterfaceElement(nestedLayout,2,caption);
        require(cn::interfaceElements(nestedLayout).at(2).bounds==caption.bounds,
                "The geometry editor must store moves relative to the parent for nested elements");
        const auto column=cn::interfaceElements(R"(<rml><body><div x="30" y="40" width="160" height="240" padding="20 10">
          <div space="parent" layout="column" width="fill" height="fill" gap="10">
            <h1 width="fill" height="35">Title</h1>
            <button width="fill" height="30" padding="5 2 0"><p space="parent" width="fill" height="fill">Label</p></button>
          </div>
        </div></body></rml>)",nestedLayout);
        require(column.size()==5 && column[1].bounds==std::array<float,4>{40,60,140,200} &&
                column[2].bounds==std::array<float,4>{40,60,140,35} && column[3].bounds==std::array<float,4>{40,105,140,30} &&
                column[4].bounds==std::array<float,4>{42,110,136,25},
                "A vertical group must lay out its children with spacing and inherit the panel's padded area");
        const auto flex=cn::interfaceElements(R"(<rml><body><div x="10" y="20" width="220" height="100"
          layout="flex" direction="row" padding="10" gap="10" align-items="center">
            <div width="50" height="20" grow="1"/>
            <div width="50" height="10" grow="2" align-self="flex-end"/>
        </div></body></rml>)",nestedLayout);
        require(flex.size()==3 && flex[1].bounds==std::array<float,4>{20,60,80,20} &&
                flex[2].bounds==std::array<float,4>{110,100,110,10},
                "Flex should distribute remaining width and allow align-self to override the parent");
        const auto shrink=cn::interfaceElements(R"(<rml><body><div width="90" height="30" layout="flex" gap="10">
          <div width="60" shrink="0"/><div width="40"/><div width="30"/>
        </div></body></rml>)",nestedLayout);
        require(shrink.size()==4 && shrink[1].bounds[2]==60 && std::abs(shrink[2].bounds[2]-40.f/7.f)<.001f &&
                std::abs(shrink[3].bounds[2]-30.f/7.f)<.001f,
                "Items with enabled shrink must absorb overflow in proportion to their bases");
        cn::fs::remove_all(minimal.root());
        cn::fs::remove_all(project.root());
        std::cout << "Project, validation, undo/redo and concurrent save verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
