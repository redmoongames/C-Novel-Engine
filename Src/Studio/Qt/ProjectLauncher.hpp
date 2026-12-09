#pragma once

#include "Core/ProjectCatalog.hpp"

#include <QWidget>

class QBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QStackedWidget;
class QVBoxLayout;

namespace cn::studio::qt {

class ProjectLauncher final : public QWidget {
public:
    explicit ProjectLauncher(QWidget* parent=nullptr,bool firstLaunch=false);

    void setCatalog(ProjectCatalog catalog);
    void focusSearch();
    std::function<void(const fs::path&)> onOpen;
    std::function<void()> onBrowse, onCreate, onRevealDirectory, onOpenVisualNovelTutorial;
    std::function<void(const QString&)> onLanguageSelected;
    std::function<void()> onFirstLaunchFinished;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void addWelcome(QVBoxLayout* layout,QWidget* content,QLabel* version);
    fs::path selection() const;
    void populate(const fs::path& selected={});

    ProjectCatalog catalog_;
    QLineEdit* search_;
    QTreeWidget* projects_;
    QBoxLayout* columns_=nullptr;
    QStackedWidget* projectPanel_;
    QLabel *emptyTitle_, *emptyDetail_;
    bool catalogReady_=false;
    QPushButton* open_;
};

}
