#pragma once

#include "Core/Project.hpp"

namespace cn::studio::qt {

bool isSceneComponentFile(const fs::path& file);
std::vector<std::string> missingComponentFiles(const Project& project,const Json& node);

}
