#pragma once

#include "Core/Gameplay.hpp"

#include <utility>

namespace cn {

struct ModuleActionDescriptor {
    std::string_view id;
    std::string_view label;
    std::vector<std::pair<std::string,std::string>> (*targets)(const Json&);
    InteractionAction (*resolve)(const Json&,std::string_view);
};

struct SteamAchievementBinding {
    std::string variable, apiName;
};

std::optional<std::uint32_t> steamAppId(const Json& manifest);
Json steamAchievementMappings(const Json& manifest);
std::vector<SteamAchievementBinding> steamAchievementBindings(const Json& manifest);

void validateGameplayModules(const Json& manifest);
std::vector<const ModuleActionDescriptor*> moduleActions(const Json& manifest);
std::vector<std::pair<std::string,std::string>> moduleActionTargets(const Json& manifest,std::string_view id);
std::optional<InteractionAction> resolveModuleAction(const Json& manifest,std::string_view id,std::string_view target);

}
