#include "Core/ProjectPreparation.hpp"

#include <iostream>
#include <string_view>

int main(int argc,char** argv) {
    cn::Json result;
    try {
        if (argc!=2) throw std::runtime_error("Usage: cnovels_prepare <project directory or manifest>");
        const std::string_view arg(argv[1]);
        result=cn::prepareProject(cn::Project::open(cn::fs::path(std::u8string(arg.begin(),arg.end()))));
    } catch (const std::exception& error) {
        const cn::Json issue={{"code","project.open"},{"severity","error"},{"path","project.cnproj"},
                              {"message",error.what()}};
        result={{"ok",false},{"issues",cn::Json::array({issue})},{"files",cn::Json::array()}};
    }
    std::cout << result.dump(2,' ',false,cn::Json::error_handler_t::replace) << '\n';
    return result.at("ok").get<bool>()?0:1;
}
