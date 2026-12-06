#include "Core/Project.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/ProjectCatalog.hpp"
#include "Core/Interface.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Inventory.hpp"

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
}

int main(int argc,char** argv) {
    try {
        require(argc==3,"Expected starter and scratch paths");
        checkInventory();
        const auto starter=cn::Project::open(argv[1]);
        require(starter.validate().empty(),"Starter must validate");
        const auto scratch=cn::fs::absolute(argv[2]);
        cn::fs::create_directories(scratch);
        const auto project=cn::Project::create(scratch,"Story",starter.root());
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
        cn::fs::remove_all(project.root());
        std::cout << "Project, validation, undo/redo and concurrent save verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
