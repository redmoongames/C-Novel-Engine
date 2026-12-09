#include "Core/GameplayModules.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>

namespace cn {
namespace {

struct GameplayModuleDescriptor {
    std::string_view id;
    int version;
    std::span<const ModuleActionDescriptor> actions;
    void (*validate)(const Json&,const Json&);
};

const Json& enabledModules(const Json& manifest) {
    static const Json empty=Json::object();
    const auto modules=manifest.find("modules");
    if (modules==manifest.end()) return empty;
    if (!modules->is_object()) throw std::runtime_error("Project modules must be an object");
    return *modules;
}

std::vector<std::pair<std::string,std::string>> questTargets(const Json& config) {
    std::vector<std::pair<std::string,std::string>> targets;
    const auto quests=config.find("quests");
    if (quests==config.end() || !quests->is_object()) return targets;
    for (const auto& [id,quest]:quests->items()) {
        if (!quest.is_object()) continue;
        const auto title=quest.find("title");
        targets.emplace_back(id,title!=quest.end() && title->is_string()?title->get<std::string>():id);
    }
    return targets;
}

InteractionAction completeQuest(const Json& config,std::string_view id) {
    const auto& quests=config.at("quests");
    const auto quest=quests.find(std::string(id));
    if (id.empty() || quest==quests.end()) throw std::runtime_error("Unknown quest: "+std::string(id));
    InteractionAction action{};
    action.kind=InteractionAction::Kind::SetVariable;
    action.variable=readVariableRef({{"scope","game"},{"name",quest->at("completedVariable")}});
    action.value=true;
    return action;
}

void validateQuests(const Json& config,const Json& variables) {
    const auto& quests=config.at("quests");
    if (!quests.is_object()) throw std::runtime_error("quests must be an object");
    for (const auto& [id,quest]:quests.items()) {
        if (id.empty() || !quest.is_object() || (quest.contains("title") && !quest.at("title").is_string()))
            throw std::runtime_error("Invalid quest: "+id);
        const auto action=completeQuest(config,id);
        if (!variable(action.variable,variables,Json::object()).is_boolean())
            throw std::runtime_error("Quest "+id+" needs a boolean completedVariable");
    }
}

constexpr ModuleActionDescriptor questActions[]={{"quest.complete","Complete quest",questTargets,completeQuest}};
constexpr GameplayModuleDescriptor modules[]={{"questLog",1,questActions,validateQuests}};

bool supportedConfig(const Json& config,const GameplayModuleDescriptor& module) {
    const auto version=config.find("version");
    return version!=config.end() && version->is_number_integer() && *version==module.version;
}

const Json& moduleConfig(const Json& manifest,const GameplayModuleDescriptor& module) {
    const auto& enabled=enabledModules(manifest);
    const auto settings=enabled.find(std::string(module.id));
    if (settings==enabled.end()) throw std::runtime_error("Action requires module: "+std::string(module.id));
    if (!supportedConfig(*settings,module))
        throw std::runtime_error("Unsupported module version: "+std::string(module.id));
    return *settings;
}

std::pair<const GameplayModuleDescriptor*,const ModuleActionDescriptor*> findAction(std::string_view id) {
    for (const auto& module:modules) {
        const auto action=std::ranges::find(module.actions,id,&ModuleActionDescriptor::id);
        if (action!=module.actions.end()) return {&module,&*action};
    }
    return {};
}

}

void validateGameplayModules(const Json& manifest) {
    const auto& enabled=enabledModules(manifest);
    if (enabled.empty()) return;
    const auto variables=variableDefaults(manifest);
    for (const auto& [id,config]:enabled.items()) {
        const auto* module=std::ranges::find(modules,id,&GameplayModuleDescriptor::id);
        if (module==std::end(modules)) throw std::runtime_error("Missing gameplay module: "+id);
        module->validate(moduleConfig(manifest,*module),variables);
    }
}

std::vector<const ModuleActionDescriptor*> moduleActions(const Json& manifest) {
    std::vector<const ModuleActionDescriptor*> result;
    const auto enabled=manifest.find("modules");
    if (enabled==manifest.end() || !enabled->is_object()) return result;
    for (const auto& module:modules) {
        const auto settings=enabled->find(std::string(module.id));
        if (settings==enabled->end() || !supportedConfig(*settings,module)) continue;
        for (const auto& action:module.actions) result.push_back(&action);
    }
    return result;
}

std::vector<std::pair<std::string,std::string>> moduleActionTargets(const Json& manifest,std::string_view id) {
    const auto [module,action]=findAction(id);
    if (!action) return {};
    return action->targets(moduleConfig(manifest,*module));
}

std::optional<InteractionAction> resolveModuleAction(const Json& manifest,std::string_view id,std::string_view target) {
    const auto [module,action]=findAction(id);
    if (!action) return std::nullopt;
    return action->resolve(moduleConfig(manifest,*module),target);
}

}
