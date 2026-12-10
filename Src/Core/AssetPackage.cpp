#include "Core/AssetPackage.hpp"

namespace cn {

std::string OfficialAssetComponent::folder() const {
    return "Assets/Asset-Store/"+std::string(publisher)+"/"+std::string(package);
}

std::string OfficialAssetComponent::manifest() const {
    return folder()+"/package.json";
}

void validateAssetComponent(const Json& manifest,const OfficialAssetComponent& required) {
    const auto components=manifest.value("components",Json::object());
    if (manifest.value("schema",0)!=1 || manifest.value("publisher",std::string{})!=required.publisher ||
        manifest.value("id",std::string{})!=required.package || !components.is_object() ||
        components.value(std::string(required.component),Json{})!=required.api)
        throw std::runtime_error("Incompatible Asset Store package "+std::string(required.publisher)+" / "+
                                 std::string(required.name)+". Required component API: "+std::to_string(required.api));
}

void requireAssetComponent(const Project& project,const OfficialAssetComponent& required) {
    const auto manifest=project.asset(required.manifest());
    if (!fs::is_regular_file(manifest))
        throw std::runtime_error("Missing Asset Store dependency "+std::string(required.publisher)+" / "+
                                 std::string(required.name)+" (component API "+std::to_string(required.api)+
                                 "). Install it in this project.");
    validateAssetComponent(readJson(manifest),required);
}

}
