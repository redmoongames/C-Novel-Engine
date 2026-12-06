#include "Studio/Qt/GameView.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/Interface.hpp"
#include "Studio/Qt/InspectorPanel.hpp"
#include "Studio/Qt/HierarchyPanel.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/AssetStorePanel.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/Workspace.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/TileAtlasModel.hpp"

#include <QAction>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileSystemModel>
#include <QDialogButtonBox>
#include <QDir>
#include <QUuid>
#include <QFont>
#include <QInputDialog>
#include <QSettings>
#include <QUrl>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QHBoxLayout>
#include <QPainter>
#include <QTemporaryDir>
#include <QToolButton>
#include <QKeySequence>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QSignalBlocker>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QTreeView>
#include <QStatusBar>
#include <QToolBar>
#include <QApplication>
#include <QClipboard>
#include <QStandardPaths>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDesktopServices>
#include <QStackedWidget>

#include <stdexcept>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

std::string sceneTab(const std::string& id) { return "scene:"+id; }
std::string sceneOf(std::string_view tab) { return tab.starts_with("scene:")?std::string(tab.substr(6)):std::string{}; }
constexpr auto layoutFile="qt-workspace.json";
constexpr auto objectClipboard="application/x-cnovel-scene-objects";
enum class Transport { Stop, Play, Pause };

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

fs::path resourceRoot() {
    const auto bin=fs::path(QCoreApplication::applicationDirPath().toStdU16String());
#ifdef Q_OS_MACOS
    const auto bundled=bin.parent_path()/"Resources";
    if (fs::exists(bundled)) return bundled;
#endif
    return bin/"Resources";
}

fs::path localPackageRoot() {
    const auto data=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (data.isEmpty()) return {};
    return fs::path(data.toStdU16String())/"C-Novel-Studio"/"Asset-Store"/"Packages";
}

fs::path draftPath(const Project& project, const std::string& id) {
    return project.root()/".cnovels"/"QtRecovery"/(QUrl::toPercentEncoding(string(id)).toStdString()+".json");
}

bool tileMapSelected(const Document& document) {
    if (document.selected=="scene" || !document.additionalSelected.empty()) return false;
    const auto* node=findNode(document.data.at("objects"),document.selected);
    return node && sceneObjectType(*node)=="Map2D";
}

std::optional<Map2D> loadWorld(const Project& project, const Document& document) {
    const auto* node=findMap2D(document.data.at("objects"));
    if (!node) return std::nullopt;
    auto map=loadMap2D(project,*node);
    applyPlacementVariables(map,variableDefaults(project.data),variableDefaults(document.data));
    return map;
}
}

