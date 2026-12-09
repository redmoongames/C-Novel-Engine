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

void validateGameplayModules(const Json& manifest);
std::vector<const ModuleActionDescriptor*> moduleActions(const Json& manifest);
std::vector<std::pair<std::string,std::string>> moduleActionTargets(const Json& manifest,std::string_view id);
std::optional<InteractionAction> resolveModuleAction(const Json& manifest,std::string_view id,std::string_view target);

}
