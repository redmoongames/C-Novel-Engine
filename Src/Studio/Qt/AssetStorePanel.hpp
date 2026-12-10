#pragma once

#include "Studio/AssetStore.hpp"
#include <QWidget>

class QLabel;
class QCheckBox;
class QListWidget;
class QPushButton;
class QShowEvent;

namespace cn::studio::qt {

#ifdef Q_OS_MACOS
class AssetStoreWebView;
#endif

class AssetStorePanel final : public QWidget {
public:
    AssetStorePanel(fs::path bundled, fs::path local, QWidget* parent=nullptr);

    void setProject(const Project* project);
    void showTilesets();
    std::function<void(const std::string&)> revealInProject;
    std::function<bool(const AssetPackage&)> onInstall;
    std::function<void()> onImported;
    std::function<void()> onCreateNovel;
    std::function<void()> onConfigureSteam;
    std::function<void()> onConfigureAchievements;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void refresh();
    void showSelection();
    void importSelected();
    void createSelectedNovel();
    void configureSelectedSteam();
    void configureSelectedAchievements();
    void openPackageFolder();
    QWidget* nativePanel_;
#ifdef Q_OS_MACOS
    void showWebStore();
    void presentWebStore(const QString& notice={},const QString& messageKey={},const QString& message={});
    void handleWebAction(const QString& action,const QString& key);
    AssetStoreWebView* webStore_=nullptr;
    bool webReady_=false;
    bool webFailed_=false;
    bool webTiles_=false;
#endif

    fs::path bundled_, local_;
    AssetCatalog catalog_;
    const Project* project_=nullptr;
    QListWidget* entries_;
    QCheckBox *tilesetsOnly_, *fontsOnly_;
    QLabel *preview_, *title_, *summary_, *details_, *status_;
    QPushButton *import_, *reveal_, *createNovel_, *configureSteam_, *configureAchievements_;
};

}