StudioWindow::StudioWindow() {
    setWindowTitle(tr("C-Novel-Studio · Qt Preview"));
    resize(1180,720);
    screens_=new QStackedWidget(this);
    launcher_=new ProjectLauncher(screens_);
    projectList_=new QFutureWatcher<ProjectCatalog>(this);
    connect(projectList_,&QFutureWatcher<ProjectCatalog>::finished,this,[this]{
        if (project_) return;
        try { launcher_->setCatalog(projectList_->result()); }
        catch (const std::exception& error) { statusBar()->showMessage(QString::fromUtf8(error.what())); }
    });
    workspace_=new Workspace(screens_);
    gameView_=new GameView(workspace_);
    workspace_->registerTab("game",tr("Игра"),gameView_,Workspace::TabType::Panel);
    screens_->addWidget(launcher_);
    screens_->addWidget(workspace_);
    setCentralWidget(screens_);
    launcher_->onOpen=[this](const fs::path& path){ run([&]{ openProject(path); }); };
    launcher_->onBrowse=[this]{ run([this]{ chooseProject(); }); };
    launcher_->onCreate=[this]{ run([this]{ createProject(); }); };
    launcher_->onRevealDirectory=[this]{
        run([this]{ QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(ensureProjectsDirectory()))); });
    };

    rpgHierarchy_=new HierarchyPanel(HierarchyKind::RPG,workspace_);
    uiHierarchy_=new HierarchyPanel(HierarchyKind::UI,workspace_);
    for (auto* hierarchy : {rpgHierarchy_,uiHierarchy_}) {
        hierarchy->onSelection=[this,hierarchy](const auto& ids){ selectFromHierarchy(hierarchy,ids); };
        hierarchy->onCommand=[this](auto command,const auto& ids,const auto& parent){
            run([&]{ editHierarchy(command,ids,parent); });
        };
        hierarchy->canPaste=[this]{ return hasObjectClipboard(); };
    }
    auto* addObject=rpgHierarchy_->addButton(tr("Добавить Object"));
    connect(addObject,&QPushButton::clicked,this,[this]{ run([this]{ addSceneNode("Object","Object"); }); });
    auto* maps=rpgHierarchy_->addButton(tr("Карты…"));
    maps->setObjectName("hierarchyMaps");
    connect(maps,&QPushButton::clicked,this,[this,maps]{ run([this,maps]{ showMapScenes(maps); }); });

    auto* addUi=uiHierarchy_->addButton(tr("Добавить UI…"));
    addUi->setObjectName("hierarchyAddUi");
    auto* uiMenu=new QMenu(addUi);
    uiMenu->addAction(tr("Добавить RPG UI…"),this,[this]{ run([this]{ selectInterfaceLayout(true); }); });
    uiMenu->addAction(tr("Назначить Visual Novel UI…"),this,[this]{ run([this]{ selectInterfaceLayout(false,"modal"); }); });
    uiMenu->addAction(tr("Назначить Radio UI…"),this,[this]{ run([this]{ selectInterfaceLayout(false,"overlay"); }); });
    addUi->setMenu(uiMenu);
    workspace_->registerTab("hierarchy",tr("RPG-иерархия"),rpgHierarchy_,Workspace::TabType::Panel);
    workspace_->registerTab("ui-hierarchy",tr("UI-иерархия"),uiHierarchy_,Workspace::TabType::Panel);

    inspector_=new InspectorPanel(workspace_);
    workspace_->registerTab("inspector",tr("Инспектор"),inspector_,Workspace::TabType::Panel);
    inspector_->onEdit=[this](const std::vector<std::string>& ids,const InspectorEdit& edit){
        if (!project_ || !document_) return;
        try {
            editInspector(*project_,*document_,canvas_ && canvas_->world()?&*canvas_->world():nullptr,ids,edit);
            if (edit.section=="editor") {
                const auto folder=project_->root()/".cnovels"/"QtEditor";
                const auto file=folder/(QUrl::toPercentEncoding(string(sceneId_)).toStdString()+".json");
                writeJson(file,{{"hidden",document_->editorHidden},{"locked",document_->editorLocked}});
            }
            refreshMap();
        } catch (const std::exception& error) {
            reportError(error.what());
            inspector_->setSelection(&*project_,document_,true);
        }
    };

    uiHierarchy_->onUiEnabled=[this](const std::string& id,bool enabled){
        inspector_->onEdit({id},{"","enabled",enabled});
    };
    uiHierarchy_->onOpenUi=[this](const std::string& path){
        run([&]{
            if (!project_) return;
            const auto file=project_->asset(path);
            if (!fs::is_regular_file(file) || (file.extension()!=".ui" && file.extension()!=".rml"))
                throw std::runtime_error("Выберите .ui или .rml для интерфейса");
            openAsset(path);
        });
    };

    assets_=new QTreeView(workspace_);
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
    assetStore_=new AssetStorePanel(resourceRoot()/"Asset-Store",localPackageRoot(),workspace_);
    assetStore_->revealInProject=[this](const std::string& folder){ run([&]{ revealAsset(folder); }); };
    workspace_->registerTab("asset-store",tr("Asset Store"),assetStore_,Workspace::TabType::Panel);
    console_=new QPlainTextEdit(workspace_);
    console_->setObjectName("studioConsole");
    console_->setReadOnly(true);
    console_->setMaximumBlockCount(2000);
    workspace_->registerTab("console",tr("Консоль"),console_,Workspace::TabType::Panel);

    auto* tilePanel=new QWidget(workspace_);
    auto* tileForm=new QFormLayout(tilePanel);
    tileLayer_=new QComboBox(tilePanel);
    tileLayer_->setObjectName("tileLayerPicker");
    tileset_=new QComboBox(tilePanel);
    tileList_=new QListView(tilePanel);
    tileList_->setViewMode(QListView::IconMode);
    tileList_->setMovement(QListView::Static);
    tileList_->setResizeMode(QListView::Adjust);
    tileList_->setUniformItemSizes(true);
    tileList_->setGridSize(QSize(40,40));
    tileList_->setMinimumHeight(65);
    tileModel_=new TileAtlasModel(tileList_);
    tileList_->setModel(tileModel_);
    tileGid_=new QSpinBox(tilePanel);
    tileGid_->setObjectName("tileBrushGid");
    tileGid_->setRange(0,0x1fffffff);
    tileGid_->setValue(1);
    tileForm->addRow(tr("Слой тайлов"),tileLayer_);
    tileForm->addRow(tr("Набор тайлов"),tileset_);
    tileForm->addRow(tileList_);
    tileForm->addRow(tr("ID тайла"),tileGid_);
    connect(tileset_,&QComboBox::currentIndexChanged,this,[this]{ chooseAtlas(); });
    connect(tileList_,&QListView::clicked,this,[this](const QModelIndex& tile){
        tileGid_->setValue(tile.data(Qt::UserRole).toInt());
    });
    auto* tileHelp=new QLabel(tr("Щелчок рисует. Shift берёт образец. Option стирает."),tilePanel);
    tileHelp->setWordWrap(true);
    tileForm->addRow(tileHelp);
    workspace_->registerTab("tiles",tr("Палитра тайлов"),tilePanel,Workspace::TabType::Panel);

    layoutSave_.setSingleShot(true);
    layoutSave_.setInterval(250);
    connect(&layoutSave_,&QTimer::timeout,this,[this]{ run([this]{ saveWorkspace(); }); });
    workspace_->onActivate=[this](const auto& tab){ activateTab(tab); };
    workspace_->onClose=[this](const auto& tabs){ run([&]{ closeTabs(tabs); }); };
    workspace_->onChange=[this]{ if (project_) layoutSave_.start(); };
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
    auto* create=file->addAction(tr("Новый проект…"),this,[this]{ run([this]{ createProject(); }); });
    create->setShortcut(QKeySequence::New);
    recent_=file->addMenu(tr("Недавние проекты"));
    connect(recent_,&QMenu::aboutToShow,this,[this]{ recentProjects(); });
    auto* open=file->addAction(tr("Открыть проект…"),this,[this]{ run([this]{ chooseProject(); }); });
    open->setShortcut(QKeySequence::Open);
    save_=file->addAction(tr("Сохранить"),this,[this]{ run([this]{ if (activeAsset_) activeAsset_->save(); else saveScene(); }); });
    save_->setObjectName("saveScene");
    save_->setShortcut(QKeySequence::Save);
    file->addAction(tr("Закрыть проект"),this,[this]{ run([this]{ closeProject(); }); });
    saveAll_=file->addAction(tr("Сохранить всё"),this,[this]{ run([this]{ saveAll(); }); });
    saveAll_->setShortcut(QKeySequence(Qt::CTRL|Qt::SHIFT|Qt::Key_S));
    closeTab_=file->addAction(tr("Закрыть вкладку"),this,[this]{ run([this]{ closeFocusedTab(); }); });
    closeTab_->setShortcut(QKeySequence::Close);
    file->addAction(tr("Создать документ UI…"),this,[this]{ run([this]{ createUiAsset(); }); });
    auto* build=file->addAction(tr("Собрать игру…"),this,[this]{ run([this]{ buildProject(); }); });
    build->setObjectName("buildProject");
    build->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_B));
    auto* edit=menuBar()->addMenu(tr("Правка"));
    auto* settingsAction=edit->addAction(tr("Настройки…"),this,[this]{ editSettings(); });
    settingsAction->setMenuRole(QAction::PreferencesRole);
    settingsAction->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_Comma));
    undo_=edit->addAction(tr("Отменить"),this,[this]{ run([this]{ if (activeAsset_) activeAsset_->history(false); else if (document_ && document_->undo()) refreshMap(); }); });
    undo_->setObjectName("undoScene");
    undo_->setShortcut(QKeySequence::Undo);
    redo_=edit->addAction(tr("Повторить"),this,[this]{ run([this]{ if (activeAsset_) activeAsset_->history(true); else if (document_ && document_->redo()) refreshMap(); }); });
    redo_->setObjectName("redoScene");
    redo_->setShortcut(QKeySequence::Redo);
    inspector_->onHistory=[this](bool redo){
        auto* action=redo?redo_:undo_;
        if (action->isEnabled()) action->trigger();
    };
    auto* find=edit->addAction(tr("Найти"),this,[this]{
        if (!project_) { launcher_->focusSearch(); return; }
        auto* hierarchy=uiHierarchy_->isVisible()?uiHierarchy_:rpgHierarchy_;
        openPanel(hierarchy==uiHierarchy_?"ui-hierarchy":"hierarchy");
        hierarchy->focusSearch();
    });
    find->setShortcut(QKeySequence::Find);
    auto* view=menuBar()->addMenu(tr("Вид"));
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
    auto* frame=view->addAction(tr("Выделение в кадр"),this,[this]{ if (canvas_) canvas_->frameSelection(); });
    frame->setObjectName("frameSelection");

    view->addAction(tr("Запустить открытую новеллу в Player"),this,[this]{ run([this]{ playNovel(); }); });

    auto* window=menuBar()->addMenu(tr("Окно"));
    workspace_->populatePanelMenu(*window,[this](const std::string& panel){ openPanel(panel); });
    for (auto* action : window->actions())
        if (action->data().toString()=="asset-store") action->setObjectName("openAssetStore");
    window->addSeparator();
    window->addAction(tr("Сбросить раскладку"),this,[this]{ resetWorkspace(); });

    scenes_=menuBar()->addMenu(tr("Сцена"));
    scenes_->setObjectName("scenePicker");
    setupPreviewControls();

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
    connect(&player_,&QProcess::readyReadStandardOutput,this,[this]{ gameView_->receiveFrames(player_.readAllStandardOutput()); });
    connect(&player_,&QProcess::readyReadStandardError,this,[this]{
        const auto output=QString::fromUtf8(player_.readAllStandardError()).trimmed();
        if (!output.isEmpty()) console_->appendPlainText(output);
    });
    connect(&player_,&QProcess::stateChanged,this,[this]{ refreshPreviewControls(); });
    connect(&player_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if (!previewStopping_) reportError(player_.errorString().toUtf8().constData());
        if (error==QProcess::FailedToStart) clearPreview();
    });
    connect(&player_,&QProcess::finished,this,[this](int code,QProcess::ExitStatus exit){
        const bool ended=previewStopping_ || (exit==QProcess::NormalExit && code==0);
        clearPreview();
        statusBar()->showMessage(ended?tr("Предпросмотр завершён"):tr("Player завершился с ошибкой. См. консоль."));
    });
    previewStopTimer_.setSingleShot(true);
    connect(&previewStopTimer_,&QTimer::timeout,this,[this]{ player_.kill(); });
    builder_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&builder_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto output=QString::fromUtf8(builder_.readAllStandardOutput()).trimmed();
        if (!output.isEmpty()) console_->appendPlainText(output);
    });
    connect(&builder_,&QProcess::errorOccurred,this,[this]{ reportError(builder_.errorString().toUtf8().constData()); });
    connect(&builder_,&QProcess::finished,this,[this](int code,QProcess::ExitStatus exit){
        statusBar()->showMessage(code==0 && exit==QProcess::NormalExit?tr("Сборка завершена"):tr("Ошибка сборки. См. консоль."));
    });
    refreshInspector();
    QTimer::singleShot(0,this,[this]{ if (!project_) run([this]{ loadProjectList(); }); });
}

