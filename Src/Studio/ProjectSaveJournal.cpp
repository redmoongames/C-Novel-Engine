#include "Studio/ProjectSaveJournal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <stdio.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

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

bool regularFile(const fs::path& path) {
    const auto status=fs::symlink_status(path);
    if (!fs::exists(status)) return false;
    if (!fs::is_regular_file(status))
        throw std::runtime_error("Expected a regular file in project save: "+path.string());
    return true;
}

bool sameFileBytes(const fs::path& path,const fs::path& snapshot) {
    if (!regularFile(snapshot))
        throw std::runtime_error("Missing project save revision: "+snapshot.string());
    if (!regularFile(path) || fs::file_size(path)!=fs::file_size(snapshot)) return false;
    std::ifstream file(path,std::ios::binary),saved(snapshot,std::ios::binary);
    if (!file || !saved) throw std::runtime_error("Cannot compare project save revisions: "+path.string());
    std::array<char,64*1024> current{},before{};
    for (;;) {
        file.read(current.data(),current.size());
        saved.read(before.data(),before.size());
        if (file.bad() || saved.bad()) throw std::runtime_error("Cannot compare project save revisions: "+path.string());
        const auto count=file.gcount();
        if (count!=saved.gcount() || !std::equal(current.data(),current.data()+count,before.data())) return false;
        if (file.eof() && saved.eof()) return true;
    }
}

void syncSavePath(const fs::path& path,bool directory=false) {
#ifdef _WIN32
    if (directory) return;
    const auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),path.string());
    const auto error=FlushFileBuffers(handle)?0:static_cast<int>(GetLastError());
    CloseHandle(handle);
    if (error) throw std::system_error(error,std::system_category(),path.string());
#else
    const int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|(directory?O_DIRECTORY:0));
    if (fd<0) throw std::system_error(errno,std::generic_category(),path.string());
    int result;
    do { result=::fsync(fd); } while (result<0 && errno==EINTR);
    const auto error=errno;
    ::close(fd);
    if (result<0) throw std::system_error(error,std::generic_category(),path.string());
#endif
}

void moveWithoutReplacement(const fs::path& source,const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH))
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),source.string());
#elif defined(__APPLE__)
    if (::renamex_np(source.c_str(),destination.c_str(),RENAME_EXCL)!=0)
        throw std::system_error(errno,std::generic_category(),source.string());
#elif defined(__linux__) && defined(SYS_renameat2)
    if (::syscall(SYS_renameat2,AT_FDCWD,source.c_str(),AT_FDCWD,destination.c_str(),RENAME_NOREPLACE)!=0)
        throw std::system_error(errno,std::generic_category(),source.string());
#else
    throw std::runtime_error("Exclusive file move is unavailable: "+source.string()+" → "+destination.string());
#endif
}

fs::path projectSaveData(const Project& project) {
    const auto path=project.asset(".cnovels/QtSceneSaveData");
    if (fs::weakly_canonical(path)!=path)
        throw std::runtime_error("Invalid project save data folder: "+path.string());
    return path;
}

fs::path projectFilePath(const Project& project,const fs::path& file) {
    const auto absolute=(file.is_absolute()?file:project.root()/file).lexically_normal();
    const auto path=fs::weakly_canonical(absolute);
    if (path==project.root() || !containsPath(project.root(),absolute) ||
        fs::is_symlink(fs::symlink_status(absolute)))
        throw std::runtime_error("Invalid project save path: "+file.string());
    return path;
}

bool inAssetDirectory(const Project& project,const fs::path& path) {
    return path!=fs::weakly_canonical(project.root()/"Assets") && containsPath(project.root()/"Assets",path);
}

bool inSaveMetadata(const Project& project,const fs::path& path) {
    return containsPath(project.root()/".cnovels",path) || containsPath(project.root()/".git",path) ||
           containsPath(project.root()/"Output",path);
}

