#pragma once

#include "Core/ProjectCatalog.hpp"
#include "Studio/Qt/ProjectTemplates.hpp"

#include <QWidget>

class QLabel;
class QComboBox;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QStackedWidget;
class QVBoxLayout;

namespace cn::studio::qt {

class ProjectCreationPage;

class ProjectLauncher final : public QWidget {
public:
    explicit ProjectLauncher(QWidget* parent=nullptr,bool firstLaunch=false);

    void setCatalog(ProjectCatalog catalog);
    void focusSearch();
    void setQuickStart(bool show, bool dismissed);
    void setProjectsDirectory(const fs::path& directory);
    void setLanguage(const QString& language);
    void showProjects();
    void showCreation();
    void leaveCreation();
    bool isCreating() const;
    ProjectCreationPage* creationPage() const { return creation_; }
    std::function<void(const fs::path&)> onOpen;
    std::function<void()> onBrowse, onCreate, onRevealDirectory, onDismissQuickStart, onSettings;
    std::function<void(ProjectTemplate)> onOpenTutorial;
    std::function<void(const QString&)> onLanguageSelected;
    std::function<void()> onFirstLaunchFinished;

private:
    void addWelcome(QVBoxLayout* layout,QWidget* content,QLabel* version);
    void buildNavigation();
    QWidget* buildProjects();
    QWidget* buildLearning(bool quickStart);
    QWidget* buildSettings();
    void selectPage(QWidget* page);
    fs::path selection() const;
    void populate(const fs::path& selected={});

    ProjectCatalog catalog_;
    QLineEdit* search_=nullptr;
    QComboBox* language_=nullptr;
    QTreeWidget* projects_=nullptr;
    QStackedWidget *pages_=nullptr, *projectPanel_=nullptr;
    QWidget *library_=nullptr, *quickStart_=nullptr, *learning_=nullptr, *settings_=nullptr, *returnPage_=nullptr;
    ProjectCreationPage* creation_=nullptr;
    QLabel *emptyTitle_=nullptr, *emptyDetail_=nullptr, *emptyIcon_=nullptr, *projectsDirectory_=nullptr;
    QWidget *projectActions_=nullptr, *emptyActions_=nullptr;
    bool catalogReady_=false;
    QPushButton *open_=nullptr, *quickNav_=nullptr, *projectsNav_=nullptr, *learningNav_=nullptr, *settingsNav_=nullptr;
};

}
