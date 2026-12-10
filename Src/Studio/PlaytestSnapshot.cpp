#include "Studio/PlaytestSnapshot.hpp"
#include "Core/SceneAsset.hpp"

#include "Studio/SceneEditing.hpp"

#include <stdexcept>

#ifdef __APPLE__
#include <sys/clonefile.h>
#endif

namespace cn::studio {
namespace {

bool excluded(const fs::path& path) {
    if (path.empty()) return false;
    const auto root=*path.begin();
    return root==".cnovels" || root==".git" || root=="Output" || path.filename()==".DS_Store";
}

void copyFile(const fs::path& source,const fs::path& destination) {
#ifdef __APPLE__
    if (clonefile(source.c_str(),destination.c_str(),0)==0) return;
#endif
    fs::copy_file(source,destination);
}

struct DiskRevision {
    fs::file_time_type modified;
    std::uintmax_t size;
    bool operator==(const DiskRevision&) const = default;
};

DiskRevision diskRevision(const fs::path& path) {
    return {fs::last_write_time(path),fs::is_regular_file(path)?fs::file_size(path):0};
}

void copyProject(const fs::path& source,const fs::path& destination) {
    if (!fs::create_directory(destination))
        throw std::runtime_error("Play snapshot directory already exists: "+destination.string());
    std::vector<std::pair<fs::path,DiskRevision>> revisions{{source,diskRevision(source)}};
    for (fs::recursive_directory_iterator item(source),end;item!=end;++item) {
        const auto relative=item->path().lexically_relative(source);
        if (excluded(relative)) {
            item.disable_recursion_pending();
            continue;
        }
        const auto output=destination/relative;
        const auto status=item->symlink_status();
        if (fs::is_symlink(status)) {
            std::error_code error;
            const auto target=fs::canonical(item->path(),error);
            if (error || !containsPath(source,target)) continue;
            const auto targetRelative=target.lexically_relative(source);
            if (excluded(targetRelative)) continue;
            const auto savedTarget=(destination/targetRelative).lexically_relative(output.parent_path());
            if (fs::is_directory(target)) fs::create_directory_symlink(savedTarget,output);
            else if (fs::is_regular_file(target)) fs::create_symlink(savedTarget,output);
        } else if (fs::is_directory(status) || fs::is_regular_file(status)) {
            revisions.emplace_back(item->path(),diskRevision(item->path()));
            if (fs::is_directory(status)) fs::create_directory(output);
            else copyFile(item->path(),output);
        }
    }
    for (const auto& [path,revision]:revisions)
        if (diskRevision(path)!=revision)
            throw std::runtime_error("Project changed while capturing Play: "+path.lexically_relative(source).generic_string());
}

}

Project stagePlaytestProject(const Project& source,const fs::path& destination,
                             std::span<const PlaytestSceneDraft> scenes,
                             const std::map<fs::path,std::string>& assetDrafts,
                             const std::optional<DetachedNovelPreview>& detached) {
    copyProject(source.root(),destination);
    auto staged=Project::open(destination/source.manifest.filename());
    if (staged.data!=source.data)
        throw std::runtime_error("Project manifest was changed outside Studio. Reopen the project before Play.");

    std::map<fs::path,std::string> writes;
    const auto collect=[&](const fs::path& path,std::string text) {
        const auto target=fs::weakly_canonical(path);
        if (!containsPath(staged.root(),target))
            throw std::runtime_error("Play draft is outside its snapshot: "+path.string());
        const auto [existing,inserted]=writes.try_emplace(target,std::move(text));
        if (!inserted && existing->second!=text)
            throw std::runtime_error("Play drafts contain conflicting revisions of "+target.lexically_relative(staged.root()).generic_string());
    };
    const JsonWriter collectJson=[&](const fs::path& path,const Json& value){ collect(path,value.dump(2)+'\n'); };
    for (const auto& [path,draft]:assetDrafts) collect(staged.asset(path.generic_string()),draft);

    for (const auto& [id,reference]:scenes) {
        const auto& document=reference.get();
        if (!document.dirty() && !hasUnsavedMapAssets(staged,document.data,&document.savedData())) continue;
        const auto path=staged.scenePath(id);
        if (readText(path)!=document.baseRevision())
            throw std::runtime_error("Scene "+id+" was changed outside Studio. Reopen it before Play.");
        auto scene=document.data;
        scene.erase("editorMapReferences");
        saveSceneMapAssets(staged,scene,collectJson,&document.savedData());
        collectJson(path,encodeSceneAsset(std::move(scene)));
    }

    if (detached) {
        auto& declared=staged.data.at("scenes");
        if (declared.contains(detached->scene)) throw std::runtime_error("The detached novel preview scene ID is already in use");
        const std::string scenePath=".cnovels/NovelPreview.scene";
        const Json node={{"id",detached->object},{"name","Novel preview"},{"type","VisualNovel"},
                         {"asset",detached->asset},{"mode","fullscreen"},{"entry",detached->entry}};
        declared[detached->scene]=scenePath;
        collectJson(staged.asset(scenePath),{{"schema",1},{"id",detached->scene},{"objects",Json::array({node})}});
        collectJson(staged.manifest,staged.data);
    }

    for (const auto& [path,text]:writes) writeText(path,text);
    return staged;
}

}
