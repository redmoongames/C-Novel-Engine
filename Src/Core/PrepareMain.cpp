#include "Core/ProjectPreparation.hpp"
#include "Core/SceneAsset.hpp"
#include "Core/Novel.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {

cn::fs::path argumentPath(std::string_view input) {
    return cn::fs::path(std::u8string(input.begin(),input.end()));
}

void writeWindowsIcon(const cn::ApplicationIcon& icon,const cn::fs::path& directory) {
    for (const int size:{16,32,48,256}) {
        const auto maskStride=((size+31)/32)*4;
        const auto colorBytes=size*size*4;
        constexpr int headerSize=40;
        std::vector<std::uint8_t> dib(headerSize+colorBytes+size*maskStride);
        const std::array header{headerSize,size,size*2,1|(32<<16),0,0,0,0,0,0};
        for (std::size_t i=0;i<header.size();++i)
            for (int byte=0;byte<4;++byte)
                dib[i*4+byte]=static_cast<std::uint8_t>(header[i]>>(8*byte));
        for (int y=0;y<size;++y) for (int x=0;x<size;++x) {
            std::array<std::uint64_t,3> color{};
            std::uint64_t alpha=0;
            const int left=x*icon.size/size,right=std::max(left+1,(x+1)*icon.size/size);
            const int top=y*icon.size/size,bottom=std::max(top+1,(y+1)*icon.size/size);
            for (int sy=top;sy<bottom;++sy) for (int sx=left;sx<right;++sx) {
                const auto* pixel=icon.rgba.data()+(sy*icon.size+sx)*4;
                alpha+=pixel[3];
                for (std::size_t channel=0;channel<color.size();++channel)
                    color[channel]+=pixel[channel]*pixel[3];
            }
            const auto row=size-1-y;
            auto* target=dib.data()+headerSize+(row*size+x)*4;
            target[3]=static_cast<std::uint8_t>(alpha/((right-left)*(bottom-top)));
            if (target[3]) {
                for (std::size_t channel=0;channel<color.size();++channel)
                    target[2-channel]=static_cast<std::uint8_t>(color[channel]/alpha);
            } else {
                dib[headerSize+colorBytes+row*maskStride+x/8]|=0x80>>(x%8);
            }
        }
        std::ofstream image(directory/(std::to_string(size)+".dib"),std::ios::binary);
        image.write(reinterpret_cast<const char*>(dib.data()),static_cast<std::streamsize>(dib.size()));
        image.close();
        if (!image) throw std::runtime_error("Could not write the Windows icon image");
    }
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
        } else if (action=="--windows-icon" && argc==2) {
            const auto request=cn::Json::parse(std::cin);
            const auto icon=cn::readApplicationIcon(argumentPath(request.at("source").get_ref<const std::string&>()));
            writeWindowsIcon(icon,argumentPath(request.at("directory").get_ref<const std::string&>()));
            result={{"ok",true}};
        } else if (action=="--inspect" && argc==6) {
            result=inspectProject(cn::Project::open(argumentPath(argv[2])),argv[3],argv[4],std::string_view(argv[5])=="summary");
        } else if (action=="--novel-voices" && argc==3) {
            const auto project=cn::Project::open(argumentPath(argv[2]));
            result=cn::prepareProject(project);
            if (result.at("ok")==true) {
                auto lines=cn::Json::array();
                const auto recordings=project.data.value("novelVoices",cn::Json::object());
                for (const auto& entry:result.at("files")) {
                    const auto relative=entry.get<std::string>();
                    const auto path=project.asset(relative);
                    if (path.extension()!=".novel") continue;
                    const auto source=cn::readText(path);
                    if (!cn::isTextNovel(source)) continue;
                    const auto program=cn::compileProjectNovel(source,path,project.data);
                    for (const auto& instruction:program.instructions) {
                        if (instruction.kind!=cn::NovelInstruction::Kind::Say || instruction.textKey.empty()) continue;
                        lines.push_back({{"id",instruction.textKey},{"source",relative},{"line",instruction.line},
                            {"speaker",instruction.name},{"text",instruction.text},
                            {"recordings",recordings.value(instruction.textKey,cn::Json::object())}});
                    }
                }
                result={{"ok",true},{"lines",std::move(lines)}};
            }
        } else if (action=="--manifest-override" && argc==3) {
            auto project=cn::Project::open(argumentPath(argv[2]));
            project.data=cn::Json::parse(std::cin);
            result=cn::prepareProject(project,true);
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