fs::path projectWritePath(const Project& project,const fs::path& file) {
    const auto path=projectFilePath(project,file);
    if (path==project.manifest) return path;
    const auto extension=path.extension();
    if (extension==".json" && path.parent_path()==project.asset(".cnovels/MapReferences")) return path;
    if (inAssetDirectory(project,path) && containsPath(project.root()/"Assets/Asset-Store",path)) return path;
    const auto name=path.filename().generic_u8string();
    const bool asset=extension==".scene" || extension==".map" || extension==".ui" || extension==".rml" ||
        extension==".rcss" || extension==".novel" || extension==".lua" || extension==".prefab" ||
        extension==".furniture" || extension==".tmj" || extension==".tsj" ||
        name.ends_with(u8".map2d.json") || name.ends_with(u8".canvas.json") ||
        (extension==".json" && inAssetDirectory(project,path));
    const auto& scenes=project.data.at("scenes");
    const bool scene=std::ranges::any_of(scenes.items(),[&](const auto& entry){
        return fs::weakly_canonical(project.scenePath(entry.key()))==path;
    });
    if (!(asset || scene) || inSaveMetadata(project,path))
        throw std::runtime_error("Invalid file in project save: "+file.string());
    return path;
}

bool inAssetHistory(const Project& project,const fs::path& path) {
    const auto history=project.root()/".cnovels"/"asset-history";
    return fs::weakly_canonical(history)==history && path!=history && containsPath(history,path);
}

fs::path projectMovePath(const Project& project,const fs::path& file) {
    const auto path=projectFilePath(project,file);
    if (!(inAssetDirectory(project,path) && !inSaveMetadata(project,path)) && !inAssetHistory(project,path))
        throw std::runtime_error("Invalid asset path in project save: "+file.string());
    return path;
}

std::string encodedPath(const Project& project,const fs::path& path) {
    const auto text=path.lexically_relative(project.root()).generic_u8string();
    return {text.begin(),text.end()};
}

fs::path decodedPath(const Json& value) {
    const auto& text=value.get_ref<const std::string&>();
    auto path=fs::path(std::u8string(text.begin(),text.end()));
    if (path.empty() || path.is_absolute())
        throw std::runtime_error("Expected a project-relative path in project save");
    return path;
}

void reservePath(std::set<fs::path>& paths,const fs::path& path) {
    if (!paths.insert(path).second)
        throw std::runtime_error("Conflicting operations in project save: "+path.string());
}

fs::path blob(const fs::path& data,std::string_view purpose,std::size_t index) {
    return data/(std::string(purpose)+"-"+std::to_string(index));
}

void copyRevision(const fs::path& path,const fs::path& snapshot) {
    fs::copy_file(path,snapshot);
#ifdef _WIN32
    fs::permissions(snapshot,fs::perms::owner_write,fs::perm_options::add);
#endif
    syncSavePath(snapshot);
}

struct ProjectWrite {
    fs::path path,before,after;

    bool pending() const {
        if (sameFileBytes(path,after)) return false;
        if (before.empty() ? !regularFile(path) : sameFileBytes(path,before)) return true;
        throw std::runtime_error("A file changed outside Studio during project save: "+path.string());
    }
};

struct ProjectMove {
    fs::path source,destination,before;

    bool pending() const {
        if (!fs::is_directory(destination.parent_path()))
            throw std::runtime_error("Project save destination folder no longer exists: "+destination.parent_path().string());
        if (!regularFile(destination) && sameFileBytes(source,before)) return true;
        if (!regularFile(source) && sameFileBytes(destination,before)) return false;
        throw std::runtime_error("A file changed outside Studio during project save: "+source.string()+" → "+destination.string());
    }

    void apply() const {
        if (pending()) {
#ifndef _WIN32
            syncSavePath(source);
#endif
            moveWithoutReplacement(source,destination);
        }
        syncSavePath(source.parent_path(),true);
        if (source.parent_path()!=destination.parent_path()) syncSavePath(destination.parent_path(),true);
    }
};