StudioWindow::~StudioWindow() {
    if (player_.state()!=QProcess::NotRunning) {
        player_.disconnect(this);
        player_.kill();
        player_.waitForFinished();
    }
}

void StudioWindow::openProject(const fs::path& path, std::string scene) {
    auto project=Project::open(path);
    if (project.locked()) throw std::runtime_error("Для проектов со старым рантаймом используйте Studio на AppKit");
    if (project_ && project_->manifest==project.manifest) {
        if (!scene.empty()) openScene(scene);
        return;
    }
    if (!leaveProject()) return;
    project_=std::move(project);
    assetStore_->setProject(&*project_);
    QSettings settings;
    auto recents=settings.value("recentProjects").toStringList();
    const auto manifest=pathString(project_->manifest);
    recents.removeAll(manifest);
    recents.prepend(manifest);
    while (recents.size()>12) recents.removeLast();
    settings.setValue("recentProjects",recents);
    browseAssets(project_->root()/"Assets");
    scenes_->clear();
    for (const auto& [id,file] : project_->data.at("scenes").items()) {
        auto* action=scenes_->addAction(QFileInfo(string(file.get<std::string>())).completeBaseName(),this,[this,id]{
            run([this,id]{ openScene(id); });
            syncSceneMenu();
        });
        action->setData(string(id));
        action->setCheckable(true);
    }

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
            if (!state.value("separateHierarchies",false) && !layout.groupWith("ui-hierarchy")) {
                if (const auto group=layout.groupWith("hierarchy"); group) {
                    const auto selected=layout.group(group)->selected;
                    layout.open("ui-hierarchy",group);
                    if (!selected.empty()) layout.activate(selected);
                }
            }
            focus=state.value("activeScene",std::string{});
            focusAsset=state.value("activeAsset",std::string{});
        }
    } catch (const std::exception& error) {
        reportError(error.what());
        for (const auto& tab : documentTabs()) workspace_->forgetTab(tab);
        documents_.clear();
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
    screens_->setCurrentWidget(workspace_);
    sceneToolbar_->show();
}

bool StudioWindow::leaveProject() {
    if (!project_) return true;
    const auto previouslyOpen=documentTabs();
    if (!confirmClose(previouslyOpen)) return false;
    layoutSave_.stop();
    draftSave_.stop();
    saveWorkspace();
    for (const auto& tab : sceneTabs()) clearDraft(sceneOf(tab));
    if (project_) writeJson(project_->root()/".cnovels"/"QtAgent"/"studio.json",agentState(false));
    lastAgentState_=nullptr;
    stopPreview();
    for (const auto& tab : previouslyOpen) workspace_->forgetTab(tab);
    documents_.clear();
    assetEditors_.clear();
    activeAsset_=nullptr;
    document_=nullptr;
    canvas_=nullptr;
    sceneId_.clear();
    assetStore_->setProject(nullptr);
    project_.reset();
    return true;
}

