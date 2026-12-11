#pragma once

#include "Studio/HierarchyEditing.hpp"
#include "Studio/PlaytestSnapshot.hpp"
#include "Studio/ProjectEditSession.hpp"
#include "UI/ResponsiveUi.hpp"
#include "Core/Prefab.hpp"
#include "Studio/Qt/AssetFileHistory.hpp"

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
class QLockFile;
class QPlainTextEdit;
class QTextBrowser;
class QMenu;
class QListView;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QSettings;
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
class FrameProfiler;
class ProjectLauncher;
class ProjectCreationPage;
class InspectorPanel;
class HierarchyPanel;
enum class HierarchyCommand;
class AssetEditor;
class AssetStorePanel;
class BuildPanel;
class AssetTree;
class Workspace;
class TileAtlasModel;
class RoomPanel;
enum class ProjectTemplate;

class StudioWindow final : public QMainWindow {
public:
    explicit StudioWindow(fs::path projectsRoot={});
    ~StudioWindow() override;
    void openProject(const fs::path& path, std::string scene = {});
    void configureQuickStart(bool firstLaunch,QSettings& settings);

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    enum class MapTool { Select, Brush, Erase, Rectangle, Sample, Fill, Hand };
    enum class ObjectTool { Off, Brush, Row, Rectangle, Grid, Zone };
    MapTool visualTool() const;
    void chooseProject();
    void editProjectStartup();
    void editProjectAppearance();
    void editProjectAudio();
    void editProjectSteam();
    void editProjectAchievements();
    void saveProjectSettings(const fs::path& path,const Json& original,Json data);
    void loadProjectList();
    void loadProject(Project project,std::string scene);
    bool leaveProject();
    bool canLeaveProject();
    void unloadProject();
    void closeProject();
    void showProjectCreation(ProjectTemplate source);
    void createProject(const fs::path& directory,const std::string& name,const fs::path& folder,ProjectTemplate source);
    fs::path projectsDirectory() const;
    void recentProjects();
    void editSettings();
    void writeDraft();
    void clearDraft(const std::string& id);
    void pollAgent();
    void closeAgentSession();
    Json agentState(bool running=true) const;
    Json agentRequest(const Json& request, const std::string& token);
    Json agentSceneRequest(const Json& request,const std::string& scene,const std::string& id,const std::string& value);
    Json agentProjectRequest(const std::string& action,const Json& request);
    std::unique_ptr<QLockFile> lockSave() const;
    void resetWorkspace();
    void openScene(const std::string& id);
    void openAsset(const std::string& id);
    void loadAssetTab(const std::string& tab);
    void createUiAsset();
    void importUiAsset(bool reimport=false);
    Json importUiPackage(const Json& options,bool plan,const std::string& confirmation,
                         const std::string& scene={},const std::string& revision={});
    std::string sceneRevision(const Document& document) const;
    void checkUiImportUndo(const AssetFileHistory::StagedFolder& folder,const std::string& scene,
                           const Json& updated,bool saved) const;
    void closeUiImportTabs(const fs::path& folder);
    void createNovelAsset();
    void createLuaScript(const std::string& target={});
    void saveObjectPrefab(const std::string& target);
    void addObjectPrefab(const std::string& asset);
    void refreshUiEditors();
    void sendPreviewStyles();
    UiSources uiSourceOverrides() const;
    struct SceneTab;
    Document readSceneDocument(const std::string& id,bool reportRecovery=false);
    void loadSceneTab(const std::string& id);
    void addSceneTab(const std::string& id,Document document);
    void bindMapCanvas(const std::string& id, MapCanvas* canvas);
    void paintRoomPlan(MapCanvas* canvas,const std::vector<RoomCell>& cells,Qt::KeyboardModifiers modifiers,
                       bool eraseSelection=false);
    void refreshSceneUi(SceneTab& entry,bool refreshPreview=false);
    UiState novelCanvasPreview(const Json& scene,const Json& novel) const;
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
    void saveComponentFiles(const Json& scene,const JsonWriter& write);
    void syncAssetWarnings();
    void saveSceneAssets(Json& scene,const JsonWriter& write=writeJson,const Json* savedScene=nullptr);
    void openPanel(const std::string& id);
    void revealAsset(const std::string& path);
    void browseAssets(const fs::path& directory);
    void showAssetMenu(const QPoint& point);
    std::optional<QString> askAssetName(const QString& title,const QString& label,const QString& initial);
    void createAssetFolder(const fs::path& directory);
    enum class AssetFileType { Map, Ui, Item };
    void createAssetFile(const fs::path& directory,AssetFileType type);
    void renameAsset(const fs::path& path);
    void deleteAssets(std::vector<fs::path> paths);
    void focusAssets();
    void assetFilesChanged();
    bool openAssetInEditor(const fs::path& file);
    void editItemAsset(const fs::path& file);
    void showAssetInFileBrowser(const fs::path& file);
    void addFurniture(const std::string& asset);
    void addTileset(const std::string& asset);
    void openSelectedMapTools();
    void setupVisualMapEditor();
    void openVisualMapEditor();
    void syncVisualMapEditor();
    void refreshVisualMap();
    void refreshVisualMapTools();
    bool visualRoomEditing() const;
    const Json* selectedTileLayer() const;
    const TileLayer* visualPaintLayer() const;
    bool visualBrushAvailable() const;
    void finishVisualStroke(const std::vector<RoomCell>& cells,Qt::KeyboardModifiers modifiers);
    void visualTileClick(RoomCell cell,Qt::KeyboardModifiers modifiers);
    void editVisualMapReference();
    void refreshVisualMapReference();
    void finishVisualObjectStroke(const std::vector<RoomCell>& cells);
    void copyVisualObjectZone();
    void pasteVisualObjectZone();
    fs::path mapReferencePath(const std::string& scene) const;
    bool saveMapReferences(const std::string& scene,Json& serialized,const Document& document,const JsonWriter& write) const;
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
    void addTopDownMechanic();
    void addCanvas();
    void addTileMap(std::string target);
    void addVisualNovel(const NovelScreenPrefab& screen={},bool fromPackage=false);
    void useNovelMenuPrefab(const fs::path& file);
    void createNovelFromPackage();
    void populateHierarchyAddMenu(QMenu& menu,const std::string& id,const QString& element={});
    bool canInitializeRoomPlan() const;
    void addRoomRoot(const std::string& suppliedKit={},bool inVisualEditor=false);
    void refreshRoomPanel();
    void changeRoom(const std::function<void(Json&)>& edit);
    void roomSetting(const std::string& key,const Json& value,const std::string& zone,
                     bool replaceTiles=false);
    bool addRoomZone();
    void paintRoomMaterial(RoomCell point);
    void renameSceneObject(const std::string& id,const QString& name);
    void editHierarchy(HierarchyCommand command,const std::vector<std::string>& ids,const std::string& parent);
    Json deleteObjects(const std::vector<std::string>& ids,const std::string* agentConfirmation=nullptr,
                       const std::string& scene={});
    bool editMapFile(const std::string& target,const std::string& path);
    Json applySceneObjectEdit(const std::function<SceneObjectEdit(const ReadScene&,const ReadReferenceIndex&)>& planEdit,
                              bool mapFileEdit,const std::string* agentConfirmation=nullptr,const std::string& scene={});
    bool hasObjectClipboard() const;
    void selectNovelLayout(const std::string& novelMode={});
    bool reloadSceneView(SceneTab& entry,bool refreshPreview);
    void refreshMap(bool refreshPreview=false);
    void refreshLinkedScenes(const std::vector<std::string>& ids,const std::string& origin);
    void previewInspectorColor(const std::vector<std::string>& ids,const std::string& field,const QColor& color);
    void selectObject(const std::string& id);
    void toggleObjectSelection(const std::string& id);
    void refreshInspector();
    bool refreshSceneTabTitle(const std::string& id);
    bool assetsHaveFocus() const;
    void refreshHistoryActions();
    void editHistory(bool redo);
    void editSceneHistory(bool redo,const std::string& id={});
    void trackLinkedHistory(const Document::HistoryGroup& group);
    std::set<std::string,std::less<>> scenesToSave(std::set<std::string,std::less<>> scenes) const;
    void saveLinkedScenes(const std::string& id);
    void saveProjectDocuments(std::set<std::string,std::less<>> scenes,const std::vector<std::string>& assetTabs);
    void finishPendingProjectSave();
    void saveCurrent();
    bool sceneNeedsSave(const Document& document) const;
    void saveScene();
    void saveAll();
    void closeFocusedTab();
    void launchPreview(const std::string& scene,const std::string& novel={},bool editing=false,
                       const std::string& novelEntry={},const std::string& detachedNovel={},
                       int novelLine=0,AssetEditor* frameEditor=nullptr,const fs::path& novelRoute={});
    void playScene(const std::string& novel={});
    void playNovel(bool chooseEntry=false,AssetEditor* editor=nullptr,int novelLine=0,bool still=false);
    void editNovelDelivery(AssetEditor& editor,int line);
    void saveNovelSettings(Json manifest);
    void setupPreviewControls();
    void refreshPreviewControls();
    void setPreviewPaused(bool paused);
    void stopPreview();
    void clearPreview();
    void readCombatPreview();
    Project capturePlaytest(const fs::path& destination,const std::optional<DetachedNovelPreview>& detached={});
    static std::string playtestRevision(const Project& snapshot,const Json& preparation);
    struct PreviewValidationError : std::runtime_error {
        PreviewValidationError(std::string message,Json diagnostics)
            : std::runtime_error(std::move(message)),issues(std::move(diagnostics)) {}
        Json issues;
    };

