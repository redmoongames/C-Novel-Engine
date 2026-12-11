#include "Core/ItemContainers.hpp"
#include "Studio/Qt/GameView.hpp"
#include "Studio/Qt/FrameProfiler.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Core/SceneAsset.hpp"
#include "Core/AssetPackage.hpp"
#include "Studio/Qt/StudioComponentFiles.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/NovelChapter.hpp"
#include "Studio/PlaytestSnapshot.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/ProjectSaveJournal.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/ProjectPreparation.hpp"
#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Core/Prefab.hpp"
#include "Studio/Qt/InspectorPanel.hpp"
#include "Studio/Qt/HierarchyPanel.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/AssetFileHistory.hpp"
#include "Studio/Qt/AssetStorePanel.hpp"
#include "Studio/Qt/AssetTree.hpp"
#include "Studio/Qt/BuildPanel.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/Workspace.hpp"
#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/ProjectCreationPage.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/RoomPanel.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/AssetStore.hpp"

#include <QAction>
#include <QActionGroup>
#include <QLocale>
#include <QCloseEvent>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QFileSystemModel>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QDir>
#include <QUuid>
#include <QFont>
#include <QInputDialog>
#include <QSettings>
#include <QUrl>
#include <QLineEdit>
#include <QLockFile>
#include <QHeaderView>
#include <QImage>
#include <QPixmap>
#include <QRegularExpression>
#include <QTableWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QHBoxLayout>
#include <QPainter>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QTabBar>
#include <QToolButton>
#include <QKeySequence>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QSignalBlocker>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QUrlQuery>
#include <QSaveFile>
#include <QShortcut>
#include <QStatusBar>
#include <QToolBar>
#include <QApplication>
#include <QClipboard>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDesktopServices>
#include <QStackedWidget>

#include <cmath>
#include <stdexcept>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

std::string sceneTab(const std::string& id) { return "scene:"+id; }
std::string sceneOf(std::string_view tab) { return tab.starts_with("scene:")?std::string(tab.substr(6)):std::string{}; }
constexpr auto layoutFile="qt-workspace.json";
constexpr auto objectClipboard="application/x-cnovel-scene-objects";
constexpr auto emptyRpgUi=R"(<rml version="2" role="rpg">
  <head>
  </head>
  <body style="width: 100%; height: 100%; margin: 0;">
  </body>
</rml>
)";
enum class Transport { Stop, Play, Pause };

bool createSceneAsset(const fs::path& path,const QByteArray& bytes,const std::function<void()>& attach) {
    QFile file(pathString(path));
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) {
        if (fs::exists(fs::symlink_status(path))) return false;
        throw std::runtime_error(file.errorString().toStdString());
    }
    try {
        if (file.write(bytes)!=bytes.size() || !file.flush()) throw std::runtime_error(file.errorString().toStdString());
        file.close();
        attach();
    } catch (...) {
        file.close();
        file.remove();
        throw;
    }
    return true;
}

QIcon transportIcon(Transport kind) {
    QIcon result;
    for (const auto& [mode,ink] : {std::pair{QIcon::Normal,QColor("#E2E2E2")},
                                   std::pair{QIcon::Disabled,QColor("#737373")}}) {
        QPixmap pixmap(32,32);
        pixmap.setDevicePixelRatio(2);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        switch (kind) {
        case Transport::Stop:
            painter.drawRoundedRect(QRectF(3,3,10,10),1,1);
            break;
        case Transport::Play:
            painter.drawPolygon(QPolygonF{{4,2},{13.5,8},{4,14}});
            break;
        case Transport::Pause:
            painter.drawRoundedRect(QRectF(4,3,3,10),.7,.7);
            painter.drawRoundedRect(QRectF(9,3,3,10),.7,.7);
            break;
        }
        painter.end();
        result.addPixmap(pixmap,mode);
    }
    return result;
}

fs::path draftPath(const Project& project, const std::string& id) {
    return project.root()/".cnovels"/"QtRecovery"/(QUrl::toPercentEncoding(string(id)).toStdString()+".json");
}

bool tileMapSelected(const Document& document) {
    if (document.selected=="scene" || !document.additionalSelected.empty()) return false;
    const auto* node=findNode(document.data.at("objects"),document.selected);
    if (!node) return false;
    const auto type=sceneObjectType(*node);
    return type=="Map2D" || type=="TileMap2D" || isTileLayerObject(*node);
}

std::optional<Map2D> loadWorld(const Project& project, const Document& document) {
    if (!document.data.value("enabled",true)) return std::nullopt;
    const auto* node=editingMap(document);
    if (!node || document.isEditorHidden(node->at("id").get_ref<const std::string&>())) return std::nullopt;
    const auto scene=variableDefaults(document.data);
    auto map=loadSceneMap2D(project,document.data.at("objects"),*node,{},document.editorHidden,&scene);
    applyPlacementVariables(map,variableDefaults(project.data),scene);
    return map;
}

bool sceneCanvasVisible(const Document& document,const std::string& id) {
    if (!document.data.value("enabled",true) || document.isEditorHidden(id)) return false;
    const auto* node=findNode(document.data.at("objects"),id);
    return node && node->value("enabled",true);
}

const Json* sceneCamera(const Json& nodes) {
    const Json* camera=nullptr;
    for (const auto& node : nodes) {
        if (!node.value("enabled",true) || sceneObjectType(node)=="TopDownMechanic") continue;
        if (hasCameraComponent(node)) camera=&node;
        if (node.contains("children"))
            if (const auto* child=sceneCamera(node.at("children"))) camera=child;
    }
    return camera;
}

const Json* sceneCamera(const Json& nodes,const Json* map) {
    if (map) if (const auto* mechanic=topDownMechanic(nodes,map->at("id").get_ref<const std::string&>())) {
        return mechanicMainCamera(nodes,*mechanic,true);
    }
    if (!map) if (const auto* borrowed=maplessMechanicCamera(nodes,true)) return borrowed;
    if (const auto* camera=sceneCamera(nodes)) return camera;
    return map?nullptr:maplessMechanicCamera(nodes);
}

QSize sceneResolution(const Json* camera) {
    if (!camera) return {480,270};
    const auto& settings=componentSettings(*camera,"camera");
    return {std::clamp(settings.value("width",480),64,4096),
            std::clamp(settings.value("height",270),64,4096)};
}

using UiBackground=std::function<void(SDL_Renderer*,QSize)>;

UiBackground uiBackground(const Project& project,const Json& scene,const Json& background) {
    const auto* node=sceneMap(background,scene.value("backgroundMap",std::string{}));
    if (!node) return {};
    auto map=std::make_shared<const Map2D>(loadSceneMap2D(project,background.at("objects"),*node));
    auto player=map->spawn;
    const auto spawn=scene.value("backgroundSpawn",std::string{});
    if (!spawn.empty()) player=map->spawns.at(spawn);
    const auto* camera=sceneCamera(background.at("objects"),node);
    const auto frame=sceneResolution(camera);
    const auto* sceneView=sceneCamera(scene.at("objects"),findSceneMap(scene.at("objects")));
    const auto size=sceneResolution(sceneView);
    const auto visible=sceneView?readLayerMask(componentSettings(*sceneView,"camera"),"cullingMask"):allLayers;
    auto center=player;
    if (camera && !cameraFollowsLegacyPlayer(*camera)) {
        center={camera->value("x",frame.width()/2.f),camera->value("y",frame.height()/2.f)};
        if (const auto* target=cameraFollowTarget(background.at("objects"),*camera))
            center=target->at("id")==map->playerObjectId?player:cameraTargetPosition(*map,*target);
    }
    const SDL_FPoint origin{cameraOffset(center.x,frame.width(),map->columns*map->tileWidth),
                            cameraOffset(center.y,frame.height(),map->rows*map->tileHeight)};
    return [map=std::move(map),origin,player,size,visible](SDL_Renderer* renderer,QSize output) {
        MapRenderer world;
        const auto scale=std::min(float(output.width())/size.width(),float(output.height())/size.height());
        const MapViewport view{.origin=origin,.width=output.width(),.height=output.height(),.scale=scale,
                               .layers=visible,.showImplicitPlayer=false};
        world.draw(renderer,*map,view,player,map->playerFacing);
    };
}

}

StudioWindow::StudioWindow(fs::path projectsRoot):projectsDirectory_(std::move(projectsRoot)) {
    setWindowTitle(tr("C Novel"));
    resize(1180,720);
    screens_=new QStackedWidget(this);
    launcher_=new ProjectLauncher(screens_);
    launcher_->setProjectsDirectory(projectsDirectory());
    projectCreation_=launcher_->creationPage();
    projectList_=new QFutureWatcher<ProjectCatalog>(this);
    connect(projectList_,&QFutureWatcher<ProjectCatalog>::finished,this,[this]{
        try { launcher_->setCatalog(projectList_->result()); }
        catch (const std::exception& error) { statusBar()->showMessage(studioDiagnostic(error.what())); }
    });
    workspace_=new Workspace(screens_);
    gameView_=new GameView(workspace_);
    workspace_->registerTab("game",tr("Игра"),gameView_,Workspace::TabType::Panel);
    screens_->addWidget(launcher_);
    screens_->addWidget(workspace_);
    setCentralWidget(screens_);
    launcher_->onOpen=[this](const fs::path& path){ run([&]{ openProject(path); }); };
    launcher_->onBrowse=[this]{ run([this]{ chooseProject(); }); };
    launcher_->onCreate=[this]{ run([this]{ showProjectCreation(ProjectTemplate::Starter); }); };
    launcher_->onOpenTutorial=[this](ProjectTemplate source){ run([this,source]{ showProjectCreation(source); }); };
    launcher_->onSettings=[this]{ editSettings(); };
    projectCreation_->onBack=[this]{
        launcher_->leaveCreation();
        screens_->setCurrentWidget(project_?static_cast<QWidget*>(workspace_):launcher_);
        sceneToolbar_->setVisible(project_.has_value());
        if (!project_) launcher_->focusSearch();
        refreshInspector();
    };
    projectCreation_->onCreate=[this](const fs::path& directory,const std::string& name,const fs::path& folder,ProjectTemplate source){
        try { createProject(directory,name,folder,source); }
        catch (const std::exception& error) { projectCreation_->showError(studioDiagnostic(error.what())); }
    };
    launcher_->onRevealDirectory=[this]{
        run([this]{ QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(ensureProjectsDirectory(projectsDirectory())))); });
    };

    rpgHierarchy_=new HierarchyPanel(HierarchyKind::RPG,workspace_);
    rpgHierarchy_->onSelection=[this](const auto& ids){ selectFromHierarchy(ids); };
    rpgHierarchy_->onImportFile=[this](const fs::path& file){ run([&]{ importComponentFile(file); }); };
    rpgHierarchy_->onCommand=[this](auto command,const auto& ids,const auto& parent){
        run([&]{ editHierarchy(command,ids,parent); });
    };
    rpgHierarchy_->onRename=[this](const auto& id,const QString& name){
        run([&]{ renameSceneObject(id,name); });
    };
    rpgHierarchy_->onMove=[this](const auto& ids,const auto& parent,auto drop){
        run([&]{
            if (!document_) return;
            moveSceneHierarchy(*document_,ids,parent,drop);
            refreshMap();
        });
    };
    rpgHierarchy_->canPaste=[this]{ return hasObjectClipboard(); };
    rpgHierarchy_->onAddMenu=[this](QMenu& menu,const std::string& id,const QString& element){
        populateHierarchyAddMenu(menu,id,element);
    };
    addHierarchy_=rpgHierarchy_->addButton(tr("+ Добавить"));
    addHierarchy_->setObjectName("hierarchyAdd");
    auto* addMenu=new QMenu(addHierarchy_);
    addHierarchy_->setMenu(addMenu);
    connect(addMenu,&QMenu::aboutToShow,this,[this,addMenu]{
        if (!document_ || activeAsset_ || !document_->additionalSelected.empty()) { addMenu->clear(); return; }
        const auto [canvas,element]=rpgHierarchy_->selectedElement();
        populateHierarchyAddMenu(*addMenu,canvas.empty()?document_->selected:canvas,element);
    });
    workspace_->registerTab("hierarchy",tr("Иерархия"),rpgHierarchy_,Workspace::TabType::Panel);
    rpgHierarchy_->onElementSelected=[this](const std::string& id,const QString& path){ selectUiElement(id,path); };

    inspectorDock_=new QStackedWidget(workspace_);
    inspectorDock_->setObjectName("sceneInspectorDock");
    inspector_=new InspectorPanel(inspectorDock_);
    inspectorDock_->addWidget(inspector_);
    workspace_->registerTab("inspector",tr("Инспектор"),inspectorDock_,Workspace::TabType::Panel);
    inspector_->onAddSceneRoot=[this](bool canvas){ run([&]{ if (canvas) addCanvas(); else addTopDownMechanic(); }); };
    inspector_->onSelectSceneObject=[this](const std::string& id){ selectObject(id); };
    inspector_->onShowSceneOrigin=[this]{
        if (!document_) return;
        const auto id=sceneId_;
        openScene(id);
        auto& tab=documents_.at(id);
        tab.page->setCurrentWidget(tab.canvas);
        tab.canvas->showSceneOrigin();
        tab.canvas->setFocus(Qt::OtherFocusReason);
    };
    inspector_->onLockChanged=[this]{ syncUiDocks(); };
    inspector_->onOpenVisualMap=[this](const std::string& id){ run([&]{
        if (document_ && document_->selected!=id) selectObject(id);
        openVisualMapEditor();
    }); };
    inspector_->onStoreComponent=[this](const std::string& id){ run([&]{ if (document_) storeComponentAs(id); }); };
    inspector_->onCreateLua=[this](const std::string& id){ run([&]{ createLuaScript(id); }); };
    inspector_->onSavePrefab=[this](const std::string& id){ run([&]{ saveObjectPrefab(id); }); };
    inspector_->onColorPreview=[this](const auto& ids,const auto& field,const QColor& color){
        previewInspectorColor(ids,field,color);
    };
    inspector_->onEdit=[this](const std::vector<std::string>& ids,const InspectorEdit& edit){
        if (!project_ || !document_) return;
        try {
            if (ids.size()==1 && (edit.field=="mapFile" || edit.field=="asset") && edit.section.empty()) {
                const auto& nodes=document_->data.at("objects");
                const auto* target=findNode(nodes,ids.front());
                const auto type=target?sceneObjectType(*target):std::string{};
                if (type=="Map2D" || type=="TileMap2D") {
                    const auto* owner=sceneOwner(nodes,ids.front());
                    const auto current=owner?(edit.field=="mapFile"?owner->value("mapFile",std::string{}):
                        mapTileSource(*owner).value("asset",std::string{})):std::string{};
                    if (owner && current!=edit.value && needsMapAssetSave(*project_,*owner,&document_->data,&document_->savedData()) &&
                        QMessageBox::question(this,tr("Заменить файл карты?"),tr("У текущей карты есть несохранённые изменения."),
                            QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Discard) {
                        inspector_->setSelection(&*project_,document_,true);
                        return;
                    }
                }
            }
            if (edit.section=="prefab" && edit.field=="refresh") refreshObjectPrefab(*project_,*document_,ids.front());
            else if (edit.field=="mapFile" && ids.size()==1) {
                if (!editMapFile(ids.front(),edit.value.get<std::string>()))
                    inspector_->setSelection(&*project_,document_,true);
                return;
            } else {
                std::optional<Map2D> pinnedMap;
                const auto* world=canvas_ && canvas_->world()?&*canvas_->world():nullptr;
                if (!ids.empty() && inspector_->lockedFor(document_)) {
                    const auto& roots=document_->data.at("objects");
                    if (const auto* owner=sceneOwner(roots,ids.front());owner && sceneObjectType(*owner)=="Map2D" &&
                        (!world || owner->at("id")!=document_->editorMap)) {
                        pinnedMap=loadSceneMap2D(*project_,roots,*owner);
                        world=&*pinnedMap;
                    }
                }
                editInspector(*project_,*document_,world,ids,edit);
            }
            if (edit.section=="editor") {
                const auto folder=project_->root()/".cnovels"/"QtEditor";
                const auto file=folder/(QUrl::toPercentEncoding(string(sceneId_)).toStdString()+".json");
                writeJson(file,{{"hidden",document_->editorHidden},{"locked",document_->editorLocked}});
            }
            refreshMap(edit.section=="novelView" || (edit.section=="component" && edit.field=="novelView"));
            if (edit.field=="enabled") showSelectedSceneView();
            else if (edit.section=="editor" && edit.field=="hidden") showSelectedSceneView(false);
        } catch (const std::exception& error) {
            reportError(error.what());
            inspector_->setSelection(&*project_,document_,true);
        }
    };

    rpgHierarchy_->onVisibilityChanged=[this](const std::string& id,bool hidden){
        inspector_->onEdit({id},{"editor","hidden",hidden});
    };
    rpgHierarchy_->onOpenUi=[this](const std::string& path){
        run([&]{
            if (!project_) return;
            const auto file=project_->asset(path);
            if (!fs::is_regular_file(file) || (file.extension()!=".ui" && file.extension()!=".rml"))
                throw std::runtime_error("Выберите .ui или .rml для интерфейса");
            if (document_) {
                auto& entry=documents_.at(sceneId_);
                const auto tab="asset:"+file.lexically_relative(project_->root()).generic_string();
                const auto found=std::ranges::find_if(entry.canvasAssets,[&](const auto& canvas){ return canvas.second==tab; });
                if (found!=entry.canvasAssets.end()) {
                    selectUiElement(found->first,{});
                    return;
                }
            }
            openAsset(path);
        });
    };

    assets_=new AssetTree(workspace_);
    assets_->setObjectName("projectAssets");
    assetsModel_=new QFileSystemModel(assets_);
    assetsModel_->setReadOnly(true);
    assets_->setModel(assetsModel_);
    assets_->setHeaderHidden(true);
    for (int column=1;column<assetsModel_->columnCount();++column) assets_->hideColumn(column);
    auto* browser=new QWidget(workspace_);
    auto* assetLayout=new QVBoxLayout(browser);
    assetLayout->setContentsMargins(2,2,2,2);
    assetsHome_=new QPushButton(tr("Все ассеты"),browser);
    assetsHome_->setObjectName("allProjectAssets");
    assetsHome_->hide();
    connect(assetsHome_,&QPushButton::clicked,this,[this]{
        if (project_) browseAssets(project_->root()/"Assets");
    });
    assetLayout->addWidget(assetsHome_,0,Qt::AlignLeft);
    assetLayout->addWidget(assets_,1);
    workspace_->registerTab("assets",tr("Ассеты"),browser,Workspace::TabType::Panel);
    assetStore_=new AssetStorePanel(resourceRoot()/"AssetStore",localPackageRoot(),workspace_);
    assetStore_->revealInProject=[this](const std::string& folder){ run([&]{ revealAsset(folder); }); };
    assetStore_->onInstall=[this](const AssetPackage& package){
        const auto lock=lockSave();
        finishPendingProjectSave();
        return importAssetPackage(*project_,package);
    };
    assetStore_->onImported=[this]{ scanProjectTilesets(); refreshTilePalette(); refreshInspector(); };
    assetStore_->onCreateNovel=[this]{ run([this]{ createNovelFromPackage(); }); };
    assetStore_->onConfigureSteam=[this]{ run([this]{ editProjectSteam(); }); };
    assetStore_->onConfigureAchievements=[this]{ run([this]{ editProjectAchievements(); }); };
    workspace_->registerTab("asset-store",tr("Asset Store"),assetStore_,Workspace::TabType::Panel);
    auto* roomHost=new QWidget(workspace_);
    auto* roomLayout=new QVBoxLayout(roomHost);
    roomLayout->setContentsMargins(0,0,0,0);
    roomPanel_=new RoomPanel(roomHost);
    roomLayout->addWidget(roomPanel_);
    workspace_->registerTab("rooms",tr("Комнаты"),roomHost,Workspace::TabType::Panel);
    roomPanel_->onNewRoom=[this]{run([this]{addRoomRoot();});};
    roomPanel_->onEdit=[this](const std::string& key,const Json& value){run([&]{roomSetting(key,value,roomPanel_->zone());});};
    roomPanel_->onTargetChanged=[this]{roomWall_.reset();roomZone_=roomPanel_->zone();refreshRoomPanel();};
    roomPanel_->onModeChanged=[this]{roomPlace_=false;refreshRoomPanel();};
    roomPanel_->onTiles=[this]{
        if (document_) if (const auto* map=editingMap(*document_)) {
            const auto id=map->at("id").get<std::string>();
            document_->selectObject(id);
            rpgHierarchy_->setSelection(document_->selection());
            refreshInspector();
            openTilePalette();
        }
    };
    roomPanel_->onNewZone=[this]{run([this]{addRoomZone();});};
    roomPanel_->onPlace=[this]{
        if (!roomPanel_->furnitureAsset().empty()) {
            roomPlace_=true;
            statusBar()->showMessage(tr("Щёлкните по клетке пола, чтобы поставить предмет."),4500);
        }
    };
    roomPanel_->onReplace=[this]{run([this]{
        if (!project_ || !document_) return;
        const auto* node=findNode(document_->data.at("objects"),document_->selected);
        if (!node || !node->contains("sprite") || !roomPanel_->sameFurnitureKind(node->at("sprite").value("asset","")))
            throw std::runtime_error("Выберите на карте предмет того же вида");
        const auto asset=roomPanel_->furnitureAsset();
        if (asset.empty()) return;
        const auto id=document_->selected;
        const auto definition=readJson(project_->asset(asset));
        const auto orientation=furnitureOrientation(*project_,definition);
        document_->change([&](Json& scene){
            auto& sprite=findNode(scene.at("objects"),id)->at("sprite");
            sprite["asset"]=asset;
            sprite["orientation"]=orientation;
        });
        refreshMap();
    });};
    console_=new QPlainTextEdit(workspace_);
    console_->setObjectName("studioConsole");
    console_->setReadOnly(true);
    console_->setMaximumBlockCount(2000);
    workspace_->registerTab("console",tr("Консоль"),console_,Workspace::TabType::Panel);
    buildPanel_=new BuildPanel(resourceRoot(),workspace_);
    buildPanel_->onPrepare=[this] {
        try {
            saveAll();
            return true;
        } catch (const std::exception& error) {
            reportError(error.what());
            return false;
        }
    };
    buildPanel_->onMessage=[this](const QString& message) {
        console_->appendPlainText(message);
    };
    workspace_->registerTab("build",tr("Build"),buildPanel_,Workspace::TabType::Panel);

    setupTilePalette();

    layoutSave_.setSingleShot(true);
    layoutSave_.setInterval(250);
    connect(&layoutSave_,&QTimer::timeout,this,[this]{ run([this]{ saveWorkspace(); }); });
    workspace_->onActivate=[this](const auto& tab){ activateTab(tab); };
    workspace_->onClose=[this](const auto& tabs){ run([&]{ closeTabs(tabs); }); };
    workspace_->onChange=[this]{
        syncVisualMapEditor();
        if (project_) layoutSave_.start();
    };
    workspace_->restore(WorkspaceLayout::defaults());

    draftSave_.setSingleShot(true);
    draftSave_.setInterval(500);
    connect(&draftSave_,&QTimer::timeout,this,[this]{ run([this]{ writeDraft(); }); });
    connect(&agentPoll_,&QTimer::timeout,this,[this]{ run([this]{ pollAgent(); }); });
    agentPoll_.start(200);
    QSettings settings;
    auto font=QApplication::font();
    font.setPointSize(settings.value("editorFontSize",12).toInt());
    QApplication::setFont(font);
    auto* file=menuBar()->addMenu(tr("Файл"));
    auto* create=file->addAction(tr("Новый проект…"),this,[this]{ run([this]{ showProjectCreation(ProjectTemplate::Starter); }); });
    create->setObjectName("newProject");
    create->setShortcut(QKeySequence::New);
    recent_=file->addMenu(tr("Недавние проекты"));
    connect(recent_,&QMenu::aboutToShow,this,[this]{ recentProjects(); });
    auto* open=file->addAction(tr("Открыть проект…"),this,[this]{ run([this]{ chooseProject(); }); });
    open->setShortcut(QKeySequence::Open);
    save_=file->addAction(tr("Сохранить"),this,[this]{ run([this]{ saveCurrent(); }); });
    save_->setObjectName("saveScene");
    save_->setShortcut(QKeySequence::Save);
    file->addAction(tr("Закрыть проект"),this,[this]{ run([this]{ closeProject(); }); });
    saveAll_=file->addAction(tr("Сохранить всё"),this,[this]{ run([this]{ saveAll(); }); });
    saveAll_->setObjectName("saveAll");
    saveAll_->setShortcut(QKeySequence(Qt::CTRL|Qt::SHIFT|Qt::Key_S));
    closeTab_=file->addAction(tr("Закрыть вкладку"),this,[this]{ run([this]{ closeFocusedTab(); }); });
    closeTab_->setShortcut(QKeySequence::Close);
    file->addAction(tr("Создать скрипт Lua…"),this,[this]{ run([this]{ createLuaScript(); }); });
    file->addAction(tr("Создать документ UI…"),this,[this]{ run([this]{ createUiAsset(); }); });
    file->addAction(tr("Импортировать UI из Figma…"),this,[this]{ run([this]{ importUiAsset(); }); });
    file->addAction(tr("Повторно импортировать UI из Figma…"),this,[this]{ run([this]{ importUiAsset(true); }); });
    file->addAction(tr("Создать сценарий новеллы…"),this,[this]{ run([this]{ createNovelAsset(); }); });
    file->addAction(tr("Учебный проект «Visual Novel»…"),this,
                    [this]{ run([this]{ showProjectCreation(ProjectTemplate::VisualNovel); }); });
    file->addAction(tr("Учебный проект «Top Down RPG»…"),this,
                    [this]{ run([this]{ showProjectCreation(ProjectTemplate::TopDownRpg); }); });
    auto* battleTutorial=file->addAction(tr("Учебный проект «Пошаговый бой»…"),this,
                                        [this]{ run([this]{ showProjectCreation(ProjectTemplate::Battle); }); });
    battleTutorial->setObjectName("openTurnBasedBattleTutorial");
    auto* propsTutorial=file->addAction(tr("Учебный проект «Ящики и баррикады»…"),this,
                                        [this]{ run([this]{ showProjectCreation(ProjectTemplate::Barricades); }); });
    propsTutorial->setObjectName("openCratesAndBarricadesTutorial");
    auto* build=file->addAction(tr("Собрать игру…"),this,[this]{ openPanel("build"); });
    build->setObjectName("buildProject");
    build->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_B));
    auto* projectMenu=menuBar()->addMenu(tr("Проект"));
    projectStartup_=projectMenu->addAction(tr("Запуск игры…"),this,[this]{ run([this]{ editProjectStartup(); }); });
    projectStartup_->setObjectName("projectStartup");
    projectStartup_->setEnabled(false);
    projectAppearance_=projectMenu->addAction(tr("Оформление игры…"),this,[this]{ run([this]{ editProjectAppearance(); }); });
    projectAppearance_->setObjectName("projectAppearance");
    projectAppearance_->setEnabled(false);
    projectAudio_=projectMenu->addAction(tr("Аудио…"),this,[this]{ run([this]{ editProjectAudio(); }); });
    projectAudio_->setObjectName("projectAudio");
    projectAudio_->setEnabled(false);
    auto* edit=menuBar()->addMenu(tr("Правка"));
    edit->addAction(tr("Инспектор игрового UI…"),this,[this]{ openPanel("game"); gameView_->openUiInspector(); });
    auto* settingsAction=edit->addAction(tr("Настройки…"),this,[this]{ editSettings(); });
    settingsAction->setMenuRole(QAction::PreferencesRole);
    settingsAction->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_Comma));
    auto* languageMenu=edit->addMenu(tr("Язык интерфейса"));
    languageMenu->setObjectName("studioLanguageMenu");
    auto* languages=new QActionGroup(languageMenu);
    const auto& preferredLanguage=studioLanguage(QLocale().name().section('_',0,0));
    launcher_->setLanguage(preferredLanguage.code);
    for (const auto& language : studioLanguages) {
        const auto code=QString::fromLatin1(language.code);
        const QIcon flag(QString(":/studio/Flags/%1.png").arg(language.flag));
        auto* action=languageMenu->addAction(flag,QString::fromUtf8(language.name));
        action->setObjectName("studioLanguage_"+code);
        action->setCheckable(true);
        languages->addAction(action);
        action->setChecked(&language==&preferredLanguage);
        connect(action,&QAction::triggered,this,[this,code] {
            QSettings().setValue("studioLanguage",code);
            launcher_->setLanguage(code);
            statusBar()->showMessage(tr("Язык интерфейса изменится при следующем запуске Studio."),7000);
        });
    }
    launcher_->onLanguageSelected=[languages](const QString& code) {
        for (auto* action : languages->actions())
            if (action->objectName()==QStringLiteral("studioLanguage_")+code) {
                action->trigger();
                return;
            }
    };
    undo_=edit->addAction(tr("Отменить"),this,[this]{ run([this]{ editHistory(false); }); });
    undo_->setObjectName("undoScene");
    undo_->setShortcut(QKeySequence::Undo);
    redo_=edit->addAction(tr("Повторить"),this,[this]{ run([this]{ editHistory(true); }); });
    redo_->setObjectName("redoScene");
    redo_->setShortcut(QKeySequence::Redo);
    setupVisualMapEditor();
    inspector_->onHistory=[this](bool redo){
        auto* action=redo?redo_:undo_;
        if (action->isEnabled()) action->trigger();
    };
    auto* find=edit->addAction(tr("Найти"),this,[this]{
        if (!project_) { launcher_->focusSearch(); return; }
        openPanel("hierarchy");
        rpgHierarchy_->focusSearch();
    });
    find->setShortcut(QKeySequence::Find);
    auto* view=menuBar()->addMenu(tr("Вид"));
    mapGeometry_=view->addAction(tr("Коллизии и зоны взаимодействия"));
    mapGeometry_->setObjectName("showMapGeometry");
    mapGeometry_->setCheckable(true);
    mapGeometry_->setChecked(QSettings().value("mapGeometry",false).toBool());
    connect(mapGeometry_,&QAction::toggled,this,[this](bool visible){
        QSettings().setValue("mapGeometry",visible);
        for (const auto& [id,scene]:documents_) scene.canvas->showMapGeometry(visible);
        visualCanvas_->showMapGeometry(visible);
    });
    combatGuides_=view->addAction(tr("Радиусы спавна и маршруты монстров"));
    combatGuides_->setObjectName("showCombatGuides");
    combatGuides_->setCheckable(true);
    combatGuides_->setChecked(QSettings().value("combatGuides",true).toBool());
    connect(combatGuides_,&QAction::toggled,this,[this](bool visible){
        QSettings().setValue("combatGuides",visible);
        for (const auto& [id,scene] : documents_) scene.canvas->showCombatGuides(visible);
    });
    combatPreviewTimer_.setInterval(90);
    connect(&combatPreviewTimer_,&QTimer::timeout,this,[this]{ readCombatPreview(); });
    previewStyleTimer_.setSingleShot(true);
    previewStyleTimer_.setInterval(180);
    connect(&previewStyleTimer_,&QTimer::timeout,this,[this]{ run([this]{ sendPreviewStyles(); }); });
    auto* frame=view->addAction(tr("Выделение в кадр"),this,[this]{ if (canvas_) canvas_->frameSelection(); });
    frame->setObjectName("frameSelection");

    auto* playNovelAction=view->addAction(tr("Запустить открытую новеллу в Player"),this,[this]{ run([this]{ playNovel(); }); });
    playNovelAction->setObjectName("playOpenNovel");

    auto* window=menuBar()->addMenu(tr("Окно"));
    workspace_->populatePanelMenu(*window,[this](const std::string& panel){ openPanel(panel); });
    for (auto* action : window->actions()) {
        if (action->data().toString()=="asset-store") action->setObjectName("openAssetStore");
        if (action->data().toString()=="build") action->setObjectName("openBuild");
    }
    window->addSeparator();
    window->addAction(tr("Сбросить раскладку"),this,[this]{ resetWorkspace(); });

    scenes_=menuBar()->addMenu(tr("Сцена"));
    scenes_->setObjectName("scenePicker");
    setupPreviewControls();
    workspace_->setWindowActions({create,open,save_,saveAll_,closeTab_,build,settingsAction,undo_,redo_,find,
                                  playProject_,play_,pause_,stop_});

    connect(assets_,&QTreeView::doubleClicked,this,[this](const QModelIndex& index){
        if (!project_ || !index.isValid() || assetsModel_->isDir(index)) return;
        const auto file=fs::path(assetsModel_->filePath(index).toStdU16String());
        run([&]{
            const auto relative=file.lexically_relative(project_->root()).generic_string();
            if (file.extension()==".tsj") addTileset(relative);
            else if (file.extension()==".furniture") addFurniture(relative);
            else openAssetInEditor(file);
        });
    });
    assets_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(assets_,&QTreeView::customContextMenuRequested,this,[this](const QPoint& point){
        showAssetMenu(point);
    });
    assets_->onDrop=[this](AssetTree::Paths paths,const fs::path& directory) {
        run([&]{ if (assetHistory_ && assetHistory_->drop(std::move(paths),directory)) assetFilesChanged(); });
    };
    const auto assetShortcut=[this](const QKeySequence& key,auto action) {
        auto* shortcut=new QShortcut(key,assets_);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut,&QShortcut::activated,this,[this,action]{ run(action); });
    };
    assetShortcut(QKeySequence(Qt::Key_F2),[this]{
        const auto paths=assets_->selectedPaths();
        if (paths.size()==1) renameAsset(paths.front());
    });
    const auto deleteSelection=[this]{ deleteAssets(assets_->selectedPaths()); };
    assetShortcut(QKeySequence(Qt::Key_Delete),deleteSelection);