void StudioWindow::closeProject() {
    if (!leaveProject()) return;
    workspace_->restore(WorkspaceLayout::defaults());
    scenes_->clear();
    syncHierarchy();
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
    const auto old=appKitRecentProjects();
    recent.insert(recent.end(),old.begin(),old.end());
    projectList_->setFuture(QtConcurrent::run([recent=std::move(recent)]{
        const auto directory=defaultProjectsDirectory();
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

void StudioWindow::chooseProject() {
    const auto path=QFileDialog::getOpenFileName(this,tr("Открыть проект"),pathString(defaultProjectsDirectory()),tr("Проект C-Novel-Studio (*.cnproj)"));
    if (!path.isEmpty()) openProject(fs::path(path.toStdU16String()));
}

void StudioWindow::createProject() {
    bool accepted=false;
    const auto name=QInputDialog::getText(this,tr("Новый проект"),tr("Название проекта"),QLineEdit::Normal,{},&accepted).trimmed();
    if (!accepted || name.isEmpty()) return;
    const auto directory=QFileDialog::getExistingDirectory(this,tr("Выберите родительскую папку проекта"),
                                                           pathString(ensureProjectsDirectory()));
    if (directory.isEmpty()) return;
    const auto starter=resourceRoot()/"Starter";
    if (!fs::is_regular_file(starter/"project.cnproj")) throw std::runtime_error("В сборке отсутствует шаблон Starter");
    const auto created=Project::create(fs::path(directory.toStdU16String()),name.toStdString(),starter);
    openProject(created.manifest);
}

void StudioWindow::recentProjects() {
    recent_->clear();
    QSettings settings;
    for (const auto& path : settings.value("recentProjects").toStringList())
        if (QFileInfo::exists(path))
            recent_->addAction(QFileInfo(path).dir().dirName(),this,[this,path]{
                run([&]{ openProject(fs::path(path.toStdU16String())); });
            })->setToolTip(path);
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

void StudioWindow::buildProject() {
    if (!project_ || builder_.state()!=QProcess::NotRunning) return;
    QSettings settings;
    auto cli=settings.value("buildTool").toString();
    if (!QFileInfo(cli).isExecutable()) {
        cli=QFileDialog::getOpenFileName(this,tr("Укажите Tools/cnovels из папки движка"));
        if (cli.isEmpty()) return;
        if (!QFileInfo(cli).isExecutable()) throw std::runtime_error("Выбранный файл не исполняется");
        settings.setValue("buildTool",cli);
    }
    const auto file=project_->root()/".cnovels"/"build-profiles.json";
    auto profiles=fs::exists(file)?readJson(file):Json::object();
    const auto native=profiles.value("platforms",Json::object()).value("macos",Json::object());
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Сборка macOS"));
    QFormLayout form(&dialog);
    QComboBox config(&dialog);
    config.addItems({"Release","Debug"});
    config.setCurrentText(string(native.value("config",std::string{"Release"})));
    QLineEdit version(string(native.value("version",project_->data.value("version",std::string{"0.1.0"}))),&dialog);
    form.addRow(tr("Конфигурация"),&config);
    form.addRow(tr("Версия игры"),&version);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    connect(&buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted || !confirmClose(documentTabs())) return;
    if (std::ranges::any_of(documents_,[](const auto& entry){ return entry.second.document.dirty(); }) ||
        std::ranges::any_of(assetEditors_,[](const auto& entry){ return entry.second->dirty(); }))
        throw std::runtime_error("Сохраните все открытые документы перед сборкой");
    profiles["selected"]="macos";
    profiles["platforms"]["macos"]={{"config",config.currentText().toStdString()},{"version",version.text().toStdString()}};
    writeJson(file,profiles);
    openPanel("console");
    builder_.start(cli,{"build",pathString(project_->manifest),"--platform","macos","--config",config.currentText(),
                        "--version",version.text()});
}

void StudioWindow::writeDraft() {
    if (!project_) return;
    for (const auto& [id,entry] : documents_) {
        if (entry.document.dirty())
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
    if (path.extension()!=".novel" && path.extension()!=".rml" && path.extension()!=".ui" && path.extension()!=".rcss" && path.extension()!=".lua" && path.extension()!=".prefab")
        throw std::runtime_error("Unknown editable asset");
    auto* editor=new AssetEditor(path,*project_,workspace_,resourceRoot()/"Fonts/UI");
    const auto title=QFileInfo(pathString(path)).fileName();
    editor->changed=[this,tab,editor,title]{
        workspace_->setTitle(tab,title+(editor->dirty()?" *":""));
        refreshInspector();
        if (editor->path.extension()==".rcss") refreshUiEditors();
    };
    editor->openStyle=[this](const fs::path& path){ run([&]{ openAsset(path.lexically_relative(project_->root()).generic_string()); }); };
    editor->sourceOverrides=[this]{ return uiSourceOverrides(); };
    workspace_->registerTab(tab,title,editor);
    assetEditors_.emplace(tab,editor);
}

UiSources StudioWindow::uiSourceOverrides() const {
    UiSources result;
    for (const auto& [id,editor] : assetEditors_)
        if (editor->dirty() && (editor->path.extension()==".ui" || editor->path.extension()==".rcss"))
            result.emplace(fs::weakly_canonical(editor->path),editor->source());
    return result;
}

void StudioWindow::refreshUiEditors() {
    for (const auto& [id,editor] : assetEditors_) editor->refreshUi();
}

void StudioWindow::createUiAsset() {
    if (!project_) throw std::runtime_error("Откройте проект");
    const QStringList names{tr("RPG UI"),tr("Visual Novel UI"),tr("Radio UI")};
    bool accepted=false;
    const auto type=QInputDialog::getItem(this,tr("Документ UI"),tr("Роль"),names,0,false,&accepted);
    if (!accepted) return;
    const auto index=names.indexOf(type);
    const std::array<std::string,3> templates{"hud","dialogue","radio"};
    const auto folder=project_->root()/"Assets"/"UI";
    const auto selected=QFileDialog::getSaveFileName(this,tr("Создать документ UI"),
        pathString(folder/(templates.at(index)+".ui")),tr("Документ UI (*.ui)"),nullptr,QFileDialog::DontUseNativeDialog);
    if (selected.isEmpty()) return;
    auto file=fs::path(selected.toStdU16String());
    if (file.extension()!=".ui") file+=".ui";
    const auto name=file.lexically_relative(project_->root()).generic_string();
    file=project_->asset(name);
    if (fs::exists(file)) throw std::runtime_error("Выберите новое имя документа UI");
    const auto source=resourceRoot()/"Starter/Assets/UI";
    const auto stylesheet=file.parent_path()/"game-ui.rcss";
    if (!fs::exists(stylesheet)) writeText(stylesheet,readText(source/"game-ui.rcss"));
    writeText(file,readText(source/(templates.at(index)+".ui")));
    openAsset(name);
}

void StudioWindow::loadSceneTab(const std::string& id) {
    if (documents_.contains(id)) return;
    Document document(project_->scenePath(id));
    const auto draft=draftPath(*project_,id);
    if (fs::is_regular_file(draft)) {
        try {
            const auto state=readJson(draft);
            if (state.value("base",std::string{})==document.baseRevision() && state.contains("scene")) {
                if (!state.at("scene").at("objects").is_array()) throw std::runtime_error("Invalid scene draft");
                document.change([&](Json& data){ data=state.at("scene"); });
                statusBar()->showMessage(tr("Восстановлен черновик %1").arg(string(id)));
            }
        } catch (const std::exception& error) { reportError(error.what()); }
    }
    const auto editorState=project_->root()/".cnovels"/"QtEditor"/(QUrl::toPercentEncoding(string(id)).toStdString()+".json");
    if (fs::exists(editorState)) try {
        const auto state=readJson(editorState);
        document.editorHidden=state.at("hidden").get<std::set<std::string>>();
        document.editorLocked=state.at("locked").get<std::set<std::string>>();
    } catch (const std::exception& error) { reportError(error.what()); }
    auto map=loadWorld(*project_,document);
    auto* canvas=new MapCanvas(workspace_);
    canvas->setProperty("sceneId",string(id));
    canvas->showCombatGuides(combatGuides_->isChecked());
    if (id==previewCombatScene_) canvas->setCombatPreview(previewCombat_);
    const auto* mapNode=findMap2D(document.data.at("objects"));
    const auto empty=Json::array();
    canvas->setMap(std::move(map),mapNode && mapNode->contains("children")?mapNode->at("children"):empty,true,document.editorHidden,document.editorLocked);
    canvas->onSelect=[this,id](const std::string& node){ activateTab(sceneTab(id)); selectObject(node); };
    canvas->onToggleSelect=[this,id](const std::string& node){ activateTab(sceneTab(id)); toggleObjectSelection(node); };
    canvas->onPrepareMove=[this,id,canvas](const std::string& node)->std::optional<SceneObjectMove> {
        const auto scene=documents_.find(id);
        if (!project_ || scene==documents_.end() || !canvas->world()) return std::nullopt;
        try { return prepareSceneObjectMove(*project_,scene->second.document,*canvas->world(),node); }
        catch (const std::exception& error) { reportError(error.what()); return std::nullopt; }
    };
    canvas->onMove=[this,id](const std::string& node,double x,double y){
        run([&]{
            activateTab(sceneTab(id));
            if (moveSceneObject(*project_,*document_,node,x,y)) refreshMap();
        });
    };
    canvas->onTile=[this,id,canvas](int x,int y,Qt::KeyboardModifiers mods){
        const auto scene=documents_.find(id);
        if (scene==documents_.end() || !tileMapSelected(scene->second.document) || !canvas->world()) return false;
        const auto* group=workspace_->layout().group(workspace_->layout().groupWith("tiles"));
        if (!group || group->selected!="tiles") return false;
        activateTab(sceneTab(id));
        const auto layer=tileLayer_->currentData().toString().toStdString();
        if (layer.empty()) return false;
        const auto gid=tileGid_->value();
        const auto& map=*canvas->world();
        if (x<0 || y<0 || x>=map.columns || y>=map.rows) return true;
        run([&]{
            if (mods.testFlag(Qt::ShiftModifier)) {
                for (const auto* layers : {&map.back,&map.front})
                    for (const auto& entry : *layers)
                        if (entry.name==layer) tileGid_->setValue(entry.cells.at(y*entry.width+x)&0x1fffffff);
                return;
            }
            paintTile(*project_,*document_,layer,x,y,mods.testFlag(Qt::AltModifier)?0:gid);
            refreshMap();
        });
        return true;
    };
    workspace_->registerTab(sceneTab(id),QFileInfo(pathString(document.path)).completeBaseName(),canvas);
    documents_.emplace(id,SceneTab{std::move(document),canvas});
}

void StudioWindow::activateTab(const std::string& tab) {
    if (const auto asset=assetEditors_.find(tab);asset!=assetEditors_.end()) {
        activeAsset_=asset->second;
        refreshInspector();
        layoutSave_.start();
        return;
    }
    const auto id=sceneOf(tab);
    const auto found=documents_.find(id);
    if (found==documents_.end()) return;
    if (activeAsset_) { activeAsset_=nullptr; refreshInspector(); layoutSave_.start(); }
    if (sceneId_==id) return;
    document_=&found->second.document;
    canvas_=found->second.canvas;
    sceneId_=id;
    syncSceneMenu();
    syncHierarchy();
    layoutSave_.start();
}

void StudioWindow::syncSceneMenu() {
    for (auto* action : scenes_->actions()) action->setChecked(action->data().toString()==string(sceneId_));
}

void StudioWindow::syncHierarchy() {
    const auto name=document_?string(document_->data.value("name",sceneId_)):QString{};
    rpgHierarchy_->setDocument(document_,name);
    uiHierarchy_->setDocument(document_,name);
    if (document_) canvas_->selectObjects(document_->selection());
    else syncSceneMenu();
    refreshTiles();
    refreshInspector();
}

void StudioWindow::selectFromHierarchy(HierarchyPanel* source,const std::vector<std::string>& ids) {
    if (!document_) return;
    activateTab(sceneTab(sceneId_));
    document_->selectObject(ids.empty()?"scene":ids.front());
    if (!ids.empty()) document_->additionalSelected.assign(ids.begin()+1,ids.end());
    auto* other=source==rpgHierarchy_?uiHierarchy_:rpgHierarchy_;
    other->setSelection(document_->selection());
    canvas_->selectObjects(document_->selection());
    refreshInspector();
    if (tileMapSelected(*document_)) openTilePalette();
}

bool StudioWindow::hasObjectClipboard() const {
    const auto* mime=QApplication::clipboard()->mimeData();
    return project_ && mime && mime->hasFormat(objectClipboard);
}

void StudioWindow::editHierarchy(HierarchyCommand command,const std::vector<std::string>& ids,const std::string& parent) {
    if (!project_ || !document_) return;
    if (command==HierarchyCommand::Copy) {
        const auto nodes=copySceneObjects(*document_,ids);
        if (nodes.empty()) return;
        auto* mime=new QMimeData;
        const Json clipboard={{"project",project_->manifest.generic_string()},{"objects",nodes}};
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
        inserted=pasteSceneObjects(*project_,*document_,parent,std::move(data.at("objects")));
        break;
    }
    case HierarchyCommand::Duplicate:
        inserted=duplicateSceneObjects(*document_,ids);
        break;
    case HierarchyCommand::Delete:
        deleteSceneObjects(*document_,ids);
        break;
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
        uiHierarchy_->setSelection(document_->selection(),true);
    }
}

void StudioWindow::showMapScenes(QPushButton* anchor) {
    if (!project_) return;
    auto* menu=new QMenu(anchor);
    menu->setObjectName("hierarchyMapScenes");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const auto& [id,file] : project_->data.at("scenes").items()) {
        try {
            const auto open=documents_.find(id);
            const auto scene=open==documents_.end()?readJson(project_->scenePath(id)):open->second.document.data;
            if (!findMap2D(scene.at("objects"))) continue;
            auto* action=menu->addAction(string(id),this,[this,id]{ run([this,id]{ openScene(id); }); });
            action->setData(string(id));
            action->setCheckable(true);
            action->setChecked(id==sceneId_);
        } catch (const std::exception& failure) { reportError(failure.what()); }
    }
    if (menu->actions().isEmpty()) menu->addAction(tr("В проекте нет карт"))->setEnabled(false);
    menu->popup(anchor->mapToGlobal(QPoint(0,anchor->height())));
}

void StudioWindow::selectInterfaceLayout(bool createInterface,const std::string& novelMode) {
    if (!project_ || !document_) return;
    const auto selected=document_->selected;
    if (!createInterface) {
        const auto* novel=findNode(document_->data.at("objects"),selected);
        if (!novel || sceneObjectType(*novel)!="VisualNovel")
            throw std::runtime_error("Выберите новеллу в UI-иерархии");
    }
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
    interfaceElements(layout,createInterface?UiRole::Rpg:novelUiRole(novelMode));

    const auto id=createInterface?QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString():selected;
    document_->change([&](Json& data) {
        auto& root=data.at("objects");
        if (createInterface)
            root.push_back({{"id",id},{"name","RPG UI"},{"type","Interface"},{"asset",relative}});
        else if (auto* node=findNode(root,id)) {
            (*node)["layout"]=relative;
            (*node)["mode"]=novelMode;
        }
    });
    activateTab(sceneTab(sceneId_));
    document_->selectObject(id);
    refreshMap();
    uiHierarchy_->setSelection(document_->selection(),true);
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

bool StudioWindow::confirmClose(const std::vector<std::string>& tabs) {
    std::vector<std::function<void()>> save;
    for (const auto& tab : tabs) {
        fs::path path;
        std::function<void()> persist;
        if (const auto it=documents_.find(sceneOf(tab)); it!=documents_.end() && it->second.document.dirty()) {
            auto* entry=&it->second;
            path=entry->document.path;
            persist=[this,entry,tab]{
                entry->document.save();
                workspace_->setTitle(tab,QFileInfo(pathString(entry->document.path)).completeBaseName());
            };
        } else if (const auto asset=assetEditors_.find(tab); asset!=assetEditors_.end() && asset->second->dirty()) {
            auto* editor=asset->second;
            path=editor->path;
            persist=[editor]{ editor->save(); };
        }
        if (!persist) continue;
        const auto name=QFileInfo(pathString(path)).fileName();
        const auto result=QMessageBox::question(this,tr("Несохранённые изменения"),tr("Сохранить изменения в %1?").arg(name),
            QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
        if (result==QMessageBox::Cancel) return false;
        if (result==QMessageBox::Save) save.push_back(std::move(persist));
    }
    for (const auto& persist : save) persist();
    refreshInspector();
    return true;
}

void StudioWindow::closeTabs(const std::vector<std::string>& tabs) {
    if (!confirmClose(tabs)) return;
    const auto oldGroup=workspace_->layout().groupWith(sceneTab(sceneId_));
    for (const auto& tab : tabs) {
        if (const auto asset=assetEditors_.find(tab); asset!=assetEditors_.end()) {
            if (activeAsset_==asset->second) activeAsset_=nullptr;
            workspace_->forgetTab(tab);
            assetEditors_.erase(asset);
        }
        if (const auto id=sceneOf(tab); !id.empty()) {
            if (id==sceneId_) { sceneId_.clear(); document_=nullptr; canvas_=nullptr; }
            workspace_->forgetTab(tab);
            documents_.erase(id);
            clearDraft(id);
        }
    }
    workspace_->close(tabs);
    refreshUiEditors();
    if (!document_) {
        if (const auto* group=workspace_->layout().group(oldGroup)) activateTab(group->selected);
        if (!document_ && !documents_.empty()) workspace_->activate(sceneTab(documents_.begin()->first));
        if (!document_) syncHierarchy();
    }
    refreshInspector();
}

void StudioWindow::resetWorkspace() {
    auto layout=WorkspaceLayout::defaults();
    const int center=layout.editorGroup();
    for (const auto& tab : documentTabs()) layout.open(tab,center);
    if (!sceneId_.empty()) layout.activate(sceneTab(sceneId_));
    if (activeAsset_) for (const auto& [tab,editor] : assetEditors_)
        if (editor==activeAsset_) layout.activate(tab);
    workspace_->restore(std::move(layout));
    layoutSave_.start();
}

void StudioWindow::openPanel(const std::string& id) {
    const auto& layout=workspace_->layout();
    if (id=="asset-store" || id=="game") {
        workspace_->open(id,layout.editorGroup());
        return;
    }
    auto group=layout.groupWith(id=="hierarchy" || id=="ui-hierarchy" || id=="inspector"?sceneTab(sceneId_):id=="assets"?"console":"assets");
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
    const auto index=assets_->indexAt(point);
    if (!project_ || !index.isValid()) return;

    assets_->setCurrentIndex(index);
    const auto file=fs::path(assetsModel_->filePath(index).toStdU16String());
    const auto relative=file.lexically_relative(project_->root()).generic_string();
    const auto directory=assetsModel_->isDir(index);
    auto* menu=new QMenu(assets_);
    menu->setObjectName("projectAssetMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* open=menu->addAction(directory?tr("Открыть папку"):tr("Открыть"),this,[this,file,directory]{
        run([&]{
            if (directory) browseAssets(file);
            else if (!openAssetInEditor(file) && !QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(file))))
                throw std::runtime_error("Не удалось открыть выбранный ассет");
        });
    });
    open->setObjectName("openProjectAsset");
    QAction* use=nullptr;
    if (!directory && file.extension()==".tsj")
        use=menu->addAction(tr("Подключить к открытой карте"),this,[this,relative]{ run([&]{ addTileset(relative); }); });
    if (!directory && file.extension()==".furniture")
        use=menu->addAction(tr("Добавить на карту"),this,[this,relative]{ run([&]{ addFurniture(relative); }); });
    if (use) {
        use->setEnabled(canvas_ && canvas_->world().has_value());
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
    menu->popup(assets_->viewport()->mapToGlobal(point));
}

bool StudioWindow::openAssetInEditor(const fs::path& file) {
    if (file.extension()==".novel" || file.extension()==".rml" || file.extension()==".ui" || file.extension()==".rcss" || file.extension()==".lua" || file.extension()==".prefab") {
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
    if (const auto* map=findMap2D(document_->data.at("objects"))) selectObject(map->at("id"));
    const auto canonical=fs::weakly_canonical(project_->asset(asset));
    for (const auto& entry : canvas_->world()->atlases)
        if (fs::weakly_canonical(entry.definition)==canonical) {
            tileset_->setCurrentIndex(tileset_->findData(entry.first));
            break;
        }
}

void StudioWindow::openTilePalette() {
    const auto tab=sceneTab(sceneId_);
    workspace_->activate(tab);
    openPanel("tiles");
    const auto canvasGroup=workspace_->layout().groupWith(tab);
    if (canvasGroup && workspace_->layout().groupWith("tiles")==canvasGroup) {
        workspace_->move("tiles",canvasGroup,DropZone::Bottom,0);
        workspace_->activate(tab);
    }
}

void StudioWindow::saveWorkspace() {
    if (!project_) return;
    const auto directory=project_->root()/".cnovels";
    fs::create_directories(directory);
    auto state=workspace_->layout().save();
    state["activeScene"]=sceneId_;
    state["separateHierarchies"]=true;
    if (activeAsset_) for (const auto& [tab,editor] : assetEditors_)
        if (editor==activeAsset_) state["activeAsset"]=tab;
    QSaveFile file(pathString(directory/layoutFile));
    const auto bytes=QByteArray::fromStdString(state.dump(2)+"\n");
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}

void StudioWindow::refreshMap() {
    auto world=loadWorld(*project_,*document_);
    const auto* map=findMap2D(document_->data.at("objects"));
    const auto empty=Json::array();
    canvas_->setMap(std::move(world),map && map->contains("children")?map->at("children"):empty,false,document_->editorHidden,document_->editorLocked);
    document_->retainExistingSelection();
    syncHierarchy();
    draftSave_.start();
}

void StudioWindow::selectObject(const std::string& id) {
    document_->selectObject(id);
    rpgHierarchy_->setSelection(document_->selection(),true);
    uiHierarchy_->setSelection(document_->selection(),true);
    canvas_->selectObject(id);
    refreshInspector();
    if (tileMapSelected(*document_)) openTilePalette();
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
    uiHierarchy_->setSelection(document_->selection());
    canvas_->selectObjects(document_->selection());
    refreshInspector();
}

void StudioWindow::refreshInspector() {
    const bool dirty=document_ && document_->dirty();
    const bool painting=document_ && !activeAsset_ && tileMapSelected(*document_) && tileLayer_->count()>1;
    tileLayer_->setEnabled(painting);
    tileset_->setEnabled(painting);
    tileList_->setEnabled(painting);
    tileGid_->setEnabled(painting);
    if (painting && tileLayer_->currentIndex()<=0) tileLayer_->setCurrentIndex(1);
    inspector_->setSelection(project_?&*project_:nullptr,activeAsset_?nullptr:document_);
    refreshPreviewControls();
    closeTab_->setEnabled(project_.has_value());
    saveAll_->setEnabled(project_.has_value());
    scenes_->setEnabled(project_.has_value());
    save_->setEnabled(activeAsset_?activeAsset_->dirty():dirty);
    if (document_)
        workspace_->setTitle(sceneTab(sceneId_),QFileInfo(pathString(document_->path)).completeBaseName()+(dirty?" *":""));
    undo_->setEnabled(activeAsset_?activeAsset_->canUndo():document_!=nullptr);
    redo_->setEnabled(activeAsset_?activeAsset_->canRedo():document_!=nullptr);
    setWindowTitle(project_?tr("C-Novel-Studio · Qt Preview — %1%2").arg(string(project_->name()),dirty?" *":""):
                            tr("C-Novel-Studio · Qt Preview"));
}

void StudioWindow::refreshTiles() {
    const auto current=tileLayer_->currentData();
    const auto atlas=tileset_->currentData();
    const QSignalBlocker atlasSignals(tileset_);
    tileset_->clear();
    tileLayer_->clear();
    tileLayer_->addItem(tr("Выберите слой"),QString{});
    if (canvas_ && canvas_->world()) {
        const auto& map=*canvas_->world();
        for (const auto& entry : map.atlases)
            tileset_->addItem(pathString(entry.definition.filename())+QString(" · %1").arg(entry.first),entry.first);
        for (const auto* layers : {&map.back,&map.front})
            for (const auto& layer : *layers)
                tileLayer_->addItem(string(layer.name),string(layer.name));
    }
    const auto index=tileLayer_->findData(current);
    if (index>=0) tileLayer_->setCurrentIndex(index);
    if (const auto selected=tileset_->findData(atlas);selected>=0) tileset_->setCurrentIndex(selected);
    chooseAtlas();
}

void StudioWindow::chooseAtlas() {
    const auto index=tileset_->currentIndex();
    if (canvas_ && canvas_->world() && index>=0 && static_cast<std::size_t>(index)<canvas_->world()->atlases.size())
        tileModel_->setAtlas(&canvas_->world()->atlases.at(index));
    else tileModel_->setAtlas(nullptr);
}

std::string StudioWindow::addSceneNode(const std::string& type,const std::string& name) {
    if (!document_) throw std::runtime_error("Откройте сцену");
    if (type!="Object" && type!="Group") throw std::runtime_error("Qt Studio can add Object and Group");
    const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    document_->change([&](Json& data) {
        auto& root=data.at("objects");
        Json node={{"id",id},{"name",name.empty()?type:name},{"type",type}};
        if (type=="Object") {
            const auto* map=findMap2D(root);
            if (!map || !canvas_->world()) throw std::runtime_error("Откройте сцену с 2D-картой");
            auto* target=findNode(root,map->at("id").get<std::string>());
            const auto anchor=canvas_->world()->spawn;
            node["x"]=anchor.x;
            node["y"]=anchor.y;
            (*target)["children"].push_back(std::move(node));
        } else root.push_back(std::move(node));
    });
    document_->selectObject(id);
    refreshMap();
    return id;
}

void StudioWindow::saveAll() {
    for (auto& [id,entry] : documents_) {
        if (!entry.document.dirty()) continue;
        entry.document.save();
        clearDraft(id);
        workspace_->setTitle(sceneTab(id),QFileInfo(pathString(entry.document.path)).completeBaseName());
    }
    for (const auto& [id,asset] : assetEditors_) if (asset->dirty()) asset->save();
    refreshInspector();
}

void StudioWindow::closeFocusedTab() {
    auto tab=workspace_->focusedTab();
    if (tab.empty() && activeAsset_)
        for (const auto& [id,asset] : assetEditors_) if (activeAsset_==asset) tab=id;
    if (tab.empty() && document_) tab=sceneTab(sceneId_);
    if (!tab.empty()) closeTabs({tab});
}

void StudioWindow::saveScene() {
    document_->save();
    clearDraft(sceneId_);
    refreshInspector();
    statusBar()->showMessage(tr("Сцена сохранена"));
}

void StudioWindow::playNovel() {
    if (!activeAsset_ || activeAsset_->path.extension()!=".novel")
        throw std::runtime_error("Откройте вкладку новеллы в «Ассетах»");
    if (player_.state()!=QProcess::NotRunning) throw std::runtime_error("Сначала остановите Player");
    auto* editor=activeAsset_;
    if (editor->dirty()) {
        if (QMessageBox::question(this,tr("Предпросмотр"),tr("Сохранить новеллу перед запуском Player?"),
            QMessageBox::Save|QMessageBox::Cancel,QMessageBox::Save)!=QMessageBox::Save) return;
        editor->save();
    }
    const auto findNovel=[&](auto& self,const Json& nodes) -> std::string {
        for (const auto& node : nodes) {
            if (node.value("type",std::string{})=="VisualNovel" && node.value("enabled",true)) {
                const auto asset=node.value("asset",std::string{});
                if (!asset.empty() && project_->asset(asset)==editor->path) return node.at("id");
            }
            if (node.contains("children"))
                if (auto match=self(self,node.at("children"));!match.empty()) return match;
        }
        return {};
    };
    if (document_) {
        const auto novel=findNovel(findNovel,document_->data.at("objects"));
        if (!novel.empty()) { playScene(novel); return; }
    }
    for (const auto& [id,path] : project_->data.at("scenes").items()) {
        const auto open=documents_.find(id);
        const auto data=open==documents_.end()?readJson(project_->scenePath(id)):open->second.document.data;
        if (const auto novel=findNovel(findNovel,data.at("objects")); !novel.empty()) {
            openScene(id);
            playScene(novel);
            return;
        }
    }
    throw std::runtime_error("Добавьте эту новеллу в сцену как VisualNovel");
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
            const bool dirtyAssets=std::ranges::any_of(assetEditors_,[](const auto& entry){ return entry.second->dirty(); });
            if (dirtyAssets) {
                if (QMessageBox::question(this,tr("Предпросмотр"),tr("Сохранить открытые ассеты перед запуском проекта?"),
                    QMessageBox::Save|QMessageBox::Cancel,QMessageBox::Save)!=QMessageBox::Save) return;
                for (const auto& [id,asset] : assetEditors_) if (asset->dirty()) asset->save();
                refreshInspector();
            }
            launchPreview(project_->startupScene());
        });
    });
    playProject_->setShortcut(QKeySequence(Qt::CTRL|Qt::Key_R));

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
        const auto snapshot=readJson(previewStatePath_);
        const auto scene=snapshot.at("scene").get<std::string>();
        const auto combat=snapshot.at("combat");
        for (const auto& [id,tab] : documents_) {
            if (id==scene) tab.canvas->setCombatPreview(combat);
            else if (id==previewCombatScene_) tab.canvas->setCombatPreview({});
        }
        previewCombatScene_=scene;
        previewCombat_=combat;
        previewStateStamp_=modified;
    } catch (const std::exception&) {
        // The next Player snapshot can replace a missing or incomplete one.
    }
}

