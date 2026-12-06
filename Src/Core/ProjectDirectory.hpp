#pragma once

#include <filesystem>
#include <vector>

namespace cn {

std::filesystem::path defaultProjectsDirectory();
std::vector<std::filesystem::path> legacyRecentProjects();
std::filesystem::path ensureProjectsDirectory(const std::filesystem::path& directory = defaultProjectsDirectory());

}
