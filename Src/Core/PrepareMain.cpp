#include "Core/ProjectPreparation.hpp"
#include "Core/SceneAsset.hpp"

#include <iostream>
#include <string_view>

namespace {

cn::fs::path argumentPath(std::string_view input) {
    return cn::fs::path(std::u8string(input.begin(),input.end()));
}

cn::Json inspectProject(const cn::Project& project,std::string_view selected,std::string_view node,bool summary) {
    auto result=cn::Json{{"ok",true},{"source","disk"},{"representation","normalized"},
                         {"project",project.root().string()},{"manifest",project.data}};
    if (summary) return result;
    auto indexed=project;
    indexed.indexMapAssets();
    auto scenes=cn::Json::object();
    auto issues=cn::Json::array();
    const auto& declared=project.data.at("scenes");
    if (!selected.empty() && !declared.contains(selected)) throw std::runtime_error("Unknown scene ID");
    for (const auto& [id,path]:declared.items()) {
        if (!selected.empty() && id!=selected) continue;
        try {
            auto document=indexed.readScene(id);
            if (node.empty()) scenes[id]=std::move(document);
            else if (const auto* object=cn::findNode(document.at("objects"),std::string(node))) result["node"]=*object;
            else if (document.contains("editorFolders") && document.at("editorFolders").contains(node))
                result["node"]=document.at("editorFolders").at(node);
            else throw std::runtime_error("Unknown scene object or folder");
        } catch (const std::exception& failure) {
            issues.push_back({{"code","scene.inspect"},{"severity","error"},{"scene",id},{"path",path},{"message",failure.what()}});
        }
    }
    if (node.empty()) result["scenes"]=std::move(scenes);
    result["ok"]=issues.empty();
    result["issues"]=std::move(issues);
    return result;
}

cn::Json sceneMigration(const cn::Project& project) {
    auto scenes=cn::Json::object();
    auto issues=cn::Json::array();
    for (const auto& [id,file]:project.data.at("scenes").items()) {
        try {
            const auto source=cn::readJson(project.scenePath(id));
            if (source.at("id")!=id) throw std::runtime_error("Mismatched scene ID");
            auto upgraded=cn::upgradeSceneAsset(source);
            if (upgraded!=source) scenes[id]={{"path",file},{"data",std::move(upgraded)}};
        } catch (const std::exception& error) {
            issues.push_back({{"code","scene.migration"},{"path",file},{"scene",id},{"message",error.what()}});
        }
    }
    return {{"ok",issues.empty()},{"scenes",std::move(scenes)},{"issues",std::move(issues)}};
}

}

int main(int argc,char** argv) {
    cn::Json result;
    try {
        if (argc<2) throw std::runtime_error("Usage: cnovels_prepare <project directory or manifest>");
        const std::string_view action(argv[1]);
        if ((action=="--init" || action=="--init-current") && argc==5) {
            const auto directory=cn::fs::absolute(argumentPath(argv[2]));
            const auto project=cn::Project::create(directory.parent_path(),argv[3],directory.filename(),argumentPath(argv[4]),
                                                   action=="--init-current");
            result={{"ok",true},{"project",project.root().string()},{"manifest",project.manifest.string()}};
        } else if (action=="--scene-migration" && argc==3) {
            result=sceneMigration(cn::Project::open(argumentPath(argv[2])));
        } else if (action=="--decode-scene" && argc==3) {
            auto scene=cn::readJson(argumentPath(argv[2]));
            cn::decodeSceneAsset(scene);
            result={{"ok",true},{"scene",std::move(scene)}};
        } else if (action=="--encode-scene" && argc==2) {
            result={{"ok",true},{"scene",cn::encodeSceneAsset(cn::Json::parse(std::cin))}};
        } else if (action=="--inspect" && argc==6) {
            result=inspectProject(cn::Project::open(argumentPath(argv[2])),argv[3],argv[4],std::string_view(argv[5])=="summary");
        } else if (argc==2) result=cn::prepareProject(cn::Project::open(argumentPath(action)));
        else throw std::runtime_error("Invalid project preparation arguments");
    } catch (const std::exception& error) {
        const cn::Json issue={{"code","project.open"},{"severity","error"},{"path","project.cnproj"},
                              {"message",error.what()}};
        result={{"ok",false},{"issues",cn::Json::array({issue})},{"files",cn::Json::array()}};
    }
    std::cout << result.dump(2,' ',false,cn::Json::error_handler_t::replace) << '\n';
    return result.at("ok").get<bool>()?0:1;
}
