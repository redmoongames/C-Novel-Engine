#pragma once

#include "Core/ItemContainers.hpp"

namespace cn {

struct QuestObjective {
    std::string id,title,event;
    int count;
};

struct QuestStage {
    std::string id,title;
    std::vector<QuestObjective> objectives;
};

struct QuestDefinition {
    std::string title,completedVariable,rewardContainer;
    std::vector<QuestStage> stages;
    std::vector<std::string> prerequisites;
    std::map<std::string,int,std::less<>> rewardItems;
};

using QuestCatalog=std::map<std::string,QuestDefinition,std::less<>>;
QuestCatalog readQuestCatalog(const Json& manifest,const ContainerCatalog& items);

class QuestBook {
public:
    using Events=std::vector<std::pair<std::string,Json>>;
    explicit QuestBook(const QuestCatalog& catalog):catalog_(&catalog) {}

    bool signal(std::string_view event,int amount,ItemContainers& inventory,Json& game,Events& events);
    bool claim(std::string_view quest,ItemContainers& inventory,Json& game,Events& events);
    Json status(std::string_view quest) const;
    Json save() const;
    static QuestBook restore(const QuestCatalog& catalog,const Json& state);

private:
    struct Quest {
        std::size_t stage=0;
        std::map<std::string,int,std::less<>> counts;
        bool done=false;
    };
    bool unlocked(const QuestDefinition& quest) const;
    bool ready(const Quest& quest,const QuestDefinition& definition) const;
    bool complete(std::string_view id,Quest& quest,const QuestDefinition& definition,
                  ItemContainers& inventory,Json& game,Events& events);
    const QuestCatalog* catalog_;
    std::map<std::string,Quest,std::less<>> progress_;
};

}
