#include "Core/QuestBook.hpp"

#include "Core/Gameplay.hpp"

#include <algorithm>

namespace cn {
namespace {

int questCount(const Json& value,int minimum=1,int maximum=100000) {
    if (!value.is_number_integer() || value<minimum || value>maximum) throw std::runtime_error("Invalid quest count");
    return value.get<int>();
}

}

QuestCatalog readQuestCatalog(const Json& manifest,const ContainerCatalog& items) {
    QuestCatalog catalog;
    const auto quests=manifest.value("quests",Json::object());
    if (!quests.is_object()) throw std::runtime_error("quests must be an object");
    const auto vars=variableDefaults(manifest);
    for (const auto& [id,data]:quests.items()) {
        if (id.empty() || !data.is_object()) throw std::runtime_error("Invalid quest: "+id);
        auto& quest=catalog[id];
        quest.title=data.value("title",id);
        quest.completedVariable=data.value("completedVariable",std::string{});
        if (!quest.completedVariable.empty() && (!vars.contains(quest.completedVariable) ||
            !vars.at(quest.completedVariable).is_boolean())) throw std::runtime_error("Quest completion requires a boolean: "+id);
        quest.prerequisites=data.value("prerequisites",std::vector<std::string>{});
        const auto& stages=data.at("stages");
        if (!stages.is_array() || stages.empty()) throw std::runtime_error("Quest needs stages: "+id);
        std::set<std::string,std::less<>> stageIds,objectives;
        for (const auto& entry:stages) {
            QuestStage stage{entry.at("id"),entry.value("title",std::string{}),{}};
            const auto& goals=entry.at("objectives");
            if (stage.id.empty() || !stageIds.insert(stage.id).second || !goals.is_array() || goals.empty())
                throw std::runtime_error("Invalid quest stage: "+id);
            for (const auto& goal:goals) {
                QuestObjective objective{goal.at("id"),goal.value("title",std::string{}),goal.at("event"),
                    questCount(goal.value("count",Json(1)))};
                if (objective.id.empty() || objective.event.empty() || !objectives.insert(objective.id).second)
                    throw std::runtime_error("Invalid quest objective: "+id);
                stage.objectives.push_back(std::move(objective));
            }
            quest.stages.push_back(std::move(stage));
        }
        const auto reward=data.value("reward",Json::object());
        const auto stacks=reward.value("items",Json::object());
        if (!stacks.is_object()) throw std::runtime_error("Quest reward items must be an object");
        quest.rewardContainer=reward.value("container",std::string{});
        if (!stacks.empty() && !items.containers.contains(quest.rewardContainer))
            throw std::runtime_error("Quest reward needs an inventory container: "+id);
        for (const auto& [item,count]:stacks.items()) {
            if (!items.items.contains(item)) throw std::runtime_error("Unknown quest reward item: "+item);
            quest.rewardItems.emplace(item,questCount(count));
        }
    }
    std::set<std::string,std::less<>> checked,visiting;
    const auto check=[&](auto& self,const std::string& id)->void {
        if (checked.contains(id)) return;
        if (!visiting.insert(id).second) throw std::runtime_error("Quest prerequisites form a cycle at "+id);
        const auto quest=catalog.find(id);
        if (quest==catalog.end()) throw std::runtime_error("Unknown prerequisite quest: "+id);
        for (const auto& prerequisite:quest->second.prerequisites) self(self,prerequisite);
        visiting.erase(id);
        checked.insert(id);
    };
    for (const auto& [id,quest]:catalog) check(check,id);
    return catalog;
}

bool QuestBook::unlocked(const QuestDefinition& definition) const {
    return std::ranges::all_of(definition.prerequisites,[&](const auto& id) {
        const auto found=progress_.find(id);
        return found!=progress_.end() && found->second.done;
    });
}

bool QuestBook::ready(const Quest& quest,const QuestDefinition& definition) const {
    return std::ranges::all_of(definition.stages.at(quest.stage).objectives,[&](const auto& objective) {
        const auto count=quest.counts.find(objective.id);
        return count!=quest.counts.end() && count->second>=objective.count;
    });
}

bool QuestBook::complete(std::string_view id,Quest& quest,const QuestDefinition& definition,
                         ItemContainers& inventory,Json& game,Events& events) {
    if (quest.done || !ready(quest,definition)) return false;
    if (quest.stage+1<definition.stages.size()) {
        ++quest.stage;
        events.emplace_back("quest.stage_changed",Json{{"quest",id},{"stage",definition.stages[quest.stage].id}});
        return true;
    }
    if (!definition.rewardItems.empty()) {
        auto rewarded=inventory;
        for (const auto& [item,count]:definition.rewardItems)
            if (!rewarded.add(definition.rewardContainer,item,count)) return false;
        inventory=std::move(rewarded);
    }
    if (!definition.completedVariable.empty()) game.at(definition.completedVariable)=true;
    quest.done=true;
    events.emplace_back("quest.completed",Json{{"quest",id},{"stage",definition.stages[quest.stage].id}});
    return true;
}

bool QuestBook::signal(std::string_view event,int amount,ItemContainers& inventory,Json& game,Events& events) {
    if (amount<1 || amount>100000 || event.empty()) return false;
    bool changed=false;
    std::vector<std::string_view> active;
    for (const auto& [id,definition]:*catalog_) if (unlocked(definition)) active.push_back(id);
    for (const auto id:active) {
        const auto& definition=catalog_->find(id)->second;
        const auto found=progress_.find(id);
        if (found!=progress_.end() && found->second.done) continue;
        const auto stage=found==progress_.end()?0:found->second.stage;
        const auto& objectives=definition.stages[stage].objectives;
        if (std::ranges::none_of(objectives,[&](const auto& goal){return goal.event==event;})) continue;
        auto& quest=progress_[std::string(id)];
        for (const auto& objective:objectives) {
            if (objective.event!=event) continue;
            auto& count=quest.counts[objective.id];
            const auto updated=std::min(objective.count,count+amount);
            changed|=updated!=count;
            count=updated;
        }
        changed=complete(id,quest,definition,inventory,game,events) || changed;
    }
    return changed;
}

bool QuestBook::claim(std::string_view id,ItemContainers& inventory,Json& game,Events& events) {
    const auto quest=progress_.find(id);
    const auto definition=catalog_->find(id);
    return quest!=progress_.end() && definition!=catalog_->end() &&
        complete(id,quest->second,definition->second,inventory,game,events);
}

Json QuestBook::status(std::string_view id) const {
    const auto definition=catalog_->find(id);
    if (definition==catalog_->end()) return nullptr;
    const auto found=progress_.find(id);
    const auto& data=definition->second;
    const Quest empty;
    const auto& quest=found==progress_.end()?empty:found->second;
    const auto& stage=data.stages.at(quest.stage);
    auto objectives=Json::array();
    for (const auto& goal:stage.objectives) {
        const auto count=quest.counts.find(goal.id);
        objectives.push_back({{"id",goal.id},{"title",goal.title.empty()?goal.id:goal.title},
                              {"count",count==quest.counts.end()?0:count->second},{"target",goal.count}});
    }
    return {{"id",id},{"title",data.title},{"stage",stage.id},{"stageTitle",stage.title},
            {"unlocked",unlocked(data)},{"completed",quest.done},{"ready",!quest.done && ready(quest,data)},{"objectives",objectives}};
}

Json QuestBook::save() const {
    auto quests=Json::object();
    for (const auto& [id,quest]:progress_) quests[id]={{"stage",catalog_->at(id).stages.at(quest.stage).id},
        {"counts",quest.counts},{"completed",quest.done}};
    return {{"version",1},{"quests",quests}};
}

QuestBook QuestBook::restore(const QuestCatalog& catalog,const Json& state) {
    if (!state.at("version").is_number_integer() || state.at("version")!=1 || !state.at("quests").is_object())
        throw std::runtime_error("Unsupported saved quests");
    QuestBook book(catalog);
    for (const auto& [id,saved]:state.at("quests").items()) {
        const auto& definition=catalog.at(id);
        const auto stage=std::ranges::find(definition.stages,saved.at("stage").get<std::string>(),&QuestStage::id);
        if (stage==definition.stages.end() || !saved.at("counts").is_object())
            throw std::runtime_error("Invalid saved quest: "+id);
        Quest quest{std::size_t(stage-definition.stages.begin()),{},saved.at("completed").get<bool>()};
        for (const auto& [goal,count]:saved.at("counts").items()) {
            const QuestObjective* definitionGoal=nullptr;
            for (auto current=definition.stages.begin();current<=stage;++current) {
                const auto found=std::ranges::find(current->objectives,goal,&QuestObjective::id);
                if (found!=current->objectives.end()) { definitionGoal=&*found; break; }
            }
            if (!definitionGoal) throw std::runtime_error("Unknown saved quest objective: "+goal);
            quest.counts.emplace(goal,questCount(count,0,definitionGoal->count));
        }
        if (quest.done && (std::next(stage)!=definition.stages.end() || !book.ready(quest,definition)))
            throw std::runtime_error("Saved completion does not match quest: "+id);
        book.progress_.emplace(id,std::move(quest));
    }
    for (const auto& [id,quest]:book.progress_)
        if (!book.unlocked(catalog.at(id))) throw std::runtime_error("Saved quest prerequisites are missing: "+id);
    return book;
}

}
