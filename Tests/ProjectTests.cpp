#include "Core/Project.hpp"
#include "Core/Interface.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc,char** argv) {
    try {
        require(argc==3,"Expected starter and scratch paths");
        const auto starter=cn::Project::open(argv[1]);
        require(starter.validate().empty(),"Starter must validate");
        const auto scratch=cn::fs::absolute(argv[2]);
        cn::fs::create_directories(scratch);
        const auto project=cn::Project::create(scratch,"Story",starter.root());
        require(project.startupScene()=="start","Expected menu entry");
        require(project.validate().empty(),"New project must validate");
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
        const auto ui=project.asset("Assets/UI/main-menu.rml");
        require(!cn::interfaceButtons(ui).empty(),"Starter menu must expose button IDs");
        cn::setInterfaceAction(ui,"new-game","on_click","command game.start mansion");
        require(cn::interfaceAction(ui,"new-game","on_click")=="command game.start mansion","Button action must round trip");
        cn::fs::remove_all(project.root());
        std::cout << "Project, validation, undo/redo and concurrent save verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
