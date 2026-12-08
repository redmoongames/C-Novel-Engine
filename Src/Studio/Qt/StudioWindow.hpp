#pragma once

#include "UI/ResponsiveUi.hpp"

#include "World/Map2D.hpp"

#include <QMainWindow>
#include <QProcess>
#include <QTimer>

#include <map>
#include <memory>

class QAction;
class QComboBox;
class QDockWidget;
class QFormLayout;
class QLabel;
class QLineEdit;
class QFileSystemModel;
class QTreeView;
class QPlainTextEdit;
class QMenu;
class QListView;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolBar;
class QTabWidget;
class QTemporaryDir;
class QVBoxLayout;
template<class T> class QFutureWatcher;

namespace cn { struct ProjectCatalog; }

namespace cn::studio::qt {

class MapCanvas;
class UiEditor;
class GameView;
class ProjectLauncher;
class InspectorPanel;
class HierarchyPanel;
enum class HierarchyCommand;
class AssetEditor;
class AssetStorePanel;
class Workspace;
class TileAtlasModel;
class RoomPanel;

class StudioWindow final : public QMainWindow {
public:
    StudioWindow();
    ~StudioWindow() override;
    void openProject(const fs::path& path, std::string scene = {});

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    enum class MapTool { Select, Brush, Erase, Rectangle, Sample };
    void chooseProject();
    void loadProjectList();
    bool leaveProject();
    void closeProject();
    void createProject();
    void recentProjects();
    void editSettings();
    void buildProject();
    void writeDraft();
    void clearDraft(const std::string& id);
    void pollAgent();
    Json agentState(bool running=true) const;
    Json agentRequest(const Json& request, const std::string& token);
    void resetWorkspace();
    void openScene(const std::string& id);
    void openAsset(const std::string& id);
    void loadAssetTab(const std::string& tab);
    void createUiAsset();
    void createLuaScript(const std::string& target={});
    void saveObjectPrefab(const std::string& target);
    void addObjectPrefab(const std::string& asset);
    void refreshUiEditors();
    UiSources uiSourceOverrides() const;
    struct SceneTab;
    void loadSceneTab(const std::string& id);
    void bindMapCanvas(const std::string& id, MapCanvas* canvas);
    void refreshSceneUi(SceneTab& entry);
    AssetEditor* editingAsset() const;
    std::vector<std::string> tabsClosingWithUiAssets(const std::vector<std::string>& tabs) const;
    void activateTab(const std::string& tab);
    void closeTabs(const std::vector<std::string>& tabs);
    bool confirmClose(const std::vector<std::string>& tabs);
    std::vector<std::string> sceneTabs() const;
    std::vector<std::string> documentTabs() const;
    void saveWorkspace();
    void syncHierarchy();
    void syncUiDocks();
    void selectUiElement(const std::string& id,const QString& path);
    UiEditor* canvasEditor(const std::string& id) const;
    void syncSceneMenu();
    void openPanel(const std::string& id);
    void revealAsset(const std::string& path);
    void browseAssets(const fs::path& directory);
    void showAssetMenu(const QPoint& point);
    bool openAssetInEditor(const fs::path& file);
    void showAssetInFileBrowser(const fs::path& file);
    void addFurniture(const std::string& asset);
    void addTileset(const std::string& asset);
    void openSelectedMapTools();
    void setupVisualMapEditor();
    void openVisualMapEditor();
    void refreshVisualMap();
    void refreshVisualMapTools();
    void openTilePalette();
    void refreshTiles();
    void chooseAtlas();
    std::string addSceneNode(const std::string& type,const std::string& name,Json components=Json::object());
    void selectFromHierarchy(const std::vector<std::string>& ids);
    void showSelectedSceneView();
    void addMapRoot();
    void addRoomRoot(const std::string& suppliedKit={});
    void refreshRoomPanel();
    void changeRoom(const std::function<void(Json&)>& edit);
    void roomSetting(const std::string& key,const Json& value);
    void renameSceneObject(const std::string& id,const QString& name);
    void editHierarchy(HierarchyCommand command,const std::vector<std::string>& ids,const std::string& parent);
    bool hasObjectClipboard() const;
    void showMapScenes(QPushButton* anchor);
    void selectInterfaceLayout(bool createInterface,const std::string& novelMode={});
    void refreshMap();
    void selectObject(const std::string& id);
    void toggleObjectSelection(const std::string& id);
    void refreshInspector();
    void editHistory(bool redo);
    void saveCurrent();
    void saveScene();
    void saveAll();
    void closeFocusedTab();
    void launchPreview(const std::string& scene,const std::string& novel={},bool editing=false);
    void playScene(const std::string& novel={});
    void playNovel();
    void setupPreviewControls();
    void refreshPreviewControls();
    void setPreviewPaused(bool paused);
    void stopPreview();
    void clearPreview();
    void readCombatPreview();

