#pragma once

#include "Core/Project.hpp"

namespace cn {

inline constexpr std::string_view novelCastSuffix=".novel-cast.json";

struct NovelCharacterView {
    std::string avatar, portrait;
    std::map<std::string,std::string,std::less<>> poses;
    bool outgoing=false;
};

struct NovelCast {
    std::string chatTitle;
    std::map<std::string,NovelCharacterView,std::less<>> characters;
};

NovelCast readNovelCast(const fs::path& projectRoot,const Json& data);
NovelCast readNovelView(const Project& project,const Json& canvas,const std::string* draft=nullptr);

}