    template<class Action>
    void run(Action action) {
        try { action(); }
        catch (const std::exception& error) { reportError(error.what()); }
    }
    void reportError(const char* detail);

    std::optional<Project> project_;
    std::unique_ptr<AssetFileHistory> assetHistory_;
    struct SceneTab {
        Document& document;
        MapCanvas* canvas;
        QStackedWidget* page;
        QTabWidget* uiPage=nullptr;
        std::vector<std::string> uiAssets;
        std::map<std::string,std::string,std::less<>> canvasAssets;
    };
    ProjectEditSession editSession_;
    std::map<std::string,SceneTab> documents_;
    struct PendingProjectSave {
        struct Revision {
            std::string disk;
            Json snapshot;
        };
        std::map<std::string,Revision,std::less<>> scenes;
        std::map<std::string,std::string,std::less<>> assetRevisions;
        std::vector<std::pair<Document::HistoryGroup,bool>> groups;
    };
    std::optional<PendingProjectSave> pendingProjectSave_;
    std::set<Document::HistoryGroup> unsavedSceneGroups_;
    std::map<Document::HistoryGroup,AssetFileHistory::StagedFolder> uiImportHistory_;
    std::map<std::string,AssetEditor*> assetEditors_;
    AssetEditor* activeAsset_=nullptr;
    Document* document_=nullptr;
    std::string sceneId_;
    MapCanvas* canvas_=nullptr;
    QPointer<MapCanvas> colorPreviewCanvas_;
    Workspace* workspace_;
    GameView* gameView_;
    FrameProfiler* frameProfiler_=nullptr;
    QStackedWidget* screens_;
    ProjectLauncher* launcher_=nullptr;
    fs::path projectsDirectory_;
    ProjectCreationPage* projectCreation_;
    QFutureWatcher<ProjectCatalog>* projectList_=nullptr;
    QToolBar* sceneToolbar_=nullptr;
    QFileSystemModel* assetsModel_;
    AssetTree* assets_;
    QPushButton* assetsHome_;
    QPushButton* addHierarchy_;
    AssetStorePanel* assetStore_;
    BuildPanel* buildPanel_;
    QPlainTextEdit* console_;
    QTextBrowser* novelInspector_=nullptr;
    QString novelInspectorHtml_;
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
    RoomPanel* visualRoomPanel_;
    QScrollArea* visualRoomTools_;
    static constexpr auto visualMapTab="visual-map";
    QWidget* visualEditor_=nullptr;
    bool visualMapActive_=false;
    MapCanvas* visualCanvas_;
    QLabel* visualMapInfo_;
    QLabel* visualMapWarning_;
    QActionGroup* visualTools_;
    QToolBar* visualToolbar_;
    QPushButton *visualPlanButton_, *visualPaintButton_;
    QComboBox* visualObjectTool_;
    QPushButton* visualObjectBrush_;
    ObjectTool objectTool_=ObjectTool::Off;
    Json objectBrush_=nullptr,objectZone_=nullptr;
    std::string objectBrushScene_,objectZoneScene_;
    bool visualPlanning_=false;
    std::string visualSelectionLayer_;
    std::string visualSceneId_, visualMapId_;
    std::optional<RoomCell> roomWall_;
    std::string roomZone_;
    bool roomPlace_=false;
    QSpinBox* tileGid_;
    QTimer layoutSave_, draftSave_, agentPoll_;
    std::unique_ptr<QLockFile> projectSessionLock_;
    std::string agentSession_;
    qint64 agentHeartbeat_=0;
    Json lastAgentState_;
    std::set<std::string> reportedMissingFiles_;
    QMenu* recent_;
    HierarchyPanel* rpgHierarchy_;
    QMenu* scenes_;
    QAction *save_, *undo_, *redo_, *play_, *stop_, *pause_, *playProject_, *closeTab_, *saveAll_;
    QProcess player_;
    Json agentPreview_=nullptr;
    std::unique_ptr<QTemporaryDir> preview_;
    QTimer previewStopTimer_, combatPreviewTimer_;
    QTimer previewStyleTimer_;
    std::uint64_t previewStyleRevision_=0;
    std::uint64_t previewStyleReported_=0;
    QAction* combatGuides_=nullptr;
    QAction* mapGeometry_=nullptr;
    QAction* projectAudio_=nullptr;
    QAction* projectStartup_=nullptr;
    QAction* projectAppearance_=nullptr;
    fs::path previewStatePath_;
    fs::file_time_type previewStateStamp_{};
    std::string previewCombatScene_;
    Json previewCombat_;

    std::string previewReturnTab_;
    bool previewPaused_=false;
    bool previewStopping_=false;
};

}
