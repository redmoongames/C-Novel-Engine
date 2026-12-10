#include "Core/NovelView.hpp"

namespace cn {

NovelCast readNovelCast(const fs::path& projectRoot,const Json& data) {
    if (!data.is_object() || data.value("schema",0)!=1 || !data.at("characters").is_object())
        throw std::runtime_error("Novel cast requires schema 1 and a characters object");
    const auto image=[&](const std::string& reference) {
        if (reference.empty()) return std::string{};
        const auto relative=fs::path(std::u8string(reference.begin(),reference.end())).lexically_normal();
        const auto file=projectRoot/relative;
        if (relative.has_root_path() || !containsPath(projectRoot,file) || !fs::is_regular_file(file))
            throw std::runtime_error("Novel cast image must exist inside the project: "+reference);
        return relative.generic_string();
    };
    NovelCast result;
    result.chatTitle=data.value("chatTitle",std::string{});
    for (const auto& [id,config]:data.at("characters").items()) {
        if (id.empty() || !config.is_object()) throw std::runtime_error("Invalid novel cast character: "+id);
        NovelCharacterView view;
        view.avatar=image(config.value("avatar",std::string{}));
        view.portrait=image(config.value("portrait",std::string{}));
        view.outgoing=config.value("outgoing",false);
        const auto poses=config.value("poses",Json::object());
        if (!poses.is_object()) throw std::runtime_error("Novel cast poses must be an object: "+id);
        for (const auto& [sprite,portrait]:poses.items()) {
            const auto pose=image(sprite);
            const auto picture=image(portrait.get<std::string>());
            if (pose.empty() || picture.empty() || !view.poses.emplace(pose,picture).second)
                throw std::runtime_error("Invalid or duplicate novel cast pose: "+sprite);
        }
        result.characters.emplace(id,std::move(view));
    }
    return result;
}

NovelCast readNovelView(const Project& project,const Json& canvas,const std::string* draft) {
    if (!canvas.contains("novelView")) return {};
    if (sceneObjectType(canvas)!="Interface" || !canvas.at("novelView").is_object())
        throw std::runtime_error("Novel View requires a Canvas");
    const auto cast=canvas.at("novelView").value("cast",std::string{});
    if (cast.empty()) return {};
    const auto file=project.asset(cast);
    if (!cast.ends_with(novelCastSuffix))
        throw std::runtime_error("Novel View requires a .novel-cast.json file: "+cast);
    return readNovelCast(project.root(),draft?Json::parse(*draft):readJson(file));
}

}