void clearProjectSave(const fs::path& journal,const fs::path& data) {
    fs::remove_all(data);
    fs::remove(journal);
}

bool replayProjectSaveV2(const Project& project,const fs::path& journal,const Json& plan,const PublishProjectFile& publish) {
    if (plan.at("manifest")!=encodedPath(project,project.manifest))
        throw std::runtime_error("Invalid project save journal: "+journal.string());
    const auto data=projectSaveData(project);
    if (plan.value("complete",false)) {
        clearProjectSave(journal,data);
        return true;
    }
    if (!plan.at("writes").is_array() || !plan.at("files").is_array() || !plan.at("drafts").is_array())
        throw std::runtime_error("Invalid project save journal: "+journal.string());

    std::set<fs::path> paths;
    std::vector<ProjectWrite> writes;
    for (const auto& file:plan.at("writes")) {
        const auto path=projectWritePath(project,decodedPath(file.at("path")));
        reservePath(paths,path);
        const auto index=writes.size();
        auto before=file.at("before").get<bool>()?blob(data,"write-before",index):fs::path{};
        if (!before.empty() && !regularFile(before))
            throw std::runtime_error("Missing project save preimage: "+before.string());
        writes.push_back({path,std::move(before),blob(data,"write-after",index)});
    }
    std::vector<ProjectMove> moves;
    for (const auto& file:plan.at("files")) {
        const auto source=projectMovePath(project,decodedPath(file.at("source")));
        const auto index=moves.size();
        const auto& target=file.at("destination");
        const auto destination=target.is_null()?blob(data,"deleted",index):projectMovePath(project,decodedPath(target));
        if (!inAssetDirectory(project,source) && (target.is_null() || !inAssetDirectory(project,destination)))
            throw std::runtime_error("Project save file operations require an asset path: "+source.string());
        reservePath(paths,source);
        reservePath(paths,destination);
        moves.push_back({source,destination,blob(data,"file-before",index)});
    }
    std::vector<std::pair<fs::path,fs::path>> drafts;
    for (const auto& draft:plan.at("drafts")) {
        const auto path=sceneDraftPath(project,draft.get<std::string>());
        auto before=blob(data,"draft-before",drafts.size());
        if (!regularFile(before)) throw std::runtime_error("Missing project save preimage: "+before.string());
        drafts.emplace_back(path,std::move(before));
    }

    for (const auto& write:writes) write.pending();
    for (const auto& move:moves) move.pending();
    std::stable_partition(writes.begin(),writes.end(),[&](const auto& write){ return write.path!=project.manifest; });
    for (const auto& move:moves) move.apply();
    for (const auto& write:writes)
        if (write.pending()) publish(write.path,readText(write.after));
    if (std::ranges::any_of(writes,&ProjectWrite::pending) || std::ranges::any_of(moves,&ProjectMove::pending))
        throw std::runtime_error("The project save did not apply all file operations");
    for (const auto& [draft,before]:drafts)
        if (sameFileBytes(draft,before) && fs::remove(draft)) syncSavePath(draft.parent_path(),true);

    const Json complete={{"schema",2},{"manifest",encodedPath(project,project.manifest)},{"complete",true}};
    writeDurableText(journal,complete.dump());
    clearProjectSave(journal,data);
    return true;
}

}

fs::path projectSaveJournalPath(const Project& project) {
    return project.asset(".cnovels/QtSceneSave.json");
}

