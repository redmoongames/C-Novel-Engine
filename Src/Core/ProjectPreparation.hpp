#pragma once

#include "Core/Project.hpp"

namespace cn {

// Validates the supplied project revision and lists its known static runtime dependencies.
Json prepareProject(const Project& project,bool strictDependencies=false);

struct ProjectReferenceSources {
    std::function<Json(const std::string&)> scene;
    std::function<std::optional<std::string>(const fs::path&)> asset;
};

// Reads the same reference index as preparation, with optional authoring draft inputs.
Json projectReferenceIndex(const Project& project,const ProjectReferenceSources& sources);

}