#ifdef Q_OS_MACOS
    assetShortcut(QKeySequence(Qt::Key_Backspace),deleteSelection);
    // Qt maps Control to Command on macOS. Also accept the physical Control key in Assets.
    assetShortcut(QKeySequence(Qt::META|Qt::Key_Z),[this]{ editHistory(false); });
    assetShortcut(QKeySequence(Qt::META|Qt::SHIFT|Qt::Key_Z),[this]{ editHistory(true); });
#endif
    connect(qApp,&QApplication::focusChanged,this,[this](QWidget* previous,QWidget* current){
        const auto inAssets=[this](QWidget* widget) {
            return widget && (widget==assets_ || widget==assetsHome_ || assets_->isAncestorOf(widget));
        };
        if (inAssets(previous) || inAssets(current))
            refreshHistoryActions();
    });
    connect(&player_,&QProcess::readyReadStandardOutput,this,[this]{ gameView_->receiveFrames(player_.readAllStandardOutput()); });
    connect(&player_,&QProcess::readyReadStandardError,this,[this]{
        const auto output=QString::fromUtf8(player_.readAllStandardError()).trimmed();
        if (!output.isEmpty()) console_->appendPlainText(output);
    });
    connect(&player_,&QProcess::stateChanged,this,[this]{ refreshPreviewControls(); });
    connect(&player_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if (!previewStopping_) reportError(player_.errorString().toUtf8().constData());
        if (error==QProcess::FailedToStart) {
            agentPreview_["phase"]="failed";
            agentPreview_["error"]=player_.errorString().toStdString();
            clearPreview();
        }
    });
    connect(&player_,&QProcess::finished,this,[this](int code,QProcess::ExitStatus exit){
        const bool ended=previewStopping_ || (exit==QProcess::NormalExit && code==0);
        agentPreview_["phase"]=previewStopping_?"stopped":ended?"finished":"failed";
        agentPreview_["exitCode"]=code;
        clearPreview();
        statusBar()->showMessage(ended?tr("Предпросмотр завершён"):tr("Player завершился с ошибкой. См. консоль."));
    });
    previewStopTimer_.setSingleShot(true);
    connect(&previewStopTimer_,&QTimer::timeout,this,[this]{ player_.kill(); });
    refreshInspector();
    QTimer::singleShot(0,this,[this]{ if (!project_) run([this]{ loadProjectList(); }); });
}

StudioWindow::~StudioWindow() {
    disconnect(qApp,&QApplication::focusChanged,this,nullptr);
    if (player_.state()!=QProcess::NotRunning) {
        player_.disconnect(this);
        player_.kill();
        player_.waitForFinished();
    }
    try { closeAgentSession(); } catch (const std::exception&) {}
}

void StudioWindow::configureQuickStart(bool firstLaunch,QSettings& settings) {
    launcher_->setQuickStart(firstLaunch,settings.value("hideQuickStart",false).toBool());
    launcher_->onDismissQuickStart=[&settings] {
        settings.setValue("hideQuickStart",true);
        settings.sync();
    };
}

void StudioWindow::openProject(const fs::path& path, std::string scene) {
    auto project=Project::open(path);
    const auto resources=resourceRoot();
    if (containsPath(resources,project.manifest)) {
        for (const auto& info:projectTemplates) {
            if (info.id!=ProjectTemplate::Starter && project.root()==fs::weakly_canonical(resources/"Tutorials"/info.resource)) {
                showProjectCreation(info.id);
                return;
            }
        }
        throw std::runtime_error(tr("Выберите проект за пределами ресурсов Studio.").toStdString());
    }
    if (project.locked()) throw std::runtime_error(tr("Studio открывает проекты с рантаймом cnovels. Сборка проектов со старым рантаймом доступна через Tools/cnovels build.").toStdString());
    if (project_ && project_->manifest==project.manifest) {
        if (!scene.empty()) openScene(scene);
        if (screens_->currentWidget()==launcher_) {
            launcher_->showProjects();
            screens_->setCurrentWidget(workspace_);
            sceneToolbar_->show();
            refreshInspector();
        }
        return;
    }
    if (!leaveProject()) return;
    loadProject(std::move(project),std::move(scene));
}

void StudioWindow::loadProject(Project project,std::string scene) {
    const auto sessionPath=project.root()/".cnovels"/"QtAgent";
    fs::create_directories(sessionPath);
    auto sessionLock=std::make_unique<QLockFile>(pathString(sessionPath/"studio.lock"));
    sessionLock->setStaleLockTime(0);
    if (!sessionLock->tryLock()) throw std::runtime_error("This project is already open for editing in Studio");
    const auto lock=lockProjectSave(project);
    const bool recovered=replayProjectSaveJournal(project);
    if (recovered) project=Project::open(project.manifest);
    project_=std::move(project);
    projectSessionLock_=std::move(sessionLock);
    agentSession_=QUuid::createUuid().toString(QUuid::Id128).toStdString();
    writeJson(sessionPath/"Sessions"/agentSession_/"session.json",{{"project",project_->manifest.string()}});
    agentHeartbeat_=0;
    paletteAtlasPath_.clear();
    tileSearch_->clear();
    setTileBrush(1);
    scanProjectTilesets();
    assetHistory_=std::make_unique<AssetFileHistory>(project_->root());
    assetStore_->setProject(&*project_);
    buildPanel_->setProject(&*project_);
    QSettings settings;
    auto recents=settings.value("recentProjects").toStringList();
    const auto manifest=pathString(project_->manifest);
    recents.removeAll(manifest);
    recents.prepend(manifest);
    while (recents.size()>12) recents.removeLast();
    settings.setValue("recentProjects",recents);
    browseAssets(project_->root()/"Assets");
    rebuildSceneMenu();

    const auto studio=project_->root()/".cnovels";
    const auto current=studio/layoutFile;
    const auto legacy=studio/"dock-layout.json";
    const bool savedLayout=fs::exists(current);
    auto layout=WorkspaceLayout::defaults();
    std::string focus,focusAsset;
    try {
        if (savedLayout || fs::exists(legacy)) {
            const auto state=readJson(savedLayout?current:legacy);
            layout=WorkspaceLayout::restore(state,[&](std::string_view tab){
                if (workspace_->isPanel(tab)) return true;
                if (tab.starts_with("asset:")) {
                    try { loadAssetTab(std::string(tab)); return true; }
                    catch (const std::exception& error) { reportError(error.what()); return false; }
                }
                const auto id=sceneOf(tab);
                if (id.empty() || !project_->data.at("scenes").contains(id)) return false;
                try { loadSceneTab(id); return true; }
                catch (const std::exception& error) { reportError(error.what()); return false; }
            });
            if (!layout.groupWith("hierarchy")) {
                if (const auto group=layout.groupWith("assets");group) {
                    const auto selection=layout.group(group)->selected;
                    layout.open("hierarchy",group);
                    layout.activate(selection);
                }
            }
            focus=state.value("activeScene",std::string{});
            focusAsset=state.value("activeAsset",std::string{});
        }
    } catch (const std::exception& error) {
        reportError(error.what());
        for (const auto& tab : documentTabs()) workspace_->forgetTab(tab);
        documents_.clear();
        editSession_.clear();
        assetEditors_.clear();
        layout=WorkspaceLayout::defaults();
        scene=scene.empty()?project_->startupScene():scene;
    }
    workspace_->restore(std::move(layout));
    syncHierarchy();
    if (!scene.empty()) openScene(scene);
    else if (documents_.contains(focus)) activateTab(sceneTab(focus));
    else if (!documents_.empty()) activateTab(sceneTab(documents_.begin()->first));
    else if (!savedLayout) openScene(project_->startupScene());
    if (scene.empty() && assetEditors_.contains(focusAsset)) activateTab(focusAsset);
    launcher_->showProjects();
    screens_->setCurrentWidget(workspace_);
    sceneToolbar_->show();
    if (recovered) statusBar()->showMessage(tr("Восстановлено сохранение связанных сцен"),5000);
}

std::unique_ptr<QLockFile> StudioWindow::lockSave() const {
    return lockProjectSave(*project_);
}

bool StudioWindow::leaveProject() {
    if (!project_) return true;
    if (!canLeaveProject()) return false;
    unloadProject();
    return true;
}

bool StudioWindow::canLeaveProject() {
    if (buildPanel_->busy()) {
        statusBar()->showMessage(tr("Дождитесь завершения сборки."));
        return false;
    }
    return confirmClose(documentTabs());
}

void StudioWindow::unloadProject() {
    if (!project_) return;
    layoutSave_.stop();
    draftSave_.stop();
    saveWorkspace();
    for (const auto& tab : sceneTabs()) clearDraft(sceneOf(tab));
    reportedMissingFiles_.clear();
    stopPreview();
    for (const auto& tab : documentTabs()) workspace_->forgetTab(tab);
    documents_.clear();
    editSession_.clear();
    pendingProjectSave_.reset();
    unsavedSceneGroups_.clear();
    uiImportHistory_.clear();
    assetEditors_.clear();
    objectBrush_=nullptr;
    objectZone_=nullptr;
    objectTool_=ObjectTool::Off;
    visualObjectTool_->setCurrentIndex(0);
    visualCanvas_->setObjectGrid(false);
    visualCanvas_->showMapGeometry(mapGeometry_->isChecked());
    activeAsset_=nullptr;
    document_=nullptr;
    canvas_=nullptr;
    sceneId_.clear();
    agentPreview_=nullptr;
    assetStore_->setProject(nullptr);
    buildPanel_->setProject(nullptr);
    assetHistory_.reset();
    closeAgentSession();
    project_.reset();
    scanProjectTilesets();
    workspace_->restore(WorkspaceLayout::defaults());
}

void StudioWindow::closeProject() {
    if (!leaveProject()) return;
    scenes_->clear();
    syncHierarchy();
    launcher_->showProjects();
    screens_->setCurrentWidget(launcher_);
    sceneToolbar_->hide();
    loadProjectList();
}

void StudioWindow::loadProjectList() {
    if (projectList_->isRunning()) return;
    QSettings settings;
    std::vector<fs::path> recent;
    for (const auto& path : settings.value("recentProjects").toStringList())
        recent.emplace_back(path.toStdU16String());
    const auto old=legacyRecentProjects();
    recent.insert(recent.end(),old.begin(),old.end());
    projectList_->setFuture(QtConcurrent::run([recent=std::move(recent),directory=projectsDirectory()]{
        std::error_code issue;
        fs::create_directories(directory,issue);
        return projectCatalog(directory,recent);
    }));
}

void StudioWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type()==QEvent::ActivationChange && isActiveWindow() && !project_ && launcher_)
        run([this]{ loadProjectList(); });
}

void StudioWindow::editProjectStartup() {
    if (!project_) return;
    const auto path=project_->manifest;
    const auto original=project_->data;
    const bool showLogo=project_->showEngineLogo();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Запуск игры"));
    QVBoxLayout layout(&dialog);
    QCheckBox logo(tr("Показывать логотип C-Novel при запуске"),&dialog);
    logo.setObjectName("showEngineLogo");
    logo.setChecked(showLogo);
    layout.addWidget(&logo);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    layout.addWidget(&buttons);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted || logo.isChecked()==showLogo) return;
    auto updated=original;
    updated["startup"]["showEngineLogo"]=logo.isChecked();
    saveProjectSettings(path,original,std::move(updated));
}

void StudioWindow::editProjectAppearance() {
    if (!project_) return;
    const auto project=*project_;
    const auto settings=project.applicationSettings();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Оформление игры"));
    QFormLayout form(&dialog);
    QLineEdit displayName(string(settings.displayName),&dialog);
    displayName.setObjectName("applicationDisplayName");
    displayName.setPlaceholderText(string(project.name()));
    form.addRow(tr("Отображаемое имя"),&displayName);
    QLineEdit publisher(string(settings.publisher),&dialog);
    publisher.setObjectName("applicationPublisher");
    form.addRow(tr("Издатель"),&publisher);
    QLineEdit description(string(settings.description),&dialog);
    description.setObjectName("applicationDescription");
    form.addRow(tr("Описание"),&description);
    QSpinBox buildNumber(&dialog);
    buildNumber.setObjectName("applicationBuildNumber");
    buildNumber.setRange(0,65535);
    buildNumber.setSpecialValueText(tr("По версии игры"));
    buildNumber.setValue(settings.buildNumber);
    form.addRow(tr("Номер сборки"),&buildNumber);

    QWidget iconRow(&dialog);
    QHBoxLayout iconLayout(&iconRow);
    iconLayout.setContentsMargins(0,0,0,0);
    QLineEdit iconPath(string(settings.icon),&iconRow);
    iconPath.setObjectName("applicationIcon");
    iconPath.setPlaceholderText("Assets/Art/icon.png");
    QPushButton choose(tr("Выбрать…"),&iconRow);
    QPushButton clear(tr("Очистить"),&iconRow);
    iconLayout.addWidget(&iconPath,1);
    iconLayout.addWidget(&choose);
    iconLayout.addWidget(&clear);
    form.addRow(tr("Иконка приложения"),&iconRow);

    QWidget previewRow(&dialog);
    QHBoxLayout previews(&previewRow);
    previews.setContentsMargins(0,0,0,0);
    QLabel large(&previewRow),small(&previewRow),error(&previewRow);
    large.setObjectName("applicationIconPreview");
    large.setFixedSize(64,64);
    small.setFixedSize(24,24);
    error.setWordWrap(true);
    error.setTextFormat(Qt::PlainText);
    previews.addWidget(&large);
    previews.addWidget(&small);
    previews.addWidget(&error,1);
    form.addRow(tr("Предпросмотр"),&previewRow);
    const auto updatePreview=[&] {
        large.clear();
        small.clear();
        error.clear();
        const auto asset=iconPath.text().trimmed();
        if (asset.isEmpty()) return true;
        try {
            const auto icon=readApplicationIcon(project.applicationIconPath(asset.toStdString()));
            const auto image=QImage(icon.rgba.data(),icon.size,icon.size,icon.size*4,QImage::Format_RGBA8888).copy();
            for (auto* view:{&large,&small})
                view->setPixmap(QPixmap::fromImage(image.scaled(view->size(),Qt::KeepAspectRatio,Qt::SmoothTransformation)));
            return true;
        } catch (const std::exception& failure) {
            error.setText(studioDiagnostic(failure.what()));
            return false;
        }
    };
    connect(&iconPath,&QLineEdit::textChanged,&dialog,[&]{ updatePreview(); });
    connect(&clear,&QPushButton::clicked,&iconPath,&QLineEdit::clear);
    connect(&choose,&QPushButton::clicked,&dialog,[&]{
        const auto file=QFileDialog::getOpenFileName(&dialog,tr("Выберите иконку приложения"),
            pathString(project.root()/"Assets"),tr("Изображения PNG (*.png)"));
        if (file.isEmpty()) return;
        const fs::path selected(file.toStdU16String());
        if (!containsPath(project.root()/"Assets",selected)) {
            error.setText(tr("Выберите файл из папки Assets проекта."));
            return;
        }
        iconPath.setText(QDir::fromNativeSeparators(pathString(selected.lexically_relative(project.root()))));
    });
    updatePreview();

    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{ if (updatePreview()) dialog.accept(); });
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted || !updatePreview()) return;
    auto updated=project.data;
    auto application=project.data.value("application",Json::object());
    const auto save=[&](const char* key,const QLineEdit& field) {
        const auto value=field.text().trimmed().toStdString();
        if (value.empty()) application.erase(key);
        else application[key]=value;
    };
    save("displayName",displayName);
    save("publisher",publisher);
    save("description",description);
    save("icon",iconPath);
    if (buildNumber.value()) application["buildNumber"]=buildNumber.value();
    else application.erase("buildNumber");
    if (application.empty()) updated.erase("application");
    else updated["application"]=std::move(application);
    saveProjectSettings(project.manifest,project.data,std::move(updated));
}

void StudioWindow::editProjectAudio() {
    if (!project_) return;
    const auto manifestPath=project_->manifest;
    const auto gains=readAudioBusGains(project_->data);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Аудио проекта"));
    QFormLayout form(&dialog);
    constexpr std::array labels{"Master", "Music", "Voice", "SFX", "UI"};
    std::array<QSpinBox*,audioBusKeys.size()> inputs;
    for (std::size_t i=0;i<inputs.size();++i) {
        auto* volume=new QSpinBox(&dialog);
        volume->setObjectName(QStringLiteral("projectAudio.")+QString::fromLatin1(audioBusKeys[i]));
        volume->setRange(0,100);
        volume->setSuffix(QStringLiteral(" %"));
        volume->setValue(qRound(gains[i]*100.f));
        form.addRow(QString::fromLatin1(labels[i]),volume);
        inputs[i]=volume;
    }
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted || !project_ || project_->manifest!=manifestPath) return;

    const auto lock=lockProjectSave(*project_);
    auto manifest=readJson(manifestPath);
    bool changed=false;
    for (std::size_t i=0;i<inputs.size();++i) {
        if (inputs[i]->value()==qRound(gains[i]*100.f)) continue;
        manifest["audio"]["buses"][audioBusKeys[i]]=inputs[i]->value()/100.0;
        changed=true;
    }
    if (changed) {
        writeJson(manifestPath,manifest);
        project_->data=std::move(manifest);
        if (preview_ && player_.state()!=QProcess::NotRunning)
            writeJson(fs::path(preview_->filePath("audio-buses.json").toStdU16String()),{{"audio",project_->data.at("audio")}});
    }
}

void StudioWindow::saveProjectSettings(const fs::path& path,const Json& original,Json data) {
    if (!project_ || project_->manifest!=path) throw std::runtime_error("The active project changed");
    const auto lock=lockProjectSave(*project_);
    if (readJson(path)!=original)
        throw std::runtime_error(tr("Манифест изменился на диске. Откройте настройки заново.").toStdString());
    if (data==original) return;
    writeJson(path,data);
    project_->data=std::move(data);
    refreshInspector();
}

void StudioWindow::editProjectAchievements() {
    if (!project_) return;
    requireAssetComponent(*project_,achievementsPackage);
    const auto manifestPath=project_->manifest;
    const auto original=project_->data;
    const auto modules=original.value("modules",Json::object());
    const auto achievements=modules.value("achievements",Json::object());
    if (!achievements.empty() && achievements.value("version",0)!=1)
        throw std::runtime_error("Unsupported module version: achievements");
    const auto originalEntries=achievements.value("entries",Json::object());

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Настроить достижения"));
    dialog.resize(640,380);
    QFormLayout form(&dialog);
    QTableWidget entries(0,3,&dialog);
    entries.setObjectName("projectAchievements");
    entries.setHorizontalHeaderLabels({tr("ID достижения"),tr("Название"),tr("Переменная игры")});
    entries.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    for (const auto& [id,entry]:originalEntries.items()) {
        const auto row=entries.rowCount();
        entries.insertRow(row);
        entries.setItem(row,0,new QTableWidgetItem(string(id)));
        entries.setItem(row,1,new QTableWidgetItem(string(entry.value("title",std::string{}))));
        entries.setItem(row,2,new QTableWidgetItem(string(entry.value("variable",std::string{}))));
    }
    form.addRow(&entries);
    auto* entryButtons=new QHBoxLayout;
    QPushButton add(tr("Добавить достижение"),&dialog), remove(tr("Удалить строку"),&dialog);
    entryButtons->addWidget(&add);
    entryButtons->addWidget(&remove);
    entryButtons->addStretch();
    form.addRow(entryButtons);
    connect(&add,&QPushButton::clicked,&dialog,[&]{
        const auto row=entries.rowCount();
        entries.insertRow(row);
        entries.setItem(row,0,new QTableWidgetItem);
        entries.setCurrentCell(row,0);
        entries.editItem(entries.item(row,0));
    });
    connect(&remove,&QPushButton::clicked,&dialog,[&]{
        if (entries.currentRow()>=0) entries.removeRow(entries.currentRow());
    });
    QLabel error(&dialog);
    error.setWordWrap(true);
    error.setTextFormat(Qt::PlainText);
    form.addRow(&error);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        try {
            auto manifest=original;
            auto configured=Json::object();
            for (int row=0;row<entries.rowCount();++row) {
                const auto field=[&](int column) {
                    const auto* item=entries.item(row,column);
                    return item?item->text().trimmed():QString{};
                };
                const auto id=field(0).toStdString();
                if (id.empty() && field(1).isEmpty() && field(2).isEmpty()) continue;
                if (id.empty() || configured.contains(id))
                    throw std::runtime_error(tr("У каждого достижения должен быть уникальный ID.").toStdString());
                if (!manifest.contains("variables")) manifest["variables"]=Json::object();
                auto& variables=manifest.at("variables");
                auto variable=field(2);
                if (variable.isEmpty()) {
                    variable=QStringLiteral("achievement_")+field(0);
                    variable.replace(QRegularExpression("[^A-Za-z0-9_]"),"_");
                    const auto base=variable;
                    for (int suffix=2;variables.contains(variable.toStdString());++suffix)
                        variable=base+QLatin1Char('_')+QString::number(suffix);
                }
                const auto name=variable.toStdString();
                if (!variables.contains(name)) variables[name]=false;
                auto entry=originalEntries.value(id,Json::object());
                entry["variable"]=name;
                if (field(1).isEmpty()) entry.erase("title");
                else entry["title"]=field(1).toStdString();
                configured[id]=std::move(entry);
            }
            auto module=achievements;
            module["version"]=1;
            module["entries"]=std::move(configured);
            manifest["modules"]["achievements"]=std::move(module);
            validateGameplayModules(manifest);
            if (steamAppId(manifest)) (void)steamAchievementBindings(manifest);
            saveProjectSettings(manifestPath,original,std::move(manifest));
            dialog.accept();
        } catch (const std::exception& failure) { error.setText(studioDiagnostic(failure.what())); }
    });
    dialog.exec();
}

