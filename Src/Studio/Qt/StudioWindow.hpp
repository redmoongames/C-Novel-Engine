#pragma once

#include "UI/ResponsiveUi.hpp"

#include "World/Map2D.hpp"

#include <QMainWindow>
#include <QPointer>
#include <QProcess>
#include <QTimer>

#include <map>
#include <memory>

class QAction;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QFileSystemModel;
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
class QActionGroup;
template<class T> class QFutureWatcher;

namespace cn { struct ProjectCatalog; }

namespace cn::studio::qt {

class MapCanvas;
class UiEditor;
class GameView;
class ProjectLauncher;
class ProjectCreationPage;
class InspectorPanel;
class HierarchyPanel;
enum class HierarchyCommand;
class AssetEditor;
class AssetFileHistory;
class AssetStorePanel;
class AssetTree;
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
    enum class MapTool { Select, Brush, Erase, Rectangle, Sample, Fill, Hand };
    MapTool visualTool() const;
    void chooseProject();
    void loadProjectList();
    void loadProject(Project project,std::string scene);
    bool leaveProject();
    void unloadProject();
    void closeProject();
    void showProjectCreation();
    void createProject(const fs::path& directory,const std::string& name,const fs::path& folder);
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
    void rebuildSceneMenu();
    void updateSceneFile(const std::string& id,const std::string& path);
    void storeComponentAs(std::string selection);
    void importComponentFile(const fs::path& source);
    void saveComponentFiles(const Json& scene);
    void syncAssetWarnings();
    void saveSceneAssets(Json& scene);
    void openPanel(const std::string& id);
    void revealAsset(const std::string& path);
    void browseAssets(const fs::path& directory);
    void showAssetMenu(const QPoint& point);
    std::optional<QString> askAssetName(const QString& title,const QString& label,const QString& initial);
    void createAssetFolder(const fs::path& directory);
    enum class AssetFileType { Map, Ui };
    void createAssetFile(const fs::path& directory,AssetFileType type);
    void renameAsset(const fs::path& path);
    void deleteAssets(std::vector<fs::path> paths);
    void focusAssets();
    void assetFilesChanged();
    bool openAssetInEditor(const fs::path& file);
    void showAssetInFileBrowser(const fs::path& file);
    void addFurniture(const std::string& asset);
    void addTileset(const std::string& asset);
    void openSelectedMapTools();
    void setupVisualMapEditor();
    void openVisualMapEditor();
    void syncVisualMapEditor();
    void refreshVisualMap();
    void refreshVisualMapTools();
    const Json* selectedTileLayer() const;
    const TileLayer* visualPaintLayer() const;
    bool visualBrushAvailable() const;
    void finishVisualStroke(const std::vector<RoomCell>& cells,Qt::KeyboardModifiers modifiers);
    void visualTileClick(RoomCell cell,Qt::KeyboardModifiers modifiers);
    void paintVisualTiles(std::span<const RoomCell> cells,std::uint32_t gid);
    void fillVisualTiles(RoomCell cell);
    void eraseVisualSelection();
    void setupTilePalette();
    void openTilePalette(bool focus=false);
    void refreshTiles();
    void scanProjectTilesets();
    void refreshTilePalette();
    void chooseAtlas();
    void setTileBrush(std::uint32_t gid);
    std::string addSceneNode(const std::string& type,const std::string& name,Json components=Json::object(),
                             bool underSelection=false);
    void selectFromHierarchy(const std::vector<std::string>& ids);
    void showSelectedSceneView(bool resetUiSelection=true);
    void addMapRoot();
    void addTileMap(std::string target);
    void addVisualNovel();
    void populateHierarchyAddMenu(QMenu& menu,const std::string& id,const QString& element={});
    void addRoomRoot(const std::string& suppliedKit={});
    void refreshRoomPanel();
    void changeRoom(const std::function<void(Json&)>& edit);
    void roomSetting(const std::string& key,const Json& value);
    void renameSceneObject(const std::string& id,const QString& name);
    void editHierarchy(HierarchyCommand command,const std::vector<std::string>& ids,const std::string& parent);
    bool hasObjectClipboard() const;
    void selectInterfaceLayout(bool createInterface,const std::string& novelMode={});
    void refreshMap();
    void previewInspectorColor(const std::vector<std::string>& ids,const std::string& field,const QColor& color);
    void selectObject(const std::string& id);
    void toggleObjectSelection(const std::string& id);
    void refreshInspector();
    bool assetsHaveFocus() const;
    void refreshHistoryActions();
    void editHistory(bool redo);
    void saveCurrent();
    bool sceneNeedsSave(const Document& document) const;
    void saveDocument(Document& document);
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
    std::unique_ptr<AssetFileHistory> assetHistory_;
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
    QPointer<MapCanvas> colorPreviewCanvas_;
    Workspace* workspace_;
    GameView* gameView_;
    QStackedWidget* screens_;
    ProjectLauncher* launcher_=nullptr;
    ProjectCreationPage* projectCreation_;
    QFutureWatcher<ProjectCatalog>* projectList_=nullptr;
    QToolBar* sceneToolbar_=nullptr;
    QFileSystemModel* assetsModel_;
    AssetTree* assets_;
    QPushButton* assetsHome_;
    QPushButton* addHierarchy_;
    AssetStorePanel* assetStore_;
    QPlainTextEdit* console_;
    InspectorPanel* inspector_;
    QStackedWidget* inspectorDock_;
    QComboBox *tileLayer_, *tileset_;
    QLineEdit* tileSearch_;
    QLabel* tilePaletteStatus_;
    QListView* tileList_;
    TileAtlasModel* tileModel_;
    QWidget* tilePanel_;
    QFormLayout* tileForm_;
    struct PaletteAtlas { TileAtlas atlas; QString title,search; };
    std::vector<PaletteAtlas> projectAtlases_,paletteAtlases_;
    QString paletteAtlasPath_,brushAtlasPath_;
    std::uint32_t tileBrush_=1;
    Json smartTileBrush_;
    std::uint32_t brushTileIndex_=0,brushFlags_=0;
    RoomPanel* roomPanel_;
    static constexpr auto visualMapTab="visual-map";
    QWidget* visualEditor_=nullptr;
    bool visualMapActive_=false;
    MapCanvas* visualCanvas_;
    QLabel* visualMapInfo_;
    QLabel* visualMapWarning_;
    QActionGroup* visualTools_;
    std::string visualSelectionLayer_;
    std::string visualSceneId_, visualMapId_;
    std::optional<RoomCell> roomWall_;
    std::string roomZone_;
    bool roomPlace_=false;
    QSpinBox* tileGid_;
    QTimer layoutSave_, draftSave_, agentPoll_;
    Json lastAgentState_;
    std::set<std::string> reportedMissingFiles_;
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
