#pragma once

#include <QCoreApplication>

#include <array>

namespace cn::studio::qt {

enum class ProjectTemplate { Starter, VisualNovel, TopDownRpg, Battle, Barricades };

struct ProjectTemplateInfo {
    ProjectTemplate id;
    const char* resource;
    const char* title;
    const char* description;
    const char* tutorialName;
    const char* tutorialButton;

    QString displayTitle() const { return QCoreApplication::translate("ProjectTemplates",title); }
    QString displayDescription() const { return QCoreApplication::translate("ProjectTemplates",description); }
};

inline constexpr std::array projectTemplates{
    ProjectTemplateInfo{ProjectTemplate::Starter,"Starter","Starter",
                        "Стартовая сцена и базовый интерфейс.",nullptr,nullptr},
    ProjectTemplateInfo{ProjectTemplate::VisualNovel,"VisualNovelTest","Визуальная новелла",
                        "Диалоги, выборы и ветвление истории.","Visual Novel","launcherVisualNovelTutorial"},
    ProjectTemplateInfo{ProjectTemplate::TopDownRpg,"TopDownRPG","Top Down RPG",
                        "Карта, персонажи и короткий квест.","Top Down RPG","launcherTopDownRpgTutorial"},
    ProjectTemplateInfo{ProjectTemplate::Battle,"TurnBasedBattle","Пошаговый бой",
                        "Очередность ходов и действия в бою.","Turn-Based Battle","launcherBattleTutorial"},
    ProjectTemplateInfo{ProjectTemplate::Barricades,"CratesAndBarricades","Ящики и баррикады",
                        "Интерактивные объекты и препятствия на карте.","Crates and Barricades","launcherBarricadesTutorial"},
};

inline const ProjectTemplateInfo& projectTemplate(ProjectTemplate id) {
    return projectTemplates.at(static_cast<std::size_t>(id));
}

}