void StudioWindow::clearPreview() {
    combatPreviewTimer_.stop();
    previewStatePath_.clear();
    previewStateStamp_={};
    if (const auto scene=documents_.find(previewCombatScene_);scene!=documents_.end())
        scene->second.canvas->setCombatPreview({});
    previewCombatScene_.clear();
    previewCombat_={};
    previewStopTimer_.stop();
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
    if (document_ && player_.state()==QProcess::NotRunning) launchPreview(sceneId_,novel);
}

void StudioWindow::launchPreview(const std::string& scene,const std::string& novel) {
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
    auto snapshots=Json::object();
    for (const auto& [id,tab] : documents_) {
        const auto snapshot=session/(std::to_string(snapshots.size())+".scene");
        writeJson(snapshot,tab.document.data);
        snapshots[id]=snapshot.lexically_relative(project_->root()).generic_string();
    }
    writeJson(session/"scenes.json",snapshots);
    auto sources=Json::object();
    for (const auto& [path,source] : uiSourceOverrides())
        sources[path.lexically_relative(project_->root()).generic_string()]=source;
    if (!sources.empty()) writeJson(session/"ui-sources.json",sources);
    auto scripts=Json::object();
    for (const auto& [id,editor] : assetEditors_)
        if (editor->dirty() && editor->path.extension()==".lua")
            scripts[editor->path.lexically_relative(project_->root()).generic_string()]=editor->source();
    if (!scripts.empty()) writeJson(session/"scripts.json",scripts);
    const auto state=playtest/"player.json";
    std::error_code error;
    fs::remove(state,error);
    previewStatePath_=state;
    previewStateStamp_={};
    QStringList args{"--project",pathString(project_->manifest),"--scene",string(scene),"--state",pathString(state),
                     "--preview",pathString(session),"--embedded-preview","1"};
    if (!novel.empty()) args << "--novel" << string(novel);
    if (!fs::is_regular_file(project_->root()/"Assets/Fonts/Montserrat-Regular.ttf")) {
#ifdef Q_OS_MACOS
        const auto resources=directory.parent_path()/"Resources";
#else
        const auto resources=directory/"Resources";
#endif
        args << "--font" << pathString(resources/"Fonts/Montserrat-Regular.ttf");
    }
    previewReturnTab_=activeAsset_?"asset:"+activeAsset_->path.lexically_relative(project_->root()).generic_string():sceneTab(sceneId_);
    gameView_->start(session);
    workspace_->open("game",workspace_->layout().editorGroup());
    gameView_->setFocus(Qt::OtherFocusReason);
    preview_=std::move(scratch);
    statusBar()->showMessage(tr("Запуск Player…"));
    player_.start(pathString(executable),args);
    combatPreviewTimer_.start();
}

void StudioWindow::reportError(const char* detail) {
    statusBar()->showMessage(QString::fromUtf8(detail));
    if (!project_) QMessageBox::warning(this,tr("C-Novel-Studio"),QString::fromUtf8(detail));
    console_->appendPlainText(QString::fromUtf8(detail));
}

void StudioWindow::closeEvent(QCloseEvent* event) {
    event->ignore();
    run([&]{
        if (!confirmClose(documentTabs())) return;
        layoutSave_.stop();
        draftSave_.stop();
        saveWorkspace();
        for (const auto& tab : sceneTabs()) clearDraft(sceneOf(tab));
        agentPoll_.stop();
        if (project_) writeJson(project_->root()/".cnovels"/"QtAgent"/"studio.json",agentState(false));
        event->accept();
    });
}

}
