#pragma once

#include <filesystem>
#include <vector>

namespace cn {

std::filesystem::path defaultProjectsDirectory();
std::vector<std::filesystem::path> appKitRecentProjects();
std::filesystem::path ensureProjectsDirectory(const std::filesystem::path& directory = defaultProjectsDirectory());

}
