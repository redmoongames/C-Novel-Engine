#include "Core/Prefab.hpp"

#include "Core/Combat.hpp"

namespace cn {

Json prefabFromObject(const Json& object) {
    if (object.value("type","")!="Object" || (object.contains("children") && !object.at("children").empty()))
        throw std::runtime_error("Для шаблона выберите один Object без дочерних объектов");
    auto attributes=object;
    for (const auto* key : {"id","x","y","editorName","prefab","children"}) attributes.erase(key);
    for (const auto* field : {"on_interaction","on_enter"})
        for (auto& action : attributes.value(field,Json::array()))
            if (!action.value("target",std::string{}).empty() && action.value("type","")!="load_scene")
                throw std::runtime_error("Уберите из шаблона действия со ссылками на конкретные объекты сцены");
    return {{"schema",1},{"object",std::move(attributes)}};
}

Json objectPrefab(const Project& project,const std::string& asset) {
    const auto file=project.asset(asset);
    if (file.extension()!=".prefab" || !fs::is_regular_file(file))
        throw std::runtime_error("Выберите .prefab внутри проекта");
    const auto definition=readJson(file);
    if (definition.value("schema",0)!=1) throw std::runtime_error("Неподдерживаемая версия Prefab");
    auto attributes=prefabFromObject(definition.at("object")).at("object");
    validateCombatComponents(project,attributes);
    if (attributes.contains("wall")) readWallComponent(attributes);
    for (const auto& value : {attributes,attributes.value("sprite",Json::object()),attributes.value("audioSource",Json::object())})
        for (const char* key : {"asset","overlayAsset","openAsset"}) {
            const auto path=value.value(key,std::string{});
            if (!path.empty() && !fs::is_regular_file(project.asset(path)))
                throw std::runtime_error("В Prefab отсутствует ассет: "+path);
        }
    return attributes;
}

}