    template<class Action>
    void run(Action action) {
        try { action(); }
        catch (const std::exception& error) { reportError(error.what()); }
    }
    void reportError(const char* detail);

    std::optional<Project> project_;
    struct SceneTab {
        Document document;
        MapCanvas* canvas;
        QStackedWidget* page;
        QTabWidget* uiPage=nullptr;
        std::vector<std::string> uiAssets;
        std::map<std::string,std::string,std::less<>> canvasAssets;
    };
    std::map<std::string,SceneTab> documents_;
    std::map<std::string,AssetEditor*> assetEditors_;
    AssetEditor* activeAsset_=nullptr;
    Document* document_=nullptr;
    std::string sceneId_;
    MapCanvas* canvas_=nullptr;
    Workspace* workspace_;
    GameView* gameView_;
    QStackedWidget* screens_;
    ProjectLauncher* launcher_=nullptr;
    QFutureWatcher<ProjectCatalog>* projectList_=nullptr;
    QToolBar* sceneToolbar_=nullptr;
    QFileSystemModel* assetsModel_;
    QTreeView* assets_;
    QPushButton* assetsHome_;
    QPushButton* addUiElement_;
    AssetStorePanel* assetStore_;
    QPlainTextEdit* console_;
    InspectorPanel* inspector_;
    QStackedWidget* inspectorDock_;
    QComboBox *tileLayer_, *tileset_;
    QListView* tileList_;
    TileAtlasModel* tileModel_;
    QWidget* tilePanel_;
    QFormLayout* tileForm_;
    RoomPanel* roomPanel_;
    QVBoxLayout *roomPanelHome_, *tilePanelHome_, *visualControls_;
    QPushButton *visualRoomLink_, *visualTileLink_;
    QDockWidget* visualDock_=nullptr;
    MapCanvas* visualCanvas_;
    QLabel* visualMapInfo_;
    QListView* visualLayers_;
    QComboBox* visualTool_;
    std::string visualSceneId_, visualMapId_;
    std::optional<RoomCell> roomWall_;
    std::string roomZone_;
    bool roomPlace_=false;
    QSpinBox* tileGid_;
    QTimer layoutSave_, draftSave_, agentPoll_;
    Json lastAgentState_;
    QMenu* recent_;
    QProcess builder_;
    HierarchyPanel* rpgHierarchy_;
    QMenu* scenes_;
    QAction *save_, *undo_, *redo_, *play_, *stop_, *pause_, *playProject_, *closeTab_, *saveAll_;
    QProcess player_;
    std::unique_ptr<QTemporaryDir> preview_;
    QTimer previewStopTimer_, combatPreviewTimer_;
    QAction* combatGuides_=nullptr;
    fs::path previewStatePath_;
    fs::file_time_type previewStateStamp_{};
    std::string previewCombatScene_;
    Json previewCombat_;

    std::string previewReturnTab_;
    bool previewPaused_=false;
    bool previewStopping_=false;
};

}
