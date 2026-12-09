#pragma once

#include "Studio/AssetStore.hpp"
#include <QWidget>

class QLabel;
class QCheckBox;
class QListWidget;
class QPushButton;
class QShowEvent;

namespace cn::studio::qt {

class AssetStorePanel final : public QWidget {
public:
    AssetStorePanel(fs::path bundled, fs::path local, QWidget* parent=nullptr);

    void setProject(const Project* project);
    void showTilesets();
    std::function<void(const std::string&)> revealInProject;
    std::function<void()> onImported;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void refresh();
    void showSelection();
    void importSelected();

    fs::path bundled_, local_;
    AssetCatalog catalog_;
    const Project* project_=nullptr;
    QListWidget* entries_;
    QCheckBox* tilesetsOnly_;
    QLabel *preview_, *title_, *summary_, *details_, *status_;
    QPushButton *import_, *reveal_;
};

}