void StudioWindow::editProjectSteam() {
    if (!project_) return;
    const auto manifestPath=project_->manifest;
    const auto original=project_->data;
    const auto settings=original.value("steam",Json::object());
    const auto depots=settings.value("depots",Json::object());
    const bool hasAchievements=fs::is_regular_file(project_->asset(achievementsPackage.manifest()));
    if (hasAchievements) requireAssetComponent(*project_,achievementsPackage);
    const auto mappings=steamAchievementMappings(original);
    const auto targets=hasAchievements && original.value("modules",Json::object()).contains("achievements")?
        moduleActionTargets(original,"achievement.unlock"):std::vector<std::pair<std::string,std::string>>{};

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Настроить Steam"));
    dialog.resize(680,440);
    QFormLayout form(&dialog);
    QLineEdit app(&dialog), package(&dialog);
    app.setObjectName("steamAppId");
    package.setObjectName("steamSaveProfileId");
    if (settings.contains("appId")) app.setText(string(settings.at("appId").dump()));
    package.setText(string(original.value("packageName",std::string{})));
    package.setPlaceholderText("my-novel");
    form.addRow("Steam App ID",&app);
    form.addRow(tr("Идентификатор сохранений"),&package);
    constexpr std::array platforms{"windows","macos","linux"};
    constexpr std::array labels{"Windows Depot ID","macOS Depot ID","Linux Depot ID"};
    std::array<QLineEdit*,platforms.size()> depotFields{};
    for (std::size_t i=0;i<platforms.size();++i) {
        auto* field=new QLineEdit(&dialog);
        if (depots.contains(platforms[i])) field->setText(string(depots.at(platforms[i]).dump()));
        depotFields[i]=field;
        form.addRow(QString::fromLatin1(labels[i]),field);
    }
    QTableWidget entries(0,3,&dialog);
    entries.setObjectName("steamAchievements");
    entries.setHorizontalHeaderLabels({tr("ID достижения"),tr("Название"),"Steam API Name"});
    entries.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    for (const auto& [id,title]:targets) {
        const auto row=entries.rowCount();
        entries.insertRow(row);
        for (const auto& [column,value]:std::array{std::pair{0,id},std::pair{1,title}}) {
            auto* item=new QTableWidgetItem(string(value));
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            entries.setItem(row,column,item);
        }
        entries.setItem(row,2,new QTableWidgetItem(string(mappings.value(id,std::string{}))));
    }
    if (!targets.empty()) form.addRow(&entries);
    else {
        entries.hide();
        auto* note=new QLabel(hasAchievements?tr("Добавьте игровые достижения в одноимённом ассете."):
            tr("Для сопоставления установите ассет «Достижения»."),&dialog);
        note->setWordWrap(true);
        form.addRow(note);
    }
    QLabel error(&dialog);
    error.setWordWrap(true);
    error.setTextFormat(Qt::PlainText);
    form.addRow(&error);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        try {
            const auto readId=[](const QString& value,const QString& field) {
                bool ok=false;
                const auto id=value.toUInt(&ok);
                if (!ok || !id) throw std::runtime_error((field+": "+QObject::tr("Укажите положительный ID.")).toStdString());
                return id;
            };
            auto manifest=original;
            manifest["steam"]["appId"]=readId(app.text(),"Steam App ID");
            auto configuredDepots=Json::object();
            std::set<unsigned> usedDepots;
            for (std::size_t i=0;i<platforms.size();++i) {
                if (depotFields[i]->text().trimmed().isEmpty()) continue;
                const auto depot=readId(depotFields[i]->text(),QString::fromLatin1(labels[i]));
                if (!usedDepots.insert(depot).second) throw std::runtime_error(tr("У каждой платформы должен быть свой Depot ID.").toStdString());
                configuredDepots[platforms[i]]=depot;
            }
            manifest["steam"]["depots"]=std::move(configuredDepots);
            const auto slug=package.text().trimmed();
            const auto cloud=manifest.value("saveGame",false) || !manifest.value("saveMenu",std::string{}).empty() ||
                             !manifest.value("historyMenu",std::string{}).empty();
            static const QRegularExpression slugPattern("^[A-Za-z0-9._-]+$");
            if ((cloud || !slug.isEmpty()) && (!slugPattern.match(slug).hasMatch() || slug=="." || slug==".."))
                throw std::runtime_error(tr("Укажите идентификатор сохранений, например my-novel.").toStdString());
            if (!slug.isEmpty()) manifest["packageName"]=slug.toStdString();
            else manifest.erase("packageName");

            if (hasAchievements) {
                auto configured=Json::object();
                for (int row=0;row<entries.rowCount();++row) {
                    const auto api=entries.item(row,2)->text().trimmed();
                    if (!api.isEmpty()) configured[entries.item(row,0)->text().toStdString()]=api.toStdString();
                }
                manifest["steam"]["achievements"]=std::move(configured);
                if (manifest.value("modules",Json::object()).contains("achievements"))
                    for (auto& entry:manifest.at("modules").at("achievements").at("entries")) entry.erase("steam");
            }
            (void)steamAchievementBindings(manifest);
            saveProjectSettings(manifestPath,original,std::move(manifest));
            dialog.accept();
        } catch (const std::exception& failure) { error.setText(studioDiagnostic(failure.what())); }
    });
    dialog.exec();
}

void StudioWindow::chooseProject() {
    const auto path=QFileDialog::getOpenFileName(this,tr("Открыть проект"),pathString(projectsDirectory()),tr("Проект C Novel (*.cnproj)"));
    if (!path.isEmpty()) openProject(fs::path(path.toStdU16String()));
}

void StudioWindow::showProjectCreation(ProjectTemplate source) {
    projectCreation_->reset(projectsDirectory(),source);
    sceneToolbar_->hide();
    launcher_->showCreation();
    screens_->setCurrentWidget(launcher_);
    loadProjectList();
    projectCreation_->focusName();
}

void StudioWindow::createProject(const fs::path& directory,const std::string& name,const fs::path& folder,ProjectTemplate source) {
    const auto& info=projectTemplate(source);
    const auto root=resourceRoot();
    const auto templatePath=source==ProjectTemplate::Starter?root/info.resource:root/"Tutorials"/info.resource;
    if (!fs::is_regular_file(templatePath/"project.cnproj"))
        throw std::runtime_error(tr("В сборке отсутствует шаблон «%1».").arg(info.displayTitle()).toStdString());
    if (containsPath(root,directory/folder))
        throw std::runtime_error(tr("Выберите папку сохранения за пределами ресурсов Studio.").toStdString());
    if (project_ && !canLeaveProject()) return;
    if (directory==projectsDirectory()) ensureProjectsDirectory(directory);
    auto created=Project::create(directory,name,folder,templatePath,{.currentSceneFormat=true,.inheritPackageName=false});
    unloadProject();
    loadProject(std::move(created),{});
}

fs::path StudioWindow::projectsDirectory() const {
    return projectsDirectory_.empty()?defaultProjectsDirectory():projectsDirectory_;
}

void StudioWindow::recentProjects() {
    recent_->clear();
    QSettings settings;
    for (const auto& path : settings.value("recentProjects").toStringList()) {
        try {
            const auto project=Project::open(fs::path(path.toStdU16String()));
            recent_->addAction(string(project.name()),this,[this,path]{
                run([&]{ openProject(fs::path(path.toStdU16String())); });
            })->setToolTip(path);
        } catch (const std::exception&) {}
    }
    if (recent_->isEmpty()) recent_->addAction(tr("Список пуст"))->setEnabled(false);
}

void StudioWindow::editSettings() {
    QSettings settings;
    bool accepted=false;
    const auto size=QInputDialog::getInt(this,tr("Настройки"),tr("Размер шрифта редактора"),
                                         settings.value("editorFontSize",12).toInt(),11,21,1,&accepted);
    if (!accepted) return;
    settings.setValue("editorFontSize",size);
    auto font=QApplication::font();
    font.setPointSize(size);
    QApplication::setFont(font);
}

void StudioWindow::writeDraft() {
    if (!project_) return;
    for (const auto& [id,entry] : documents_) {
        if (pendingProjectSave_) {
            const auto planned=pendingProjectSave_->scenes.find(id);
            if (planned!=pendingProjectSave_->scenes.end()) {
                if (entry.document.data!=planned->second.snapshot)
                    writeJson(draftPath(*project_,id),{{"base",planned->second.disk},{"scene",entry.document.data}});
                continue;
            }
        }
        if (sceneNeedsSave(entry.document))
            writeJson(draftPath(*project_,id),{{"base",entry.document.baseRevision()},{"scene",entry.document.data}});
        else clearDraft(id);
    }
}

void StudioWindow::clearDraft(const std::string& id) {
    if (!project_) return;
    std::error_code error;
    fs::remove(draftPath(*project_,id),error);
}

void StudioWindow::openScene(const std::string& id) {
    if (!project_ || id.empty()) return;
    loadSceneTab(id);
    const auto group=sceneId_.empty()?0:workspace_->layout().groupWith(sceneTab(sceneId_));
    workspace_->open(sceneTab(id),group?group:workspace_->layout().editorGroup());
}

void StudioWindow::openAsset(const std::string& id) {
    const auto tab="asset:"+id;
    loadAssetTab(tab);
    workspace_->open(tab,workspace_->layout().editorGroup());
}

void StudioWindow::loadAssetTab(const std::string& tab) {
    if (assetEditors_.contains(tab)) return;
    const auto path=project_->asset(tab.substr(6));
    if (path.extension()!=".novel" && path.extension()!=".rml" && path.extension()!=".ui" && path.extension()!=".rcss" &&
        path.extension()!=".lua" && path.extension()!=".prefab" && path.extension()!=".blueprint" && !path.filename().string().ends_with(novelCastSuffix))
        throw std::runtime_error("Unknown editable asset");
    auto* editor=new AssetEditor(path,*project_,workspace_,resourceRoot()/"Fonts/UI");
    const auto title=QFileInfo(pathString(path)).fileName();
    editor->changed=[this,tab,editor,title]{
        workspace_->setTitle(tab,title+(editor->dirty()?" *":""));
        for (const auto& [id,entry]:documents_)
            if (id!=sceneId_ && std::ranges::find(entry.uiAssets,tab)!=entry.uiAssets.end())
                refreshSceneTabTitle(id);
        refreshInspector();
        if (editor->path.extension()==".rcss") {
            refreshUiEditors();
            if (preview_) previewStyleTimer_.start();
        }
        if (document_ && editor->path.filename().string().ends_with(novelCastSuffix) && !editor->dirty())
            refreshSceneUi(documents_.at(sceneId_),true);
    };
    editor->openStyle=[this](const fs::path& path){ run([&]{ openAsset(path.lexically_relative(project_->root()).generic_string()); }); };
    editor->editStyle=[this](const fs::path& path,const std::string& before,const std::string& after){
        run([&]{
            if (path.extension()!=".rcss" || !containsPath(project_->root()/"Assets",path))
                throw std::runtime_error("Choose a shared RCSS file in Assets");
            const auto tab="asset:"+path.lexically_relative(project_->root()).generic_string();
            loadAssetTab(tab);
            auto* style=assetEditors_.at(tab);
            if (style->source()!=before || style->baseSource()!=readText(path))
                throw std::runtime_error("The style changed. Review the current rule before applying the edit.");
            style->replaceSource(after);
        });
    };
    editor->sourceOverrides=[this]{ return uiSourceOverrides(); };
    editor->playNovel=[this,editor]{ run([this,editor]{ playNovel(true,editor); }); };
    editor->editNovelDelivery=[this,editor](int line) { run([&]{ editNovelDelivery(*editor,line); }); };
    editor->chooseNovelAccent=[this] {
        std::string chosen;
        run([&] {
            const auto styles=novelTextStyles(project_->data);
            QStringList names;
            for (const auto& [name,color]:styles) names << string(name);
            bool accepted=false;
            const auto id=QInputDialog::getItem(this,tr("Цвет фрагмента"),tr("Стиль — выберите или введите имя"),
                                                names,0,true,&accepted).trimmed().toStdString();
            if (!accepted || id.empty()) return;
            if (!styles.contains(id)) {
                const auto color=QColorDialog::getColor(QColor("#F2A4C5"),this,tr("Цвет фрагмента"));
                if (!color.isValid()) return;
                auto manifest=project_->data;
                manifest["novelTextStyles"][id]=color.name().toStdString();
                novelTextStyles(manifest);
                saveNovelSettings(std::move(manifest));
            }
            chosen=id;
        });
        return chosen;
    };
    editor->previewNovelLine=[this,editor](int line,bool still) {
        try { playNovel(false,editor,line,still); }
        catch (const std::exception& error) { editor->showNovelMessage(studioDiagnostic(error.what())); }
    };
    workspace_->registerTab(tab,title,editor);
    assetEditors_.emplace(tab,editor);
}

UiSources StudioWindow::uiSourceOverrides() const {
    UiSources result;
    for (const auto& [id,editor] : assetEditors_)
        if (editor->dirty() && (editor->path.extension()==".ui" || editor->path.extension()==".rml" || editor->path.extension()==".rcss"))
            result.emplace(fs::weakly_canonical(editor->path),editor->source());
    return result;
}

void StudioWindow::refreshUiEditors() {
    for (const auto& [id,editor] : assetEditors_) editor->refreshUi();
    for (const auto& [id,entry] : documents_) if (entry.uiPage)
        for (int i=0;i<entry.uiPage->count();++i) static_cast<UiEditor*>(entry.uiPage->widget(i))->refresh();
}

void StudioWindow::sendPreviewStyles() {
    if (!preview_ || !project_ || previewStopping_ || player_.state()==QProcess::NotRunning) return;
    auto styles=Json::object();
    for (const auto& [id,editor]:assetEditors_) {
        if (editor->path.extension()!=".rcss") continue;
        const auto path=editor->path.lexically_relative(project_->root());
        styles[path.generic_string()]=editor->source();
    }
    const auto session=fs::path(preview_->path().toStdU16String());
    writeJson(session/"ui-style-request.json",{{"id",++previewStyleRevision_},{"styles",styles}});
}

