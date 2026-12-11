#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn::studio::qt {

using UiImportFiles = std::map<fs::path,std::string>;

struct UiImport {
    std::string title;
    UiImportFiles files;
    Json report;
};

UiImport readUiImport(const Json& package,const std::string& directory,const Json& actions);

}
