#pragma once

#include "Core/Prefab.hpp"

namespace cn::studio {

// The caller holds the project save lock and has finished any pending save.
std::string createNovelChapter(Project& project,bool makeStartup,const std::string& profileId);

struct NovelMenuTargets {
    std::string start,returnTo,previousBinding;
    bool makeStartup=false;
};
struct InstalledNovelMenu {
    fs::path layout;
    std::string scene;
};
InstalledNovelMenu installNovelMenu(Project& project,const NovelMenuPrefab& prefab,const NovelMenuTargets& targets,
                                    const std::string& profileId);

}
