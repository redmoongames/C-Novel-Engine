#pragma once

#include "Core/Project.hpp"

#include <optional>

namespace cn {

struct ProjectSummary {
    fs::path manifest;
    std::string name;
    std::optional<fs::file_time_type> edited;
};

struct ProjectCatalog {
    std::vector<ProjectSummary> recent;
    std::vector<ProjectSummary> local;
};

ProjectCatalog projectCatalog(const fs::path& directory, const std::vector<fs::path>& recent);

}
