#pragma once

#include <filesystem>

namespace cn {

std::filesystem::path defaultProjectsDirectory();
std::filesystem::path ensureProjectsDirectory(const std::filesystem::path& directory = defaultProjectsDirectory());

}
