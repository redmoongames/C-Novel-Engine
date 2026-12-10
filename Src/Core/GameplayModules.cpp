#include "Core/GameplayModules.hpp"

#include <algorithm>
#include <limits>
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

std::vector<std::pair<std::string,std::string>> namedTargets(const Json& config,std::string_view field) {
    std::vector<std::pair<std::string,std::string>> targets;
    const auto entries=config.find(field);
    if (entries==config.end() || !entries->is_object()) return targets;
    for (const auto& [id,entry]:entries->items()) {
        if (!entry.is_object()) continue;
        const auto title=entry.find("title");
        targets.emplace_back(id,title!=entry.end() && title->is_string()?title->get<std::string>():id);
    }
    return targets;
}

std::vector<std::pair<std::string,std::string>> questTargets(const Json& config) {
    return namedTargets(config,"quests");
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

std::vector<std::pair<std::string,std::string>> achievementTargets(const Json& config) {
    return namedTargets(config,"entries");
}

InteractionAction unlockAchievement(const Json& config,std::string_view id) {
    const auto& entries=config.at("entries");
    const auto entry=entries.find(id);
    if (id.empty() || entry==entries.end()) throw std::runtime_error("Unknown achievement: "+std::string(id));
    InteractionAction action{};
    action.kind=InteractionAction::Kind::SetVariable;
    action.variable=readVariableRef({{"scope","game"},{"name",entry->at("variable")}});
    action.value=true;
    return action;
}

void validateAchievements(const Json& config,const Json& variables) {
    const auto& entries=config.at("entries");
    if (!entries.is_object()) throw std::runtime_error("Achievement entries must be an object");
    for (const auto& [id,entry]:entries.items()) {
        if (id.empty() || id.find_first_of(" \t\r\n")!=std::string::npos || !entry.is_object() ||
            (entry.contains("title") && !entry.at("title").is_string()))
            throw std::runtime_error("Invalid achievement: "+id);
        const auto action=unlockAchievement(config,id);
        if (!variable(action.variable,variables,Json::object()).is_boolean())
            throw std::runtime_error("Achievement "+id+" needs a boolean game variable");
    }
}

constexpr ModuleActionDescriptor questActions[]={{"quest.complete","Complete quest",questTargets,completeQuest}};
constexpr ModuleActionDescriptor achievementActions[]={{"achievement.unlock","Unlock achievement",achievementTargets,unlockAchievement}};
constexpr GameplayModuleDescriptor achievementModule{"achievements",1,achievementActions,validateAchievements};
constexpr GameplayModuleDescriptor modules[]={{"questLog",1,questActions,validateQuests},achievementModule};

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

std::optional<std::uint32_t> steamAppId(const Json& manifest) {
    const auto steam=manifest.find("steam");
    if (steam==manifest.end()) return std::nullopt;
    if (!steam->is_object()) throw std::runtime_error("Steam settings must be an object");
    const auto& id=steam->at("appId");
    if (!id.is_number_integer() || id<1 || id>std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("Steam App ID must be a positive 32-bit integer");
    return id.get<std::uint32_t>();
}

Json steamAchievementMappings(const Json& manifest) {
    const auto steam=manifest.find("steam");
    if (steam!=manifest.end() && steam->contains("achievements")) return steam->at("achievements");
    auto mappings=Json::object();
    if (!enabledModules(manifest).contains(achievementModule.id)) return mappings;
    const auto& config=moduleConfig(manifest,achievementModule);
    for (const auto& [id,entry]:config.at("entries").items())
        if (entry.contains("steam")) mappings[id]=entry.at("steam");
    return mappings;
}

std::vector<SteamAchievementBinding> steamAchievementBindings(const Json& manifest) {
    const auto mappings=steamAchievementMappings(manifest);
    if (!mappings.is_object()) throw std::runtime_error("Steam achievement mappings must be an object");
    std::vector<SteamAchievementBinding> bindings;
    if (mappings.empty()) return bindings;
    const auto& entries=moduleConfig(manifest,achievementModule).at("entries");
    std::set<std::string> names;
    for (const auto& [id,value]:mappings.items()) {
        const auto entry=entries.find(id);
        if (entry==entries.end()) throw std::runtime_error("Steam mapping refers to an unknown achievement: "+id);
        const auto name=value.get<std::string>();
        if (name.empty() || name.find('\0')!=std::string::npos || !names.insert(name).second)
            throw std::runtime_error("Achievement "+id+" needs a unique Steam API Name");
        bindings.push_back({entry->at("variable"),name});
    }
    return bindings;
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
