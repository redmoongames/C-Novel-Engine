#include "Core/ProjectCatalog.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace cn {
namespace {

void checkTimestamp(const fs::path& file, std::optional<fs::file_time_type>& latest) {
    std::error_code error;
    if (!fs::is_regular_file(file, error)) return;
    const auto changed = fs::last_write_time(file, error);
    if (!error && (!latest || changed > *latest)) latest = changed;
}

void checkProjectFile(const Project& project, const Json& value, std::optional<fs::file_time_type>& latest) {
    if (!value.is_string()) return;
    try {
        checkTimestamp(project.asset(value.get_ref<const std::string&>()), latest);
    } catch (const std::runtime_error&) {
        // A missing or invalid reference should not hide a project from its author.
    }
}

std::optional<ProjectSummary> summary(const fs::path& manifest) {
    std::error_code error;
    if (!fs::is_regular_file(manifest, error)) return std::nullopt;
    try {
        const auto project = Project::open(manifest);
        ProjectSummary result{project.manifest, project.name(), std::nullopt};
        checkTimestamp(project.manifest, result.edited);
        const auto& startup = project.data.at("startup");
        if (startup.contains("source")) checkProjectFile(project, startup.at("source"), result.edited);
        for (const auto& file : project.data.at("scenes")) checkProjectFile(project, file, result.edited);
        return result;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}


std::vector<ProjectSummary> localProjects(const fs::path& directory) {
    std::vector<ProjectSummary> projects;
    std::set<fs::path> shown;
    if (directory.empty()) return projects;
    std::error_code error;
    const auto root = fs::canonical(directory, error);
    if (error) return projects;
    const auto addLocal = [&](const fs::path& manifest) {
        std::error_code issue;
        if (!fs::is_regular_file(manifest, issue)) return;
        const auto resolved = fs::canonical(manifest, issue);
        if (issue) return;
        const auto relative = resolved.lexically_relative(root);
        if (relative.empty() || *relative.begin() == "..") return;
        if (auto project = summary(resolved); project && shown.insert(project->manifest).second)
            projects.push_back(std::move(*project));
    };
    addLocal(root / "project.cnproj");
    fs::directory_iterator entries(root, fs::directory_options::skip_permission_denied, error);
    for (const fs::directory_iterator end; entries != end && !error; entries.increment(error)) {
        const auto leaf = entries->path().filename().generic_string();
        if (!leaf.empty() && leaf.front() != '.') addLocal(entries->path() / "project.cnproj");
    }
    std::sort(projects.begin(), projects.end(), [](const auto& a, const auto& b) {
        if (a.edited != b.edited) return a.edited > b.edited;
        if (a.name != b.name) return a.name < b.name;
        return a.manifest < b.manifest;
    });
    return projects;
}

}

ProjectCatalog projectCatalog(const fs::path& directory, const std::vector<fs::path>& recent) {
    ProjectCatalog catalog;
    catalog.local = localProjects(directory);

    std::set<fs::path> shown;
    for (const auto& project : catalog.local) shown.insert(project.manifest);
    for (const auto& manifest : recent) {
        if (auto project = summary(manifest); project && shown.insert(project->manifest).second)
            catalog.recent.push_back(std::move(*project));
    }
    return catalog;
}

}