void StudioWindow::createUiAsset() {
    if (!project_) throw std::runtime_error("Откройте проект");
    const QStringList names{tr("RPG UI"),tr("Visual Novel UI"),tr("Radio UI"),tr("Главное меню"),tr("Visual Novel View")};
    bool accepted=false;
    const auto type=QInputDialog::getItem(this,tr("Документ UI"),tr("Роль"),names,0,false,&accepted);
    if (!accepted) return;
    const auto index=names.indexOf(type);
    const std::array<std::string,5> templates{"hud","dialogue","radio","start-menu","novel-view"};
    const auto folder=project_->root()/"Assets"/"UI";
    const auto selected=QFileDialog::getSaveFileName(this,tr("Создать документ UI"),
        pathString(folder/(templates.at(index)+".ui")),tr("Документ UI (*.ui)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (selected.isEmpty()) return;
    auto file=fs::path(selected.toStdU16String());
    if (file.extension()!=".ui") file+=".ui";
    const auto name=file.lexically_relative(project_->root()).generic_string();
    file=project_->asset(name);
    if (fs::exists(file)) throw std::runtime_error("Выберите новое имя документа UI");
    if (templates.at(index)=="novel-view") writeText(file,defaultNovelView(file).source);
    else {
        const auto source=resourceRoot()/"Ui-Templates";
        const auto stylesheet=file.parent_path()/"game-ui.rcss";
        if (!fs::exists(stylesheet)) writeText(stylesheet,readText(source/"game-ui.rcss"));
        writeText(file,readText(source/(templates.at(index)+".ui")));
    }
    openAsset(name);
}

void StudioWindow::createNovelAsset() {
    if (!project_) throw std::runtime_error("Откройте проект");
    const auto folder=project_->root()/"Assets"/"Novels";
    fs::create_directories(folder);
    const auto selected=QFileDialog::getSaveFileName(this,tr("Создать сценарий новеллы"),
        pathString(folder/"Story.novel"),tr("Новелла C-Novel (*.novel)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (selected.isEmpty()) return;
    auto file=fs::path(selected.toStdU16String());
    if (file.extension()!=".novel") file+=".novel";
    const auto asset=file.lexically_relative(project_->root()).generic_string();
    file=project_->asset(asset);
    if (fs::exists(file)) throw std::runtime_error("Выберите новое имя сценария");
    const auto texts=uiTranslations(project_->root(),project_->language());
    const auto line=texts.value("First line.",project_->language()=="ru"?std::string{"Первая реплика."}:std::string{"First line."});
    writeText(file,"label start:\n    "+Json(line).dump()+"\n    return\n");
    openAsset(asset);
}

void StudioWindow::createLuaScript(const std::string& target) {
    if (!project_) throw std::runtime_error("Откройте проект");
    const auto* node=target.empty()?nullptr:findNode(document_->data.at("objects"),target);
    const bool gameplay=!node || scriptMode(node->at("script"))==ScriptMode::Gameplay;
    const auto root=project_->root()/scriptAssetsDirectory;
    fs::create_directories(root);
    const auto selected=QFileDialog::getSaveFileName(this,tr("Создать скрипт Lua"),
        pathString(root/(gameplay?"Gameplay.lua":"Behavior.lua")),tr("Lua (*.lua)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (selected.isEmpty()) return;
    auto file=fs::path(selected.toStdU16String());
    if (file.extension()!=".lua") file+=".lua";
    const auto relative=file.lexically_relative(project_->root()).generic_string();
    file=project_->asset(relative);
    if (!containsPath(root,file) || fs::exists(file)) throw std::runtime_error("Выберите новое имя в Assets/Scripts");
    writeText(file,gameplay?R"(local script = {}

function script:on_start(context)
end

function script:on_event(context, event)
    -- In a UI button: data-action="script_event <object-id> <event>"
    -- Return game/scene changes or load_scene. Context holds the current values.
end

return script
)":R"(local behavior = {}

function behavior:on_start()
end

function behavior:on_player_detected(event)
end

function behavior:on_damage(event)
end

function behavior:on_death(event)
end

function behavior:fixed_update(context, dt)
    return "wait"
end

return behavior
)");
    if (!target.empty()) {
        auto component=node->at("script");
        component["asset"]=relative;
        setObjectComponent(*project_,*document_,target,"script",component);
        refreshMap();
    }
    openAsset(relative);
}

void StudioWindow::saveObjectPrefab(const std::string& target) {
    if (!project_ || !document_) return;
    const auto* node=findNode(document_->data.at("objects"),target);
    if (!node) throw std::runtime_error("Выберите Object");
    const auto definition=prefabFromObject(*node);
    const auto folder=project_->root()/"Assets"/"Prefabs";
    fs::create_directories(folder);
    const auto selected=QFileDialog::getSaveFileName(this,tr("Сохранить Prefab"),
        pathString(folder/"Object.prefab"),tr("Prefab (*.prefab)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (selected.isEmpty()) return;
    auto file=fs::path(selected.toStdU16String());
    if (file.extension()!=".prefab") file+=".prefab";
    const auto asset=file.lexically_relative(project_->root()).generic_string();
    file=project_->asset(asset);
    if (fs::exists(file)) throw std::runtime_error("Выберите новое имя Prefab");
    writeJson(file,definition);
    document_->change([&](Json& scene){
        (*findNode(scene.at("objects"),target))["prefab"]={{"asset",asset},{"baseline",definition.at("object")}};
    });
    refreshMap();
}

void StudioWindow::addObjectPrefab(const std::string& asset) {
    const auto definition=objectPrefab(*project_,asset);
    Json fields=definition;
    fields["prefab"]={{"asset",asset},{"baseline",definition}};
    addSceneNode("Object",definition.value("name",fs::path(asset).stem().string()),std::move(fields));
}

Document StudioWindow::readSceneDocument(const std::string& id,bool reportRecovery) {
    Document document(project_->scenePath(id),[this,&id](Json& scene){
        decodeSceneAsset(scene);
        loadMapAssetDrafts(*project_,scene);
        const auto reference=mapReferencePath(id);
        if (fs::is_regular_file(reference)) scene["editorMapReferences"]=readJson(reference);
    });
    const auto draft=draftPath(*project_,id);
    if (fs::is_regular_file(draft)) {
        try {
            const auto state=readJson(draft);
            if (state.value("base",std::string{})==document.baseRevision() && state.contains("scene")) {
                if (!state.at("scene").at("objects").is_array()) throw std::runtime_error("Invalid scene draft");
                document.change([&](Json& data){
                    data=state.at("scene");
                    normalizeTileObjects(data.at("objects"));
                    normalizeMechanicObjects(data.at("objects"));
                });
                if (reportRecovery) statusBar()->showMessage(tr("Восстановлен черновик %1").arg(string(id)));
            }
        } catch (const std::exception& error) { reportError(error.what()); }
    }
    const auto editorState=project_->root()/".cnovels"/"QtEditor"/(QUrl::toPercentEncoding(string(id)).toStdString()+".json");
    if (fs::exists(editorState)) try {
        const auto state=readJson(editorState);
        document.editorHidden=state.at("hidden").get<std::set<std::string>>();
        document.editorLocked=state.at("locked").get<std::set<std::string>>();
    } catch (const std::exception& error) { reportError(error.what()); }
    return document;
}

void StudioWindow::loadSceneTab(const std::string& id) {
    if (!documents_.contains(id)) addSceneTab(id,readSceneDocument(id,true));
}

void StudioWindow::addSceneTab(const std::string& id,Document document) {
    std::optional<Map2D> map;
    run([&]{ map=loadWorld(*project_,document); });
    auto* page=new QStackedWidget(workspace_);
    auto* canvas=new MapCanvas(page);
    page->addWidget(canvas);
    canvas->setProperty("sceneId",string(id));
    canvas->showMapGeometry(mapGeometry_->isChecked());
    canvas->showCombatGuides(combatGuides_->isChecked());
    if (id==previewCombatScene_) canvas->setCombatPreview(previewCombat_);
    const auto* mapNode=editingMap(document);
    if (mapNode) document.editorMap=mapNode->at("id");
    const auto empty=Json::array();
    canvas->setMap(std::move(map),mapNode?sceneMapChildren(document.data.at("objects"),*mapNode):empty,
                   true,document.editorHidden,document.editorLocked);
    canvas->setRootGizmos(document.data,mapNode);
    bindMapCanvas(id,canvas);
    workspace_->registerTab(sceneTab(id),pathString(document.path.filename()),page);
    auto& stored=editSession_.attach(id,std::move(document));
    auto& entry=documents_.emplace(id,SceneTab{stored,canvas,page}).first->second;
    refreshSceneUi(entry);
    refreshSceneTabTitle(id);
}

void StudioWindow::bindMapCanvas(const std::string& id,MapCanvas* canvas) {
    canvas->onSelect=[this,id](const std::string& node){ activateTab(sceneTab(id)); selectObject(node); };
    canvas->onToggleSelect=[this,id](const std::string& node){ activateTab(sceneTab(id)); toggleObjectSelection(node); };
    canvas->onDeleteSelection=[this,id,canvas]{
        run([&]{
            if (canvas==visualCanvas_) {
                if (visualPlanning_) {
                    if (visualRoomEditing()) paintRoomPlan(canvas,{},Qt::NoModifier,true);
                } else eraseVisualSelection();
                return;
            }
            activateTab(sceneTab(id));
            const auto* map=editingMap(*document_);
            if (!map) return;
            auto selected=document_->selection();
            const auto children=sceneMapChildren(document_->data.at("objects"),*map);
            std::erase_if(selected,[&](const auto& object){ return !findNode(children,object); });
            if (!selected.empty()) editHierarchy(HierarchyCommand::Delete,selected,"scene");
        });
    };
    canvas->onPrepareMove=[this,id,canvas](const std::string& node)->std::optional<SceneObjectMove> {
        const auto scene=documents_.find(id);
        if (!project_ || scene==documents_.end() || !canvas->world()) return std::nullopt;
        try { return prepareSceneObjectMove(*project_,scene->second.document,*canvas->world(),node,true); }
        catch (const std::exception& error) { reportError(error.what()); return std::nullopt; }
    };
    canvas->onMove=[this,id](const std::string& node,double x,double y){
        run([&]{
            activateTab(sceneTab(id));
            if (moveSceneObject(*project_,*document_,node,x,y)) refreshMap();
        });
    };
    canvas->onGridStart=[this,id,canvas](Qt::KeyboardModifiers mods) {
        using Gesture=MapCanvas::GridGesture;
        if (sceneId_!=id || activeAsset_ || !canvas->world()) return Gesture::None;
        if (canvas==visualCanvas_) {
            if (objectTool_!=ObjectTool::Off)
                return objectTool_==ObjectTool::Brush?Gesture::Stroke:Gesture::Rectangle;
            if (visualPlanning_) {
                if (!visualRoomEditing()) return Gesture::None;
                const auto tool=visualRoomPanel_->tool();
                if (tool==RoomPanel::Fill) return Gesture::None;
                return tool==RoomPanel::Rectangle || tool==RoomPanel::ZoneRectangle || tool==RoomPanel::Select?
                    Gesture::Rectangle:Gesture::Stroke;
            }
            if (!visualPaintLayer() || mods.testFlag(Qt::ShiftModifier)) return Gesture::None;
            const bool brush=mods.testFlag(Qt::AltModifier) || visualBrushAvailable();
            switch (visualTool()) {
            case MapTool::Brush: return brush?Gesture::Stroke:Gesture::None;
            case MapTool::Erase: return Gesture::Stroke;
            case MapTool::Rectangle: return brush?Gesture::Rectangle:Gesture::None;
            case MapTool::Select: return Gesture::Rectangle;
            default: return Gesture::None;
            }
        }
        if (!canvas->world()->room || selectedTileLayer()) return Gesture::None;
        if (roomPanel_->mode()!=RoomPanel::Plan) return Gesture::None;
        const auto* group=workspace_->layout().group(workspace_->layout().groupWith("rooms"));
        if (!group || group->selected!="rooms") return Gesture::None;
        return roomPanel_->tool()==RoomPanel::Rectangle?Gesture::Rectangle:Gesture::Stroke;
    };
    canvas->onGridStroke=[this,id,canvas](const std::vector<RoomCell>& cells,Qt::KeyboardModifiers mods){
        run([&]{
            if (sceneId_!=id || activeAsset_ || !canvas->world() || cells.empty()) return;
            if (canvas==visualCanvas_ && objectTool_!=ObjectTool::Off) { finishVisualObjectStroke(cells); return; }
            if (canvas==visualCanvas_ && !visualPlanning_) { finishVisualStroke(cells,mods); return; }
            paintRoomPlan(canvas,cells,mods);
        });
    };
    canvas->onRoomFurnitureGhost=[this,id,canvas](const fs::path& file,RoomCell cell)->std::optional<MapCanvas::RoomGhost>{
        if (canvas==visualCanvas_ || !project_ || sceneId_!=id || !canvas->world() ||
            !containsPath(project_->root(),file)) return std::nullopt;
        try {
            const auto definition=readJson(file);
            const auto orientation=furnitureOrientation(*project_,definition);
            const auto& view=definition.at("views").at(orientation);
            const auto& map=*canvas->world();
            const auto cells=furnitureCells(definition,orientation);
            const auto placement=furniturePosition(map,furnitureKind(definition),cells,
                {float(cell.x*map.tileWidth),float(cell.y*map.tileHeight)});
            const auto box=placement.footprint;
            const auto width=view.value("width",box.w),height=view.value("height",box.h);
            const auto offset=view.value("offset",Json::array({(box.w-width)/2,box.h-height}));
            auto problem=std::string(placement.problem);
            const auto relative=file.lexically_relative(project_->root()).generic_string();
            const auto other=map.tileWidth==16?"/Furniture/32/":"/Furniture/16/";
            if (relative.find(other)!=std::string::npos) problem=tr("Предмет для другого размера сетки").toStdString();
            return MapCanvas::RoomGhost{
                {{box.x+offset[0].get<float>(),box.y+offset[1].get<float>(),width,height},
                 project_->asset(view.at("image")),box.y+box.h,{},view.value("flipX",false)},box,std::move(problem)};
        } catch (const std::exception&) { return std::nullopt; }
    };
    canvas->onRoomFurnitureDrop=[this,id,canvas](const fs::path& file,RoomCell cell){
        run([&]{
            if (canvas==visualCanvas_ || !project_ || sceneId_!=id || !canvas->world() ||
                !containsPath(project_->root(),file)) return;
            const auto& map=*canvas->world();
            const SDL_FPoint point{float(cell.x*map.tileWidth),float(cell.y*map.tileHeight)};
            const auto asset=file.lexically_relative(project_->root()).generic_string();
            placeFurnitureAsset(*project_,*document_,asset,QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString(),point);
            refreshMap();
        });
    };
    canvas->onTile=[this,id,canvas](int x,int y,Qt::KeyboardModifiers mods){
        if (canvas==visualCanvas_) {
            if (sceneId_==id) run([&]{
                if (visualPlanning_) {
                    if (visualRoomEditing() && visualRoomPanel_->tool()==RoomPanel::Fill)
                        paintRoomPlan(canvas,{{x,y}},mods);
                } else if (visualRoomEditing()) paintRoomMaterial({x,y});
                else visualTileClick({x,y},mods);
            });
            return true;
        }
        const auto scene=documents_.find(id);
        if (scene==documents_.end() || !canvas->world()) return false;
        const auto& world=*canvas->world();
        const auto* chosen=selectedTileLayer();
        const bool generated=world.room && !chosen;
        if (chosen && (!chosen->value("enabled",true) || document_->isEditorHidden(document_->selected) ||
                       document_->editorLocked.contains(document_->selected))) return false;
        if (generated && sceneId_==id) {
            const auto* panel=workspace_->layout().group(workspace_->layout().groupWith("rooms"));
            const bool active=panel&&panel->selected=="rooms";
            if (roomPanel_->mode()==RoomPanel::Furniture && roomPlace_) {
                roomPlace_=false;
                const auto asset=roomPanel_->furnitureAsset();
                if (!asset.empty()) canvas->onRoomFurnitureDrop(project_->asset(asset),{x,y});
                return true;
            }
            if (active && roomPanel_->mode()==RoomPanel::Finish && !roomPanel_->manual()) {
                roomWall_=world.room->wallAt(x,y,world.columns);
                const auto cell=roomWall_.value_or(world.room->atMapCell(x,y));
                if (world.room->plan.walkable(cell)) roomZone_=world.room->plan.zone(cell);
                refreshRoomPanel();
                return true;
            }
        }
        const bool roomFinish=generated&&roomPanel_->mode()==RoomPanel::Finish&&roomPanel_->manual();
        const bool sample=mods.testFlag(Qt::ShiftModifier);
        if (!tileMapSelected(scene->second.document)) return false;
        const auto* group=workspace_->layout().group(workspace_->layout().groupWith("tiles"));
        if ((!group || group->selected!="tiles") && !roomFinish) return false;
        activateTab(sceneTab(id));
        const auto layer=generated?(world.room->wallAt(x,y,world.columns)?"walls":world.room->plan.walkable(world.room->atMapCell(x,y))?"floor":""):
            chosen?chosen->at("id").get<std::string>():tileLayer_->currentData().toString().toStdString();
        if (layer.empty()) return false;
        if (!chosen && !generated)
            for (const auto* layers:{&world.back,&world.front})
                if (const auto item=std::ranges::find(*layers,layer,&TileLayer::name);item!=layers->end() && item->authored)
                    return false;
        const auto gid=tileBrush_;
        const auto& map=*canvas->world();
        if (x<0 || y<0 || x>=map.columns || y>=map.rows) return true;
        run([&]{
            if (sample) {
                for (const auto* layers : {&map.back,&map.front})
                    for (const auto& entry : *layers)
                        if (entry.name==layer && x<entry.width && y<entry.height)
                            setTileBrush(entry.cells.at(y*entry.width+x));
                return;
            }
            paintTile(*project_,*document_,layer,x,y,mods.testFlag(Qt::AltModifier)?0:gid);
            refreshMap();
        });
        return true;
    };
}

void StudioWindow::paintRoomPlan(MapCanvas* canvas,const std::vector<RoomCell>& cells,Qt::KeyboardModifiers mods,
                                bool eraseSelection) {
    if (!canvas->world() || !canvas->world()->room || (cells.empty() && !eraseSelection)) return;
    if (canvas!=visualCanvas_ && selectedTileLayer()) return;
    const auto& world=*canvas->world();
    const auto& room=*world.room;
    const auto& plan=room.plan;
    const auto* panel=canvas==visualCanvas_?visualRoomPanel_:roomPanel_;
    const auto tool=eraseSelection?RoomPanel::Erase:panel->tool();
    const QRect planBounds(roomSidePadding,roomTopPadding,plan.columns,plan.rows);
    const auto selection=canvas->tileSelection();
    const auto bounds=selection.isValid()?planBounds.intersected(selection):planBounds;
    const auto area=[&]{
        if (eraseSelection) return bounds.intersected(selection);
        const auto a=cells.front(),b=cells.back();
        return QRect(QPoint(a.x,a.y),QPoint(b.x,b.y)).normalized();
    };
    if (tool==RoomPanel::Select) {
        canvas->setTileSelection(area().intersected(planBounds));
        return;
    }
    roomWall_.reset();
    if (tool==RoomPanel::Opening) {
        const auto point=cells.back();
        const auto base=room.wallAt(point.x,point.y,world.columns);
        const auto cell=base.value_or(room.atMapCell(point.x,point.y));
        if (!plan.walkable(cell) || plan.walkable({cell.x,cell.y-1})) return;
        changeRoom([&](Json& layout){
            auto openings=layout.value("openings",Json::array());
            const Json entry=Json::array({cell.x,cell.y});
            const auto old=std::find(openings.begin(),openings.end(),entry);
            if (old==openings.end()) openings.push_back(entry);
            else openings.erase(old);
            layout["openings"]=std::move(openings);
        });
        return;
    }
    const bool erase=tool==RoomPanel::Erase || mods.testFlag(Qt::AltModifier);
    const auto zone=erase?std::string{}:panel->zone();
    const auto index=[&](RoomCell cell){return cell.y*plan.columns+cell.x;};
    changeRoom([&](Json& layout){
        auto& floor=layout.at("floor");
        auto stones=plan.masonry;
        if (tool==RoomPanel::Fill) {
            const auto point=cells.front();
            const auto start=room.atMapCell(point.x,point.y);
            const auto from=plan.zone(start);
            if (!bounds.contains(point.x,point.y) || stones.contains(start) || from==zone) return;
            std::vector<RoomCell> queue{point};
            floor[index(start)]=zone;
            for (std::size_t next=0;next<queue.size();++next) {
                const auto [x,y]=queue[next];
                for (const auto neighbor:{RoomCell{x-1,y},RoomCell{x+1,y},RoomCell{x,y-1},RoomCell{x,y+1}}) {
                    if (!bounds.contains(neighbor.x,neighbor.y)) continue;
                    const auto cell=room.atMapCell(neighbor.x,neighbor.y);
                    auto& current=floor[index(cell)];
                    if (stones.contains(cell) || current.get_ref<const std::string&>()!=from) continue;
                    current=zone;
                    queue.push_back(neighbor);
                }
            }
            return;
        }
        const auto paint=[&](RoomCell at){
            if (!bounds.contains(at.x,at.y)) return;
            const auto cell=room.atMapCell(at.x,at.y);
            if (tool==RoomPanel::ZoneRectangle) {
                if (!zone.empty() && plan.walkable(cell)) floor[index(cell)]=zone;
                return;
            }
            if (eraseSelection && !plan.walkable(cell)) return;
            if (tool==RoomPanel::Stone && !erase) stones.insert(cell);
            else stones.erase(cell);
            floor[index(cell)]=stones.contains(cell)?std::string{}:zone;
        };
        if (eraseSelection || tool==RoomPanel::Rectangle || tool==RoomPanel::ZoneRectangle) {
            const auto rectangle=area().intersected(bounds);
            for (int y=rectangle.top();y<=rectangle.bottom();++y)
                for (int x=rectangle.left();x<=rectangle.right();++x) paint({x,y});
        } else for (const auto cell:cells) paint(cell);
        if (stones!=plan.masonry) {
            layout["masonry"]=Json::array();
            for (const auto cell:stones) layout["masonry"].push_back({cell.x,cell.y});
        }
    });
}

UiState StudioWindow::novelCanvasPreview(const Json& scene,const Json& novel) const {
    const auto story=novel.at("asset").get<std::string>();
    const auto path=project_->asset(story);
    const auto draft=assetEditors_.find("asset:"+story);
    const auto program=compileProjectNovel(draft==assetEditors_.end()?readText(path):draft->second->source(),path,project_->data);
    auto cast=readProjectNovelCast(*project_);
    if (const auto* canvas=novelViewCanvas(scene.at("objects"),novel)) {
        const auto source=canvas->value("novelView",Json::object()).value("cast",std::string{});
        const auto editor=assetEditors_.find("asset:"+source);
        const std::optional<std::string> content=editor==assetEditors_.end()?std::nullopt:std::optional{editor->second->source()};
        cast=readNovelView(*project_,*canvas,content?&*content:nullptr);
    }
    const auto mode=novelMode(novel.value("mode",std::string{"modal"}));
    const auto strings=uiTranslations(project_->root(),project_->language());
    const auto translate=[&strings](const std::string& value){ return strings.value(value,value); };
    const auto textStyles=novelTextStyles(project_->data);
    auto game=variableDefaults(project_->data);
    auto local=variableDefaults(scene);
    auto profile=novelProfileDefaults(project_->data);
    const auto translateLine=[&](const std::string& value,const std::string& id) {
        const auto text=id.empty()?translate(value):strings.value("novel."+id,translate(value));
        return formatNovelMarkup(text,novelTextArguments(value,game,local),textStyles);
    };
    NovelSession session(program,novel.value("entry",std::string{}));
    UiState sample;
    for (int i=0;i<2;++i) {
        session.advance(program,game,local,&profile);
        const auto& frame=session.frame();
        if (i==0 || frame.wait==NovelFrame::Wait::Line || frame.wait==NovelFrame::Wait::Input)
            applyNovelFrame(sample,*project_,frame,mode,translate,cast,translateLine);
        if (frame.wait!=NovelFrame::Wait::Line) break;
        sample.novelMessages.push_back(novelMessage(*project_,cast,program,{frame.speaker,frame.text,false,frame.speakerId},translate,
            [&translateLine,&frame](const auto& entry){return translateLine(entry.text,frame.textKey);}));
    }
    sample.novelPlaybackAvailable=mode!=NovelMode::Overlay;
    sample.hasHistoryMenu=project_->data.contains("historyMenu");
    sample.novelCanRollback=sample.novelMessages.size()>1;
    return sample;
}

void StudioWindow::refreshSceneUi(SceneTab& entry,bool refreshPreview) {
    const auto& scene=entry.document.data;
    std::vector<std::string> tabs;
    std::map<std::string,const Json*> novelViews;
    const auto previousCanvases=std::exchange(entry.canvasAssets,{});
    {
        const auto visit=[&](auto& self,const Json& nodes)->void {
            for (const auto& node : nodes) {
                const auto asset=node.value("asset",std::string{});
                if (sceneObjectType(node)=="VisualNovel") {
                    const auto canvas=node.value("viewCanvas",std::string{});
                    if (!canvas.empty()) novelViews.try_emplace(canvas,&node);
                }
                if (sceneObjectType(node)=="Interface" && !asset.empty()) {
                    const auto extension=fs::path(asset).extension();
                    if (extension==".ui" || extension==".rml") run([&]{
                        const auto file=project_->asset(asset);
                        const auto tab="asset:"+file.lexically_relative(project_->root()).generic_string();
                        loadAssetTab(tab);
                        entry.canvasAssets.emplace(node.at("id").get<std::string>(),tab);
                        if (std::ranges::find(tabs,tab)==tabs.end()) tabs.push_back(tab);
                    });
                }
                if (node.contains("children")) self(self,node.at("children"));
            }
        };
        visit(visit,scene.at("objects"));
    }
    if (tabs==entry.uiAssets && entry.canvasAssets==previousCanvases && !refreshPreview) return;
    const bool showingUi=entry.uiPage && entry.page->currentWidget()==entry.uiPage;
    delete std::exchange(entry.uiPage,nullptr);
    entry.uiAssets=std::move(tabs);
    if (entry.uiAssets.empty()) return;

    auto* editors=new QTabWidget(entry.page);
    editors->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    editors->setObjectName("sceneUiDocuments");
    editors->tabBar()->hide();
    const auto resolution=sceneResolution(sceneCamera(scene.at("objects"),editingMap(entry.document)));
    UiBackground background;
    const auto backdrop=scene.value("backgroundScene",std::string{});
    if (!backdrop.empty()) run([&]{
        const auto found=documents_.find(backdrop);
        background=uiBackground(*project_,scene,found==documents_.end()?
            project_->readScene(backdrop):found->second.document.data);
    });
    for (const auto& tab : entry.uiAssets) {
        auto* asset=assetEditors_.at(tab);
        auto* view=asset->createUiView(*project_,resourceRoot()/"Fonts/UI",editors);
        std::optional<UiState> novelPreview;
        const auto bound=std::ranges::find_if(novelViews,[&](const auto& link){
            const auto canvas=entry.canvasAssets.find(link.first);
            return canvas!=entry.canvasAssets.end() && canvas->second==tab;
        });
        if (bound!=novelViews.end()) run([&]{ novelPreview=novelCanvasPreview(scene,*bound->second); });
        view->setScenePreview(resolution,background,variableDefaults(scene),std::move(novelPreview));
        view->attachInspector(*inspectorDock_);
        view->canvasSelection=[this,view](const QString& path){
            if (!document_) return;
            const auto& scene=documents_.at(sceneId_);
            if (!scene.uiPage || scene.uiPage->currentWidget()!=view) return;
            const auto& asset=scene.uiAssets.at(scene.uiPage->currentIndex());
            const auto selected=scene.canvasAssets.find(document_->selected);
            if (selected!=scene.canvasAssets.end() && selected->second==asset) {
                selectUiElement(selected->first,path);
                return;
            }
            const auto found=std::ranges::find_if(scene.canvasAssets,[&](const auto& canvas){ return canvas.second==asset; });
            if (found!=scene.canvasAssets.end()) selectUiElement(found->first,path);
        };
        view->hierarchyChanged=[this,view](const QString& path){
            if (!document_ || activeAsset_) return;
            const auto selected=rpgHierarchy_->selectedElement();
            for (const auto& [id,asset] : documents_.at(sceneId_).canvasAssets) {
                if (canvasEditor(id)!=view) continue;
                rpgHierarchy_->refreshCanvas(id);
                if (selected.first==id || (document_->selected==id && !path.isEmpty())) selectUiElement(id,path);
            }
        };
        editors->addTab(view,QFileInfo(pathString(asset->path)).fileName());
    }
    entry.uiPage=editors;
    entry.page->addWidget(editors);
    if (showingUi || !entry.canvas->world()) {
        const auto& nodes=scene.at("objects");
        const auto active=std::ranges::find_if(nodes,[&](const Json& node){
            const auto& id=node.at("id").get_ref<const std::string&>();
            return entry.canvasAssets.contains(id) && sceneCanvasVisible(entry.document,id);
        });
        if (active!=nodes.end()) {
            const auto& asset=entry.canvasAssets.at(active->at("id").get_ref<const std::string&>());
            editors->setCurrentIndex(std::ranges::find(entry.uiAssets,asset)-entry.uiAssets.begin());
            entry.page->setCurrentWidget(editors);
        }
    }
}

UiEditor* StudioWindow::canvasEditor(const std::string& id) const {
    if (!document_) return nullptr;
    const auto& scene=documents_.at(sceneId_);
    const auto asset=scene.canvasAssets.find(id);
    if (!scene.uiPage || asset==scene.canvasAssets.end()) return nullptr;
    const auto tab=std::ranges::find(scene.uiAssets,asset->second);
    return tab==scene.uiAssets.end()?nullptr:static_cast<UiEditor*>(scene.uiPage->widget(tab-scene.uiAssets.begin()));
}

void StudioWindow::selectUiElement(const std::string& id,const QString& path) {
    auto* view=canvasEditor(id);
    if (!view) return;
    activateTab(sceneTab(sceneId_));
    document_->selectObject(id);
    showSelectedSceneView(false);
    const bool elementSelected=!path.isEmpty() && rpgHierarchy_->selectElement(id,path);
    if (!elementSelected) rpgHierarchy_->setSelection(document_->selection(),true);
    view->selectElement(elementSelected?path:QString{});
    syncUiDocks();
    refreshInspector();
}

AssetEditor* StudioWindow::editingAsset() const {
    if (activeAsset_) return activeAsset_;
    if (!document_) return nullptr;
    const auto& entry=documents_.at(sceneId_);
    if (!entry.uiPage || entry.page->currentWidget()!=entry.uiPage || entry.uiPage->currentIndex()<0) return nullptr;
    return assetEditors_.at(entry.uiAssets.at(entry.uiPage->currentIndex()));
}

void StudioWindow::activateTab(const std::string& tab) {
    if (tab==visualMapTab) {
        if (activeAsset_ && document_) activateTab(sceneTab(sceneId_));
        return;
    }
    if (const auto asset=assetEditors_.find(tab);asset!=assetEditors_.end()) {
        activeAsset_=asset->second;
        syncUiDocks();
        refreshVisualMap();
        refreshInspector();
        layoutSave_.start();
        return;
    }
    const auto id=sceneOf(tab);
    const auto found=documents_.find(id);
    if (found==documents_.end()) return;
    const bool wasAsset=std::exchange(activeAsset_,nullptr)!=nullptr;
    if (sceneId_==id) {
        if (wasAsset) { syncHierarchy(); layoutSave_.start(); }
        return;
    }
    document_=&found->second.document;
    canvas_=found->second.canvas;
    sceneId_=id;
    syncSceneMenu();
    syncHierarchy();
    layoutSave_.start();
}

void StudioWindow::rebuildSceneMenu() {
    buildPanel_->refreshScenes();
    scenes_->clear();
    for (const auto& [id,file] : project_->data.at("scenes").items()) {
        auto* action=scenes_->addAction(QFileInfo(string(file.get<std::string>())).completeBaseName(),this,[this,id]{
            run([this,id]{ openScene(id); });
            syncSceneMenu();
        });
        action->setData(string(id));
        action->setCheckable(true);
    }
    syncSceneMenu();
}

void StudioWindow::syncSceneMenu() {
    for (auto* action : scenes_->actions()) action->setChecked(action->data().toString()==string(sceneId_));
}

void StudioWindow::syncHierarchy() {
    const auto name=document_?string(document_->data.value("name",sceneId_)):QString{};
    HierarchyPanel::Canvases canvases;
    if (document_) for (const auto& [id,asset] : documents_.at(sceneId_).canvasAssets)
        if (auto* editor=canvasEditor(id)) canvases.emplace(id,editor);
    syncAssetWarnings();
    rpgHierarchy_->setDocument(document_,name,std::move(canvases));
    if (document_) canvas_->selectObjects(document_->selection());
    else syncSceneMenu();
    syncUiDocks();
    refreshTiles();
    refreshVisualMap();
    refreshInspector();
}

void StudioWindow::syncAssetWarnings() {
    HierarchyPanel::FileWarnings warnings;
    if (project_ && document_) {
        const auto inspect=[&](auto& self,const Json& nodes)->void {
            for (const auto& node:nodes) {
                const auto id=node.at("id").get<std::string>();
                auto missing=missingComponentFiles(*project_,node);
                for (const auto& path:missing)
                    if (reportedMissingFiles_.insert(sceneId_+"/"+id+"/"+path).second)
                        console_->appendPlainText(tr("Не найден файл для %1: %2").arg(string(objectEditorName(node)),string(path)));
                if (!missing.empty()) warnings.emplace(id,std::move(missing));
                if (node.contains("children")) self(self,node.at("children"));
            }
        };
        inspect(inspect,document_->data.at("objects"));
    }
    rpgHierarchy_->setFileWarnings(std::move(warnings));
}

void StudioWindow::syncUiDocks() {
    addHierarchy_->setEnabled(!activeAsset_ && document_ && document_->additionalSelected.empty());
    const auto [id,path]=rpgHierarchy_->selectedElement();
    auto* editor=!activeAsset_ && !id.empty()?canvasEditor(id):nullptr;
    if (editor && !inspector_->lockedFor(document_)) editor->showInspector(*inspectorDock_);
    else inspectorDock_->setCurrentWidget(inspector_);
    if (document_) if (auto* view=canvasEditor(document_->selected)) {
        const auto* node=findNode(document_->data.at("objects"),document_->selected);
        const bool active=node && sceneCanvasVisible(*document_,document_->selected);
        view->setOwnerGizmo(active?node->value("editorIcon",std::string{}):std::string{});
    }

}
void StudioWindow::showSelectedSceneView(bool resetUiSelection) {
    auto& tab=documents_.at(sceneId_);
    if (auto* editor=canvasEditor(document_->selected)) {
        if (sceneCanvasVisible(*document_,document_->selected)) {
            const auto& asset=tab.canvasAssets.at(document_->selected);
            if (std::ranges::count_if(tab.canvasAssets,[&](const auto& canvas){ return canvas.second==asset; })>1) {
                const auto& scene=document_->data;
                const auto& objects=scene.at("objects");
                const auto novel=std::ranges::find_if(objects,[&](const Json& object){
                    return sceneObjectType(object)=="VisualNovel" && object.value("viewCanvas",std::string{})==document_->selected;
                });
                std::optional<UiState> sample;
                if (novel!=objects.end()) run([&]{ sample=novelCanvasPreview(scene,*novel); });
                editor->setNovelPreview(std::move(sample));
            }
            tab.page->setCurrentWidget(tab.uiPage);
            tab.uiPage->setCurrentWidget(editor);
            if (resetUiSelection) editor->selectElement({});
        } else tab.page->setCurrentWidget(tab.canvas);
        return;
    }
    if (!tab.canvas->world() && tab.uiPage) {
        const auto& current=tab.uiAssets.at(tab.uiPage->currentIndex());
        const auto visible=[&](const auto& item){ return sceneCanvasVisible(*document_,item.first); };
        if (std::ranges::any_of(tab.canvasAssets,[&](const auto& item){ return item.second==current && visible(item); })) {
            tab.page->setCurrentWidget(tab.uiPage);
            return;
        }
        if (const auto fallback=std::ranges::find_if(tab.canvasAssets,visible);fallback!=tab.canvasAssets.end()) {
            tab.uiPage->setCurrentIndex(std::ranges::find(tab.uiAssets,fallback->second)-tab.uiAssets.begin());
            tab.page->setCurrentWidget(tab.uiPage);
            return;
        }
    }
    tab.page->setCurrentWidget(tab.canvas);
}

void StudioWindow::selectFromHierarchy(const std::vector<std::string>& ids) {
    if (!document_) return;
    activateTab(sceneTab(sceneId_));
    document_->selectObject(ids.empty()?"scene":ids.front());
    if (!ids.empty()) document_->additionalSelected.assign(ids.begin()+1,ids.end());
    showSelectedSceneView();
    if (const auto* map=editingMap(*document_);map && map->at("id")!=document_->editorMap) refreshMap();
    else canvas_->selectObjects(document_->selection());
    syncUiDocks();
    refreshInspector();
    openSelectedMapTools();
}

bool StudioWindow::hasObjectClipboard() const {
    const auto* mime=QApplication::clipboard()->mimeData();
    return project_ && mime && mime->hasFormat(objectClipboard);
}

void StudioWindow::renameSceneObject(const std::string& id,const QString& name) {
    if (!document_) return;
    document_->change([&](Json& data) {
        if (editorFolder(data,id)) {
            data.at("editorFolders").at(id)["name"]=name.trimmed().toStdString();
            return;
        }
        auto* node=findNode(data.at("objects"),id);
        if (!node) throw std::runtime_error("Объект исчез из открытой сцены");
        setObjectEditorName(*node,name.trimmed().toStdString());
    });
    syncHierarchy();
    draftSave_.start();
}

void StudioWindow::editHierarchy(HierarchyCommand command,const std::vector<std::string>& ids,const std::string& parent) {
    if (!project_ || !document_) return;
    if (command==HierarchyCommand::Copy) {
        const auto nodes=copySceneObjects(*document_,ids);
        if (nodes.empty()) return;
        auto* mime=new QMimeData;
        const Json clipboard={{"project",project_->manifest.generic_string()},{"scene",sceneId_},{"objects",nodes}};
        mime->setData(objectClipboard,QByteArray::fromStdString(clipboard.dump()));
        QApplication::clipboard()->setMimeData(mime);
        return;
    }
    activateTab(sceneTab(sceneId_));
    std::vector<std::string> inserted;
    switch (command) {
    case HierarchyCommand::Paste: {
        if (!hasObjectClipboard()) return;
        auto data=Json::parse(QApplication::clipboard()->mimeData()->data(objectClipboard).toStdString());
        if (data.at("project")!=project_->manifest.generic_string())
            throw std::runtime_error("Буфер содержит объекты из другого проекта");
        auto target=parent;
        const auto& nodes=data.at("objects");
        if (target=="scene" && std::ranges::all_of(nodes,[](const Json& node){
                return !sceneRoot(node) && sceneObjectType(node)!="VisualNovel";
            }))
            if (const auto* map=editingMap(*document_)) target=mapItemRoot(document_->data.at("objects"),*map).at("id");
        inserted=pasteSceneObjects(*project_,*document_,target,std::move(data.at("objects")),data.value("scene",std::string{}));
        break;
    }
    case HierarchyCommand::Duplicate:
        inserted=duplicateSceneObjects(*project_,*document_,ids);
        break;
    case HierarchyCommand::Delete:
        deleteObjects(ids);
        return;
    case HierarchyCommand::CreateFolder:
    case HierarchyCommand::Group: {
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        createEditorFolder(*document_,id,parent,tr("Папка").toStdString(),ids);
        inserted.push_back(id);
        break;
    }
    case HierarchyCommand::Ungroup:
        deleteEditorFolder(*document_,parent);
        break;
    case HierarchyCommand::SaveMapAs:
        storeComponentAs(parent);
        return;
    case HierarchyCommand::Copy:
        return;
    }
    if (!inserted.empty()) {
        document_->selectObject(inserted.front());
        document_->additionalSelected.assign(inserted.begin()+1,inserted.end());
    }
    refreshMap();
    if (!inserted.empty()) {
        rpgHierarchy_->setSelection(document_->selection(),true);
    }
}

Json StudioWindow::deleteObjects(const std::vector<std::string>& ids,const std::string* agentConfirmation,const std::string& scene) {
    const auto origin=scene.empty()?sceneId_:scene;
    return applySceneObjectEdit([&](const ReadScene& readScene,const ReadReferenceIndex& references){
        return planSceneDeletion(*project_,origin,ids,readScene,references);
    },false,agentConfirmation,origin);
}

bool StudioWindow::editMapFile(const std::string& target,const std::string& path) {
    const auto origin=sceneId_;
    const auto result=applySceneObjectEdit([&](const ReadScene& readScene,const ReadReferenceIndex& references){
        return planMapFileEdit(*project_,origin,target,path,readScene,references);
    },true);
    return result.at("applied").get<bool>();
}

Json StudioWindow::applySceneObjectEdit(const std::function<SceneObjectEdit(const ReadScene&,const ReadReferenceIndex&)>& planEdit,
                                       bool mapFileEdit,const std::string* agentConfirmation,const std::string& scene) {
    const auto origin=scene.empty()?sceneId_:scene;
    std::map<std::string,Document,std::less<>> closed;
    const auto source=[&](const std::string& id) -> Document& {
        if (const auto tab=documents_.find(id);tab!=documents_.end()) return tab->second.document;
        if (const auto draft=closed.find(id);draft!=closed.end()) return draft->second;
        return closed.emplace(id,readSceneDocument(id)).first->second;
    };
    const auto prepare=[&]{
        closed.clear();
        std::set<std::string,std::less<>> checked;
        const ReadScene readScene=[&](const std::string& id) -> const Json& {
            const auto& document=source(id);
            if (checked.insert(id).second && readText(document.path)!=document.baseRevision())
                throw std::runtime_error("Файл сцены изменился на диске: "+id);
            return document.data;
        };
        return planEdit(readScene,[&]{
            std::map<fs::path,std::string> drafts;
            for (const auto& [id,editor]:assetEditors_)
                if (editor->dirty()) drafts.emplace(fs::weakly_canonical(editor->path),editor->source());
            return projectReferenceIndex(*project_,{readScene,[&](const fs::path& path) -> std::optional<std::string> {
                if (const auto draft=drafts.find(fs::weakly_canonical(path));draft!=drafts.end()) return draft->second;
                return std::nullopt;
            }});
        });
    };
    const auto describe=[&](const SceneObjectEdit& plan) {
        auto affected=Json::array();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(QByteArray::fromStdString(project_->manifest.generic_string()));
        hash.addData(QByteArray::fromStdString(plan.references.dump()));
        for (const auto& [id,data]:plan.scenes) {
            affected.push_back(id);
            hash.addData(QByteArray::fromStdString(Json(id).dump()));
            hash.addData(QByteArray::fromStdString(source(id).data.dump()));
            hash.addData(QByteArray::fromStdString(data.dump()));
        }
        return Json{{"ok",true},{"applied",false},{"references",plan.references},{"affectedScenes",affected},
                    {"confirmation",hash.result().toHex().toStdString()}};
    };

    auto plan=prepare();
    if (plan.scenes.empty()) return {{"ok",mapFileEdit},{"applied",false}};
    auto result=agentConfirmation || !plan.references.empty()?describe(plan):Json{{"ok",true},{"applied",false}};
    if (agentConfirmation) {
        if (agentConfirmation->empty()) return result;
        if (result.at("confirmation")!=*agentConfirmation) {
            result["ok"]=false;
            result["error"]="Deletion plan changed. Review the current references before confirming.";
            return result;
        }
    } else if (!plan.references.empty()) {
        QStringList lines;
        for (const auto& reference:plan.references) {
            const auto effect=reference.at("effect").get<std::string>();
            const auto replacement=string(reference.at("replacement").get<std::string>());
            QString operation;
            if (effect=="use_default_map")
                operation=replacement.isEmpty()?tr("открывать сцену без карты"):tr("использовать карту %1").arg(replacement);
            else if (effect=="use_map_spawn") operation=tr("использовать начальную позицию карты");
            else if (effect=="use_replacement_map") operation=tr("использовать файл карты %1").arg(replacement);
            else if (effect=="remove_transition") operation=tr("удалить переход");
            else operation=tr("удалить ссылку");
            QString location;
            if (reference.contains("file")) {
                location=string(reference.at("file").get<std::string>());
                if (const auto line=reference.value("line",0);line>0) location+=":"+QString::number(line);
            } else {
                location=QStringLiteral("%1 / %2").arg(string(reference.at("scene").get<std::string>()),
                                                       string(reference.at("object").get<std::string>()));
            }
            lines.push_back(QStringLiteral("%1 / %2 → %3 — %4").arg(location,
                string(reference.at("field").get<std::string>()),string(reference.at("target").get<std::string>()),operation));
        }
        QMessageBox confirm(QMessageBox::Question,mapFileEdit?tr("Замена карты"):tr("Удаление объектов"),
            mapFileEdit?tr("Замена затронет следующие ссылки:"):tr("Удаление затронет следующие ссылки:"),
            QMessageBox::Yes|QMessageBox::No,this);
        confirm.setObjectName(mapFileEdit?"replaceMapReferences":"deleteSceneReferences");
        confirm.setTextFormat(Qt::PlainText);
        confirm.setInformativeText(lines.mid(0,8).join(u'\n'));
        if (lines.size()>8) confirm.setDetailedText(lines.join(u'\n'));
        confirm.setDefaultButton(QMessageBox::No);
        if (confirm.exec()!=QMessageBox::Yes) return result;
        plan=prepare();
        if (describe(plan).at("confirmation")!=result.at("confirmation"))
            throw std::runtime_error("Данные сцены изменились. Повторите операцию и проверьте список ссылок.");
    }

    auto edits=prepareSceneEdits(plan,source);
    if (edits.empty()) return result;
    std::vector<std::string> changed;
    changed.reserve(edits.size());
    for (const auto& edit:edits) {
        if (const auto draft=closed.find(edit.id);draft!=closed.end()) addSceneTab(edit.id,std::move(draft->second));
        changed.push_back(edit.id);
    }

    Document::HistoryGroup group;
    if (plan.changesMap) {
        group=std::make_shared<Document::LinkedScenes>();
        group->ids=changed;
        group->origin=origin;
        trackLinkedHistory(group);
    }
    for (auto& [id,edit]:edits) documents_.at(id).document.applyReplace(std::move(edit),group);
    if (plan.changesMap || origin!=sceneId_) refreshLinkedScenes(changed,origin);
    else refreshMap();
    result["applied"]=true;
    return result;
}

void StudioWindow::addTopDownMechanic() {
    if (!project_ || !document_) return;
    const auto mechanicId=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const auto id=mechanicId+"/map";
    constexpr auto directory="Assets/Map";
    const auto folder=project_->asset(directory);
    fs::create_directories(folder);
    for (;;) {
        const auto binding=nextMapFile(*project_,document_->data);
        const auto path=project_->asset(binding);
        auto fileData=newEditableMapAsset(id);
        fileData["object"]["name"]=path.stem().generic_string();
        const auto bytes=QByteArray::fromStdString(fileData.dump(2)+"\n");
        if (createSceneAsset(path,bytes,[&]{
            auto node=std::move(fileData.at("object"));
            node["mapFile"]=binding;
            node["mapAssetId"]=fileData.at("assetId");
            node["mapObjectScope"]=false;
            auto mechanic=makeTopDownMechanic(mechanicId,std::move(node),16);
            document_->change([&](Json& data) {
                const bool firstMap=!findSceneMap(data.at("objects"));
                data.at("objects").push_back(std::move(mechanic));
                if (firstMap) data["defaultMap"]=id;
            });
        })) break;
    }
    selectObject(mechanicId);
}

void StudioWindow::populateHierarchyAddMenu(QMenu& menu,const std::string& id,const QString& element) {
    menu.clear();
    if (!project_ || !document_) return;
    const auto command=[this,&menu,&id](const QString& name,const char* actionId,auto action) {
        auto* entry=menu.addAction(name,this,[this,id,action]{
            run([&]{
                activateTab(sceneTab(sceneId_));
                if (document_->selected!=id || !document_->additionalSelected.empty()) selectObject(id);
                action();
            });
        });
        entry->setObjectName(actionId);
        return entry;
    };
    if (auto* editor=canvasEditor(id)) {
        editor->populateAddMenu(menu,[this,id,element]{ selectUiElement(id,element); });
        return;
    }
    if (id=="scene") {
        if (document_->data.at("schema")==sceneSchemaVersion) {
            command(QStringLiteral("Scene Object"),"createSceneObject",[this]{
                const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                document_->change([&](Json& data) {
                    data.at("objects").push_back({{"id",id},{"name","Scene Object"},{"type","Object"},
                                                 {"kind",sceneObjectKindName(SceneObjectKind::SceneObject)}});
                });
                refreshMap();
                selectObject(id);
            });
        }
        command(QStringLiteral("Top Down Mechanic"),"createTopDownMechanic",[this]{ addTopDownMechanic(); });
        command(QStringLiteral("Canvas"),"createSceneCanvas",[this]{ addCanvas(); });
        command(tr("Visual Novel…"),"createSceneNovel",[this]{ addVisualNovel(); });
        if (!findSceneMap(document_->data.at("objects"))) {
            command(tr("Камера"),"createSceneCamera",[this]{
                const auto cameraId=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                document_->change([&](Json& data) {
                    data.at("objects").push_back({{"id",cameraId},{"name",tr("Камера").toStdString()},
                        {"type","Object"},{"editorIcon","camera"},{"camera",{{"width",480},{"height",270}}}});
                });
                refreshMap();
                selectObject(cameraId);
            });
        }
        return;
    }
    const auto* node=findNode(document_->data.at("objects"),id);
    const auto type=node?sceneObjectType(*node):std::string{};
    if (type=="VisualNovel") {
        const auto asset=node->value("asset",std::string{});
        const auto editor=assetEditors_.find("asset:"+asset);
        const auto path=asset.empty()?fs::path{}:project_->asset(asset);
        if (editor!=assetEditors_.end()?isTextNovel(editor->second->source()):fs::is_regular_file(path) && isTextNovel(readText(path))) {
            command(tr("Открыть сценарий"),"openNovelScript",[this,asset]{ openAsset(asset); });
            const auto canvas=node->value("viewCanvas",std::string{});
            if (!canvas.empty()) command(tr("Открыть Canvas"),"openNovelView",[this,canvas]{ selectUiElement(canvas,{}); });
            else {
                command(tr("Назначить Canvas View…"),"assignNovelView",[this]{ selectNovelLayout(); });
                const auto layout=node->value("layout",std::string{});
                if (!layout.empty()) command(tr("Открыть View"),"openNovelView",[this,layout]{ openAsset(layout); });
            }
        } else {
            command(tr("Назначить Visual Novel UI…"),"assignNovelUi",[this]{ selectNovelLayout("modal"); });
            command(tr("Назначить Radio UI…"),"assignRadioUi",[this]{ selectNovelLayout("overlay"); });
        }
        return;
    }
    if (type=="TopDownMechanic" && !mechanicMember(*node,"Map2D")) {
        command(tr("Подключить Map 2D…"),"attachMechanicMap",[this,id]{
            const auto file=QFileDialog::getOpenFileName(this,tr("Выбрать файл карты"),pathString(project_->asset("Assets")),
                                                        tr("Карты C-Novel (*.map)"),nullptr,QFileDialog::DontUseNativeDialog);
            if (!file.isEmpty())
                editMapFile(id,fs::path(file.toStdU16String()).lexically_relative(project_->root()).generic_string());
        });
        return;
    }
    if (type=="Map2D") {
        command(tr("Tile Map 2D"),"createTileMap2D",[this,id]{ addTileMap(id); });
    }
    const auto& nodes=document_->data.at("objects");
    const auto* folder=editorFolder(document_->data,id);
    const auto* owner=sceneOwner(nodes,folder?folder->at("owner").get_ref<const std::string&>():id);
    const auto* mechanic=owner?topDownMechanic(nodes,owner->at("id").get_ref<const std::string&>()):nullptr;
    const auto* items=mechanic?mechanicMember(*mechanic,"MapItems"):nullptr;
    const bool itemTarget=!items || folder || type=="TopDownMechanic" || (items &&
        (items->at("id")==id || (items->contains("children") && findNode(items->at("children"),id))));
    if (owner && sceneObjectType(*owner)=="Map2D" && owner->value("enabled",true) && itemTarget &&
        (!node || !isTileObject(*node))) {
        const auto preset=[&](const QString& name,const char* key,Json components){
            command(name,key,[this,name,components]{ addSceneNode("Object",name.toStdString(),components,true); });
        };
        preset(document_->data.at("schema")==sceneSchemaVersion?QStringLiteral("World Object"):tr("Object"),
               "createMapObject",Json::object());
        command(tr("Папка"),"createMapFolder",[this]{ addSceneNode("Group",tr("Папка").toStdString(),Json::object(),true); });
        preset(tr("Камера"),"createMapCamera",{{"camera",{{"width",480},{"height",270}}},
                                             {"followObject",Json::object()}});
        if (!mechanic || !mechanicMember(*mechanic,"Player"))
            preset(tr("Игрок"),"createMapPlayer",{{"player",{{"orientation","front"}}},{"sprite",Json::object()},{"movement",{{"speed",86}}}});
        preset(tr("Светильник"),"createMapLight",{{"lightSource",{{"radius",56},{"color","#FFDDA6"}}},{"sprite",Json::object()}});
        preset(tr("Радио"),"createMapRadio",{{"sprite",Json::object()},{"audioSource",Json::object()},{"on_interaction",Json::array()}});
        preset(tr("Дверь"),"createMapDoor",{{"door",Json::object()},{"width",16},{"height",16}});
        preset(tr("Кровать"),"createMapBed",{{"sprite",Json::object()},{"collider",true}});
        preset(tr("Стена"),"createMapWall",{{"wall",{{"columns",1},{"faceRows",1},{"capRows",1}}},{"snapToGrid",true}});
    }
    if (menu.actions().isEmpty()) menu.addAction(tr("Нет доступных объектов"))->setEnabled(false);
}

void StudioWindow::addTileMap(std::string target) {
    if (!project_ || !document_) return;
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    document_->change([&](Json& scene){
        auto* map=findNode(scene.at("objects"),target);
        if (!map || sceneObjectType(*map)!="Map2D") return;
        normalizeMapSource(*map);
        if (!map->contains("mapFile")) assignNewMapFile(*project_,scene,*map);
        if (!map->contains("children")) (*map)["children"]=Json::array();
        auto& children=map->at("children");
        auto name=tr("Слой тайлов").toStdString();
        const auto base=name;
        for (unsigned number=2;std::ranges::any_of(children,[&](const auto& c){ return c.value("name","")==name; });++number)
            name=base+" "+std::to_string(number);
        children.push_back(makeTileLayer(id,name));
        loadSceneMap2D(*project_,scene.at("objects"),*map);
    });
    if (!findNode(document_->data.at("objects"),id)) return;
    document_->selectObject(id);
    refreshMap();
    selectObject(id);
}

void StudioWindow::createNovelFromPackage() {
    if (!project_) return;
    const auto choice=QMessageBox::question(this,tr("Создать новеллу"),
        tr("Сделать меню главы стартовой сценой проекта? При выборе «Да» Studio также подключит отсутствующие меню паузы, сохранений, настроек и истории."),
        QMessageBox::Yes|QMessageBox::No|QMessageBox::Cancel,QMessageBox::No);
    if (choice==QMessageBox::Cancel) return;
    const auto lock=lockSave();
    finishPendingProjectSave();
    const auto profile="cnovel-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const auto menu=createNovelChapter(*project_,choice==QMessageBox::Yes,profile);
    rebuildSceneMenu();
    openScene(menu);
}

void StudioWindow::useNovelMenuPrefab(const fs::path& file) {
    if (!project_) return;
    const auto prefab=readNovelMenuPrefab(project_->root(),file,readJson(file));
    if (containsPath(project_->asset(visualNovelPackage.folder()),file)) requireAssetComponent(*project_,visualNovelPackage);
    const std::string field(prefab.projectField());
    NovelMenuTargets targets;
    if (field.empty()) {
        QDialog dialog(this);
        dialog.setObjectName("novelMenuTargets");
        dialog.setWindowTitle(tr("Создать сцену из префаба"));
        auto* form=new QFormLayout(&dialog);
        const auto addSceneChoice=[&](const QString& label,const char* name){
            auto* choices=new QComboBox(&dialog);
            choices->setObjectName(name);
            for (auto scene=project_->data.at("scenes").begin();scene!=project_->data.at("scenes").end();++scene) {
                const auto& id=scene.key();
                choices->addItem(string(id));
            }
            form->addRow(label,choices);
            return choices;
        };
        const auto story=addSceneChoice(tr("Сцена для начала игры"),"novelMenuStart");
        const auto selected=story->findText(string(sceneId_));
        if (selected>=0) story->setCurrentIndex(selected);
        QComboBox* back=nullptr;
        QCheckBox* startup=nullptr;
        if (prefab.role=="ending") {
            back=addSceneChoice(tr("Сцена главного меню"),"novelMenuReturn");
            back->setCurrentText(string(project_->startupScene()));
        } else {
            startup=new QCheckBox(tr("Сделать стартовой сценой проекта"),&dialog);
            startup->setObjectName("novelMenuStartup");
            form->addRow(startup);
        }
        auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        form->addRow(buttons);
        if (dialog.exec()!=QDialog::Accepted) return;
        targets.start=story->currentText().toStdString();
        if (back) targets.returnTo=back->currentText().toStdString();
        targets.makeStartup=startup && startup->isChecked();
    } else {
        targets.previousBinding=project_->data.value(field,std::string{});
        if (!targets.previousBinding.empty() && QMessageBox::question(this,tr("Подключить меню проекта"),
            tr("Заменить текущее меню проекта? Его исходный файл сохранится.\n%1").arg(string(targets.previousBinding)),
            QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
    }
    const auto lock=lockSave();
    finishPendingProjectSave();
    const auto profile="cnovel-"+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const auto installed=installNovelMenu(*project_,prefab,targets,profile);
    if (!installed.scene.empty()) {
        rebuildSceneMenu();
        openScene(installed.scene);
    } else {
        openAssetInEditor(installed.layout);
    }
}

void StudioWindow::addVisualNovel(const NovelScreenPrefab& screen,bool fromPackage) {
    if (!project_ || !document_) return;
    const auto name=QFileDialog::getOpenFileName(this,tr("Выбрать новеллу"),pathString(project_->root()/"Assets"),
        tr("Новелла C-Novel (*.novel)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (name.isEmpty()) return;
    const fs::path file(name.toStdU16String());
    const auto asset=file.lexically_relative(project_->root()).generic_string();
    if (file.extension()!=".novel") throw std::runtime_error("Выберите файл .novel внутри проекта");
    const auto path=project_->asset(asset);
    const auto editor=assetEditors_.find("asset:"+asset);
    const auto source=editor==assetEditors_.end()?readText(path):editor->second->source();
    if (fromPackage) requireAssetComponent(*project_,visualNovelPackage);
    if (isTextNovel(source)) compileProjectNovel(source,path,project_->data);
    else {
        if (!screen.layout.empty()) throw std::runtime_error("Visual Novel screen prefabs require a text .novel scenario");
        readLegacyNovel(source);
    }
    workspace_->activate(sceneTab(sceneId_));
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    Json novel={{"id",id},{"name",pathString(file.stem()).toStdString()},{"type","VisualNovel"},{"asset",asset}};
    if (fromPackage) novel["packageComponent"]=visualNovelPackage.component;
    document_->change([&](Json& scene){
        auto& objects=scene.at("objects");
        if (!screen.layout.empty()) {
            const auto view=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            novel["viewCanvas"]=view;
            novel["mode"]="fullscreen";
            Json component=Json::object();
            if (!screen.cast.empty()) component["cast"]=screen.cast;
            objects.push_back({{"id",view},{"name","Canvas"},{"type","Interface"},{"asset",screen.layout},
                               {"novelView",std::move(component)}});
        }
        objects.push_back(std::move(novel));
    });
    document_->selectObject(id);
    refreshMap();
    selectObject(id);
    if (!screen.layout.empty()) rpgHierarchy_->focusObjects();
}

bool StudioWindow::canInitializeRoomPlan() const {
    if (!document_ || activeAsset_ || !canvas_ || !canvas_->world()) return false;
    const auto* map=editingMap(*document_);
    if (!map || !map->contains("tileGrid") || map->contains("asset") || map->contains("roomLayout") ||
        !canvas_->world()->atlases.empty() || !canvas_->world()->wallCollision.empty()) return false;
    const auto emptyLayers=[](const Json& nodes) {
        return std::ranges::all_of(nodes,[](const Json& node){
            return isTileLayerObject(node) && (!node.contains("children") || node.at("children").empty());
        });
    };
    const auto& nodes=document_->data.at("objects");
    const auto& itemRoot=mapItemRoot(nodes,*map);
    return (!map->contains("children") || emptyLayers(map->at("children"))) &&
        (&itemRoot==map || !itemRoot.contains("children") || itemRoot.at("children").empty());
}

void StudioWindow::addRoomRoot(const std::string& suppliedKit,bool inVisualEditor) {
    if (!project_ || !document_) return;
    const bool initialize=inVisualEditor && canInitializeRoomPlan();
    constexpr auto defaultKit="Assets/Room-Kits/Default/default.room-kit.json";
    const std::string asset=suppliedKit.empty()?defaultKit:suppliedKit;
    const auto assetFile=project_->asset(asset);
    const bool installDefault=suppliedKit.empty() && !fs::is_regular_file(assetFile);
    const QDir bundled(":/studio/Room-Kits/Default");
    const QString manifest="default.room-kit.json";
    const auto readBundled=[&](const QString& name){
        QFile file(bundled.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
        return file.readAll();
    };
    const auto kit=installDefault?Json::parse(readBundled(manifest).toStdString()):readRoomKit(*project_,asset).data;
    QDialog create(this);
    create.setObjectName("roomCreateDialog");
    create.setWindowTitle(initialize?tr("Настроить план комнаты"):tr("Новая карта комнат"));
    auto* form=new QFormLayout(&create);
    auto* grid=new QComboBox(&create);
    grid->setObjectName("roomCreateGrid");
    for (const int size:kit.at("cellSizes"))
        grid->addItem(tr("%1 × %1 px").arg(size),size);
    if (initialize) {
        const auto current=grid->findData(canvas_->world()->tileWidth);
        if (current>=0) grid->setCurrentIndex(current);
    }
    form->addRow(tr("Клетка"),grid);
    const auto number=[&](const QString& name,const char* id,int initial,int maximum,int minimum=1){
        auto* field=new QSpinBox(&create);
        field->setObjectName(id);
        field->setRange(minimum,maximum);
        field->setValue(initial);
        form->addRow(name,field);
        return field;
    };
    auto* height=number(tr("Высота стен, клеток"),"roomCreateWallHeight",
        kit.at("geometry").value("defaultWallHeightCells",5),maxRoomWallHeight);
    auto* clearance=number(tr("Пустота над стеной, клеток"),"roomCreateWallClearance",
        defaultRoomClearance,roomTopPadding-height->value(),0);
    connect(height,&QSpinBox::valueChanged,clearance,[clearance](int cells){clearance->setMaximum(roomTopPadding-cells);});
    connect(clearance,&QSpinBox::valueChanged,height,[height](int cells){
        height->setMaximum(std::min(maxRoomWallHeight,roomTopPadding-cells));
    });
    const auto* columns=number(tr("Ширина плана, клеток"),"roomCreateColumns",initialize?canvas_->world()->columns:32,roomPlanLimit);
    const auto* rows=number(tr("Глубина плана, клеток"),"roomCreateRows",initialize?canvas_->world()->rows:24,roomPlanLimit);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&create);
    connect(buttons,&QDialogButtonBox::accepted,&create,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&create,&QDialog::reject);
    form->addRow(buttons);
    if (create.exec()!=QDialog::Accepted) return;
    if (installDefault) {
        fs::create_directories(assetFile.parent_path());
        const auto install=[&](const QString& name){
            const auto target=assetFile.parent_path()/fs::path(name.toStdU16String());
            if (fs::exists(target)) return;
            const auto bytes=readBundled(name);
            QSaveFile output(pathString(target));
            if (!output.open(QIODevice::WriteOnly) || output.write(bytes)!=bytes.size() || !output.commit())
                throw std::runtime_error(output.errorString().toStdString());
        };
        for (const auto& file:bundled.entryList(QDir::Files))
            if (file!=manifest) install(file);
        install(manifest);
        readRoomKit(*project_,asset);
    }
    const int size=grid->currentData().toInt();
    const auto layout=newRoomPlan(size,height->value(),columns->value(),rows->value(),clearance->value());
    const auto id=initialize?editingMap(*document_)->at("id").get<std::string>():
        QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    if (initialize) {
        document_->change([&](Json& data) {
            auto& nodes=data.at("objects");
            auto& map=*findNode(nodes,id);
            map.erase("tileGrid");
            map.erase("mapSize");
            map["asset"]=asset;
            map["roomLayout"]=layout;
            if (!map.contains("mapFile")) assignNewMapFile(*project_,data,map);
            if (const auto* owner=topDownMechanic(nodes,id)) {
                auto& mechanic=*findNode(nodes,owner->at("id").get_ref<const std::string&>());
                mechanic["tileSize"]=size;
                for (auto& child:mechanic.at("children"))
                    if (sceneObjectType(child)=="Player" && !child.contains("useMapSpawn")) child["useMapSpawn"]=true;
            } else map["tileSize"]=size;
            loadSceneMap2D(*project_,nodes,map);
        });
        refreshMap();
        selectObject(id);
        return;
    }
    Json node={{"id",id},{"name",tr("Комнаты").toStdString()},{"type","Map2D"},{"asset",asset},
                     {"children",Json::array()},
                     {"roomLayout",layout}};
    assignNewMapFile(*project_,document_->data,node);
    auto mechanic=makeTopDownMechanic(id+"/mechanic",std::move(node),size);
    document_->change([&](Json& data) {
        const bool firstMap=!findSceneMap(data.at("objects"));
        data.at("objects").push_back(std::move(mechanic));
        if (firstMap) data["defaultMap"]=id;
    });
    selectObject(id);
    roomPanel_->setMode(RoomPanel::Plan);
    if (!inVisualEditor) openPanel("rooms");
    else openVisualMapEditor();
    refreshRoomPanel();
}

void StudioWindow::changeRoom(const std::function<void(Json&)>& edit) {
    if (!document_) return;
    const auto* node=editingMap(*document_);
    if (!node || !mapTileSource(*node).contains("roomLayout")) return;
    const auto& source=mapTileSource(*node);
    const auto id=node->at("id").get<std::string>();
    auto layout=source.at("roomLayout");
    edit(layout);
    readRoomPlan(layout);
    if (layout==source.at("roomLayout")) return;
    auto trial=*node;
    mapTileSource(trial)["roomLayout"]=layout;
    loadSceneMap2D(*project_,document_->data.at("objects"),trial);
    document_->change([&](Json& data) {
        mapTileSource(*findNode(data.at("objects"),id))["roomLayout"]=std::move(layout);
    });
    refreshMap();
}

bool StudioWindow::addRoomZone() {
    if (!document_ || !canvas_ || !canvas_->world() || !canvas_->world()->room) return false;
    bool ok=false;
    const auto name=QInputDialog::getText(this,tr("Новая комната"),tr("Название"),QLineEdit::Normal,{},&ok).trimmed();
    if (!ok || name.isEmpty()) return false;
    roomWall_.reset();
    roomZone_=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    changeRoom([&](Json& room){room["zones"][roomZone_]={{"name",name.toStdString()}};});
    return true;
}

void StudioWindow::paintRoomMaterial(RoomCell point) {
    const auto& world=*visualCanvas_->world();
    const auto& room=*world.room;
    const auto wall=room.wallAt(point.x,point.y,world.columns);
    const auto cell=wall.value_or(room.atMapCell(point.x,point.y));
    if (!room.plan.walkable(cell)) return;
    const auto material=wall?visualRoomPanel_->wallMaterial():visualRoomPanel_->floorMaterial();
    if (material.empty()) return;
    roomWall_=wall;
    roomZone_=room.plan.zone(cell);
    roomSetting(wall?"wall":"floor",material,roomZone_,true);
    refreshRoomPanel();
}

void StudioWindow::roomSetting(const std::string& key,const Json& value,const std::string& zone,bool replaceTiles) {
    if (!document_ || !canvas_ || !canvas_->world() || !canvas_->world()->room) return;
    const auto& room=*canvas_->world()->room;
    changeRoom([&](Json& layout){
        if (key=="wallHeight" || key=="clearanceAboveWall") layout[key]=value;
        else if (key=="frame" || key=="shadows" || key.ends_with("TrimEnabled")) layout["decor"][key]=value;
        else if (roomWall_ && (key=="wall" || key=="wallTrim" || key=="ceilingTrim" || key=="floorTrim")) {
            for (const auto& face:room.faces) {
                if (roomWall_->y!=face.start.y || roomWall_->x<face.start.x || roomWall_->x>=face.start.x+face.length) continue;
                for (int x=face.start.x;x<face.start.x+face.length;++x) {
                    const auto base=roomKey({x,face.start.y});
                    layout["surfaces"][base][key]=value;
                    if (replaceTiles && layout.contains("wallTiles"))
                        for (int rise=1;rise<=room.plan.wallHeight;++rise)
                            layout["wallTiles"].erase(base+","+std::to_string(rise));
                }
                break;
            }
        } else if (layout.at("zones").contains(zone)) {
            layout["zones"][zone][key]=value;
            if (replaceTiles && key=="floor" && layout.contains("floorTiles"))
                for (int y=0;y<room.plan.rows;++y) for (int x=0;x<room.plan.columns;++x)
                    if (room.plan.zone({x,y})==zone) layout["floorTiles"].erase(roomKey({x,y}));
        }
    });
}

void StudioWindow::refreshRoomPanel() {
    const auto* map=document_&&!activeAsset_?editingMap(*document_):nullptr;
    const auto* node=map?&mapTileSource(*map):nullptr;
    const auto* room=canvas_&&canvas_->world()&&canvas_->world()->room?&*canvas_->world()->room:nullptr;
    if (roomWall_ && (!room || !room->wallAt(roomWall_->x+roomSidePadding,roomWall_->y+roomTopPadding-1,
                                            canvas_->world()->columns))) roomWall_.reset();
    roomPanel_->showRoom(project_?&*project_:nullptr,room?node:nullptr,roomWall_,roomZone_,room?room->conflicts.size():0,
                         room?room->orphanedFinish:0,room?canvas_->world()->tileWidth:0);
    if (canvas_) canvas_->setRoomHighlight(roomPanel_->mode()==RoomPanel::Plan,
        roomPanel_->mode()==RoomPanel::Finish&&!roomPanel_->manual(),roomWall_,roomZone_);
    refreshVisualMapTools();
}

void StudioWindow::addCanvas() {
    if (!project_ || !document_) return;
    activateTab(sceneTab(sceneId_));
    const auto folder=project_->asset("Assets/UI");
    fs::create_directories(folder);
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const QByteArray bytes(emptyRpgUi);
    for (unsigned suffix=0;;++suffix) {
        const auto file=folder/("Canvas"+(suffix?"-"+std::to_string(suffix):std::string{})+".ui");
        const auto asset=file.lexically_relative(project_->root()).generic_string();
        if (std::ranges::any_of(document_->data.at("objects"),[&](const Json& node){
            return sceneObjectType(node)=="Interface" && node.value("asset",std::string{})==asset;
        })) continue;
        if (createSceneAsset(file,bytes,[&]{
            document_->change([&](Json& data) {
                data.at("objects").push_back({{"id",id},{"name","Canvas"},{"type","Interface"},{"asset",asset}});
            });
        })) break;
    }
    document_->selectObject(id);
    refreshMap();
    selectObject(id);
}

void StudioWindow::selectNovelLayout(const std::string& novelMode) {
    if (!project_ || !document_) return;
    const auto id=document_->selected;
    const auto* novel=findNode(document_->data.at("objects"),id);
    if (!novel || sceneObjectType(*novel)!="VisualNovel")
        throw std::runtime_error("Выберите новеллу в UI-иерархии");
    QFileDialog picker(this);
    picker.setOption(QFileDialog::DontUseNativeDialog);
    picker.setWindowTitle(tr("Выбрать интерфейс"));
    picker.setDirectory(pathString(project_->root()/"Assets"));
    picker.setNameFilter(tr("Интерфейс C-Novel (*.ui *.rml)"));
    picker.setFileMode(QFileDialog::ExistingFile);
    if (picker.exec()!=QDialog::Accepted || picker.selectedFiles().isEmpty()) return;
    const auto file=picker.selectedFiles().front();
    const auto relative=fs::path(file.toStdU16String()).lexically_relative(project_->root()).generic_string();
    const auto layout=project_->asset(relative);
    if (!fs::is_regular_file(layout) || (layout.extension()!=".ui" && layout.extension()!=".rml"))
        throw std::runtime_error("Выберите файл .ui или .rml внутри проекта");
    if (novelMode.empty()) textNovelView(layout);
    else interfaceElements(layout,novelUiRole(novelMode));

    document_->change([&](Json& data) {
        if (auto* node=findNode(data.at("objects"),id)) {
            (*node)["layout"]=relative;
            if (!novelMode.empty()) (*node)["mode"]=novelMode;
        }
    });
    activateTab(sceneTab(sceneId_));
    document_->selectObject(id);
    refreshMap();
    selectObject(id);
}

std::vector<std::string> StudioWindow::sceneTabs() const {
    std::vector<std::string> tabs;
    for (const auto& [id,entry] : documents_) tabs.push_back(sceneTab(id));
    return tabs;
}

std::vector<std::string> StudioWindow::documentTabs() const {
    auto result=sceneTabs();
    for (const auto& [tab,editor] : assetEditors_) result.push_back(tab);
    return result;
}

std::vector<std::string> StudioWindow::tabsClosingWithUiAssets(const std::vector<std::string>& tabs) const {
    std::vector<std::string> closing;
    const auto requested=[&](const std::string& tab){ return std::ranges::find(tabs,tab)!=tabs.end(); };
    for (const auto& tab : tabs) if (!tab.starts_with("asset:")) closing.push_back(tab);
    for (const auto& [tab,asset] : assetEditors_) {
        bool retained=workspace_->layout().groupWith(tab) && !requested(tab);
        bool touched=requested(tab);
        for (const auto& [id,entry] : documents_) {
            if (std::ranges::find(entry.uiAssets,tab)==entry.uiAssets.end()) continue;
            if (requested(sceneTab(id))) touched=true;
            else retained=true;
        }
        if (touched && !retained) closing.push_back(tab);
    }
    return closing;
}

bool StudioWindow::confirmClose(const std::vector<std::string>& tabs) {
    if (pendingProjectSave_) {
        const auto lock=lockProjectSave(*project_);
        finishPendingProjectSave();
    }
    std::vector<std::function<void()>> save;
    std::set<std::string,std::less<>> reviewed;
    for (const auto& tab : tabs) {
        QStringList names;
        std::function<void()> persist;
        if (const auto it=documents_.find(sceneOf(tab)); it!=documents_.end() && !reviewed.contains(it->first)) {
            for (const auto& id:scenesToSave({it->first})) {
                reviewed.insert(id);
                const auto& document=documents_.at(id).document;
                if (sceneNeedsSave(document)) names.push_back(pathString(document.path.filename()));
            }
            if (!names.empty()) persist=[this,id=it->first]{ saveLinkedScenes(id); };
        } else if (const auto asset=assetEditors_.find(tab); asset!=assetEditors_.end() && asset->second->dirty()) {
            auto* editor=asset->second;
            names.push_back(pathString(editor->path.filename()));
            persist=[editor]{ editor->save(); };
        }
        if (!persist) continue;
        const auto result=QMessageBox::question(this,tr("Несохранённые изменения"),
            tr("Сохранить изменения в %1?").arg(names.join(QStringLiteral(", "))),
            QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
        if (result==QMessageBox::Cancel) return false;
        if (result==QMessageBox::Save) save.push_back(std::move(persist));
    }
    for (const auto& persist : save) persist();
    refreshInspector();
    return true;
}

void StudioWindow::closeTabs(const std::vector<std::string>& tabs) {
    auto discardTabs=tabs;
    // Keep documents with linked undo entries available after their tabs close.
    const auto kept=std::erase_if(discardTabs,[&](const std::string& tab){
        const auto id=sceneOf(tab);
        const auto found=documents_.find(id);
        return found!=documents_.end() && (found->second.document.hasGroupedHistory() || scenesToSave({id}).size()>1 ||
            std::ranges::any_of(uiImportHistory_,[&](const auto& entry){
                return entry.first->origin==id && (entry.first->retained || entry.first->applied!=entry.first->saved);
            }));
    });
    const auto closing=tabsClosingWithUiAssets(discardTabs);
    if (!confirmClose(closing)) return;
    if (activeAsset_) for (const auto& tab : tabs) {
        const auto asset=assetEditors_.find(tab);
        if (asset!=assetEditors_.end() && asset->second==activeAsset_) activeAsset_=nullptr;
    }
    const auto oldGroup=workspace_->layout().groupWith(sceneTab(sceneId_));
    if (std::ranges::find(tabs,sceneTab(sceneId_))!=tabs.end()) {
        sceneId_.clear();
        document_=nullptr;
        canvas_=nullptr;
    }
    for (const auto& tab : closing) {
        if (const auto asset=assetEditors_.find(tab); asset!=assetEditors_.end()) {
            if (activeAsset_==asset->second) activeAsset_=nullptr;
            workspace_->forgetTab(tab);
            assetEditors_.erase(asset);
        }
        if (const auto id=sceneOf(tab); !id.empty()) {
            workspace_->forgetTab(tab);
            documents_.erase(id);
            editSession_.detach(id);
            clearDraft(id);
        }
    }
    workspace_->close(tabs);
    refreshUiEditors();
    if (!document_) {
        if (const auto* group=workspace_->layout().group(oldGroup)) activateTab(group->selected);
        if (!document_) {
            const auto open=std::ranges::find_if(documents_,[&](const auto& entry){
                return workspace_->layout().groupWith(sceneTab(entry.first));
            });
            if (open!=documents_.end()) workspace_->activate(sceneTab(open->first));
        }
        if (!document_) syncHierarchy();
    }
    syncUiDocks();
    refreshInspector();
    if (kept) statusBar()->showMessage(tr("Связанные правки сцен остались в проекте"),4000);
}

void StudioWindow::resetWorkspace() {
    auto layout=WorkspaceLayout::defaults();
    const int center=layout.editorGroup();
    for (const auto& tab : documentTabs()) if (workspace_->layout().groupWith(tab)) layout.open(tab,center);
    if (workspace_->layout().groupWith(visualMapTab)) layout.open(visualMapTab,center);
    if (!sceneId_.empty()) layout.activate(sceneTab(sceneId_));
    if (activeAsset_) for (const auto& [tab,editor] : assetEditors_)
        if (editor==activeAsset_) layout.activate(tab);
    workspace_->restore(std::move(layout));
    layoutSave_.start();
}

void StudioWindow::openPanel(const std::string& id) {
    if (id==visualMapTab) {
        run([this]{ openVisualMapEditor(); });
        return;
    }
    const auto& layout=workspace_->layout();
    if (id=="build" && !project_) return;
    if (id=="asset-store" || id=="game" || id=="build") {
        workspace_->open(id,layout.editorGroup());
        return;
    }
    auto group=layout.groupWith(id=="hierarchy" || id=="inspector"?sceneTab(sceneId_):id=="assets"?"console":"assets");
    if (!group) group=layout.editorGroup();
    workspace_->open(id,group);
}

void StudioWindow::revealAsset(const std::string& path) {
    if (!project_) return;
    const auto directory=project_->asset(path);
    if (!fs::is_directory(directory)) throw std::runtime_error("Папка пакета не найдена в проекте");
    browseAssets(directory);
    openPanel("assets");
}

void StudioWindow::browseAssets(const fs::path& directory) {
    assets_->setRootIndex(assetsModel_->setRootPath(pathString(directory)));
    assetsHome_->setVisible(directory!=project_->root()/"Assets");
}

void StudioWindow::showAssetMenu(const QPoint& point) {
    if (!assetHistory_) return;
    const auto index=assets_->indexAt(point);
    const auto file=fs::path(assetsModel_->filePath(index).toStdU16String());
    const bool directory=index.isValid() && assetsModel_->isDir(index);
    auto* menu=new QMenu(assets_);
    menu->setObjectName("projectAssetMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto parent=directory?file:index.isValid()?file.parent_path():
        fs::path(assetsModel_->rootPath().toStdU16String());
    menu->addAction(tr("Новая папка…"),this,[this,parent]{ run([&]{ createAssetFolder(parent); }); })
        ->setObjectName("newAssetFolder");
    menu->addAction(tr("Новая карта (.map)…"),this,[this,parent]{
        run([&]{ createAssetFile(parent,AssetFileType::Map); });
    })->setObjectName("newAssetMap");
    menu->addAction(tr("Новый документ UI (.ui)…"),this,[this,parent]{
        run([&]{ createAssetFile(parent,AssetFileType::Ui); });
    })->setObjectName("newAssetUi");
    menu->addAction(tr("Новый предмет (.item)…"),this,[this,parent]{
        run([&]{ createAssetFile(parent,AssetFileType::Item); });
    })->setObjectName("newAssetItem");
    const auto popup=[&]{ menu->popup(assets_->viewport()->mapToGlobal(point)); };
    if (!index.isValid()) {
        popup();
        return;
    }

    auto* selection=assets_->selectionModel();
    const auto mode=selection->isSelected(index)?QItemSelectionModel::NoUpdate:
        QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows;
    selection->setCurrentIndex(index,mode);
    auto paths=assets_->selectedPaths();
    if (paths.size()==1)
        menu->addAction(tr("Переименовать…"),this,[this,file]{ run([&]{ renameAsset(file); }); })
            ->setObjectName("renameAsset");
    menu->addAction(tr("Удалить"),this,[this,paths=std::move(paths)]{ run([&]{ deleteAssets(paths); }); })
         ->setObjectName("deleteAssets");
    menu->addSeparator();
    const auto relative=file.lexically_relative(project_->root()).generic_string();
    auto* open=menu->addAction(directory?tr("Открыть папку"):tr("Открыть"),this,[this,file,directory]{
        run([&]{
            if (directory) browseAssets(file);
            else if (!openAssetInEditor(file) && !QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(file))))
                throw std::runtime_error("Не удалось открыть выбранный ассет");
        });
    });
    open->setObjectName("openProjectAsset");
    QAction* use=nullptr;
    const bool sceneComponent=!directory && isSceneComponentFile(file);
    if (sceneComponent)
        use=menu->addAction(tr("Добавить в иерархию"),this,[this,file]{ run([&]{ importComponentFile(file); }); });
    if (!directory && file.extension()==".tsj")
        use=menu->addAction(tr("Подключить к открытой карте"),this,[this,relative]{ run([&]{ addTileset(relative); }); });
    if (!directory && file.extension()==".prefab") {
        bool novelScreen=false,novelMenu=false;
        try {
            const auto definition=readJson(file);
            novelScreen=isNovelScreenPrefab(definition);
            novelMenu=isNovelMenuPrefab(definition);
        }
        catch (const std::exception&) {} // Keep unreadable prefabs available in the source editor.
        if (novelScreen) {
            auto* insert=menu->addAction(tr("Добавить экран новеллы в сцену…"),this,[this,file]{
                run([&]{
                    const auto screen=readNovelScreenPrefab(project_->root(),file,readJson(file));
                    addVisualNovel(screen,containsPath(project_->asset(visualNovelPackage.folder()),file));
                });
            });
            insert->setObjectName("insertNovelScreenPrefab");
            insert->setEnabled(document_!=nullptr);
        } else if (novelMenu) {
            menu->addAction(tr("Использовать префаб меню…"),this,[this,file]{run([&]{useNovelMenuPrefab(file);});})
                ->setObjectName("useNovelMenuPrefab");
        } else use=menu->addAction(tr("Создать экземпляр на карте"),this,[this,relative]{ run([&]{ addObjectPrefab(relative); }); });
    }
    if (!directory && file.extension()==".prefab")
        menu->addAction(tr("Создать чертёж…"),this,[this,file,relative]{
            run([&]{
                if (!assetHistory_) return;
                const auto name=askAssetName(tr("Новый чертёж"),tr("Название чертежа"),pathString(file.stem()));
                if (!name || name->trimmed().isEmpty()) return;
                const auto id="blueprint."+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                const Json data={{"schema",1},{"id",id},{"name",name->toStdString()},{"prefab",relative},
                    {"steps",3},{"materials",Json::object()}};
                assetHistory_->createFile(file.parent_path(),fs::path(name->toStdU16String())+=".blueprint",data.dump(2)+'\n');
                assetFilesChanged();
            });
        })->setObjectName("newBlueprintFromPrefab");
    if (!directory && file.extension()==".furniture")
        use=menu->addAction(tr("Добавить на карту"),this,[this,relative]{ run([&]{ addFurniture(relative); }); });
    if (!directory && file.filename().string().ends_with(".room-kit.json"))
        menu->addAction(tr("Создать карту с этим набором"),this,[this,relative]{run([&]{addRoomRoot(relative);});});
    if (use) {
        use->setEnabled(sceneComponent?(document_ || file.extension()==".scene"):(canvas_ && canvas_->world().has_value()));
        use->setObjectName("useAssetOnMap");
    }

    menu->addSeparator();
#if defined(Q_OS_MACOS)
    const auto revealLabel=tr("Показать в Finder");
#elif defined(Q_OS_WIN)
    const auto revealLabel=tr("Показать в Проводнике");
#else
    const auto revealLabel=tr("Показать в файловом менеджере");
#endif
    auto* reveal=menu->addAction(revealLabel,this,[this,file]{
        run([&]{ showAssetInFileBrowser(file); });
    });
    reveal->setObjectName("revealProjectAsset");
    auto* copy=menu->addAction(tr("Скопировать путь в проекте"),this,[relative]{
        QApplication::clipboard()->setText(string(relative));
    });
    copy->setObjectName("copyProjectAssetPath");
    popup();
}

std::optional<QString> StudioWindow::askAssetName(const QString& title,const QString& label,const QString& initial) {
    bool accepted=false;
    auto name=QInputDialog::getText(assets_->window(),title,label,QLineEdit::Normal,initial,&accepted);
    focusAssets();
    return accepted?std::optional(std::move(name)):std::nullopt;
}

void StudioWindow::createAssetFolder(const fs::path& directory) {
    if (!assetHistory_) return;
    const auto name=askAssetName(tr("Новая папка"),tr("Название папки"),tr("Новая папка"));
    if (!name) return;
    assetHistory_->createFolder(directory,fs::path(name->toStdU16String()));
    assetFilesChanged();
}

void StudioWindow::createAssetFile(const fs::path& directory,AssetFileType type) {
    if (!assetHistory_) return;
    const bool map=type==AssetFileType::Map;
    const bool item=type==AssetFileType::Item;
    const auto extension=map?QStringLiteral(".map"):item?QStringLiteral(".item"):QStringLiteral(".ui");
    const auto suggestedName=(map?QStringLiteral("Map2D"):item?QStringLiteral("Item"):QStringLiteral("Interface"))+extension;
    auto name=askAssetName(map?tr("Новая карта"):item?tr("Новый предмет"):tr("Новый документ UI"),tr("Название файла"),suggestedName);
    if (!name) return;
    if (name->endsWith(extension,Qt::CaseInsensitive)) name->chop(extension.size());
    if (name->trimmed().isEmpty()) throw std::runtime_error("Введите название файла");
    const auto file=fs::path((*name+extension).toStdU16String());

    if (map) {
        auto data=newEditableMapAsset(QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString());
        data["object"]["name"]=name->toStdString();
        assetHistory_->createFile(directory,file,data.dump(2)+'\n');
    } else if (item) {
        const auto id="item."+QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const Json data={{"schema",1},{"id",id},{"name",name->toStdString()},{"stackLimit",1}};
        assetHistory_->createFile(directory,file,data.dump(2)+'\n');
    } else {
        assetHistory_->createFile(directory,file,emptyRpgUi);
    }
    assetFilesChanged();
}

void StudioWindow::renameAsset(const fs::path& path) {
    if (!assetHistory_) return;
    const auto name=askAssetName(tr("Переименовать"),tr("Новое имя"),pathString(path.filename()));
    if (name && assetHistory_->rename(path,fs::path(name->toStdU16String()))) assetFilesChanged();
}

void StudioWindow::deleteAssets(std::vector<fs::path> paths) {
    if (assetHistory_ && assetHistory_->erase(std::move(paths))) assetFilesChanged();
}

void StudioWindow::focusAssets() {
    assets_->window()->activateWindow();
    assets_->setFocus(Qt::OtherFocusReason);
}

void StudioWindow::assetFilesChanged() {
    if (!fs::is_directory(fs::path(assetsModel_->rootPath().toStdU16String())))
        browseAssets(project_->root()/"Assets");
    focusAssets();
    scanProjectTilesets();
    refreshTilePalette();
    syncAssetWarnings();
    refreshInspector();
}

bool StudioWindow::openAssetInEditor(const fs::path& file) {
    if (file.extension()==".item") {
        editItemAsset(file);
        return true;
    }
    if (file.filename().string().ends_with(".room-kit.json")) {
        openPanel("rooms");
        roomPanel_->inspectKit(*project_,file.lexically_relative(project_->root()).generic_string());
        return true;
    }
    if (file.extension()==".novel" || file.extension()==".rml" || file.extension()==".ui" ||
        file.extension()==".rcss" || file.extension()==".lua" || file.extension()==".prefab" || file.extension()==".blueprint" ||
        file.filename().string().ends_with(novelCastSuffix)) {
        openAsset(file.lexically_relative(project_->root()).generic_string());
        return true;
    }
    if (file.extension()==".scene")
        for (const auto& [id,path] : project_->data.at("scenes").items()) {
            if (project_->asset(path.get<std::string>())==file) {
                openScene(id);
                return true;
            }
        }
    return false;
}

void StudioWindow::editItemAsset(const fs::path& file) {
    const auto relative=file.lexically_relative(project_->root()).generic_string();
    auto data=readJson(project_->asset(relative));
    const auto [id,item]=parseItemAsset(*project_,relative,data);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Предмет"));
    QFormLayout form(&dialog);
    QLineEdit identity(string(id),&dialog);
    identity.setReadOnly(true);
    QLineEdit name(string(item.name),&dialog);
    name.setObjectName("itemName");
    QLineEdit description(string(item.description),&dialog);
    QSpinBox stack(&dialog);
    stack.setObjectName("itemStackLimit");
    stack.setRange(1,100000);
    stack.setValue(item.stackLimit);
    QStringList tagNames;
    for (const auto& tag:item.tags) tagNames.push_back(string(tag));
    QLineEdit tags(tagNames.join(QStringLiteral(", ")),&dialog);
    form.addRow(tr("ID"),&identity);
    form.addRow(tr("Название"),&name);
    form.addRow(tr("Описание"),&description);
    form.addRow(tr("Предел стака"),&stack);
    form.addRow(tr("Теги через запятую"),&tags);
    const auto imageField=[&](const QString& label,const char* key) {
        auto* row=new QWidget(&dialog);
        auto* layout=new QHBoxLayout(row);
        layout->setContentsMargins(0,0,0,0);
        auto* field=new QLineEdit(string(data.value(key,std::string{})),row);
        auto* browse=new QPushButton(tr("Выбрать…"),row);
        layout->addWidget(field);
        layout->addWidget(browse);
        connect(browse,&QPushButton::clicked,&dialog,[&,field]{
            const auto selected=QFileDialog::getOpenFileName(&dialog,tr("Выбрать изображение"),
                pathString(project_->asset("Assets")),tr("PNG (*.png *.PNG)"));
            if (selected.isEmpty()) return;
            const auto path=fs::path(selected.toStdU16String());
            if (!containsPath(project_->root(),path)) {
                QMessageBox::warning(&dialog,dialog.windowTitle(),tr("Выберите изображение внутри проекта."));
                return;
            }
            field->setText(pathString(path.lexically_relative(file.parent_path())));
        });
        form.addRow(label,row);
        return field;
    };
    const auto* icon=imageField(tr("Иконка"),"icon");
    const auto* worldSprite=imageField(tr("Спрайт на карте"),"worldSprite");
    QDialogButtonBox buttons(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        try {
            auto updated=data;
            updated["name"]=name.text().trimmed().toStdString();
            if (updated.at("name")=="") throw std::runtime_error("Введите название предмета");
            updated["description"]=description.text().toStdString();
            updated["stackLimit"]=stack.value();
            updated["icon"]=icon->text().trimmed().toStdString();
            updated["worldSprite"]=worldSprite->text().trimmed().toStdString();
            updated["tags"]=Json::array();
            for (const auto& tag:tags.text().split(',')) {
                const auto trimmed=tag.trimmed();
                if (!trimmed.isEmpty()) updated["tags"].push_back(trimmed.toStdString());
            }
            parseItemAsset(*project_,relative,updated);
            if (updated!=data) writeJson(file,updated);
            dialog.accept();
        } catch (const std::exception& failure) {
            QMessageBox::warning(&dialog,dialog.windowTitle(),QString::fromUtf8(failure.what()));
        }
    });
    dialog.exec();
}

void StudioWindow::showAssetInFileBrowser(const fs::path& file) {
#if defined(Q_OS_MACOS)
    const bool shown=QProcess::startDetached("/usr/bin/open",{"-R",pathString(file)});
#elif defined(Q_OS_WIN)
    const bool shown=QProcess::startDetached("explorer.exe",{"/select,"+QDir::toNativeSeparators(pathString(file))});
#else
    const bool shown=QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(file.parent_path())));
#endif
    if (!shown) throw std::runtime_error("Не удалось показать выбранный ассет в файловом менеджере");
}

void StudioWindow::addFurniture(const std::string& asset) {
    if (!document_) throw std::runtime_error("Откройте карту, чтобы добавить предмет");
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    placeFurnitureAsset(*project_,*document_,asset,id);
    refreshMap();
}

void StudioWindow::addTileset(const std::string& asset) {
    if (!document_) throw std::runtime_error("Откройте карту, чтобы подключить тайлсет");
    if (attachTileset(*project_,*document_,asset)) refreshMap();
    if (!canvas_->world()) return;
    if (const auto* map=editingMap(*document_)) {
        if (tileMapSelected(*document_)) openSelectedMapTools();
        else selectObject(map->at("id"));
    }
    const auto canonical=fs::weakly_canonical(project_->asset(asset));
    for (const auto& entry : canvas_->world()->atlases)
        if (fs::weakly_canonical(entry.definition)==canonical) {
            tileset_->setCurrentIndex(tileset_->findData(entry.first));
            break;
        }
}

void StudioWindow::openSelectedMapTools() {
    if (!document_ || !tileMapSelected(*document_)) return;
    if (visualMapActive_) return;
    const auto* map=editingMap(*document_);
    if (map && !selectedTileLayer() && mapTileSource(*map).contains("roomLayout")) openPanel("rooms");
    else openTilePalette();
}

void StudioWindow::openTilePalette(bool focus) {
    scanProjectTilesets();
    refreshTilePalette();
    const auto tab=visualMapActive_?std::string(visualMapTab):sceneTab(sceneId_);
    openPanel("tiles");
    const auto canvasGroup=workspace_->layout().groupWith(tab);
    if (canvasGroup && workspace_->layout().groupWith("tiles")==canvasGroup) {
        workspace_->move("tiles",canvasGroup,DropZone::Bottom,0);
        workspace_->activate(tab);
    }
    if (focus) {
        auto* window=tilePanel_->window();
        if (window!=QApplication::activeWindow()) {
            window->raise();
            window->activateWindow();
        }
        if (tileSearch_->isEnabled()) tileSearch_->setFocus(Qt::OtherFocusReason);
    }
}

void StudioWindow::saveWorkspace() {
    if (!project_) return;
    const auto directory=project_->root()/".cnovels";
    fs::create_directories(directory);
    auto state=workspace_->layout().save();
    state["activeScene"]=sceneId_;
    if (activeAsset_) for (const auto& [tab,editor] : assetEditors_)
        if (editor==activeAsset_) state["activeAsset"]=tab;
    QSaveFile file(pathString(directory/layoutFile));
    const auto bytes=QByteArray::fromStdString(state.dump(2)+"\n");
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}

void StudioWindow::previewInspectorColor(const std::vector<std::string>& ids,const std::string& field,const QColor& color) {
    if (!color.isValid()) {
        if (colorPreviewCanvas_) colorPreviewCanvas_->setColorPreview(std::nullopt);
        colorPreviewCanvas_.clear();
        visualCanvas_->setColorPreview(std::nullopt);
        return;
    }
    if (!document_ || !canvas_ || !canvas_->world()) return;

    using Field=MapCanvas::ColorPreview::Field;
    MapCanvas::ColorPreview preview{Field::Floor,
        {Uint8(color.red()),Uint8(color.green()),Uint8(color.blue()),Uint8(color.alpha())},{}};
    if (field=="color") {
        preview.field=Field::Light;
        preview.lightIds=ids;
    } else {
        if (ids.size()!=1) return;
        const auto& nodes=document_->data.at("objects");
        const auto* owner=sceneOwner(nodes,ids.front());
        if (ids.front()!=document_->editorMap && (field!="gridColor" || !owner || owner->at("id")!=document_->editorMap))
            return;
        if (field=="gridColor") preview.field=Field::Grid;
        else if (field!="backgroundColor") return;
    }
    if (colorPreviewCanvas_ && colorPreviewCanvas_!=canvas_) colorPreviewCanvas_->setColorPreview(std::nullopt);
    colorPreviewCanvas_=canvas_;
    canvas_->setColorPreview(preview);
    if (visualSceneId_==sceneId_ && visualMapId_==document_->editorMap) visualCanvas_->setColorPreview(std::move(preview));
}

bool StudioWindow::reloadSceneView(SceneTab& entry,bool refreshPreview) {
    auto& document=entry.document;
    std::optional<Map2D> world;
    run([&]{ world=loadWorld(*project_,document); });
    const auto* map=editingMap(document);
    const auto mapId=map?map->at("id").get<std::string>():std::string{};
    const auto switched=mapId!=document.editorMap;
    document.editorMap=mapId;
    const auto empty=Json::array();
    entry.canvas->setMap(std::move(world),map?sceneMapChildren(document.data.at("objects"),*map):empty,
                         switched,document.editorHidden,document.editorLocked);
    entry.canvas->setRootGizmos(document.data,map);
    document.retainExistingSelection();
    refreshSceneUi(entry,refreshPreview);
    return switched;
}

void StudioWindow::refreshMap(bool refreshPreview) {
    if (reloadSceneView(documents_.at(sceneId_),refreshPreview)) {
        roomZone_.clear();
        roomWall_.reset();
        roomPlace_=false;
        showSelectedSceneView();
    }
    syncHierarchy();
    draftSave_.start();
}

void StudioWindow::refreshLinkedScenes(const std::vector<std::string>& ids,const std::string& origin) {
    smartTileBrush_=nullptr;
    for (auto& [id,entry]:documents_) {
        if (id==sceneId_) continue;
        if (std::ranges::find(ids,id)==ids.end() && entry.document.data.value("backgroundScene",std::string{})!=origin) continue;
        reloadSceneView(entry,true);
        entry.canvas->selectObjects(entry.document.selection());
        refreshSceneTabTitle(id);
    }
    if (document_) refreshMap(true);
    else draftSave_.start();
}

void StudioWindow::selectObject(const std::string& id) {
    document_->selectObject(id);
    rpgHierarchy_->setSelection(document_->selection(),true);
    showSelectedSceneView();
    syncUiDocks();
    if (const auto* map=editingMap(*document_);map && map->at("id")!=document_->editorMap) refreshMap();
    else canvas_->selectObject(id);
    refreshInspector();
    openSelectedMapTools();
}

void StudioWindow::toggleObjectSelection(const std::string& id) {
    if (!document_) return;
    if (document_->selected==id) {
        if (document_->additionalSelected.empty()) document_->selectObject("scene");
        else {
            document_->selected=std::move(document_->additionalSelected.back());
            document_->additionalSelected.pop_back();
        }
    } else if (document_->isSelected(id)) {
        std::erase(document_->additionalSelected,id);
    } else {
        if (document_->selected!="scene") document_->additionalSelected.push_back(document_->selected);
        document_->selected=id;
    }
    rpgHierarchy_->setSelection(document_->selection());
    canvas_->selectObjects(document_->selection());
    refreshInspector();
}

bool StudioWindow::refreshSceneTabTitle(const std::string& id) {
    const auto& entry=documents_.at(id);
    const bool modified=sceneNeedsSave(entry.document) || std::ranges::any_of(entry.uiAssets,
        [this](const auto& tab){ return assetEditors_.at(tab)->dirty(); });
    workspace_->setTitle(sceneTab(id),pathString(entry.document.path.filename()),modified);
    return modified;
}

void StudioWindow::refreshInspector() {
    const bool dirty=document_ && refreshSceneTabTitle(sceneId_);
    const bool painting=document_ && !activeAsset_ && tileMapSelected(*document_) && tileLayer_->count()>1;
    if (painting) {
        const auto* selected=findNode(document_->data.at("objects"),document_->selected);
        if (selected && isTileLayerObject(*selected)) tileLayer_->setCurrentIndex(tileLayer_->findData(string(document_->selected)));
    }
    tileLayer_->setEnabled(painting);
    tileGid_->setEnabled(canvas_ && canvas_->world());
    if (painting && tileLayer_->currentIndex()<=0) tileLayer_->setCurrentIndex(1);
    inspector_->setSelection(project_?&*project_:nullptr,
        activeAsset_ && !inspector_->lockedFor(document_)?nullptr:document_);
    refreshRoomPanel();
    refreshPreviewControls();
    closeTab_->setEnabled(project_.has_value());
    saveAll_->setEnabled(project_.has_value());
    scenes_->setEnabled(project_.has_value());
    projectAudio_->setEnabled(project_.has_value());
    projectStartup_->setEnabled(project_.has_value());
    projectAppearance_->setEnabled(project_.has_value());
    save_->setEnabled(activeAsset_?activeAsset_->dirty():dirty);
    refreshHistoryActions();
    setWindowTitle(project_?tr("C Novel — %1%2").arg(string(project_->name()),dirty?" *":""):
                            tr("C Novel"));
}

const Json* StudioWindow::selectedTileLayer() const {
    if (!document_ || !document_->additionalSelected.empty()) return nullptr;
    const auto* node=findNode(document_->data.at("objects"),document_->selected);
    return node && isTileLayerObject(*node)?node:nullptr;
}

void StudioWindow::refreshTiles() {
    const auto current=tileLayer_->currentData();
    tileLayer_->clear();
    tileLayer_->addItem(tr("Выберите слой"),QString{});
    if (canvas_ && canvas_->world()) {
        const auto& map=*canvas_->world();
        const auto* node=document_?editingMap(*document_):nullptr;
        for (const auto* layers : {&map.back,&map.front})
            for (const auto& layer : *layers) {
                const auto* item=layer.authored&&node?findNode(node->at("children"),layer.name):nullptr;
                tileLayer_->addItem(string(item?objectEditorName(*item):layer.name),string(layer.name));
            }
    }
    const auto index=tileLayer_->findData(current);
    if (index>=0) tileLayer_->setCurrentIndex(index);
    refreshTilePalette();
}

std::string StudioWindow::addSceneNode(const std::string& type,const std::string& name,Json components,bool underSelection) {
    if (!document_) throw std::runtime_error("Откройте сцену");
    if (type!="Object" && type!="Group") throw std::runtime_error("Studio can add Object and Group");
    const auto& scene=documents_.at(sceneId_);
    if (scene.uiPage && scene.page->currentWidget()==scene.uiPage)
        throw std::runtime_error("Выберите Map 2D, чтобы добавить объект карты");
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    const auto* map=editingMap(*document_);
    if (!map || !canvas_->world()) throw std::runtime_error("Выберите Map 2D");
    const auto& nodes=document_->data.at("objects");
    const auto& items=mapItemRoot(nodes,*map);
    const auto itemsId=items.at("id").get<std::string>();
    const auto* folder=editorFolder(document_->data,document_->selected);
    const auto folderId=folder?document_->selected:std::string{};
    const auto* selection=findNode(nodes,document_->selected);
    const bool withinItems=selection && (selection==&items ||
        (items.contains("children") && findNode(items.at("children"),document_->selected)));
    const auto parent=withinItems && (underSelection || selection->at("type")=="Group")?document_->selected:itemsId;
    if (type=="Group") {
        createEditorFolder(*document_,id,folder?folderId:underSelection?parent:itemsId,name.empty()?tr("Папка").toStdString():name,{});
        document_->selectObject(id);
        refreshMap();
        return id;
    }
    const auto anchor=canvas_->world()->spawn;
    document_->change([&](Json& data) {
        auto& root=data.at("objects");
        Json node=std::move(components);
        node["id"]=id;
        node["name"]=name.empty()?type:name;
        node["type"]=type;
        auto* target=findNode(root,parent);
        if (type=="Object") {
            node["x"]=anchor.x;
            node["y"]=anchor.y;
            if (&items!=map && !node.contains("snapToGrid")) node["snapToGrid"]=true;
            if (node.contains("wall")) {
                node["x"]=std::floor(anchor.x/canvas_->world()->tileWidth)*canvas_->world()->tileWidth;
                node["y"]=std::floor(anchor.y/canvas_->world()->tileHeight)*canvas_->world()->tileHeight;
            } else if (node.value("snapToGrid",false)) {
                const auto position=snapToGrid(*canvas_->world(),node,anchor.x,anchor.y);
                node["x"]=position.x;
                node["y"]=position.y;
            }
        }
        (*target)["children"].push_back(std::move(node));
        if (!folderId.empty()) data.at("editorFolders").at(folderId).at("members").push_back(id);
        const auto* owner=sceneOwner(root,id);
        loadSceneMap2D(*project_,root,*owner);
        validateObjectAudio(*project_,*findNode(root,id),data);
    });
    document_->selectObject(id);
    refreshMap();
    return id;
}

bool StudioWindow::assetsHaveFocus() const {
    const auto* focus=QApplication::focusWidget();
    return focus && (focus==assets_ || assets_->isAncestorOf(focus) ||
                     (focus==assetsHome_ && assetsHome_->isVisible()));
}

void StudioWindow::refreshHistoryActions() {
    if (assetHistory_ && assetsHaveFocus()) {
        undo_->setEnabled(assetHistory_->canUndo());
        redo_->setEnabled(assetHistory_->canRedo());
    } else {
        undo_->setEnabled(activeAsset_?activeAsset_->canUndo():document_!=nullptr);
        redo_->setEnabled(activeAsset_?activeAsset_->canRedo():document_!=nullptr);
    }
}

void StudioWindow::editHistory(bool redo) {
    if (assetHistory_ && assetsHaveFocus()) {
        if (redo?assetHistory_->redo():assetHistory_->undo()) assetFilesChanged();
        return;
    }
    auto* editor=editingAsset();
    const auto* focus=QApplication::focusWidget();
    const bool sceneControls=focus && (inspector_->isAncestorOf(focus) || visualEditor_->isAncestorOf(focus) ||
        (rpgHierarchy_->isAncestorOf(focus) && rpgHierarchy_->selectedElement().first.empty()));
    if (editor && (activeAsset_ || (!sceneControls && (redo?editor->canRedo():editor->canUndo())))) {
        editor->history(redo);
    } else editSceneHistory(redo);
}

void StudioWindow::trackLinkedHistory(const Document::HistoryGroup& group) {
    if (group->ids.size()<2 && !uiImportHistory_.contains(group)) return;
    if (group->applied!=group->saved) unsavedSceneGroups_.insert(group);
    else unsavedSceneGroups_.erase(group);
}

void StudioWindow::editSceneHistory(bool redo,const std::string& id) {
    const auto found=documents_.find(id.empty()?sceneId_:id);
    if (found==documents_.end()) return;
    auto& document=found->second.document;
    const auto group=document.historyGroup(redo);
    const auto import=uiImportHistory_.find(group);
    if (!group || (group->ids.size()<2 && import==uiImportHistory_.end())) {
        if (redo?document.redo():document.undo()) {
            if (found->first==sceneId_) refreshMap();
            else refreshLinkedScenes({found->first},found->first);
        }
        return;
    }
    std::vector<std::pair<Document*,Json>> changes;
    changes.reserve(group->ids.size());
    for (const auto& id:group->ids) {
        auto& related=documents_.at(id).document;
        if (related.historyGroup(redo)!=group)
            throw std::runtime_error((redo?"Сначала повторите связанные правки сцены: ":
                                            "Сначала отмените более поздние правки сцены: ")+id);
        auto updated=related.previewHistoryStep(redo);
        if (!updated) throw std::runtime_error("История связанной сцены недоступна: "+id);
        related.reserveHistoryStep(!redo);
        changes.emplace_back(&related,std::move(*updated));
    }
    if (import!=uiImportHistory_.end()) {
        const auto lock=lockSave();
        finishPendingProjectSave();
        const auto& folder=import->second;
        if (!redo) checkUiImportUndo(folder,group->origin,changes.front().second,group->saved);
        // A saved scene keeps its on-disk assets until its undone binding is saved.
        if (!group->saved) assetHistory_->showFolder(folder,redo);
        if (!redo) closeUiImportTabs(folder.visible);
    }
    if (group->ids.size()>1 && redo!=group->saved) unsavedSceneGroups_.insert(group);
    for (auto& [related,updated]:changes) related->applyHistoryStep(redo,std::move(updated));
    group->applied=redo;
    trackLinkedHistory(group);
    refreshLinkedScenes(group->ids,group->origin);
    if (import!=uiImportHistory_.end()) assetFilesChanged();
}

std::set<std::string,std::less<>> StudioWindow::scenesToSave(std::set<std::string,std::less<>> scenes) const {
    for (std::size_t count=0;count!=scenes.size();) {
        count=scenes.size();
        for (const auto& group:unsavedSceneGroups_)
            if (std::ranges::any_of(group->ids,[&](const auto& member){ return scenes.contains(member); }))
                scenes.insert(group->ids.begin(),group->ids.end());
    }
    return scenes;
}

void StudioWindow::saveLinkedScenes(const std::string& id) {
    saveProjectDocuments({id},{});
}

void StudioWindow::saveProjectDocuments(std::set<std::string,std::less<>> scenes,const std::vector<std::string>& assetTabs) {
    const auto lock=lockProjectSave(*project_);
    finishPendingProjectSave();
    scenes=scenesToSave(std::move(scenes));
    ProjectSavePlan transaction;
    for (const auto& scene:scenes) {
        const auto& document=documents_.at(scene).document;
        if (readText(document.path)!=document.baseRevision())
            throw std::runtime_error("Файл сцены изменился на диске: "+scene);
        transaction.revisions.emplace(fs::weakly_canonical(document.path),document.baseRevision());
    }
    PendingProjectSave pending;
    const auto collectText=[&](const fs::path& path,std::string text) {
        const auto file=fs::weakly_canonical(path);
        const auto [saved,inserted]=transaction.writes.try_emplace(file,std::move(text));
        if (!inserted && saved->second!=text) throw std::runtime_error("Черновики сохраняют разные версии файла: "+path.string());
    };
    for (const auto& tab:assetTabs) {
        auto* asset=assetEditors_.at(tab);
        if (auto draft=asset->prepareSave()) {
            const auto path=fs::weakly_canonical(asset->path);
            transaction.revisions.emplace(path,std::move(draft->before));
            collectText(path,draft->after);
            pending.assetRevisions.emplace(tab,std::move(draft->after));
        }
    }
    const JsonWriter collectJson=[&](const fs::path& path,const Json& value){ collectText(path,value.dump(2)+'\n'); };
    for (const auto& scene:scenes) {
        transaction.drafts.push_back(draftPath(*project_,scene));
        const auto& document=documents_.at(scene).document;
        if (!sceneNeedsSave(document)) continue;
        auto serialized=document.data;
        saveSceneAssets(serialized,collectJson,&document.savedData());
        auto revision=document.baseRevision();
        if (saveMapReferences(scene,serialized,document,collectJson)) {
            collectJson(document.path,encodeSceneAsset(std::move(serialized)));
            revision=transaction.writes.at(fs::weakly_canonical(document.path));
        }
        pending.scenes.emplace(scene,PendingProjectSave::Revision{std::move(revision),document.data});
    }
    for (const auto& group:unsavedSceneGroups_) {
        if (!scenes.contains(group->ids.front())) continue;
        pending.groups.emplace_back(group,group->applied);
        const auto imported=uiImportHistory_.find(group);
        if (imported==uiImportHistory_.end() || group->applied || !group->saved) continue;
        const auto& folder=imported->second;
        checkUiImportUndo(folder,group->origin,documents_.at(group->origin).document.data,true);
        fs::create_directory(folder.archive);
        for (const auto& entry:fs::directory_iterator(folder.visible))
            transaction.moves.push_back({entry.path(),folder.archive/entry.path().filename()});
    }

    if (transaction.writes.empty() && transaction.drafts.empty()) return;
    pendingProjectSave_=std::move(pending);
    try { stageProjectSave(*project_,transaction); }
    catch (...) {
        if (!fs::exists(projectSaveJournalPath(*project_))) pendingProjectSave_.reset();
        throw;
    }
    finishPendingProjectSave();
}

void StudioWindow::finishPendingProjectSave() {
    if (!pendingProjectSave_) {
        if (fs::exists(projectSaveJournalPath(*project_)))
            throw std::runtime_error("Обнаружено незавершённое сохранение. Откройте проект заново для восстановления.");
        return;
    }
    if (!replayProjectSaveJournal(*project_))
        throw std::runtime_error("Журнал незавершённого сохранения исчез: "+projectSaveJournalPath(*project_).string());
    auto pending=std::move(*pendingProjectSave_);
    pendingProjectSave_.reset();
    std::vector<std::string> refreshed;
    for (auto& [id,revision]:pending.scenes) {
        auto& document=documents_.at(id).document;
        if (document.data==revision.snapshot) {
            auto saved=Json::parse(revision.disk);
            decodeSceneAsset(saved);
            loadMapAssetDrafts(*project_,saved);
            if (saved!=document.data) {
                document.rebaseCurrent(saved);
                document.retainExistingSelection();
                revision.snapshot=std::move(saved);
                refreshed.push_back(id);
            }
        }
        document.markSaved(std::move(revision.disk),std::move(revision.snapshot));
        refreshSceneTabTitle(id);
    }
    for (const auto& [group,saved]:pending.groups) {
        const auto imported=uiImportHistory_.find(group);
        if (imported!=uiImportHistory_.end() && !saved && group->saved) {
            std::error_code cleanup;
            fs::remove(imported->second.visible,cleanup);
            closeUiImportTabs(imported->second.visible);
        }
        group->saved=saved;
        trackLinkedHistory(group);
    }
    for (auto& [tab,content]:pending.assetRevisions) assetEditors_.at(tab)->markSaved(std::move(content));
    if (!refreshed.empty() && document_) refreshLinkedScenes(refreshed,sceneId_);
}

void StudioWindow::saveCurrent() {
    if (activeAsset_) {
        const auto tab=std::ranges::find_if(assetEditors_,[this](const auto& entry){ return entry.second==activeAsset_; });
        if (tab!=assetEditors_.end()) saveProjectDocuments({}, {tab->first});
        return;
    }
    if (!document_) return;
    const bool sceneDirty=sceneNeedsSave(*document_) || scenesToSave({sceneId_}).size()>1;
    std::set<std::string,std::less<>> scenes;
    if (sceneDirty) scenes.insert(sceneId_);
    saveProjectDocuments(std::move(scenes),documents_.at(sceneId_).uiAssets);
    if (sceneDirty) {
        refreshInspector();
        statusBar()->showMessage(tr("Сцена сохранена"));
    }
}

void StudioWindow::saveAll() {
    if (!project_) return;
    std::set<std::string,std::less<>> scenes;
    for (auto& [id,entry] : documents_) {
        if (sceneNeedsSave(entry.document)) scenes.insert(id);
    }
    std::vector<std::string> assets;
    for (const auto& [id,asset]:assetEditors_) if (asset->dirty()) assets.push_back(id);
    saveProjectDocuments(std::move(scenes),assets);
    refreshInspector();
}

void StudioWindow::closeFocusedTab() {
    auto tab=workspace_->focusedTab();
    if (tab.empty() && activeAsset_)
        for (const auto& [id,asset] : assetEditors_) if (activeAsset_==asset) tab=id;
    if (tab.empty() && document_) tab=sceneTab(sceneId_);
    if (!tab.empty()) closeTabs({tab});
}

bool StudioWindow::sceneNeedsSave(const Document& document) const {
    return document.dirty()||hasUnsavedMapAssets(*project_,document.data,&document.savedData());
}

void StudioWindow::saveSceneAssets(Json& scene,const JsonWriter& write,const Json* savedScene) {
    // Saving a scene can create new Map 2D files. Preserve paths intentionally cleared in Assets.
    const auto check=[&](auto& self,const Json& nodes)->void {
        for (const auto& node : nodes) {
            if (node.contains("mapFile") && !node.contains("mapAssetId") && assetHistory_) {
                const auto asset=node.at("mapFile").get<std::string>();
                const auto path=project_->asset(asset);
                if (!fs::exists(fs::symlink_status(path)) && assetHistory_->affects(path))
                    throw std::runtime_error("Файл карты перемещён или удалён: "+asset+
                        ". Восстановите файл или выберите актуальный путь в инспекторе.");
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    check(check,scene.at("objects"));
    saveSceneMapAssets(*project_,scene,write,savedScene);
    saveComponentFiles(scene,write);
}

void StudioWindow::saveScene() {
    saveLinkedScenes(sceneId_);
    refreshInspector();
    statusBar()->showMessage(tr("Сцена сохранена"));
}

void StudioWindow::editNovelDelivery(AssetEditor& editor,int line) {
    const auto program=compileProjectNovel(editor.source(),editor.path,project_->data);
    const auto statement=std::ranges::find(program.instructions,line,&NovelInstruction::line);
    QStringList scopes{tr("По умолчанию для проекта"),tr("Эта новелла")};
    std::vector<std::pair<std::string,std::string>> keys{{"default",{}},
        {"novels",editor.path.lexically_relative(project_->root()).generic_string()}};
    if (statement!=program.instructions.end() && statement->kind==NovelInstruction::Kind::Say) {
        if (!statement->name.empty()) {
            scopes << tr("Персонаж %1").arg(string(statement->name));
            keys.emplace_back("characters",statement->name);
        }
        if (!statement->textKey.empty()) {
            scopes << tr("Реплика %1").arg(string(statement->textKey));
            keys.emplace_back("lines",statement->textKey);
        }
    }
    auto selected=0;
    if (scopes.size()>1) {
        bool confirmed=false;
        const auto scope=QInputDialog::getItem(this,tr("Подача текста"),tr("Настройки для"),scopes,0,false,&confirmed);
        if (!confirmed) return;
        selected=scopes.indexOf(scope);
    }
    const auto& [group,key]=keys.at(static_cast<std::size_t>(selected));
    auto manifest=project_->data;
    auto& settings=manifest["novelDelivery"];
    auto& preset=key.empty()?settings[group]:settings[group][key];
    if (preset.is_null()) preset=Json::object();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Подача текста"));
    QFormLayout form(&dialog);
    QDoubleSpinBox cps(&dialog),gain(&dialog);
    cps.setRange(-1,240);
    cps.setSpecialValueText(tr("По умолчанию"));
    cps.setValue(preset.value("cps",-1.));
    gain.setRange(-1,100);
    gain.setSpecialValueText(tr("По умолчанию"));
    gain.setValue(preset.contains("soundGain")?100.*preset.at("soundGain").get<double>():-1.);
    QSpinBox frequency(&dialog);
    frequency.setRange(0,64);
    frequency.setSpecialValueText(tr("По умолчанию"));
    frequency.setValue(preset.value("soundEvery",0));
    QWidget soundPicker(&dialog);
    QHBoxLayout soundLayout(&soundPicker);
    soundLayout.setContentsMargins(0,0,0,0);
    QLineEdit sound(string(preset.value("sound",std::string{})),&soundPicker);
    sound.setPlaceholderText(tr("Путь к WAV, OGG или FLAC в проекте"));
    QPushButton browseSound(tr("Выбрать…"),&soundPicker);
    soundLayout.addWidget(&sound);
    soundLayout.addWidget(&browseSound);
    connect(&browseSound,&QPushButton::clicked,&dialog,[&] {
        const auto file=QFileDialog::getOpenFileName(&dialog,tr("Короткий звук"),pathString(project_->root()),
                                                     tr("Аудиофайл (*.wav *.ogg *.flac)"));
        if (file.isEmpty()) return;
        const auto relative=fs::path(file.toStdU16String()).lexically_relative(project_->root());
        if (relative.empty() || *relative.begin()=="..") {
            QMessageBox::information(&dialog,tr("Короткий звук"),tr("Выберите аудиофайл в папке проекта."));
            return;
        }
        sound.setText(string(relative.generic_string()));
    });
    QCheckBox silence(tr("Явно отключить короткий звук"),&dialog);
    silence.setChecked(preset.contains("sound") && sound.text().isEmpty());
    QComboBox voice(&dialog);
    voice.addItems({tr("По умолчанию"),tr("Ждать окончания"),tr("Разрешить продолжить")});
    if (preset.contains("waitVoice")) voice.setCurrentIndex(preset.at("waitVoice").get<bool>()?1:2);
    QComboBox effect(&dialog);
    effect.addItem(tr("По умолчанию"),QString{});
    effect.addItem(tr("Печать"),"type");
    effect.addItem(tr("Плавное появление"),"fade");
    effect.addItem(tr("Падение с отскоком"),"bounce");
    effect.setCurrentIndex(std::max(0,effect.findData(string(preset.value("effect",std::string{})))));
    const auto motionField=[&](QDoubleSpinBox& field,const char* key,double minimum,double maximum,double scale) {
        field.setRange(minimum-1.,maximum);
        field.setSpecialValueText(tr("По умолчанию"));
        field.setValue(preset.contains(key)?preset.at(key).get<double>()*scale:minimum-1.);
    };
    QDoubleSpinBox animationDuration(&dialog),height(&dialog),flash(&dialog),pitch(&dialog);
    motionField(animationDuration,"duration",50.,1000.,1000.);
    motionField(height,"height",0.,40.,1.);
    motionField(flash,"accentFlash",0.,100.,100.);
    motionField(pitch,"pitchVariation",0.,25.,100.);
    form.addRow(tr("Графем в секунду, 0 — мгновенно"),&cps);
    form.addRow(tr("Эффект появления"),&effect);
    form.addRow(tr("Длительность эффекта, мс"),&animationDuration);
    form.addRow(tr("Высота падения, dp"),&height);
    form.addRow(tr("Усиление акцента при появлении, %"),&flash);
    form.addRow(tr("Короткий звук"),&soundPicker);
    form.addRow(&silence);
    form.addRow(tr("Громкость звука, %"),&gain);
    form.addRow(tr("Звук на каждую N-ю букву"),&frequency);
    form.addRow(tr("Разброс тона, %"),&pitch);
    form.addRow(tr("Ручной переход при озвучке"),&voice);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    for (const auto* field:{"cps","sound","soundGain","soundEvery","waitVoice","effect","duration","height","accentFlash","pitchVariation"})
        preset.erase(field);
    if (cps.value()>=0.) preset["cps"]=cps.value();
    if (gain.value()>=0.) preset["soundGain"]=gain.value()/100.;
    if (frequency.value()>0) preset["soundEvery"]=frequency.value();
    if (voice.currentIndex()>0) preset["waitVoice"]=voice.currentIndex()==1;
    if (effect.currentIndex()>0) preset["effect"]=effect.currentData().toString().toStdString();
    if (animationDuration.value()>=50.) preset["duration"]=animationDuration.value()/1000.;
    if (height.value()>=0.) preset["height"]=height.value();
    if (flash.value()>=0.) preset["accentFlash"]=flash.value()/100.;
    if (pitch.value()>=0.) preset["pitchVariation"]=pitch.value()/100.;
    if (silence.isChecked() || !sound.text().trimmed().isEmpty())
        preset["sound"]=silence.isChecked()?std::string{}:sound.text().trimmed().toStdString();
    for (const auto& asset:novelDeliveryAssets(manifest))
        if (!fs::is_regular_file(project_->asset(asset))) throw std::runtime_error("Missing novel delivery sound: "+asset);
    saveNovelSettings(std::move(manifest));
    statusBar()->showMessage(tr("Подача текста сохранена"));
}

void StudioWindow::saveNovelSettings(Json manifest) {
    const auto before=readText(project_->manifest);
    if (Json::parse(before)!=project_->data) throw std::runtime_error("The project manifest changed on disk");
    ProjectSavePlan transaction;
    transaction.revisions[project_->manifest]=before;
    transaction.writes[project_->manifest]=manifest.dump(2)+'\n';
    stageProjectSave(*project_,transaction);
    replayProjectSaveJournal(*project_);
    project_->data=std::move(manifest);
}

void StudioWindow::playNovel(bool chooseEntry,AssetEditor* editor,int novelLine,bool still) {
    if (!editor) editor=activeAsset_;
    if (!editor || editor->path.extension()!=".novel")
        throw std::runtime_error("Откройте вкладку новеллы в «Ассетах»");
    if (!still && player_.state()!=QProcess::NotRunning) throw std::runtime_error("Сначала остановите Player");
    const auto path=editor->path;
    const auto source=editor->source();
    const auto program=isTextNovel(source)?std::optional{compileProjectNovel(source,path,project_->data)}:std::nullopt;
    struct Binding { std::string scene,id,name,entry; };
    std::vector<Binding> bindings;
    const auto findNovels=[&](auto& self,const std::string& scene,const Json& nodes)->void {
        for (const auto& node : nodes) {
            if (!node.value("enabled",true)) continue;
            if (sceneObjectType(node)=="VisualNovel") {
                const auto asset=node.value("asset",std::string{});
                if (!asset.empty() && project_->asset(asset)==path)
                    bindings.push_back({scene,node.at("id"),node.value("name",node.at("id").get<std::string>()),
                                        node.value("entry",std::string{})});
            }
            if (node.contains("children")) self(self,scene,node.at("children"));
        }
    };
    if (document_) findNovels(findNovels,sceneId_,document_->data.at("objects"));
    if (bindings.empty() || (chooseEntry && program))
        for (const auto& [id,file]:project_->data.at("scenes").items()) {
            if (document_ && id==sceneId_) continue;
            const auto open=documents_.find(id);
            const auto data=open==documents_.end()?project_->readScene(id):open->second.document.data;
            findNovels(findNovels,id,data.at("objects"));
        }
    if (bindings.empty() && !program) throw std::runtime_error("Добавьте эту новеллу в сцену как VisualNovel");

    Binding binding=bindings.empty()?Binding{novelPreviewScene,"draft",{}, {}}:bindings.front();
    if (document_) {
        const auto selected=std::ranges::find_if(bindings,[&](const auto& item) {
            return item.scene==sceneId_ && item.id==document_->selected;
        });
        if (selected!=bindings.end()) binding=*selected;
    }
    if (program && (chooseEntry || novelLine) && bindings.size()>1) {
        QStringList contexts;
        for (const auto& item:bindings) contexts << string(item.scene+" / "+item.name+" ("+item.id+")");
        const auto selected=std::ranges::find_if(bindings,[&](const auto& item){ return item.scene==binding.scene && item.id==binding.id; });
        bool accepted=false;
        const auto context=QInputDialog::getItem(this,tr("Предпросмотр новеллы"),tr("Сцена и View"),
                                                contexts,int(selected-bindings.begin()),false,&accepted);
        if (!accepted) return;
        binding=bindings.at(contexts.indexOf(context));
    }
    std::string entry;
    if (program && chooseEntry) {
        QStringList labels;
        for (const auto& label:program->labels) labels << string(label);
        const auto initial=string(binding.entry.empty()?"start":binding.entry);
        bool accepted=false;
        const auto label=QInputDialog::getItem(this,tr("Предпросмотр новеллы"),tr("Начальная метка"),
                                              labels,std::max(0,int(labels.indexOf(initial))),false,&accepted);
        if (!accepted) return;
        entry=label.toStdString();
    }
    const auto detached=bindings.empty()?path.lexically_relative(project_->root()).generic_string():std::string{};
    launchPreview(binding.scene,binding.id,true,entry,detached,novelLine,still?editor:nullptr);
}

void StudioWindow::setupPreviewControls() {
    auto* toolbar=sceneToolbar_=addToolBar(tr("Предпросмотр"));
    toolbar->setObjectName("previewToolbar");
    toolbar->setMovable(false);
    toolbar->setFloatable(false);
    toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
    toolbar->hide();

    auto* menu=menuBar()->addMenu(tr("Предпросмотр"));
    play_=menu->addAction(transportIcon(Transport::Play),tr("Играть сцену"),this,[this]{
        run([this]{
            if (player_.state()==QProcess::NotRunning) playScene();
            else stopPreview();
        });
        refreshPreviewControls();
    });
    play_->setObjectName("playScene");
    play_->setShortcut(QKeySequence(Qt::CTRL|Qt::SHIFT|Qt::Key_R));
    play_->setCheckable(true);
    pause_=menu->addAction(transportIcon(Transport::Pause),tr("Пауза"),this,[this]{
        run([this]{ setPreviewPaused(!previewPaused_); });
        refreshPreviewControls();
    });
    pause_->setObjectName("pausePlayer");
    pause_->setShortcut(QKeySequence(Qt::CTRL|Qt::SHIFT|Qt::Key_P));
    pause_->setCheckable(true);
    stop_=menu->addAction(transportIcon(Transport::Stop),tr("Стоп"),this,[this]{ stopPreview(); });
    stop_->setObjectName("stopPlayer");
    stop_->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_Period));
    menu->addSeparator();
    playProject_=menu->addAction(tr("Играть проект"),this,[this]{
        run([this]{
            if (!project_ || player_.state()!=QProcess::NotRunning) return;
            launchPreview({});
        });
    });
    playProject_->setObjectName("playProject");
    playProject_->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_R));
    menu->addAction(tr("Проиграть маршрут новеллы…"),this,[this] {
        run([this] {
            if (!project_ || player_.state()!=QProcess::NotRunning) return;
            const auto selected=QFileDialog::getOpenFileName(this,tr("Маршрут новеллы"),pathString(project_->root()),
                                                            tr("Маршрут новеллы (*.json)"));
            if (selected.isEmpty()) return;
            const fs::path route(selected.toStdU16String());
            const auto specification=readJson(route);
            launchPreview(specification.at("scene").get<std::string>(),{},false,{},{},0,nullptr,route);
        });
    });
    menu->addAction(tr("Состояние новеллы…"),this,[this] {
        if (!novelInspector_) {
            auto* dialog=new QDialog(this);
            dialog->setWindowTitle(tr("Состояние новеллы"));
            auto* layout=new QVBoxLayout(dialog);
            novelInspector_=new QTextBrowser(dialog);
            novelInspector_->setOpenLinks(false);
            novelInspector_->setPlainText(tr("Запустите новеллу в предпросмотре."));
            connect(novelInspector_,&QTextBrowser::anchorClicked,this,[this](const QUrl& link) {
                run([&] {
                    const QUrlQuery destination(link);
                    const auto source=destination.queryItemValue("file",QUrl::FullyDecoded).toStdString();
                    auto line=destination.queryItemValue("line").toInt();
                    if (!project_ || source.empty() || line<=0) return;
                    openAsset(source);
                    auto* editor=assetEditors_.at("asset:"+source);
                    const auto menu=destination.queryItemValue("menu",QUrl::FullyDecoded).toStdString();
                    if (!menu.empty()) {
                        const auto script=compileProjectNovel(editor->source(),editor->path,project_->data);
                        const auto found=std::ranges::find(script.instructions,menu,&NovelInstruction::resumeKey);
                        if (found==script.instructions.end() || found->kind!=NovelInstruction::Kind::Menu) {
                            statusBar()->showMessage(tr("Развилка «%1» отсутствует в текущем сценарии.").arg(string(menu)),5000);
                            return;
                        }
                        const auto choice=destination.queryItemValue("choice",QUrl::FullyDecoded).toStdString();
                        const auto option=std::ranges::find(found->options,choice,&NovelInstruction::Option::id);
                        line=option==found->options.end()?found->line:option->line;
                    }
                    editor->goToLine(line);
                    raise();
                    activateWindow();
                });
            });
            layout->addWidget(novelInspector_);
            dialog->resize(580,460);
        }
        novelInspector_->window()->show();
        novelInspector_->window()->raise();
        previewStateStamp_={};
        if (!previewStatePath_.empty()) readCombatPreview();
    });
    menu->addSeparator();
    frameProfiler_=new FrameProfiler(*gameView_,this);
    auto* profiler=menu->addAction(tr("Профайлер кадров…"),this,[this]{
        frameProfiler_->show();
        frameProfiler_->raise();
        frameProfiler_->activateWindow();
    });
    profiler->setObjectName("openFrameProfiler");

    auto* strip=new QWidget(toolbar);
    auto* controls=new QHBoxLayout(strip);
    controls->setContentsMargins(0,4,0,4);
    controls->setSpacing(2);
    controls->addStretch();
    const QString style=QStringLiteral(R"QSS(
        QToolButton { background: #373737; border: 1px solid #525252; border-radius: 4px; padding: 0; }
        QToolButton:hover { background: #484848; }
        QToolButton:checked { background: #3E5F96; border-color: #698CBF; }
        QToolButton:focus { border-color: #91B2E0; }
        QToolButton:disabled { background: #303030; border-color: #414141; }
    )QSS");
    for (auto* action : {stop_,play_,pause_}) {
        auto* button=new QToolButton(strip);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setFixedSize(35,27);
        button->setIconSize(QSize(16,16));
        button->setFocusPolicy(Qt::StrongFocus);
        button->setStyleSheet(style);
        controls->addWidget(button);
    }
    controls->addStretch();
    toolbar->addWidget(strip);
}

void StudioWindow::refreshPreviewControls() {
    const bool running=player_.state()!=QProcess::NotRunning;
    const bool controllable=running && !previewStopping_;
    play_->setEnabled(controllable || (!running && document_));
    play_->setChecked(running);
    play_->setText(running?tr("Завершить предпросмотр"):tr("Играть сцену"));
    play_->setToolTip(running?tr("Завершить предпросмотр"):tr("Играть текущую сцену"));
    pause_->setEnabled(controllable);
    pause_->setChecked(running && previewPaused_);
    pause_->setText(previewPaused_?tr("Продолжить"):tr("Пауза"));
    pause_->setToolTip(previewPaused_?tr("Продолжить предпросмотр"):tr("Приостановить предпросмотр"));
    stop_->setEnabled(controllable);
    playProject_->setEnabled(project_ && !running);
}

void StudioWindow::setPreviewPaused(bool paused) {
    if (!preview_ || previewStopping_ || player_.state()==QProcess::NotRunning) return;
    writeText(fs::path(preview_->filePath("control").toStdU16String()),paused?"pause":"resume");
    gameView_->releaseInput();
    previewPaused_=paused;
    if (!paused && gameView_->isVisible()) gameView_->setFocus(Qt::OtherFocusReason);
    statusBar()->showMessage(paused?tr("Предпросмотр на паузе"):tr("Предпросмотр продолжается"));
}

void StudioWindow::stopPreview() {
    if (player_.state()==QProcess::NotRunning || previewStopping_) return;
    previewStopping_=true;
    agentPreview_["phase"]="stopping";
    refreshPreviewControls();
    try { writeText(fs::path(preview_->filePath("control").toStdU16String()),"stop"); }
    catch (const std::exception&) { player_.terminate(); }
    previewStopTimer_.start(2000);
}

void StudioWindow::readCombatPreview() {
    std::error_code error;
    const auto modified=fs::last_write_time(previewStatePath_,error);
    if (error || modified==previewStateStamp_) return;
    try {
        if (preview_ && previewStyleRevision_>previewStyleReported_) {
            const auto path=fs::path(preview_->filePath("ui-style-result.json").toStdU16String());
            if (fs::is_regular_file(path)) {
                const auto reload=readJson(path);
                const auto revision=reload.at("id").get<std::uint64_t>();
                if (revision>previewStyleReported_) {
                    previewStyleReported_=revision;
                    if (!reload.at("ok").get<bool>()) {
                        for (const auto& issue:reload.at("issues")) reportError(issue.get_ref<const std::string&>().c_str());
                    }
                }
            }
        }
        const auto snapshot=readJson(previewStatePath_);
        const auto scene=snapshot.at("scene").get<std::string>();
        if (agentPreview_.value("phase",std::string{})=="starting") {
            agentPreview_["phase"]="ready";
            statusBar()->showMessage(previewPaused_?tr("Предпросмотр на паузе"):tr("Предпросмотр запущен"));
        }
        const auto combat=snapshot.at("combat");
        for (const auto& [id,tab] : documents_) {
            if (id==scene) tab.canvas->setCombatPreview(combat);
            else if (id==previewCombatScene_) tab.canvas->setCombatPreview({});
        }
        previewCombatScene_=scene;
        previewCombat_=combat;
        if (novelInspector_ && novelInspector_->window()->isVisible()) {
            QStringList lines;
            const auto source=snapshot.value("novelSource",std::string{});
            const auto openLine=[](const QString& label,const std::string& file,int line,
                                   const std::string& menu={},const std::string& choice={}) {
                QUrl link("novel-source:");
                QUrlQuery query;
                query.addQueryItem("file",string(file));
                query.addQueryItem("line",QString::number(line));
                query.addQueryItem("menu",string(menu));
                query.addQueryItem("choice",string(choice));
                link.setQuery(query);
                return QStringLiteral("<a href=\"%1\">%2</a>").arg(link.toString(QUrl::FullyEncoded).toHtmlEscaped(),
                                                                   label.toHtmlEscaped());
            };
            const auto sourceLine=snapshot.value("novelLine",0);
            if (!source.empty() && sourceLine>0)
                lines << openLine(string(source)+u':'+QString::number(sourceLine),source,sourceLine) << QString{};
            const auto writes=snapshot.value("novelVariableWrites",Json::object());
            for (const auto& [scope,key]:{std::pair{"game","gameVariables"},std::pair{"scene","sceneVariables"},std::pair{"profile","novelProfile"}}) {
                const auto values=snapshot.value(key,Json::object());
                for (const auto& [name,value]:values.items()) {
                    const auto variable=std::string(scope)+"."+name;
                    auto row=string(variable+" = "+value.dump()).toHtmlEscaped().replace(u' ',QStringLiteral("&nbsp;"));
                    if (const auto written=writes.find(variable);written!=writes.end() && !source.empty()) {
                        const auto line=written->get<int>();
                        row+=openLine(tr(" · строка %1").arg(line),source,line);
                    }
                    lines << row;
                }
            }
            const auto choices=snapshot.value("novelChoiceIds",std::vector<std::string>{});
            const auto reasons=snapshot.value("novelChoiceReasons",std::vector<std::string>{});
            const auto hidden=snapshot.value("novelHiddenChoices",Json::array());
            if (!choices.empty() || !hidden.empty()) lines << QString{} << tr("Варианты");
            for (std::size_t i=0;i<choices.size();++i)
                lines << (i<reasons.size() && !reasons[i].empty()?string(choices[i])+tr(" · закрыт — %1").arg(string(reasons[i])):string(choices[i])).toHtmlEscaped();
            for (const auto& choice:hidden)
                lines << openLine(string(choice.at("id").get<std::string>()),source,choice.at("line").get<int>())
                      +tr(" · скрыт, условие не выполнено");
            const auto routes=snapshot.value("novelRoutes",Json::object());
            if (!routes.empty()) lines << QString{} << tr("Открытые маршруты");
            for (const auto& [key,edge]:routes.items()) {
                const auto file=edge.value("file",std::string{});
                const auto line=edge.value("line",0);
                const auto menu=edge.value("menu",std::string{});
                const auto choice=edge.value("choice",std::string{});
                const auto target=edge.value("target",std::string{});
                if (!file.empty() && line>0)
                    lines << openLine(string(menu+" · "+choice+" → "+target),file,line,menu,choice);
            }
            const auto message=lines.join(QStringLiteral("<br/>"));
            if (novelInspectorHtml_!=message) {
                novelInspectorHtml_=message;
                novelInspector_->setHtml(message);
            }
        }
        previewStateStamp_=modified;
    } catch (const std::exception&) {
        // The next Player snapshot can replace a missing or incomplete one.
    }
}

void StudioWindow::clearPreview() {
    combatPreviewTimer_.stop();
    previewStyleTimer_.stop();
    previewStyleRevision_=0;
    previewStyleReported_=0;
    previewStatePath_.clear();
    previewStateStamp_={};
    if (novelInspector_) {
        novelInspectorHtml_.clear();
        novelInspector_->setPlainText(tr("Запустите новеллу в предпросмотре."));
    }
    if (const auto scene=documents_.find(previewCombatScene_);scene!=documents_.end())
        scene->second.canvas->setCombatPreview({});
    previewCombatScene_.clear();
    previewCombat_={};
    previewStopTimer_.stop();
    gameView_->receiveFrames(player_.readAllStandardOutput());
    frameProfiler_->finishSession();
    gameView_->finish();
    preview_.reset();
    if (gameView_->isVisible()) {
        const auto tab=previewReturnTab_;
        if (workspace_->layout().groupWith(tab)) workspace_->activate(tab);
    }
    previewReturnTab_.clear();
    previewPaused_=false;
    previewStopping_=false;
    refreshPreviewControls();
}

void StudioWindow::playScene(const std::string& novel) {
    if (document_ && player_.state()==QProcess::NotRunning) launchPreview(sceneId_,novel,true);
}

Project StudioWindow::capturePlaytest(const fs::path& destination,const std::optional<DetachedNovelPreview>& detached) {
    const auto lock=lockProjectSave(*project_);
    finishPendingProjectSave();
    std::vector<PlaytestSceneDraft> scenes;
    for (const auto& [id,tab]:documents_) scenes.push_back({id,std::cref(tab.document)});
    std::map<fs::path,std::string> assets;
    for (const auto& [id,editor]:assetEditors_)
        if (editor->dirty()) assets.emplace(editor->path.lexically_relative(project_->root()),editor->source());
    const auto snapshot=stagePlaytestProject(*project_,destination,scenes,assets,detached);
    buildPanel_->applyPlayProfile(snapshot);
    return Project::open(snapshot.manifest);
}

std::string StudioWindow::playtestRevision(const Project& snapshot,const Json& preparation) {
    auto paths=preparation.value("files",std::set<std::string>{});
    paths.insert(snapshot.manifest.filename().generic_string());
    QCryptographicHash aggregate(QCryptographicHash::Sha256);
    for (const auto& path:paths) {
        QFile input(pathString(snapshot.asset(path)));
        if (!input.open(QIODevice::ReadOnly)) continue;
        QCryptographicHash file(QCryptographicHash::Sha256);
        if (!file.addData(&input)) throw std::runtime_error("Cannot hash snapshot file: "+path);
        aggregate.addData(QByteArray::fromStdString(Json(path).dump()));
        aggregate.addData(file.result());
    }
    return aggregate.result().toHex().toStdString();
}

void StudioWindow::launchPreview(const std::string& requestedScene,const std::string& novel,bool editing,
                                 const std::string& novelEntry,const std::string& detachedNovel,
                                 int novelLine,AssetEditor* frameEditor,const fs::path& novelRoute) {
    const auto directory=fs::path(QCoreApplication::applicationDirPath().toStdU16String());
#ifdef Q_OS_WIN
    const auto executable=directory/"cnovels_player.exe";
#else
    const auto executable=directory/"cnovels_player";
#endif
    const auto playtest=project_->root()/".cnovels"/"QtPlaytest";
    fs::create_directories(playtest);
    auto scratch=std::make_unique<QTemporaryDir>(pathString(playtest/"Session-XXXXXX"));
    if (!scratch->isValid()) throw std::runtime_error(scratch->errorString().toStdString());
    const auto session=fs::path(scratch->path().toStdU16String());
    std::optional<DetachedNovelPreview> detached;
    if (!detachedNovel.empty()) detached=DetachedNovelPreview{requestedScene,novel,detachedNovel,novelEntry};
    const auto snapshot=capturePlaytest(session/"Project",detached);
    const auto scene=requestedScene.empty()?snapshot.startupScene():requestedScene;
    const auto preparation=prepareProject(snapshot);
    if (!preparation.at("ok").get<bool>()) {
        QStringList errors;
        for (const auto& issue:preparation.at("issues")) {
            if (issue.value("severity","error")!="error") continue;
            auto path=issue.value("path",std::string{});
            if (const auto line=issue.value("line",0);line>0) path+=":"+std::to_string(line);
            if (!path.empty()) path+=": ";
            const auto code=issue.at("code").get<std::string>();
            errors << string("["+code+"] "+path+issue.at("message").get<std::string>());
        }
        throw PreviewValidationError(errors.join(u'\n').toStdString(),preparation.at("issues"));
    }
    auto profile=project_->root()/".cnovels"/"PlaytestProfile";
    if (const auto named=snapshot.data.find("buildProfile");named!=snapshot.data.end() && named->is_object()) {
        const auto id=named->value("id",std::string{});
        if (QRegularExpression("^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$").match(string(id)).hasMatch())
            profile/="BuildProfiles"/fs::path(id);
    }
    QStringList args{"--project",pathString(snapshot.manifest),"--scene",string(scene),
                     "--preview",pathString(session),"--playtest-profile",pathString(profile),"--embedded-preview","1"};
    if (editing && document_ && sceneId_==scene) {
        if (const auto* map=editingMap(*document_))
            args << "--map" << string(map->at("id").get<std::string>());
    }
    if (!novel.empty()) args << "--novel" << string(novel);
    if (!novelEntry.empty()) args << "--novel-entry" << string(novelEntry);
    if (novelLine) args << "--novel-line" << QString::number(novelLine);
    if (!novelRoute.empty()) args << "--novel-route" << pathString(novelRoute);
    const auto fallbackFont=resourceRoot()/"Fonts/Montserrat-Regular.ttf";
    if (!fs::is_regular_file(snapshot.root()/"Assets/Fonts/Montserrat-Regular.ttf") && fs::is_regular_file(fallbackFont))
        args << "--font" << pathString(fallbackFont);
    if (frameEditor) {
        if (auto* previous=frameEditor->findChild<QProcess*>("novelFramePlayer")) {
            previous->setObjectName({});
            previous->disconnect(frameEditor);
            previous->kill();
            previous->deleteLater();
        }
        const auto frameDirectory=std::shared_ptr<QTemporaryDir>(std::move(scratch));
        auto* process=new QProcess(frameEditor);
        process->setObjectName("novelFramePlayer");
        process->setStandardOutputFile(QProcess::nullDevice());
        connect(process,&QProcess::finished,frameEditor,[frameEditor,process,frameDirectory](int code,QProcess::ExitStatus exit) {
            if (code==0 && exit==QProcess::NormalExit)
                frameEditor->showNovelFrame(fs::path(frameDirectory->filePath("frame.bmp").toStdU16String()));
            else {
                const auto error=QString::fromUtf8(process->readAllStandardError()).trimmed();
                const auto detail=error.lastIndexOf("C-Novels: ");
                frameEditor->showNovelMessage(detail<0?tr("Не удалось построить кадр"):error.mid(detail+10));
            }
            process->deleteLater();
        });
        connect(process,&QProcess::errorOccurred,frameEditor,[frameEditor,process](QProcess::ProcessError error) {
            if (error!=QProcess::FailedToStart) return;
            frameEditor->showNovelMessage(process->errorString());
            process->deleteLater();
        });
        QTimer::singleShot(10000,process,[process]{ if (process->state()!=QProcess::NotRunning) process->kill(); });
        frameEditor->showNovelMessage(tr("Построение кадра…"));
        process->start(pathString(executable),args << "--shot" << frameDirectory->filePath("frame.bmp"));
        return;
    }

    const auto state=playtest/"player.json";
    const auto diagnostics=playtest/"diagnostics.json";
    agentPreview_={{"id",session.filename().string()},{"scene",scene},{"phase","starting"},
                   {"revision",playtestRevision(snapshot,preparation)}};
    std::error_code error;
    fs::remove(state,error);
    fs::remove(diagnostics,error);
    previewStatePath_=state;
    previewStateStamp_={};
    args << "--state" << pathString(state) << "--diagnostics-output" << pathString(diagnostics);
    previewReturnTab_=activeAsset_?"asset:"+activeAsset_->path.lexically_relative(project_->root()).generic_string():sceneTab(sceneId_);
    gameView_->start(session);
    frameProfiler_->setSession(session);
    workspace_->open("game",workspace_->layout().editorGroup());
    gameView_->setFocus(Qt::OtherFocusReason);
    preview_=std::move(scratch);
    statusBar()->showMessage(tr("Запуск Player…"));
    player_.start(pathString(executable),args);
    combatPreviewTimer_.start();
}

void StudioWindow::reportError(const char* detail) {
    const auto message=studioDiagnostic(detail);
    statusBar()->showMessage(message);
    if (!project_) QMessageBox::warning(this,tr("C Novel"),message);
    console_->appendPlainText(message);
}

void StudioWindow::closeEvent(QCloseEvent* event) {
    event->ignore();
    run([&]{
        if (!canLeaveProject()) return;
        layoutSave_.stop();
        draftSave_.stop();
        saveWorkspace();
        for (const auto& tab : sceneTabs()) clearDraft(sceneOf(tab));
        agentPoll_.stop();
        closeAgentSession();
        event->accept();
    });
}

}
