#pragma once

#include "Core/Project.hpp"

#include <map>
#include <optional>
#include <span>

namespace cn::studio {

struct PlaytestSceneDraft {
    std::string id;
    std::reference_wrapper<const Document> document;
};

struct DetachedNovelPreview {
    std::string scene, object, asset, entry;
};

Project stagePlaytestProject(const Project& source,const fs::path& destination,
                             std::span<const PlaytestSceneDraft> scenes,
                             const std::map<fs::path,std::string>& assetDrafts,
                             const std::optional<DetachedNovelPreview>& detached);

}
