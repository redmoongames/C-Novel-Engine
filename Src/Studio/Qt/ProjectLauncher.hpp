#pragma once

#include "Core/ProjectCatalog.hpp"

#include <QWidget>

class QBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QStackedWidget;

namespace cn::studio::qt {

class ProjectLauncher final : public QWidget {
public:
    explicit ProjectLauncher(QWidget* parent=nullptr);

    void setCatalog(ProjectCatalog catalog);
    void focusSearch();
    std::function<void(const fs::path&)> onOpen;
    std::function<void()> onBrowse, onCreate, onRevealDirectory;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    fs::path selection() const;
    void populate(const fs::path& selected={});

    ProjectCatalog catalog_;
    QLineEdit* search_;
    QTreeWidget* projects_;
    QBoxLayout* columns_;
    QStackedWidget* projectPanel_;
    QLabel *emptyTitle_, *emptyDetail_;
    bool catalogReady_=false;
    QPushButton* open_;
};

}
