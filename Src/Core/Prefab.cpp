#include "Core/Prefab.hpp"

#include "Core/Combat.hpp"
#include "Core/Interface.hpp"
#include "Core/NovelView.hpp"

namespace cn {

Json prefabFromObject(const Json& object) {
    if (object.value("type","")!="Object" || (object.contains("children") && !object.at("children").empty()))
        throw std::runtime_error("Select one Object without children for the template");
    auto attributes=object;
    for (const auto* key : {"id","x","y","editorName","prefab","children"}) attributes.erase(key);
    for (const auto* field : {"on_interaction","on_enter"})
        for (auto& action : attributes.value(field,Json::array()))
            if (!action.value("target",std::string{}).empty() && action.value("type","")!="load_scene")
                throw std::runtime_error("Remove actions that reference specific scene objects from the template");
    return {{"schema",1},{"object",std::move(attributes)}};
}

Json objectPrefab(const Project& project,const std::string& asset) {
    const auto file=project.asset(asset);
    if (file.extension()!=".prefab" || !fs::is_regular_file(file))
        throw std::runtime_error("Choose a .prefab file inside the project");
    const auto definition=readJson(file);
    if (definition.value("schema",0)!=1) throw std::runtime_error("Unsupported Prefab version");
    auto attributes=prefabFromObject(definition.at("object")).at("object");
    validateCombatComponents(project,attributes);
    if (attributes.contains("wall")) readWallComponent(attributes);
    for (const auto& value : {attributes,attributes.value("sprite",Json::object()),attributes.value("audioSource",Json::object())})
        for (const char* key : {"asset","overlayAsset","openAsset"}) {
            const auto path=value.value(key,std::string{});
            if (!path.empty() && !fs::is_regular_file(project.asset(path)))
                throw std::runtime_error("Missing asset in Prefab: "+path);
        }
    return attributes;
}

bool isNovelScreenPrefab(const Json& definition) {
    return definition.is_object() && definition.contains("kind") && definition.at("kind")=="novel-screen";
}

NovelScreenPrefab readNovelScreenPrefab(const fs::path& projectRoot,const fs::path& file,const Json& definition) {
    if (!isNovelScreenPrefab(definition) || definition.value("schema",0)!=1)
        throw std::runtime_error("Unsupported Visual Novel screen prefab: "+file.string());
    const auto asset=[&](const std::string& reference) {
        const auto relative=fs::path(std::u8string(reference.begin(),reference.end()));
        const auto target=(file.parent_path()/relative).lexically_normal();
        if (relative.empty() || relative.has_root_path() || !containsPath(projectRoot,target))
            throw std::runtime_error("Visual Novel screen prefab requires relative assets inside the project: "+file.string());
        return target;
    };
    const auto layout=asset(definition.value("layout",std::string{}));
    textNovelView(layout);
    NovelScreenPrefab result{layout.lexically_relative(projectRoot).generic_string(),{}};
    const auto reference=definition.value("cast",std::string{});
    if (!reference.empty()) {
        if (!reference.ends_with(novelCastSuffix))
            throw std::runtime_error("Visual Novel screen prefab requires a .novel-cast.json file: "+reference);
        const auto cast=asset(reference);
        readNovelCast(projectRoot,readJson(cast));
        result.cast=cast.lexically_relative(projectRoot).generic_string();
    }
    return result;
}

bool isNovelMenuPrefab(const Json& definition) {
    return definition.is_object() && definition.contains("kind") && definition.at("kind")=="novel-menu";
}

std::string_view NovelMenuPrefab::projectField() const {
    if (role=="pause") return "pauseMenu";
    if (role=="saves") return "saveMenu";
    if (role=="settings") return "settingsMenu";
    if (role=="history") return "historyMenu";
    return {};
}

NovelMenuPrefab readNovelMenuPrefab(const fs::path& projectRoot,const fs::path& file,const Json& definition) {
    if (!isNovelMenuPrefab(definition) || definition.value("schema",0)!=1)
        throw std::runtime_error("Unsupported Visual Novel menu prefab: "+file.string());
    NovelMenuPrefab result;
    result.role=definition.at("role").get<std::string>();
    if (result.projectField().empty() && result.role!="main" && result.role!="ending")
        throw std::runtime_error("Unknown Visual Novel menu role: "+result.role);
    const auto asset=[&](const char* key,const char* extension){
        const auto text=definition.at(key).get<std::string>();
        const fs::path relative(std::u8string(text.begin(),text.end()));
        const auto path=(file.parent_path()/relative).lexically_normal();
        if (relative.has_root_path() || path.extension()!=extension || !containsPath(projectRoot,path) || !fs::is_regular_file(path))
            throw std::runtime_error("Invalid asset in Visual Novel menu prefab: "+path.string());
        return path;
    };
    result.layout=asset("layout",".ui");
    result.style=asset("style",".rcss");
    const auto ui=uiDocument(result.layout,UiRole::Rpg);
    if (ui.version!=2 || !ui.modal)
        throw std::runtime_error("Visual Novel menu prefabs require a modal version 2 .ui document");
    return result;
}

}
