#include "Studio/SceneSave.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace cn::studio {
namespace {

std::optional<std::string> existingText(const fs::path& path) {
    const auto status=fs::symlink_status(path);
    if (!fs::exists(status)) return std::nullopt;
    if (!fs::is_regular_file(status))
        throw std::runtime_error("Expected a regular file while saving linked scenes: "+path.string());
    return readText(path);
}

fs::path sceneSavePath(const Project& project,const std::string& relative) {
    const auto path=fs::weakly_canonical(project.asset(relative));
    const auto& scenes=project.data.at("scenes");
    const auto name=path.filename().string();
    const bool asset=path.extension()==".map" || name.ends_with(".map2d.json") || name.ends_with(".canvas.json");
    const bool scene=asset || std::ranges::any_of(scenes.items(),[&](const auto& entry){
        return fs::weakly_canonical(project.scenePath(entry.key()))==path;
    });
    if (!scene || path==project.manifest || containsPath(project.root()/".cnovels",path) ||
        containsPath(project.root()/".git",path))
        throw std::runtime_error("Invalid file in linked scene save: "+relative);
    return path;
}

fs::path sceneDraftPath(const Project& project,const std::string& relative) {
    const auto path=project.asset(relative).lexically_normal();
    if (path.parent_path()!=project.asset(".cnovels/QtRecovery") || path.extension()!=".json")
        throw std::runtime_error("Invalid draft in linked scene save: "+relative);
    return path;
}

std::string relativePath(const Project& project,const fs::path& path) {
    return path.lexically_relative(project.root()).generic_string();
}

struct SceneWrite {
    fs::path path;
    std::optional<std::string> before;
    std::string after;

    bool needsWrite() const {
        const auto current=existingText(path);
        if (current && *current==after) return false;
        if (current!=before)
            throw std::runtime_error("A file changed outside Studio during a linked scene save: "+path.string());
        return true;
    }
};

}

fs::path sceneSaveJournal(const Project& project) {
    return project.asset(".cnovels/QtSceneSave.json");
}

void stageSceneSave(const Project& project,const SceneSaveFiles& files,const std::vector<fs::path>& drafts,
                    const SceneSaveFiles& sceneRevisions) {
    const auto journal=sceneSaveJournal(project);
    if (fs::exists(fs::symlink_status(journal))) throw std::runtime_error("Finish the pending linked scene save first");
    auto writes=Json::array();
    for (const auto& [file,after]:files) {
        const auto path=sceneSavePath(project,relativePath(project,file));
        const auto before=existingText(path);
        const auto revision=sceneRevisions.find(path);
        if (revision!=sceneRevisions.end() && before!=revision->second)
            throw std::runtime_error("A scene changed outside Studio before saving: "+path.string());
        if (before && *before==after) continue;
        writes.push_back({{"path",relativePath(project,path)},{"before",before?Json(*before):Json(nullptr)},{"after",after}});
    }
    auto savedDrafts=Json::array();
    for (const auto& draft:drafts) {
        const auto file=relativePath(project,draft);
        const auto before=existingText(sceneDraftPath(project,file));
        if (before) savedDrafts.push_back({{"path",file},{"before",*before}});
    }
    const Json plan={{"schema",1},{"manifest",project.manifest.filename().generic_string()},
                     {"writes",std::move(writes)},{"drafts",std::move(savedDrafts)}};
    writeDurableText(journal,plan.dump());
}

bool finishSceneSave(const Project& project,const PublishSceneFile& publish) {
    const auto journal=sceneSaveJournal(project);
    const auto contents=existingText(journal);
    if (!contents) return false;
    const auto plan=Json::parse(*contents);
    if (plan.at("schema")!=1 || plan.at("manifest")!=project.manifest.filename().generic_string() ||
        !plan.at("writes").is_array() || !plan.at("drafts").is_array())
        throw std::runtime_error("Invalid linked scene save journal: "+journal.string());
    std::vector<SceneWrite> writes;
    std::set<fs::path> paths;
    for (const auto& file:plan.at("writes")) {
        auto path=sceneSavePath(project,file.at("path"));
        if (!paths.insert(path).second) throw std::runtime_error("Duplicate file in linked scene save: "+path.string());
        const auto& before=file.at("before");
        writes.push_back({std::move(path),before.is_null()?std::nullopt:std::optional{before.get<std::string>()},
                          file.at("after").get<std::string>()});
    }
    std::vector<std::pair<fs::path,std::string>> drafts;
    for (const auto& draft:plan.at("drafts")) {
        auto path=sceneDraftPath(project,draft.at("path"));
        drafts.emplace_back(std::move(path),draft.at("before").get<std::string>());
    }
    for (const auto& write:writes) write.needsWrite();
    for (const auto& write:writes)
        if (write.needsWrite()) publish(write.path,write.after);
    for (const auto& [path,before]:drafts)
        if (existingText(path)==before) fs::remove(path);

    // A replay of this marker is harmless if the journal's removal was interrupted.
    const Json complete={{"schema",1},{"manifest",project.manifest.filename().generic_string()},
                         {"writes",Json::array()},{"drafts",Json::array()}};
    if (!writes.empty() || !drafts.empty()) writeDurableText(journal,complete.dump());
    fs::remove(journal);
    return true;
}

}
