#pragma once

#include "Core/Project.hpp"

namespace cn {

Json prefabFromObject(const Json& object);
Json objectPrefab(const Project& project,const std::string& asset);
bool isNovelScreenPrefab(const Json& definition);
struct NovelScreenPrefab {
    std::string layout, cast;
};
NovelScreenPrefab readNovelScreenPrefab(const fs::path& projectRoot,const fs::path& file,const Json& definition);

bool isNovelMenuPrefab(const Json& definition);
struct NovelMenuPrefab {
    std::string role;
    fs::path layout,style;
    std::string_view projectField() const;
};
NovelMenuPrefab readNovelMenuPrefab(const fs::path& projectRoot,const fs::path& file,const Json& definition);

}
