#pragma once

#include "Core/Project.hpp"

namespace cn {

struct OfficialAssetComponent {
    std::string_view publisher, package, name, component;
    int api;

    std::string folder() const;
    std::string manifest() const;
};

inline constexpr OfficialAssetComponent visualNovelPackage{"C-Novel","Visual-Novel","Visual Novel","visualNovel",1};
inline constexpr OfficialAssetComponent achievementsPackage{"C-Novel","Achievements","Achievements","achievements",1};

inline constexpr OfficialAssetComponent containerWorldPackage{"C-Novel","Container-World","Container World","containerWorld",1};
inline constexpr OfficialAssetComponent constructionPackage{"C-Novel","Construction","Construction","construction",1};

void validateAssetComponent(const Json& manifest,const OfficialAssetComponent& required);
void requireAssetComponent(const Project& project,const OfficialAssetComponent& required);

}