void stageLegacySceneSave(const Project& project,const ProjectFileContents& files,const std::vector<fs::path>& drafts,
                    const ProjectFileContents& sceneRevisions) {
    const auto journal=projectSaveJournalPath(project);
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

void stageProjectSave(const Project& project,const ProjectSavePlan& save) {
    const auto journal=projectSaveJournalPath(project);
    if (fs::exists(fs::symlink_status(journal))) throw std::runtime_error("Finish the pending project save first");
    const auto data=projectSaveData(project);
    fs::remove_all(data);
    fs::create_directories(data);
    try {
        ProjectFileContents expected;
        for (const auto& [file,revision]:save.revisions) {
            const auto path=projectWritePath(project,file);
            if (existingText(path)!=revision)
                throw std::runtime_error("A file changed outside Studio before saving: "+path.string());
            expected.emplace(path,revision);
        }

        Json writes=Json::array(),files=Json::array(),drafts=Json::array();
        std::set<fs::path> paths;
        const auto stageWrite=[&](const fs::path& file,const std::string& after) {
            const auto path=projectWritePath(project,file);
            reservePath(paths,path);
            const auto before=existingText(path);
            const auto revision=expected.find(path);
            if (revision!=expected.end() && before!=revision->second)
                throw std::runtime_error("A file changed outside Studio before saving: "+path.string());
            if (before && save.newFiles.contains(file))
                throw std::runtime_error("The project already contains a file at: "+path.string());
            if (before && *before==after) return;
            const auto index=writes.size();
            if (before) writeDurableText(blob(data,"write-before",index),*before);
            writeDurableText(blob(data,"write-after",index),after);
            writes.push_back({{"path",encodedPath(project,path)},{"before",before.has_value()}});
        };
        for (const auto& [file,after]:save.writes)
            if (file!=save.publishLast) stageWrite(file,after);
        if (!save.publishLast.empty()) stageWrite(save.publishLast,save.writes.at(save.publishLast));

        const auto stageFile=[&](const fs::path& file,const fs::path& target) {
            const auto source=projectMovePath(project,file);
            const auto index=files.size();
            const auto destination=target.empty()?blob(data,"deleted",index):projectMovePath(project,target);
            if (!inAssetDirectory(project,source) && (target.empty() || !inAssetDirectory(project,destination)))
                throw std::runtime_error("Project save file operations require an asset path: "+source.string());
            reservePath(paths,source);
            reservePath(paths,destination);
            if (!regularFile(source) || fs::exists(fs::symlink_status(destination)) ||
                !fs::is_directory(destination.parent_path()))
                throw std::runtime_error("Cannot stage project save file: "+source.string()+" → "+destination.string());
            copyRevision(source,blob(data,"file-before",index));
            files.push_back({{"source",encodedPath(project,source)},
                             {"destination",target.empty()?Json(nullptr):Json(encodedPath(project,destination))}});
        };
        for (const auto& move:save.moves) {
            if (move.destination.empty()) throw std::runtime_error("Missing destination in project save move");
            stageFile(move.source,move.destination);
        }
        for (const auto& path:save.deletes) stageFile(path,{});

        for (const auto& draft:save.drafts) {
            const auto relative=relativePath(project,draft);
            const auto path=sceneDraftPath(project,relative);
            if (!regularFile(path)) continue;
            copyRevision(path,blob(data,"draft-before",drafts.size()));
            drafts.push_back(relative);
        }

        syncSavePath(data,true);
        const Json plan={{"schema",2},{"manifest",encodedPath(project,project.manifest)},
                         {"writes",std::move(writes)},{"files",std::move(files)},{"drafts",std::move(drafts)}};
        writeDurableText(journal,plan.dump());
    } catch (...) {
        std::error_code cleanup;
        if (!fs::exists(journal,cleanup) && !cleanup) fs::remove_all(data,cleanup);
        throw;
    }
}

bool replayProjectSaveJournal(const Project& project,const PublishProjectFile& publish) {
    const auto journal=projectSaveJournalPath(project);
    const auto contents=existingText(journal);
    if (!contents) return false;
    const auto plan=Json::parse(*contents);
    if (plan.at("schema")==2) return replayProjectSaveV2(project,journal,plan,publish);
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
