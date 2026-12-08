#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/AssetStorePanel.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/StudioTheme.hpp"
#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/Workspace.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QFileDialog>
#include <QElapsedTimer>
#include <QContextMenuEvent>
#include <QAbstractButton>
#include <QComboBox>
#include <QMouseEvent>
#include <QMenu>
#include <QMessageBox>
#include <QTabBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QLabel>
#include <QStatusBar>
#include <QPlainTextEdit>
#include <QPainter>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDockWidget>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QTabWidget>
#include <QSpinBox>
#include <QLineEdit>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QFileSystemModel>
#include <QTreeView>
#include <QListWidget>
#include <QListView>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>

#include <QTemporaryDir>
#include <QTest>
#include <SDL3/SDL.h>

#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using cn::Json;
namespace fs=std::filesystem;

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

QPointF inspectorPosition(QWidget& studio) {
    auto* x=studio.findChild<QDoubleSpinBox*>("inspector.transform.x");
    auto* y=studio.findChild<QDoubleSpinBox*>("inspector.transform.y");
    require(x && y,"Scene selection must expose inline Transform controls");
    return {x->value(),y->value()};
}

bool containsColor(QWidget& canvas,const QColor& color) {
    const auto pixels=canvas.grab().toImage();
    for (int y=0;y<pixels.height();++y)
        for (int x=0;x<pixels.width();++x)
            if (pixels.pixelColor(x,y)==color) return true;
    return false;
}

void selectionFootprint(const fs::path& art) {
    cn::Map2D map;
    map.columns=map.rows=16;
    map.spawn={96,88};
    map.furniture.emplace("furniture",cn::MapFurniture{{72,56,40,40},{80,96,32,16},"floor"});
    map.sprites.push_back({{72,56,40,40},art,96,{},false,"furniture"});
    cn::studio::qt::MapCanvas canvas;
    canvas.resize(360,220);
    canvas.setMap(std::move(map),Json::array({{{"id","furniture"},{"type","Object"},{"x",80},{"y",96}}}),true);
    const auto normal=canvas.grab().toImage();
    canvas.selectObject("furniture");
    const auto selected=canvas.grab().toImage();
    const auto pixel=[&](QPointF world){ return canvas.mapToCanvas(world).toPoint(); };
    require(selected.pixelColor(pixel({80,104}))==QColor(70,157,251) &&
            selected.pixelColor(pixel({96,104})).blue()>selected.pixelColor(pixel({92,104})).blue(),
            "The blue selection must show the footprint outline and its internal tile division");
    require(selected.pixelColor(pixel({72,56}))==normal.pixelColor(pixel({72,56})) &&
            selected.pixelColor(pixel({88,75})).blue()>normal.pixelColor(pixel({88,75})).blue(),
            "A sprite offset from the footprint must retain its translucent silhouette");
}

void selectInspectorMenuAction(QPushButton& button,const QString& title) {
    bool invoked=false;
    QTimer::singleShot(0,&button,[&]{
        if (auto* menu=button.findChild<QMenu*>()) {
            menu->close();
            for (auto* action : menu->actions()) {
                if (action->text()==title && action->isEnabled()) {
                    action->trigger();
                    invoked=true;
                    break;
                }
            }
        }
    });
    button.click();
    require(invoked,"The expected component action should be enabled in the inspector menu");
    QTest::qWait(10);
}

QLineEdit* hierarchyNameInput(QTreeWidget& tree) {
    QLineEdit* field=nullptr;
    require(QTest::qWaitFor([&]{
        for (auto* editor : tree.findChildren<QLineEdit*>("hierarchyNameEditor"))
            if (editor->isVisible()) { field=editor; return true; }
        return false;
    },1000),"The hierarchy must open an inline name editor");
    return field;
}

void finishHierarchyRename(QTreeWidget& tree,const QString& name,Qt::Key key=Qt::Key_Return) {
    auto* field=hierarchyNameInput(tree);
    field->setText(name);
    QTest::keyClick(field,key);
    require(QTest::qWaitFor([&]{
        for (const auto* editor : tree.findChildren<QLineEdit*>("hierarchyNameEditor"))
            if (editor->isVisible()) return false;
        return true;
    },1000),"The name editor must close when confirmed or cancelled");
    QCoreApplication::processEvents();
}

void sceneUiWorkflow(const fs::path& starter,const fs::path& font) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Scene UI Test",starter);
    const auto fontTarget=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
    fs::create_directories(fontTarget.parent_path());
    if (!fs::exists(fontTarget)) fs::copy_file(font,fontTarget);
    const std::string menu="Assets/UI/test-menu.rml";
    const std::string original=R"(<rml><body><button id="new-game" x="35" y="115" width="165" height="30" onclick="new_game prologue">New game</button></body></rml>)";
    const auto start=project.scenePath("start");
    auto scene=cn::readJson(start);
    scene["objects"]=Json::array({{{"id","menu"},{"name","Main menu"},{"type","Interface"},{"asset",menu}}});
    scene["backgroundScene"]="interactions";
    cn::writeJson(start,scene);
    cn::writeText(project.asset(menu),original);

    cn::studio::qt::StudioWindow studio;
    studio.openProject(project.manifest,"start");
    studio.show();
    auto* documents=studio.findChild<QTabWidget*>("sceneUiDocuments");
    require(documents && documents->isVisible(),"A scene without a map must open its UI in the scene tab");
    auto* view=documents->findChild<QGraphicsView*>("uiPreview");
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* source=documents->findChild<QPlainTextEdit*>("assetSource");
    require(view && tree && source,"The scene UI needs a canvas, a hierarchy and an editable source");
    require(QTest::qWaitFor([&]{ return view->sceneRect().size()==QSizeF(480,270); },3000),
            "A legacy menu must render at the scene's logical size");
    const auto canvasRoot=[&]{ return tree->topLevelItem(0)->child(0); };
    require(tree->topLevelItemCount()==1 && tree->topLevelItem(0)->childCount()==1 &&
            canvasRoot()->text(0)=="Canvas · test-menu.rml" && canvasRoot()->childCount()==1 &&
            canvasRoot()->child(0)->text(0)=="button #new-game",
            "The scene hierarchy must show the linked file as a Canvas root with its visual elements below it");
    tree->setCurrentItem(canvasRoot()->child(0));
    tree->setFocus();
    QTest::keyClick(tree,Qt::Key_F2);
    finishHierarchyRename(*tree,QString::fromUtf8("Запуск игры"));
    require(QTest::qWaitFor([&]{ return canvasRoot()->child(0)->text(0)==QString::fromUtf8("Запуск игры"); },1000) &&
            source->toPlainText().contains("id=\"new-game\"") &&
            source->toPlainText().contains("onclick=\"new_game prologue\"") &&
            source->toPlainText().contains(">New game</button>") && cn::readText(project.asset(menu))==original,
            "An inline Canvas element name must only change its editor label and preserve the gameplay draft");
    tree->setFocus();
    studio.findChild<QAction*>("undoScene")->trigger();
    require(QTest::qWaitFor([&]{ return canvasRoot()->child(0)->text(0)=="button #new-game"; },1000) &&
            source->toPlainText().toStdString()==original,
            "Undo from the UI hierarchy must restore the exact source without leaving an editor label");

    auto* inspector=studio.findChild<QStackedWidget*>("sceneInspectorDock");
    tree->setCurrentItem(canvasRoot());
    auto* file=inspector->currentWidget()->findChild<QLineEdit*>("inspector..asset");
    require(file && file->text()==QString::fromStdString(menu),"Selecting Canvas must show the linked interface file in the scene inspector");
    canvasRoot()->setCheckState(1,Qt::Unchecked);
    require(QTest::qWaitFor([&]{ return studio.findChild<QAction*>("saveScene")->isEnabled(); },1000) &&
            canvasRoot()->checkState(1)==Qt::Unchecked && canvasRoot()->childCount()==1,
            "Disabling the Canvas in gameplay must keep its elements available for layout editing");
    tree->setFocus();
    studio.findChild<QAction*>("undoScene")->trigger();
    require(canvasRoot()->checkState(1)==Qt::Checked && cn::readText(project.asset(menu))==original,
            "Undoing the Canvas flag must affect the scene and leave its layout source intact");
    QImage image(480,270,QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    view->scene()->render(&painter);
    painter.end();
    require(image.pixelColor(37,117)==QColor(62,47,49) && image.pixelColor(240,130)!=QColor(32,25,32),
            "The editor must render the actual menu over the scene backdrop");
    QTest::mouseClick(view->viewport(),Qt::LeftButton,Qt::NoModifier,view->mapFromScene({45,125}));
    require(tree->currentItem()->text(0)=="button #new-game","Selecting the canvas button must select the hierarchy row");
    QLineEdit* position=nullptr;
    require(QTest::qWaitFor([&]{ return (position=inspector->currentWidget()->findChild<QLineEdit*>("ui.property.x")); },1000) &&
            position->text()=="35","The inspector must show authored legacy coordinates");
    position->setText("55");
    QMetaObject::invokeMethod(position,"editingFinished");
    auto* save=studio.findChild<QAction*>("saveScene");
    require(save->isEnabled() && source->toPlainText().contains("x=\"55\"") && cn::readText(project.asset(menu))==original,
            "Scene UI editing must update the shared draft without writing to disk");
    studio.findChild<QAction*>("undoScene")->trigger();
    require(source->toPlainText().toStdString()==original,"Undo must restore the exact menu source");
    studio.findChild<QAction*>("redoScene")->trigger();
    save->trigger();
    require(cn::readText(project.asset(menu)).find("x=\"55\"")!=std::string::npos && cn::readJson(start)==scene,
            "Saving a scene UI edit must write the interface asset and preserve the scene file");
    auto* button=canvasRoot()->child(0);
    tree->setCurrentItem(button);
    const auto buttons=studio.findChildren<QPushButton*>("uiAddElement");
    const auto activeAdd=std::ranges::find_if(buttons,[](const QPushButton* button){ return button->isVisible(); });
    require(activeAdd!=buttons.end() && (*activeAdd)->menu(),"The Canvas hierarchy must allow adding a child to the selected button");
    auto* add=*activeAdd;
    QMetaObject::invokeMethod(add->menu(),"aboutToShow");
    const auto entries=add->menu()->actions();
    const auto label=std::ranges::find_if(entries,[](const QAction* action){ return action->text()=="Label"; });
    require(label!=entries.end(),"The add menu must offer a text element");
    (*label)->trigger();
    button=canvasRoot()->child(0);
    require(button->childCount()==1 && button->child(0)->text(0)=="p #label1" && tree->currentItem()==button->child(0),
            "Adding text to a selected button must create and select its child in the same tree");
    const auto layout=cn::interfaceElements(source->toPlainText().toStdString(),project.asset(menu));
    require(layout.size()==2 && layout[0].text.empty() && layout[0].click=="new_game prologue" &&
            layout[1].text=="New game" && layout[1].parent==0 && layout[1].bounds[0]==57 && layout[1].bounds[1]==120,
            "Adding the child must move the original caption into it without changing where the button acts");
    tree->setCurrentItem(button);
    QPushButton* addComponent=nullptr;
    require(QTest::qWaitFor([&]{ return (addComponent=inspector->currentWidget()->findChild<QPushButton*>("ui.addComponent")); },1000) &&
            addComponent->menu(),"A UI container can add a Flex component from its inspector");
    auto* attach=addComponent->menu()->findChild<QAction*>("ui.addFlex");
    require(attach,"The UI component menu must offer Flex");
    attach->trigger();
    QComboBox* direction=nullptr;
    require(QTest::qWaitFor([&]{ return (direction=inspector->currentWidget()->findChild<QComboBox*>("ui.flex.flex-direction")); },1000) &&
            direction->currentData()=="column" && source->toPlainText().contains("layout=\"flex\""),
            "Adding Flex must expose its direction and persist it in the document");
    const auto row=direction->findData(QStringLiteral("row"));
    direction->setCurrentIndex(row);
    QMetaObject::invokeMethod(direction,"activated",Q_ARG(int,row));
    require(source->toPlainText().contains("direction=\"row\""),"The Flex component must be able to arrange children in a row");
    button=canvasRoot()->child(0);
    tree->setCurrentItem(button->child(0));
    require(QTest::qWaitFor([&]{ return inspector->currentWidget()->findChild<QPushButton*>("ui.component.flexItem"); },1000),
            "Only a child in a Flex container should get Flex item settings");
    tree->setCurrentItem(button);
    QPushButton* remove=nullptr;
    require(QTest::qWaitFor([&]{ return (remove=inspector->currentWidget()->findChild<QPushButton*>("ui.removeFlex")); },1000),
            "The Flex card must offer removal");
    const auto before=cn::interfaceElements(source->toPlainText().toStdString(),project.asset(menu));
    remove->click();
    const auto after=cn::interfaceElements(source->toPlainText().toStdString(),project.asset(menu));
    require(!source->toPlainText().contains("layout=\"flex\"") && after.at(1).bounds==before.at(1).bounds,
            "Removing legacy Flex must preserve its children's resolved positions and dimensions");
}

void responsiveComponentsWorkflow(const fs::path& starter,const fs::path& font) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Component Test",starter);
    const auto asset=project.asset("Assets/UI/component-test.ui");
    const auto original=R"(<rml version="2" role="rpg"><body style="width: 100%; height: 100%;">
        <div id="panel" style="display: block; width: 120px; height: 80px;"><p id="label">Hello</p></div>
        </body></rml>)";
    cn::writeText(asset,original);
    auto* source=new QPlainTextEdit;
    source->setPlainText(QString::fromUtf8(original));
    cn::studio::qt::UiEditor editor(asset,project,font,source);
    editor.show();
    editor.selectElement("0/0");
    QPushButton* menuButton=nullptr;
    require(QTest::qWaitFor([&]{ return (menuButton=editor.findChild<QPushButton*>("ui.addComponent")); },1000) && menuButton->menu(),
            "A responsive panel must expose component authoring");
    const auto attach=[&](const QString& name){
        auto* button=editor.findChild<QPushButton*>("ui.addComponent");
        const auto actions=button->menu()->actions();
        const auto match=std::ranges::find_if(actions,[&](QAction* action){ return action->text()==name; });
        require(match!=actions.end(),"The Inspector must offer the requested UI component");
        (*match)->trigger();
    };
    attach("9-slice");
    QSpinBox* top=nullptr;
    require(QTest::qWaitFor([&]{ return (top=editor.findChild<QSpinBox*>("ui.nineSlice.0")); },1000),
            "Attaching 9-slice must expose individually editable edges");
    top->setValue(12);
    QMetaObject::invokeMethod(top,"editingFinished");
    require(source->toPlainText().contains("data-cn-slices=\"12 4 4 4\"") && cn::readText(asset)==original,
            "Inspector edits must go into the shared UI draft");
    attach(QString::fromUtf8("Размытие"));
    require(QTest::qWaitFor([&]{ return editor.findChild<QDoubleSpinBox*>("ui.componentField.data-cn-blur-radius"); },1000) &&
            source->toPlainText().contains("data-cn-blur-mode=\"backdrop\""),
            "The Blur inspector must initialize a real backdrop filter in the document");
    editor.selectElement("0/0/0");
    QComboBox* alignment=nullptr;
    require(QTest::qWaitFor([&]{ return (alignment=editor.findChild<QComboBox*>("ui.componentField.text-align")); },1000),
            "A text element must expose alignment in the Inspector");
    const auto right=alignment->findData(QString("right"));
    alignment->setCurrentIndex(right);
    QMetaObject::invokeMethod(alignment,"activated",Q_ARG(int,right));
    require(source->toPlainText().contains("text-align: right;"),"Selecting right alignment must change the layout source");
    source->undo();
    require(!source->toPlainText().contains("text-align: right;"),"Component edits must participate in undo");
}

void workflow(const fs::path& starter,const fs::path& font) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Qt Studio Test",starter);
    const auto fontTarget=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
    fs::create_directories(fontTarget.parent_path());
    if (!fs::exists(fontTarget)) fs::copy_file(font,fontTarget);
    const auto scene=project.scenePath("interactions");
    auto original=cn::readJson(scene);
    auto* map=cn::findNode(original.at("objects"),"map");
    const auto testArt=project.asset("Assets/selection-test.png");
    QImage art(16,16,QImage::Format_ARGB32);
    art.fill(Qt::transparent);
    for (int y=4;y<12;++y)
        for (int x=4;x<12;++x) art.setPixelColor(x,y,QColor(200,150,30));
    require(art.save(QString::fromStdU16String(testArt.u16string())),"Selection test artwork must be available");
    selectionFootprint(testArt);
    map->at("children").push_back({{"id","test-sprite"},{"name","Sprite"},{"type","Object"},
                                  {"sprite",{{"asset","Assets/selection-test.png"}}},
                                  {"collider",true},{"snapToGrid",true},{"x",288},{"y",160}});
    map->at("children").push_back({{"id","blocking-object"},{"name","Blocker"},{"type","Object"},
                                  {"sprite",Json::object()},{"collider",true},{"snapToGrid",true},{"x",352},{"y",176}});
    cn::writeJson(scene,original);

    cn::studio::qt::StudioWindow studio;
    studio.show();
    auto* launcher=static_cast<cn::studio::qt::ProjectLauncher*>(studio.findChild<QWidget*>("projectLauncher"));
    require(launcher && launcher->isVisible(),"Studio must display the project chooser on empty launch");
    launcher->setCatalog(cn::projectCatalog(project.root().parent_path(),{}));
    auto* search=launcher->findChild<QLineEdit*>("projectSearch");
    auto* open=launcher->findChild<QPushButton*>("openSelectedProject");
    auto* logo=launcher->findChild<QLabel*>("launcherLogo");
    require(logo && !logo->pixmap().isNull(),"The launcher must carry the shared Studio icon");
    require(search && open && open->isEnabled(),"The startup catalog must list local projects");
    int commandCount=0;
    for (const auto& [id,callback] : {
        std::pair{"launcherCreateProject",&launcher->onCreate},
        std::pair{"launcherBrowseProject",&launcher->onBrowse},
        std::pair{"launcherRevealProjects",&launcher->onRevealDirectory}}) {
        auto* button=launcher->findChild<QPushButton*>(id);
        require(button && !button->accessibleName().isEmpty(),"Each launcher card needs an accessible action");
        auto originalCallback=std::exchange(*callback,[&]{ ++commandCount; });
        QTest::mouseClick(button,Qt::LeftButton);
        *callback=std::move(originalCallback);
    }
    require(commandCount==3,"Each launcher command must forward to its original workflow");
    search->setText("no match here");
    auto* empty=launcher->findChild<QLabel*>("launcherEmptyTitle");
    require(!open->isEnabled() && empty && empty->isVisible(),"A search with no results must show feedback and disable Open");
    search->setText(directory.path());
    require(open->isEnabled(),"Searching by project directory must match its catalog entry");
    search->setText("Qt Studio Test");
    require(open->isEnabled(),"Searching by project name must restore its entry");
    search->setFocus();
    QTest::keyClick(search,Qt::Key_Return);
    require(!launcher->isVisible(),"Opening a listed project should switch to the editor");
    studio.openProject(project.manifest,"interactions");
    QTest::qWait(50);
    cn::studio::qt::MapCanvas* canvas=nullptr;
    for (auto* candidate : studio.findChildren<QWidget*>("mapCanvas"))
        if (candidate->property("sceneId").toString()=="interactions")
            canvas=static_cast<cn::studio::qt::MapCanvas*>(candidate);
    auto* save=studio.findChild<QAction*>("saveScene");
    auto* undo=studio.findChild<QAction*>("undoScene");
    auto* redo=studio.findChild<QAction*>("redoScene");
    auto* play=studio.findChild<QAction*>("playScene");
    auto* stop=studio.findChild<QAction*>("stopPlayer");
    auto* pause=studio.findChild<QAction*>("pausePlayer");
    require(canvas && save && undo && redo && play && stop && pause,"The Qt editor must expose the editing and preview actions");
    auto* toolbar=studio.findChild<QToolBar*>("previewToolbar");
    require(toolbar,"The preview toolbar must exist");
    const auto buttons=toolbar->findChildren<QToolButton*>(QString{},Qt::FindChildrenRecursively);
    QToolButton* playButton=nullptr;
    QToolButton* pauseButton=nullptr;
    QToolButton* stopButton=nullptr;
    int visibleButtons=0;
    for (auto* button : buttons) {
        if (button->isVisible()) ++visibleButtons;
        if (button->defaultAction()==play) playButton=button;
        if (button->defaultAction()==pause) pauseButton=button;
        if (button->defaultAction()==stop) stopButton=button;
    }
    require(visibleButtons==3 && playButton && pauseButton && stopButton &&
            std::abs(playButton->mapToGlobal(playButton->rect().center()).x()-
                     toolbar->mapToGlobal(toolbar->rect().center()).x())<=2,
            "The main toolbar must contain only the three centered transport buttons");
    require(play->isEnabled() && !pause->isEnabled() && !stop->isEnabled(),
            "Pause and Stop must be inactive before a preview starts");

    const auto frame=canvas->grab().toImage();
    const auto floor=canvas->mapToCanvas({64,64}).toPoint();
    require(frame.valid(floor) && frame.pixelColor(floor)!=canvas->palette().window().color(),
            "The map must be drawn by the shared renderer");
    const auto from=canvas->mapToCanvas({296,168}).toPoint();
    const auto to=from+QPoint{22,21};
    QTest::mousePress(canvas,Qt::LeftButton,Qt::NoModifier,from);
    const auto selected=canvas->grab().toImage();
    const auto outside=canvas->mapToCanvas({285,161}).toPoint();
    require(selected.pixelColor(from).blue()>frame.pixelColor(from).blue() &&
            selected.pixelColor(outside)==frame.pixelColor(outside),
            "The blue selection must tint the sprite and leave the map outside its footprint unchanged");
    QTest::mouseMove(canvas,to);
    require(containsColor(*canvas,QColor(82,229,146)),"A free destination must show a green ghost");
    QTest::keyClick(canvas,Qt::Key_Escape);
    QTest::mouseRelease(canvas,Qt::LeftButton,Qt::NoModifier,to);
    require(inspectorPosition(studio)==QPointF(288,160) && !save->isEnabled(),"Escape must cancel the drag");
    const auto blocked=canvas->mapToCanvas({360,184}).toPoint();
    QTest::mousePress(canvas,Qt::LeftButton,Qt::NoModifier,from);
    QTest::mouseMove(canvas,blocked);
    require(containsColor(*canvas,QColor(252,103,109)),"An occupied destination must show a red ghost");
    QTest::mouseRelease(canvas,Qt::LeftButton,Qt::NoModifier,blocked);
    require(inspectorPosition(studio)==QPointF(288,160) && !save->isEnabled(),"Red ghost must never commit a move");


    QTest::mousePress(canvas,Qt::LeftButton,Qt::NoModifier,from);
    QTest::mouseMove(canvas,to);
    QTest::mouseRelease(canvas,Qt::LeftButton,Qt::NoModifier,to);
    require(inspectorPosition(studio)==QPointF(304,176) && save->isEnabled(),"Dragging a Sprite must use the shared grid rules");
    require(cn::readJson(scene)==original,"Moving a Sprite must stay in the document until Save");
    undo->trigger();
    require(inspectorPosition(studio)==QPointF(288,160) && !save->isEnabled(),"Undo must restore the original location");
    redo->trigger();
    require(inspectorPosition(studio)==QPointF(304,176) && save->isEnabled(),"Redo must restore the snapped location");
    save->trigger();
    auto expected=original;
    auto* sprite=cn::findNode(expected.at("objects"),"test-sprite");
    (*sprite)["x"]=304;
    (*sprite)["y"]=176;
    require(cn::readJson(scene)==expected,"Save must change only the two coordinates of the moved object");

    auto* name=studio.findChild<QLineEdit*>("inspector..name");
    require(name,"Object name should be editable inline");
    name->setFocus();
    name->selectAll();
    QTest::keyClicks(name,"Furniture");
    require(name->text()=="Furniture","The F shortcut must travel into an inspector text field");
    QTest::keyClick(name,Qt::Key_Return);
    require(save->isEnabled() && cn::readJson(scene)==expected,"Inspector edits must go into the current document");
    QTest::qWait(10);
    auto* committed=studio.findChild<QLineEdit*>("inspector..name");
    require(committed && committed->text()=="Furniture","The inspector should display the committed edit");
    committed->setFocus();
    QTest::keyClick(committed,Qt::Key_Z,Qt::ControlModifier);
    require(!save->isEnabled(),"Undo from the committed inspector field must revert the document edit");


    auto* disclosure=studio.findChild<QPushButton*>("inspectorSection.transform");
    auto* x=studio.findChild<QDoubleSpinBox*>("inspector.transform.x");
    auto* y=studio.findChild<QDoubleSpinBox*>("inspector.transform.y");
    require(disclosure && disclosure->isChecked() && x && y &&
            x->mapToGlobal(QPoint()).y()==y->mapToGlobal(QPoint()).y(),
            "Transform must start expanded with both axes in the same row");
    const auto* coordinate=x->findChild<QLineEdit*>();
    require(coordinate && coordinate->width()>20 && coordinate->text()=="304",
            "The themed number control must expose a legible editable value");
    disclosure->click();
    require(!x->isVisible() && !y->isVisible() && !save->isEnabled(),
            "Collapsing a component should hide its fields without editing the scene");

    auto* assetPick=studio.findChild<QPushButton*>("inspectorAssetPick");
    require(assetPick,"The Sprite component must have an asset picker");
    bool openedQtPicker=false;
    QTimer::singleShot(0,assetPick,[&]{
        if (auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            openedQtPicker=dialog->testOption(QFileDialog::DontUseNativeDialog);
            dialog->reject();
        }
    });
    assetPick->click();
    require(openedQtPicker && !save->isEnabled(),"Cancelling the Qt asset picker must leave the Sprite unchanged");

    auto* add=studio.findChild<QPushButton*>("inspectorAddComponent");
    require(add,"An Object must offer Add Component");
    selectInspectorMenuAction(*add,"Light Source");
    auto* light=studio.findChild<QPushButton*>("inspectorSection.lightSource");
    auto* enabled=studio.findChild<QCheckBox*>("inspector.lightSource.enabled");
    x=studio.findChild<QDoubleSpinBox*>("inspector.transform.x");
    require(light && enabled && enabled->isChecked() && x && !x->isVisible(),
            "Adding a component must keep the previous collapse state and expose its enabled control");
    auto* safe=studio.findChild<QCheckBox*>("inspector.lightSource.combatSafe");
    require(safe && !safe->isChecked(),"A new light must remain decorative until marked safe");
    safe->click();
    QTest::qWait(10);
    auto* safeWidth=studio.findChild<QDoubleSpinBox*>("inspector.lightSource.safeWidth");
    require(safeWidth && safeWidth->isVisible() && safeWidth->value()==112,
            "The safe light must expose its own dimensions");
    undo->trigger();
    QTest::qWait(10);
    require(!studio.findChild<QDoubleSpinBox*>("inspector.lightSource.safeWidth"),
            "Undoing a safe light must hide the zone dimensions again");
    auto* swatch=studio.findChild<QPushButton*>("inspectorColor");
    require(swatch,"Light Source must expose a color swatch");
    bool pickedColor=false;
    QTimer::singleShot(0,swatch,[&]{
        if (auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget())) {
            pickedColor=dialog->testOption(QColorDialog::DontUseNativeDialog);
            dialog->setCurrentColor(QColor("#407CA8"));
            dialog->accept();
        }
    });
    swatch->click();
    QTest::qWait(10);
    auto* color=studio.findChild<QLineEdit*>("inspector.lightSource.color");
    require(pickedColor && color && color->text()=="#407ca8",
            "The Qt color picker must commit the selected color in scene format");
    undo->trigger();
    QTest::qWait(10);
    light=studio.findChild<QPushButton*>("inspectorSection.lightSource");
    enabled=studio.findChild<QCheckBox*>("inspector.lightSource.enabled");
    require(light && enabled,"Undoing the color edit must preserve the component");
    light->click();
    require(enabled->isVisible(),"The enabled control must remain available when the component is collapsed");
    enabled->click();
    QTest::qWait(10);
    enabled=studio.findChild<QCheckBox*>("inspector.lightSource.enabled");
    require(enabled && !enabled->isChecked() && save->isEnabled(),"The header checkbox must edit Light Source");
    undo->trigger();
    QTest::qWait(10);
    enabled=studio.findChild<QCheckBox*>("inspector.lightSource.enabled");
    auto* more=studio.findChild<QPushButton*>("inspectorComponentMenu.lightSource");
    require(enabled && enabled->isChecked() && more,"Undo must restore the component checkbox");
    selectInspectorMenuAction(*more,QStringLiteral("Удалить компонент"));
    require(!studio.findChild<QPushButton*>("inspectorSection.lightSource") && !save->isEnabled(),
            "Removing a component through its header must restore the original scene data");
    add=studio.findChild<QPushButton*>("inspectorAddComponent");
    selectInspectorMenuAction(*add,"Attack");
    auto* mode=studio.findChild<QComboBox*>("inspector.attack.mode");
    require(mode && mode->count()==3,"Attack must offer a marked ground area");
    mode->activated(mode->findText(QStringLiteral("Отмеченная область")));
    QTest::qWait(10);
    auto* radius=studio.findChild<QDoubleSpinBox*>("inspector.attack.radius");
    require(radius && radius->value()==13. && !studio.findChild<QDoubleSpinBox*>("inspector.attack.projectileSpeed"),
            "Ground attack must expose its own radius");
    undo->trigger();
    undo->trigger();
    QTest::qWait(10);
    require(!save->isEnabled(),"Undo must restore the object before adding an Attack component");

    canvas->onSelect("camera");
    auto* width=studio.findChild<QDoubleSpinBox*>("inspector..width");
    require(width,"The camera width must be editable");
    width->setValue(504);
    width->editingFinished();
    require(save->isEnabled() && cn::readJson(scene)==expected,"The scene should have an unsaved camera edit");

    QTest::mouseClick(playButton,Qt::LeftButton);
    const auto playtest=project.root()/".cnovels/QtPlaytest";
    const auto stateFile=playtest/"player.json";
    const auto waitForState=[&](const auto& predicate,const char* message) {
        Json state;
        require(QTest::qWaitFor([&]{
            if (!fs::is_regular_file(stateFile)) return false;
            state=cn::readJson(stateFile);
            return predicate(state);
        },5000),message);
        return state;
    };
    const auto first=waitForState([](const Json& state){ return state.at("frame")>0; },"Player must open the selected scene");
    auto* game=studio.findChild<QWidget*>("studioGameView");
    require(game && game->isVisible(),"Play must switch to the embedded Game tab");
    require(QTest::qWaitFor([&]{return game->property("hasFrame").toBool();},3000),
            "The Player must render a frame into the Game tab");
    game->setFocus();
    QTest::keyPress(game,Qt::Key_S);
    waitForState([&](const Json& result){ return result.at("player")!=first.at("player"); },
                 "The Player must consume movement keys from the Game tab");
    QTest::keyRelease(game,Qt::Key_S);
    require(first.at("scene")=="interactions" && first.at("camera").at(0)==504 && cn::readJson(scene)==expected &&
            play->isChecked() && pause->isEnabled() && stop->isEnabled(),
            "Play must use the unsaved scene snapshot while leaving the source scene untouched");
    QTest::mouseClick(pauseButton,Qt::LeftButton);
    const auto frozen=waitForState([](const Json& state){ return state.at("paused").get<bool>(); },
                                   "The Player must acknowledge Pause");
    QTest::qWait(250);
    require(cn::readJson(stateFile)==frozen && pause->isChecked() && play->isChecked(),
            "Pause must freeze the play session while the Studio remains responsive");
    QTest::mouseClick(pauseButton,Qt::LeftButton);
    waitForState([&](const Json& state){ return !state.at("paused").get<bool>() &&
                                             state.at("frame")>frozen.at("frame") && state.at("player")==frozen.at("player"); },
                 "A second click on Pause must resume the same Player state");
    QTest::mouseClick(pauseButton,Qt::LeftButton);
    waitForState([](const Json& state){ return state.at("paused").get<bool>(); },"The Player must pause again");
    QTest::mouseClick(stopButton,Qt::LeftButton);
    require(QTest::qWaitFor([&]{ return !play->isChecked(); },3500) && !pause->isEnabled() &&
            !stop->isEnabled() && save->isEnabled() && cn::readJson(scene)==expected &&
            std::ranges::none_of(fs::directory_iterator(playtest),[](const auto& entry){ return entry.is_directory(); }),
            "Stop must close a paused Player, discard its session and preserve the editor draft");
    QTest::mouseClick(playButton,Qt::LeftButton);
    waitForState([](const Json& state){ return !state.at("paused").get<bool>(); },"Play must start a fresh session after Stop");
    QTest::mouseClick(playButton,Qt::LeftButton);
    require(QTest::qWaitFor([&]{ return !play->isChecked(); },3500),"Clicking Play again should exit play mode");
    undo->trigger();
    require(!save->isEnabled() && cn::readJson(scene)==expected,"Play mode must preserve the editor's undo history");
}

using cn::studio::DropZone;
using cn::studio::qt::MapCanvas;
using cn::studio::qt::StudioWindow;
using cn::studio::qt::Workspace;

QWidget* groupView(Workspace& workspace,int id) {
    for (auto* group : workspace.findChildren<QWidget*>("workspaceGroup"))
        if (group->property("groupId").toInt()==id) return group;
    throw std::runtime_error("Workspace group was not rendered");
}

void drop(Workspace& workspace,std::string_view tab,int target,DropZone zone) {
    auto* group=groupView(workspace,target);
    const auto* bar=group->findChild<QTabBar*>();
    auto point=group->rect().center();
    if (zone==DropZone::Tabs) point={5,bar->height()/2};
    if (zone==DropZone::Right) point.setX(group->width()-5);
    if (zone==DropZone::Bottom) point.setY(group->height()-5);
    if (zone==DropZone::Top) point.setY(bar->height()+4);
    if (zone==DropZone::Left) point.setX(4);
    auto* source=groupView(workspace,workspace.layout().groupWith(tab))->findChild<QTabBar*>();
    int tabIndex=0;
    while (tabIndex<source->count() && source->tabData(tabIndex).toString().toStdString()!=tab) ++tabIndex;
    require(tabIndex<source->count(),"The source tab must be present");
    const auto start=source->tabRect(tabIndex).center();
    const auto endGlobal=group->mapToGlobal(point);
    const auto end=source->mapFromGlobal(endGlobal);
    QTest::mousePress(source,Qt::LeftButton,Qt::NoModifier,start);
    QMouseEvent move(QEvent::MouseMove,QPointF(end),QPointF(endGlobal),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(source,&move);
    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(end),QPointF(endGlobal),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(source,&release);
    QTest::qWait(10);
}

void menuClose(Workspace& workspace,const std::string& tab,bool all) {
    auto* bar=groupView(workspace,workspace.layout().groupWith(tab))->findChild<QTabBar*>();
    int index=0;
    while (index<bar->count() && bar->tabData(index).toString().toStdString()!=tab) ++index;
    require(index<bar->count(),"Tab should be present in the context menu target");
    const auto center=bar->tabRect(index).center();
    QContextMenuEvent open(QContextMenuEvent::Mouse,center,bar->mapToGlobal(center));
    QApplication::sendEvent(bar,&open);
    auto* menu=bar->findChild<QMenu*>();
    require(menu && menu->actions().size()==2,"Each tab should have both close commands");
    auto* command=menu->actions().at(all?1:0);
    menu->close();
    command->trigger();
    QTest::qWait(10);
}

void openPanelFromGroup(Workspace& workspace,int group,const QString& id) {
    auto* bar=groupView(workspace,group)->findChild<QTabBar*>();
    const QPoint point(bar->width()-2,bar->height()/2);
    require(bar->rect().contains(point) && bar->tabAt(point)<0,
            "The tab bar must leave a clickable blank area beside its tabs");
    QContextMenuEvent open(QContextMenuEvent::Mouse,point,bar->mapToGlobal(point));
    QApplication::sendEvent(bar,&open);
    auto* menu=bar->findChild<QMenu*>();
    require(menu && menu->actions().size()==1 && menu->actions().front()->menu(),
            "Blank tab bar space should offer an Open Window submenu");
    const auto actions=menu->actions().front()->menu()->actions();
    std::set<QString> panels;
    QAction* requested=nullptr;
    for (auto* action : actions) {
        const auto panel=action->data().toString();
        panels.insert(panel);
        if (panel==id) requested=action;
    }
    require(panels==std::set<QString>{"assets","hierarchy","inspector","console","tiles","asset-store","game","rooms"} &&
            actions.size()==8 && requested,"Open Window must offer every registered tool panel once");
    menu->close();
    requested->trigger();
    QTest::qWait(10);
}

QMenu* assetMenu(QTreeView& browser,const fs::path& file) {
    const auto* model=qobject_cast<QFileSystemModel*>(browser.model());
    require(model,"The Assets view must use the project file model");
    const auto path=QString::fromStdU16String(file.u16string());
    QElapsedTimer timer;
    timer.start();
    auto index=model->index(path);
    while (!browser.visualRect(index).isValid() && timer.elapsed()<3000) {
        QTest::qWait(20);
        index=model->index(path);
    }
    require(index.isValid() && browser.visualRect(index).isValid(),"The asset menu target must be visible");
    browser.scrollTo(index);
    const auto point=browser.visualRect(index).center();
    QContextMenuEvent open(QContextMenuEvent::Mouse,point,browser.viewport()->mapToGlobal(point));
    QApplication::sendEvent(browser.viewport(),&open);
    auto* menu=browser.findChild<QMenu*>("projectAssetMenu");
    require(menu && browser.currentIndex()==index,"Right-click must act on the clicked asset");
    return menu;
}

MapCanvas* sceneCanvas(StudioWindow& studio,std::string_view id) {
    for (auto* child : studio.findChildren<QWidget*>("mapCanvas"))
        if (child->property("sceneId").toString().toStdString()==id) return static_cast<MapCanvas*>(child);
    throw std::runtime_error("Scene canvas is missing");
}

void workspaceWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Qt Workspace Test",starter);
    const std::string first="scene:interactions",second="scene:mansion";
    const auto moveId="workspace-sprite";
    for (const auto* id : {"interactions","mansion"}) {
        const auto path=project.scenePath(id);
        auto scene=cn::readJson(path);
        auto* map=cn::findNode(scene.at("objects"),"map");
        require(map,"Both test scenes must use maps");
        map->at("children").push_back({{"id",moveId},{"name","Workspace Sprite"},{"type","Object"},
                                      {"sprite",Json::object()},{"collider",true},{"snapToGrid",true},{"x",288},{"y",160}});
        cn::writeJson(path,scene);
    }
    const auto firstScene=project.scenePath("interactions");
    const auto secondScene=project.scenePath("mansion");
    Json savedLayout;
    {
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        auto& workspace=*static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
        const auto groupFor=[&](const std::string& id) {
            for (auto* panel : workspace.findChildren<QWidget*>("workspaceGroup"))
                if (panel->property("groupId").toInt()==workspace.layout().groupWith(id)) return panel;
            throw std::runtime_error("Missing default workspace group");
        };
        QTest::qWait(25);
        auto* hierarchy=groupFor("hierarchy");
        auto* assets=groupFor("assets");
        auto* scene=groupFor(first);
        auto* console=groupFor("console");
        auto* inspector=groupFor("inspector");
        const auto left=hierarchy->mapTo(&workspace,QPoint(0,0));
        const auto middle=scene->mapTo(&workspace,QPoint(0,0));
        const auto right=inspector->mapTo(&workspace,QPoint(0,0));
        const auto total=hierarchy->width()+scene->width()+inspector->width();
        require(workspace.layout().groupWith("game")==workspace.layout().groupWith(first) &&
                assets->mapTo(&workspace,QPoint(0,0)).x()==left.x() && assets->mapTo(&workspace,QPoint(0,0)).y()>left.y() &&
                console->mapTo(&workspace,QPoint(0,0)).x()==middle.x() && console->mapTo(&workspace,QPoint(0,0)).y()>middle.y() &&
                right.y()==left.y() && inspector->height()>=hierarchy->height()+assets->height() &&
                std::abs(hierarchy->width()*4-total)<36 && std::abs(scene->width()*2-total)<24 &&
                std::abs(inspector->width()*4-total)<36,
                "The default workspace must display left and centre stacks, Game beside the scene, and a full-height Inspector at 25/50/25");
        auto* chooser=studio.findChild<QMenu*>("scenePicker");
        require(chooser,"The Scene menu must be available outside the toolbar");
        QAction* mansion=nullptr;
        for (auto* action : chooser->actions())
            if (action->data().toString()=="mansion") mansion=action;
        require(mansion,"The Scene menu must list every scene");
        mansion->trigger();
        QTest::qWait(25);
        require(workspace.layout().groupWith(first)==workspace.layout().groupWith(second),
                "Opening the second scene should keep both scene tabs");
        auto* firstCanvas=sceneCanvas(studio,"interactions");
        auto* secondCanvas=sceneCanvas(studio,"mansion");
        firstCanvas->onMove(moveId,304,176);
        secondCanvas->onMove(moveId,320,192);
        require(cn::findNode(cn::readJson(firstScene).at("objects"),moveId)->at("x")==288 &&
                cn::findNode(cn::readJson(secondScene).at("objects"),moveId)->at("x")==288,
                "Both edits must still be unsaved");

        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Right);
        require(workspace.layout().groupWith(first)!=workspace.layout().groupWith(second) &&
                firstCanvas->isVisible() && secondCanvas->isVisible(),
                "The edge of a map must split the group and show both scenes");
        drop(workspace,"inspector",workspace.layout().groupWith("assets"),DropZone::Tabs);
        require(workspace.layout().groupWith("assets")==workspace.layout().groupWith("inspector"),
                "A panel must join tabs from another group");
        menuClose(workspace,"inspector",false);
        require(!workspace.layout().groupWith("inspector") && workspace.layout().groupWith("assets"),
                "Closing one panel must leave its neighbours open");
        menuClose(workspace,"assets",true);
        require(!workspace.layout().groupWith("assets") && workspace.layout().groupWith("console") &&
                workspace.layout().groupWith(first) && workspace.layout().groupWith(second),
                "Closing a group must affect only that group");

        const auto leftGroup=workspace.layout().groupWith(first);
        const auto rightGroup=workspace.layout().groupWith(second);
        openPanelFromGroup(workspace,leftGroup,"console");
        require(workspace.layout().groupWith("console")==leftGroup &&
                workspace.layout().group(leftGroup)->selected=="console",
                "An existing tool should move into and activate in the clicked group");
        openPanelFromGroup(workspace,rightGroup,"hierarchy");
        require(workspace.layout().groupWith("hierarchy")==rightGroup &&
                workspace.layout().group(rightGroup)->tabs.size()==2,
                "An existing tool must move into the clicked group without duplicating");
        workspace.activate(second);
        openPanelFromGroup(workspace,rightGroup,"hierarchy");
        require(workspace.layout().group(rightGroup)->selected=="hierarchy" &&
                workspace.layout().group(rightGroup)->tabs.size()==2,
                "A tool already in the group should activate without duplication");

        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Center);
        require(workspace.layout().groupWith(first)==workspace.layout().groupWith(second),"Centre drop must join groups");
        int prompt=0;
        QTimer responder;
        responder.setInterval(10);
        QObject::connect(&responder,&QTimer::timeout,&studio,[&]{
            if (auto* confirm=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                auto* button=confirm->button(prompt++==0?QMessageBox::Save:QMessageBox::Cancel);
                if (button) button->click();
            }
        });
        responder.start();
        menuClose(workspace,first,true);
        responder.stop();
        require(prompt==2 && workspace.layout().groupWith(first)==workspace.layout().groupWith(second) &&
                cn::findNode(cn::readJson(firstScene).at("objects"),moveId)->at("x")==288 &&
                cn::findNode(cn::readJson(secondScene).at("objects"),moveId)->at("x")==288,
                "Cancelling a group close must preserve both tabs and defer all writes");

        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Top);
        require(workspace.layout().groupWith(first)!=workspace.layout().groupWith(second),"The top edge must split vertically");
        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Left);
        require(workspace.layout().groupWith(first)!=workspace.layout().groupWith(second),"The left edge must split horizontally");
        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Bottom);
        require(workspace.layout().groupWith(first)!=workspace.layout().groupWith(second),
                "The bottom edge must split vertically");
        auto* save=studio.findChild<QAction*>("saveScene");
        auto* redo=studio.findChild<QAction*>("redoScene");
        auto* undo=studio.findChild<QAction*>("undoScene");
        workspace.activate(first);
        firstCanvas->onSelect(moveId);
        require(inspectorPosition(studio)==QPointF(304,176),"First scene must retain its changes after regrouping");
        undo->trigger();
        require(inspectorPosition(studio)==QPointF(288,160),"First scene must retain an independent undo history");
        redo->trigger();
        save->trigger();
        secondCanvas->onSelect(moveId);
        require(inspectorPosition(studio)==QPointF(320,192),"Second scene must retain its independent edit");
        save->trigger();
        require(studio.close(),"Closing the studio after saving both scenes must succeed");
        savedLayout=cn::readJson(project.root()/".cnovels/qt-workspace.json");
    }
    require(cn::findNode(cn::readJson(firstScene).at("objects"),moveId)->at("x")==304 &&
            cn::findNode(cn::readJson(secondScene).at("objects"),moveId)->at("x")==320,
            "Both scenes must be saved independently");
    StudioWindow restarted;
    restarted.openProject(project.manifest);
    restarted.show();
    QTest::qWait(20);
    const auto& layout=static_cast<Workspace*>(restarted.findChild<QWidget*>("studioWorkspace"))->layout();
    require(layout.save().at("root")==savedLayout.at("root") &&
            sceneCanvas(restarted,"interactions")->isVisible() && sceneCanvas(restarted,"mansion")->isVisible(),
            "Restart must restore both groups, orientation, proportions, selection and panel arrangement");
    auto* chooser=restarted.findChild<QMenu*>("scenePicker");
    require(chooser,"The Scene menu must survive a restart");
    QAction* active=nullptr;
    for (auto* action : chooser->actions()) if (action->isChecked()) active=action;
    require(active && active->data().toString()=="mansion","Restart must restore the active scene");
}
QTreeWidgetItem* hierarchyItem(QTreeWidget& tree,const std::string& id) {
    for (QTreeWidgetItemIterator it(&tree);*it;++it)
        if ((*it)->data(0,Qt::UserRole).toString().toStdString()==id) return *it;
    return nullptr;
}

void hierarchyAction(QTreeWidget& tree,const std::string& target,const char* command) {
    auto* item=hierarchyItem(tree,target);
    require(item,"The context menu target must be present in its hierarchy");
    tree.scrollToItem(item);
    const auto point=tree.visualItemRect(item).center();
    QContextMenuEvent open(QContextMenuEvent::Mouse,point,tree.viewport()->mapToGlobal(point));
    QApplication::sendEvent(tree.viewport(),&open);
    auto* menu=tree.findChild<QMenu*>("hierarchyObjectMenu");
    require(menu,"A right click must open the hierarchy context menu");
    auto* action=menu->findChild<QAction*>(command);
    require(action && action->isEnabled(),"The selected hierarchy command must be available");
    if (QByteArray(command)=="renameHierarchyItem") {
        menu->setActiveAction(action);
        QTest::keyClick(menu,Qt::Key_Return);
    } else {
        menu->close();
        action->trigger();
    }
    QTest::qWait(10);
}

void hierarchyWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Hierarchy Editing",starter);
    const auto sceneFile=project.scenePath("interactions");
    auto scene=cn::readJson(sceneFile);
    auto* map=cn::findNode(scene.at("objects"),"map");
    map->at("children").push_back({
        {"id","source-group"},{"type","Group"},{"name","Source"},
        {"children",Json::array({
            {{"id","lamp-node"},{"type","Object"},{"x",260},{"y",160},
             {"lightSource",{{"radius",48},{"offsetX",16},{"offsetY",-5}}}},
            {{"id","switch-node"},{"type","Object"},{"name","Switch in the hall"},{"x",244},{"y",160},
             {"on_interaction",Json::array({{{"type","toggle_light"},{"target","lamp-node"}}})}}
        })}
    });
    map->at("children").push_back({{"id","destination-group"},{"type","Group"},{"name","Destination"}});
    auto second=*map;
    second["id"]="map-2";
    second["children"]=Json::array({{{"id","other-map-prop"},{"type","Object"},{"x",0},{"y",0}}});
    scene.at("objects").push_back(second);
    scene.at("objects").push_back({{"id","hud-copy"},{"name","HUD"},{"type","Interface"},{"asset","Assets/UI/hud.ui"}});
    cn::writeJson(sceneFile,scene);
    cn::Document model(sceneFile);
    cn::studio::createEditorFolder(model,"living-room","map","Living Room",{"lamp-node","switch-node"});
    require(model.data.at("objects")==scene.at("objects") && model.undo() && model.data==scene && model.redo(),
            "Grouping must only edit the authoring tree and Undo must restore all selected members");
    cn::studio::moveSceneHierarchy(model,{"switch-node"},"lamp-node",cn::studio::HierarchyDrop::Before);
    require(model.data.at("editorFolders").at("living-room").at("members").front()=="switch-node" &&
            model.data.at("objects")==scene.at("objects"),
            "Reordering members in a folder must preserve their game order");
    const auto grouped=model.data;
    const auto reject=[&](const auto& operation) {
        try { operation(); }
        catch (const std::exception&) { return model.data==grouped; }
        return false;
    };
    require(reject([&]{ cn::studio::moveSceneHierarchy(model,{"lamp-node"},"map-2",cn::studio::HierarchyDrop::Inside); }) &&
            reject([&]{ cn::studio::moveSceneHierarchy(model,{"source-group"},"lamp-node",cn::studio::HierarchyDrop::Inside); }) &&
            reject([&]{ cn::studio::pasteSceneObjects(project,model,"hud-copy",cn::studio::copySceneObjects(model,{"lamp-node"})); }),
            "The hierarchy must reject cross-root moves, cycles and pasting world objects into Canvas without changes");
    cn::studio::deleteEditorFolder(model,"living-room");
    require(model.data==scene,"Ungrouping must reveal the game objects in their original positions");
    const auto sourceAsset=project.root()/"Assets/Prefabs/test-light.prefab";
    const auto sourcePath=sourceAsset.lexically_relative(project.root()).generic_string();
    auto sample=cn::studio::prefabFromObject(*cn::findNode(scene.at("objects"),"lamp-node"));
    cn::writeJson(sourceAsset,sample);
    model.change([&](Json& data) {
        auto& lamp=*cn::findNode(data.at("objects"),"lamp-node");
        lamp["prefab"]={{"asset",sourcePath},{"baseline",sample.at("object")}};
        lamp["lightSource"]["offsetY"]=4;
    });
    sample["object"]["lightSource"]["radius"]=72;
    sample["object"]["lightSource"]["offsetY"]=12;
    cn::writeJson(sourceAsset,sample);
    cn::studio::refreshObjectPrefab(project,model,"lamp-node");
    const auto& instance=cn::findNode(model.data.at("objects"),"lamp-node")->at("lightSource");
    require(instance.at("radius")==72 && instance.at("offsetY")==4 && model.undo() &&
            cn::findNode(model.data.at("objects"),"lamp-node")->at("lightSource").at("radius")==48,
            "Refreshing a prefab must update inherited properties, preserve local edits and allow Undo");


    StudioWindow studio;
    studio.openProject(project.manifest,"interactions");
    studio.show();
    QTest::qWait(25);
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* ui=tree;
    auto& workspace=*static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
    require(tree && workspace.layout().groupWith("hierarchy") && !workspace.layout().groupWith("ui-hierarchy"),
            "The scene must have one hierarchy");
    require(hierarchyItem(*tree,"source-group")->parent()==hierarchyItem(*tree,"map") &&
            hierarchyItem(*tree,"radio-response"),
            "Map objects and narrative UI must appear under their scene roots");

    auto* save=studio.findChild<QAction*>("saveScene");
    auto* undo=studio.findChild<QAction*>("undoScene");
    const auto saved=[&]{ save->trigger(); return cn::readJson(sceneFile); };
    const auto selectForRename=[&](const std::string& id){
        auto* row=hierarchyItem(*tree,id);
        require(row,"Expected a row to rename");
        tree->setCurrentItem(row);
        tree->scrollToItem(row);
        tree->setFocus();
        return row;
    };
    workspace.activate("hierarchy");
    selectForRename("source-group");
    QTest::keyClick(tree,Qt::Key_F2);
    finishHierarchyRename(*tree,QString::fromUtf8("Гостиная"));
    require(QTest::qWaitFor([&]{ return hierarchyItem(*tree,"source-group")->text(0)==QString::fromUtf8("Гостиная"); },1000),
            "F2 must rename the selected group");
    selectForRename("switch-node");
    QTest::keyClick(tree,Qt::Key_Return);
    finishHierarchyRename(*tree,"Cancelled",Qt::Key_Escape);
    require(hierarchyItem(*tree,"switch-node")->text(0)=="Switch in the hall",
            "Escape must leave the object name intact");
    QTest::keyClick(tree,Qt::Key_Enter);
    finishHierarchyRename(*tree,"   ");
    require(hierarchyItem(*tree,"switch-node")->text(0)=="Switch in the hall",
            "Whitespace-only input must leave the object name intact");
    auto* row=selectForRename("switch-node");
    const auto point=tree->visualItemRect(row).center();
    QTest::mouseClick(tree->viewport(),Qt::LeftButton,Qt::NoModifier,point);
    QTest::mouseDClick(tree->viewport(),Qt::LeftButton,Qt::NoModifier,point);
    finishHierarchyRename(*tree,"Hall switch");
    require(QTest::qWaitFor([&]{ return hierarchyItem(*tree,"switch-node")->text(0)=="Hall switch"; },1000),
            "Double click on the name must activate the inline editor");
    hierarchyAction(*tree,"map","renameHierarchyItem");
    finishHierarchyRename(*tree,"Main map");
    require(QTest::qWaitFor([&]{ return hierarchyItem(*tree,"map")->text(0).endsWith("Main map"); },1000),
            "The context command must rename the clicked map, even with another row selected");
    const auto renamed=saved();
    const auto* switchNode=cn::findNode(renamed.at("objects"),"switch-node");
    const auto* baseSwitch=cn::findNode(scene.at("objects"),"switch-node");
    require(switchNode && switchNode->value("editorName","")=="Hall switch" &&
            switchNode->value("name","")==baseSwitch->value("name","") &&
            switchNode->at("on_interaction")==baseSwitch->at("on_interaction"),
            "A hierarchy name must preserve references and the original gameplay label");
    for (int i=0;i<3;++i) undo->trigger();
    require(saved()==scene,"Undo must restore the original scene after all three hierarchy renames");

    auto* canvas=sceneCanvas(studio,"interactions");
    require(canvas && containsColor(*canvas,QColor(255,209,139)),"Unselected light sources must be visible on the canvas");
    QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,canvas->mapToCanvas({276,155}).toPoint());
    require(hierarchyItem(*tree,"lamp-node")->isSelected(),"The light marker must select its owning Object at the component offset");
    QTest::keyClick(canvas,Qt::Key_Backspace);
    auto afterDelete=saved();
    require(!cn::findNode(afterDelete.at("objects"),"lamp-node") &&
            cn::findNode(afterDelete.at("objects"),"switch-node")->at("on_interaction").empty(),
            "Canvas Backspace must delete the selected light and clean up its links");
    undo->trigger();
    require(hierarchyItem(*tree,"lamp-node"),"Canvas deletion must participate in Undo");
    QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,canvas->mapToCanvas({248,166}).toPoint());
    require(hierarchyItem(*tree,"switch-node")->isSelected(),"A canvas click must select the ordinary object");
    QTest::keyClick(canvas,Qt::Key_Delete);
    require(!hierarchyItem(*tree,"switch-node"),"Canvas Delete must remove the selected object");
    undo->trigger();
    require(hierarchyItem(*tree,"switch-node"),"Undo must restore the ordinary object");
    hierarchyAction(*tree,"source-group","duplicateSceneObjects");
    auto result=saved();
    const auto& siblings=cn::findNode(result.at("objects"),"map")->at("children");
    const auto position=std::find_if(siblings.begin(),siblings.end(),[](const auto& node){ return node.at("id")=="source-group"; });
    require(position!=siblings.end() && std::next(position)->at("id")=="source-group-copy",
            "Duplicate must insert after its original under the same parent");
    const auto* copiedSwitch=cn::findNode(result.at("objects"),"switch-node-copy");
    require(copiedSwitch && copiedSwitch->at("on_interaction").front().at("target")=="lamp-node-copy",
            "Component links between duplicate nodes must target the duplicated objects");

    hierarchyAction(*tree,"source-group","copySceneObjects");
    tree->setCurrentItem(hierarchyItem(*tree,"source-group"));
    hierarchyAction(*tree,"destination-group","pasteSceneObjects");
    result=saved();
    require(cn::findNode(result.at("objects"),"destination-group")->at("children").front().at("id")=="source-group-copy-2",
            "Paste must insert into the right-clicked object, regardless of the previous selection");

    auto* paste=hierarchyItem(*tree,"source-group-copy-2");
    require(paste,"Pasted objects must be immediately visible to the hierarchy");
    tree->setCurrentItem(paste);
    tree->setFocus();
    require(paste->isSelected(),"The pasted subtree must be selected for keyboard deletion");
    QTest::keyClick(tree,Qt::Key_Backspace);
    require(!hierarchyItem(*tree,"source-group-copy-2"),"Backspace must remove the selected object");
    undo->trigger();
    require(hierarchyItem(*tree,"source-group-copy-2"),"Undo must restore the pasted subtree");

    auto* lamp=hierarchyItem(*tree,"lamp-node-copy");
    require(lamp,"The cloned light should be visible");
    tree->setCurrentItem(lamp);
    tree->setFocus();
    QTest::keyClick(tree,Qt::Key_Delete);
    result=saved();
    require(!cn::findNode(result.at("objects"),"lamp-node-copy") &&
            cn::findNode(result.at("objects"),"switch-node-copy")->at("on_interaction").empty(),
            "Delete must remove the light and clean the actions that target it");
    undo->trigger();
    require(hierarchyItem(*tree,"lamp-node-copy"),"Undo must restore the deleted component owner");
    hierarchyAction(*tree,"source-group-copy","deleteSceneObjects");
    require(!hierarchyItem(*tree,"source-group-copy"),"The Delete menu command must remove its own target");
    undo->trigger();
    require(hierarchyItem(*tree,"source-group-copy"),"The menu delete must use the same undo history");
    saved();
    require(project.validate().empty(),"Editing the object tree must leave the scene valid");

    workspace.activate("hierarchy");
    ui->setCurrentItem(hierarchyItem(*ui,"radio-response"));
    auto* uiButton=studio.findChild<QPushButton*>("hierarchyAddUi");
    require(uiButton && uiButton->menu() && uiButton->menu()->actions().size()==5 &&
            uiButton->menu()->findChild<QAction*>("createRoomMap"),
            "The UI hierarchy must offer an explicit workflow for each interface role");
    const auto chooseLayout=[&](int role,const char* file) {
        bool selected=false;
        QTimer fallback;
        fallback.setSingleShot(true);
        QObject::connect(&fallback,&QTimer::timeout,&studio,[]{
            if (auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) dialog->reject();
        });
        fallback.start(2000);
        QTimer::singleShot(60,&studio,[&]{
            if (auto* picker=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                const auto asset=project.asset(file);
                picker->setDirectory(QString::fromStdU16String(asset.parent_path().u16string()));
                const auto name=QString::fromStdU16String(asset.filename().u16string());
                picker->selectFile(name);
                selected=true;
                QTimer::singleShot(60,picker,[picker,name]{
                    if (auto* input=picker->findChild<QLineEdit*>("fileNameEdit")) input->setText(name);
                    static_cast<QDialog*>(picker)->accept();
                });
            }
        });
        uiButton->menu()->actions().at(role)->trigger();
        fallback.stop();
        require(selected,"Choosing an interface role must open the RML picker");
    };
    chooseLayout(2,"Assets/UI/dialogue.rml");
    result=saved();
    const auto* radio=cn::findNode(result.at("objects"),"radio-response");
    require(radio && radio->at("layout")=="Assets/UI/dialogue.rml" && radio->at("mode")=="overlay",
            "Radio UI must assign layout and overlay mode to the selected novel");
    auto* radioRow=hierarchyItem(*ui,"radio-response");
    require(radioRow && radioRow->checkState(1)==Qt::Checked,"Scene UI must expose its live enabled state in the hierarchy");
    radioRow->setCheckState(1,Qt::Unchecked);
    QTest::qWait(30);
    require(cn::findNode(saved().at("objects"),"radio-response")->at("enabled")==false,
            "The UI hierarchy switch must disable the scene instance");
    undo->trigger();
    require(hierarchyItem(*ui,"radio-response")->checkState(1)==Qt::Checked,
            "Scene Undo must restore the enabled UI instance");
    chooseLayout(0,"Assets/UI/hud.ui");
    result=saved();
    require(std::ranges::any_of(result.at("objects"),[](const Json& node){
        return node.value("type","")=="Interface" && node.value("name","")=="Canvas" &&
               node.value("asset","")=="Assets/UI/hud.ui";
    }),"Adding a HUD must store an Interface in the active scene");

    workspace.activate("hierarchy");
    auto* maps=studio.findChild<QPushButton*>("hierarchyMaps");
    require(maps,"The RPG hierarchy must offer direct navigation to maps");
    maps->click();
    auto* mapMenu=maps->findChild<QMenu*>("hierarchyMapScenes");
    require(mapMenu && mapMenu->actions().size()==2,"Only scenes with maps belong in the RPG map menu");
    auto* mansion=mapMenu->actions().front();
    for (auto* action : mapMenu->actions()) if (action->data().toString()=="mansion") mansion=action;
    require(mansion->data().toString()=="mansion","A registered map must be available from the RPG hierarchy");
    mapMenu->close();
    mansion->trigger();
    require(workspace.layout().groupWith("scene:mansion"),"Selecting a map must open its scene tab");

}

void assetsAndDrafts(const fs::path& starter,const fs::path& font) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Qt Recovery Test",starter);
    const auto script=project.asset("Assets/Novels/prologue.novel");
    const auto original=cn::readText(script);
    const std::string menuAsset="Assets/Menu test.novel";
    cn::writeText(project.asset(menuAsset),original);
    const std::string uiAsset="Assets/Test.ui";
    const auto markup=cn::readText(project.asset("Assets/UI/hud.ui"));
    cn::writeText(project.asset(uiAsset),markup);
    cn::writeText(project.asset("Assets/game-ui.rcss"),cn::readText(project.asset("Assets/UI/game-ui.rcss")));
    fs::create_directories(project.asset("Assets/Fonts"));
    fs::copy_file(font,project.asset("Assets/Fonts/Montserrat-Regular.ttf"),
                  fs::copy_options::overwrite_existing);
    {
        const auto behavior=project.asset("Assets/Scripts/Test.lua");
        cn::writeText(behavior,"return {fixed_update=function(self, context, dt) return 'wait' end}");
        cn::studio::qt::AssetEditor lua(behavior,project);
        auto* check=lua.findChild<QPushButton*>("validateLuaBehavior");
        auto* status=lua.findChild<QLabel*>("luaBehaviorStatus");
        require(check && status,"Lua assets must offer validation");
        check->click();
        require(status->text().startsWith("Player"),"The behavior template must load into the Player VM");
        lua.findChild<QPlainTextEdit*>("assetSource")->setPlainText("return {");
        check->click();
        require(status->text().contains("Test.lua") && status->text().contains(":1:"),
                "Syntax diagnostics must report the source path and line for unsaved Lua text");
        cn::studio::qt::AssetEditor editor(script,project);
        auto* source=editor.findChild<QPlainTextEdit*>("assetSource");
        source->moveCursor(QTextCursor::End);
        source->insertPlainText("invalid");
        bool rejected=false;
        try { editor.save(); }
        catch (const std::exception&) { rejected=true; }
        require(rejected && cn::readText(script)==original,"A malformed novel must not overwrite the asset");
        source->undo();
        source->moveCursor(QTextCursor::End);
        source->insertPlainText("\n ");
        editor.save();
        require(!editor.dirty() && Json::parse(cn::readText(script))==Json::parse(original),
                "A valid novel must save without changing its parsed data");
    }

    const auto path=project.scenePath("interactions");
    const auto before=cn::readJson(path);
    const auto agent=project.root()/".cnovels/QtAgent";
    std::string added;
    {
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        auto* browser=studio.findChild<QTreeView*>("projectAssets");
        require(browser,"Studio must expose the project asset browser");
        auto* menu=assetMenu(*browser,project.asset(menuAsset));
        auto* open=menu->findChild<QAction*>("openProjectAsset");
        auto* reveal=menu->findChild<QAction*>("revealProjectAsset");
        auto* copy=menu->findChild<QAction*>("copyProjectAssetPath");
        require(open && reveal && copy && !menu->findChild<QAction*>("useAssetOnMap"),
                "A novel needs Open, Reveal and Copy Path without any map action");
#ifdef Q_OS_MACOS
        require(reveal->text().contains("Finder"),"The macOS asset menu must name Finder");
#endif
        copy->trigger();
        require(QApplication::clipboard()->text()==QString::fromStdString(menuAsset),
                "Copy Path must copy the selected asset's project-relative path");
        menu->close();
        open->trigger();
        const auto& layout=static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"))->layout();
        require(layout.groupWith("asset:"+menuAsset),"Open must dispatch the novel to Studio's asset editor");
        QTest::qWait(10);
        menu=assetMenu(*browser,project.asset(uiAsset));
        open=menu->findChild<QAction*>("openProjectAsset");
        menu->close();
        require(open,"A UI document must offer Open");
        open->trigger();
        require(layout.groupWith("asset:"+uiAsset),"Open must dispatch the .ui document to Studio's asset editor");
        const auto editors=studio.findChildren<QWidget*>("uiEditor");
        const auto active=std::ranges::find_if(editors,[](const auto* editor){ return editor->isVisible(); });
        require(active!=editors.end(),"An adaptive document must open the visual UI editor");
        auto* ui=*active;
        auto* preview=ui->findChild<QGraphicsView*>("uiPreview");
        auto* tree=ui->findChild<QTreeWidget*>("uiElementTree");
        auto* sizes=ui->findChild<QComboBox*>("uiViewportSize");
        auto* tabs=ui->findChild<QTabWidget*>("uiEditorTabs");
        auto* source=ui->findChild<QPlainTextEdit*>("assetSource");
        // Source is also a page of the UI editor and shares its undo history.
        require(preview && tree && sizes && tabs && source,"UI editing needs a tree, preview and source");
        QTest::qWait(245);
        auto* status=ui->findChild<QLabel*>("uiEditorStatus");
        require(!preview->scene()->items().empty() && preview->sceneRect().width()==960 && status->text().isEmpty(),
                "The visual editor must render the shared SDL preview at 960 x 540");
        sizes->setCurrentIndex(2);
        QTest::qWait(245);
        require(preview->sceneRect().size()==QSizeF(390,640),"The preview must rerender at a narrow viewport");

        QTreeWidgetItem* hud=nullptr;
        for (QTreeWidgetItemIterator it(tree);*it;++it) if ((*it)->text(0)=="div #hud-bar") hud=*it;
        require(hud,"The UI tree must include the authored HUD container");
        tree->setCurrentItem(hud);
        QTest::qWait(10);
        hud->setCheckState(1,Qt::Unchecked);
        QTest::qWait(230);
        require(source->toPlainText().contains("data-cn-enabled=\"false\""),
                "A checkbox must save document visibility in the XML");
        studio.findChild<QAction*>("undoScene")->trigger();
        QTest::qWait(230);
        require(source->toPlainText().toStdString()==markup,"Undo must restore the exact document before the visibility change");
        for (QTreeWidgetItemIterator it(tree);*it;++it) if ((*it)->text(0)=="div #hud-bar") hud=*it;
        tree->setCurrentItem(hud);
        const auto point=tree->visualItemRect(hud).center();
        QContextMenuEvent menuEvent(QContextMenuEvent::Mouse,point,tree->viewport()->mapToGlobal(point));
        QApplication::sendEvent(tree->viewport(),&menuEvent);
        auto* hide=tree->findChild<QAction*>("uiPreviewHide");
        require(hide,"The UI element menu must offer a temporary visibility command");
        auto* popup=qobject_cast<QMenu*>(hide->parent());
        hide->trigger();
        if (popup) popup->close();
        QTest::qWait(235);
        require(source->toPlainText().toStdString()==markup && !studio.findChild<QAction*>("saveScene")->isEnabled(),
                "Editor-only visibility must leave the XML and save state unchanged");
        auto* interactive=ui->findChild<QCheckBox*>("uiInteractivePreview");
        require(interactive,"The UI editor must expose an interaction preview mode");
        interactive->setChecked(true);
        QTest::qWait(235);
        require(preview->sceneRect().width()==390,"Interactive mode must retain the current responsive size");
        QTest::mouseClick(preview->viewport(),Qt::LeftButton,Qt::NoModifier,preview->mapFromScene({355,26}));
        require(status->text().contains("main_menu"),
                "Interactive preview must run the UI click handler with authored visibility restored");
        interactive->setChecked(false);
        QTest::qWait(235);
        auto* add=ui->findChild<QPushButton*>("uiAddElement");
        require(add && add->menu() && add->menu()->actions().size()>=6,"The UI editor must offer the element palette");
        add->menu()->actions().at(1)->trigger();
        QTest::qWait(240);
        require(source->toPlainText().contains("label1"),"A visual addition must update the XML");
        auto* text=ui->findChild<QLineEdit*>("ui.property.text");
        require(text,"The selected Label must expose editable text");
        text->setText("New text <with XML escaping>");
        QMetaObject::invokeMethod(text,"editingFinished");
        QTest::qWait(245);
        require(source->toPlainText().contains("New text &lt;with XML escaping>") ||
                source->toPlainText().contains("New text &lt;with XML escaping&gt;"),
                "Visual text edits must preserve XML escaping");
        studio.findChild<QAction*>("undoScene")->trigger();
        require(!source->toPlainText().contains("New text"),"Undo must reverse the visual property edit");
        studio.findChild<QAction*>("undoScene")->trigger();
        require(source->toPlainText().toStdString()==markup,"Undo must restore the exact original markup");

        tabs->setCurrentIndex(1);
        source->moveCursor(QTextCursor::End);
        source->insertPlainText("invalid");
        QTest::qWait(245);
        require(!status->text().isEmpty() && !preview->scene()->items().empty(),
                "Invalid XML must report its location and retain the last valid preview");
        source->undo();
        source->moveCursor(QTextCursor::End);
        source->insertPlainText("\n ");
        studio.findChild<QAction*>("saveScene")->trigger();
        require(cn::readText(project.asset(uiAsset))==markup+"\n ",
                "Saving the UI tab must write the edited XML");
        QTest::qWait(10);
        menu=assetMenu(*browser,project.asset("Assets/Novels"));
        open=menu->findChild<QAction*>("openProjectAsset");
        require(open && menu->findChild<QAction*>("revealProjectAsset"),"A folder must offer Open and Reveal");
        menu->close();
        open->trigger();
        const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
        require(model->fileName(browser->rootIndex())=="Novels","Open Folder must navigate the Assets panel");

        const auto request=agent/"Requests/add.json";
        const auto response=agent/"Responses/add.json";
        cn::writeJson(request,{{"action","add"},{"type","Group"},{"value","Draft Group"}});
        QElapsedTimer timer;
        timer.start();
        while (!fs::is_regular_file(response) && timer.elapsed()<3000) QTest::qWait(20);
        require(fs::is_regular_file(response),"The live Qt agent must answer document commands");
        const auto result=cn::readJson(response);
        require(result.value("ok",false),"The agent must create the group through Qt's document session");
        added=result.at("node");
        const auto draft=project.root()/".cnovels/QtRecovery/interactions.json";
        timer.restart();
        while (!fs::is_regular_file(draft) && timer.elapsed()<3000) QTest::qWait(20);
        require(fs::is_regular_file(draft) && cn::readJson(path)==before,
                "The draft must be created while the scene file is still unchanged");
    }
    {
        StudioWindow restarted;
        restarted.openProject(project.manifest,"interactions");
        restarted.show();
        auto* save=restarted.findChild<QAction*>("saveScene");
        require(save && save->isEnabled(),"An unsaved draft must be recovered as a dirty document");
        save->trigger();
        require(cn::readJson(path).at("editorFolders").at(added).at("name")=="Draft Group",
                "Saving the recovered draft must preserve its editor folder");
        require(!fs::exists(project.root()/".cnovels/QtRecovery/interactions.json"),"Save should remove the recovery copy");
        require(restarted.close(),"Recovered project should close cleanly");
    }
}

void assetStoreWorkflow(const fs::path& starter,const fs::path& packages) {
    using namespace cn::studio;
    QTemporaryDir directory;
    require(directory.isValid(),"Asset Store test directory must be available");
    const auto root=fs::path(directory.path().toStdU16String());
    const auto project=cn::Project::create(root,"Catalog Project",starter);
    const auto catalog=assetCatalog(packages,{});
    require(catalog.errors.empty() && catalog.packages.size()==4,"Studio should ship four readable resource packages");
    const auto before=cn::readText(project.manifest);

    qt::AssetStorePanel panel(packages,root/"Library");
    panel.setProject(&project);
    panel.show();
    auto* list=panel.findChild<QListWidget*>("assetStorePackages");
    auto* import=panel.findChild<QPushButton*>("assetStoreImport");
    require(list && import && list->count()==4,"Qt must list all four supplied packages");
    for (int row=0; row<list->count(); ++row) {
        list->setCurrentRow(row);
        require(import->isEnabled(),"A package that is absent should be importable");
        QTest::mouseClick(import,Qt::LeftButton);
        const auto& package=catalog.packages.at(row);
        require(!import->isEnabled() && packageState(project,package)==PackageState::Imported,
                "The Asset Store must record an imported package in the project");
        const auto destination=project.asset(package.projectFolder());
        require(fs::is_regular_file(destination/"LICENSE.txt"),"Every imported pack must carry its license");
        for (const auto& entry : fs::recursive_directory_iterator(destination)) {
            if (entry.path().extension()==".furniture") {
                const auto furniture=cn::readJson(entry.path());
                for (const auto& sprite : furniture.at("views"))
                    require(fs::is_regular_file(project.asset(sprite.at("image"))),
                            "Furniture views must resolve entirely inside the imported project");
            } else if (entry.path().extension()==".tsj") {
                const auto tileset=cn::readJson(entry.path());
                require(fs::is_regular_file(entry.path().parent_path()/tileset.at("image").get<std::string>()),
                        "An imported tileset must retain its atlas");
            }
        }
        const auto userFile=destination/"My-Notes.txt";
        cn::writeText(userFile,"author edits");
        require(!importAssetPackage(project,package) && cn::readText(userFile)=="author edits",
                "Reimporting a pack should keep the existing author files");
    }
    require(cn::readText(project.manifest)==before,"Import must not rewrite the game project manifest");

    {
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        auto* store=static_cast<qt::AssetStorePanel*>(studio.findChild<QWidget*>("assetStore"));
        auto* browser=studio.findChild<QTreeView*>("projectAssets");
        auto* all=studio.findChild<QPushButton*>("allProjectAssets");
        require(store && browser && all,"Studio must connect the Asset Store and project browser");
        store->revealInProject(catalog.packages.front().projectFolder());
        const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
        require(model && model->fileName(browser->rootIndex())==QString::fromStdString(catalog.packages.front().id) &&
                all->isVisible(),"Revealing a package must open its folder in the project browser");
        QTest::mouseClick(all,Qt::LeftButton);
        require(model->fileName(browser->rootIndex())=="Assets" && !all->isVisible(),
                "The author must be able to return to the project's complete Assets folder");
    }


    const std::string atlas="Assets/Asset-Store/Redmoon-Games/Locked-Tiles/Tilesets/Locations/Hoshi-Room/terrain.tsj";
    const std::string bed="Assets/Asset-Store/Redmoon-Games/Locked-Furniture/Furniture/mari-room-blue-bed.furniture";
    const auto blank=project.asset("Assets/Maps/asset-store-test.tmj");
    cn::writeJson(blank,{{"width",32},{"height",18},{"tilewidth",16},{"tileheight",16},
                        {"tilesets",Json::array({{{"firstgid",1},
                            {"source","../Asset-Store/Redmoon-Games/Locked-Tiles/Tilesets/Locations/Hoshi-Corridor/terrain.tsj"}}})},
                        {"layers",Json::array({
                            {{"name","floor"},{"type","tilelayer"},{"width",32},{"height",18},
                             {"data",std::vector<int>(32*18,1)}},
                            {{"name","overhead"},{"type","tilelayer"},{"width",32},{"height",18},
                             {"data",std::vector<int>(32*18,0)}}})}});
    const auto file=project.scenePath("interactions");
    auto data=cn::readJson(file);
    auto* map=cn::findNode(data.at("objects"),"map");
    (*map)["asset"]="Assets/Maps/asset-store-test.tmj";
    map->at("children")=Json::array();
    cn::writeJson(file,data);
    cn::Document doc(file);
    require(attachTileset(project,doc,atlas) && !attachTileset(project,doc,atlas),
            "An imported tileset should attach to a Tiled map once");
    const auto model=cn::loadMap2D(project,*cn::findMap2D(doc.data.at("objects")));
    require(model.atlases.size()==2 && model.atlases.front().definition==project.asset(atlas),"Player must resolve the attached atlas");
    paintTile(project,doc,"floor",1,1,model.atlases.front().first);
    placeFurnitureAsset(project,doc,bed,"test-bed");
    const auto loaded=cn::loadMap2D(project,*cn::findMap2D(doc.data.at("objects")));
    require(loaded.furniture.contains("test-bed") && loaded.back.front().cells[33]==model.atlases.front().first,
            "The shared Player loader should see both the placed bed and painted tile");
    require(doc.undo() && !cn::findNode(doc.data.at("objects"),"test-bed") && doc.redo(),
            "Editing with imported assets should preserve the normal scene history");
    auto copy=doc.data.at("objects");
    auto secondary=*cn::findMap2D(copy);
    secondary["id"]="map-second";
    secondary.erase("tileEdits");
    secondary["children"]=Json::array();
    const auto sourceMapBefore=cn::readJson(blank);
    doc.change([&](Json& scene){ scene.at("objects").push_back(secondary); });
    doc.selectObject("map-second");
    paintTile(project,doc,"floor",1,1,0);
    require(cn::loadMap2D(project,*cn::editingMap(doc)).back.front().cells[33]==0 &&
            cn::loadMap2D(project,*cn::findMap2D(doc.data.at("objects"),"map")).back.front().cells[33]==model.atlases.front().first &&
            cn::readJson(blank)==sourceMapBefore,
            "The same map asset must support an independent brush override in each root");
    require(doc.undo() && doc.undo(),"Both the brush and map creation must be undoable");
    doc.selectObject("scene");
    doc.save();

    {
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        QTest::qWait(25);
        auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
        auto* tileRow=hierarchyItem(*tree,"map");
        auto* bedRow=hierarchyItem(*tree,"test-bed");
        require(tileRow && tileRow->text(0)=="Map 2D" &&
                bedRow && bedRow->parent()==tileRow,
                "The map root must contain its placed objects");

        auto& workspace=*static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
        auto* layer=studio.findChild<QComboBox*>("tileLayerPicker");
        auto* brush=studio.findChild<QSpinBox*>("tileBrushGid");
        auto* canvas=sceneCanvas(studio,"interactions");
        auto* save=studio.findChild<QAction*>("saveScene");
        auto* undo=studio.findChild<QAction*>("undoScene");
        require(!workspace.layout().groupWith("tiles"),"The tile palette should start closed");

        QTest::mouseClick(tree->viewport(),Qt::LeftButton,Qt::NoModifier,tree->visualItemRect(tileRow).center());
        const auto* palette=workspace.layout().group(workspace.layout().groupWith("tiles"));
        require(palette && palette->selected=="tiles" && layer->isEnabled() && layer->currentData()=="floor",
                "Selecting Tile Map must open the palette with a usable layer");
        const auto paintGid=model.atlases.front().first;
        brush->setValue(paintGid);
        const auto tile=canvas->mapToCanvas({136,72}).toPoint();
        require(canvas->rect().contains(tile),"The fixture's target tile must be on the canvas");
        QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,tile);
        require(save->isEnabled() && canvas->world()->back.front().cells[136]==paintGid,
                "The brush must paint the selected layer");
        undo->trigger();
        require(!save->isEnabled() && canvas->world()->back.front().cells[136]==1,
                "Undo must restore the original tile and clean scene state");

        auto* openVisual=studio.findChild<QPushButton*>("openVisualMapEditor");
        auto* visualDock=studio.findChild<QDockWidget*>("visualMapEditor");
        auto* visualLayers=studio.findChild<QListView*>("visualMapLayers");
        auto* visualTool=studio.findChild<QComboBox*>("visualMapTool");
        auto* visual=static_cast<MapCanvas*>(studio.findChild<QWidget*>("visualMapCanvas"));
        require(openVisual&&visualDock&&visualLayers&&visualTool&&visual,"The manual map needs a visual editor");
        openVisual->click();
        QTest::qWait(40);
        require(visualDock->isFloating()&&visualLayers->isEnabled(),"Open the editing window with selectable layers");
        visualLayers->setCurrentIndex(visualLayers->model()->index(layer->findData("overhead"),0));
        require(layer->currentData()=="overhead","Choose a layer in the editing window");
        visualTool->setCurrentIndex(3);
        const auto start=visual->mapToCanvas({136,72}).toPoint();
        const auto end=visual->mapToCanvas({152,72}).toPoint();
        require(visual->rect().contains(start)&&visual->rect().contains(end),"Frame the manual map");
        QTest::mousePress(visual,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(visual,end);
        QTest::mouseRelease(visual,Qt::LeftButton,Qt::NoModifier,end);
        require(visual->world()->front.front().cells[136]==paintGid && canvas->world()->front.front().cells[137]==paintGid &&
                canvas->world()->back.front().cells[136]==1,"Paint a rectangle into just the selected layer on both canvases");
        undo->trigger();
        require(!save->isEnabled()&&visual->world()->front.front().cells[136]==0&&visual->world()->front.front().cells[137]==0,
                "Undo removes one whole manual gesture");
        visualDock->close();

        tree->setCurrentItem(hierarchyItem(*tree,"test-bed"));
        require(!layer->isEnabled(),"Selecting an object must disable tile painting");
        QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,tile);
        require(!save->isEnabled() && canvas->world()->back.front().cells[136]==1,
                "An open palette must not paint in object mode");
    }

    const auto& package=catalog.packages.front();
    const auto localRoot=root/"Library";
    const auto local=localRoot/package.publisher/package.id/"1.1.0";
    fs::create_directories(local.parent_path());
    fs::copy(package.directory,local,fs::copy_options::recursive);
    auto manifest=cn::readJson(local/"package.json");
    manifest["version"]="1.1.0";
    cn::writeJson(local/"package.json",manifest);
    const auto newer=assetCatalog(packages,localRoot);
    require(newer.errors.empty() && newer.packages.front().version=="1.1.0" && !newer.packages.front().bundled,
            "A newer locally stored package should appear without keeping a duplicate entry");
    require(packageState(project,newer.packages.front())==PackageState::Conflict,
            "A different version should not replace files in an imported package");
    const auto fresh=cn::Project::create(root,"Fresh Project",starter);
    cn::writeText(local/"Content/package.json","conflicting package file");
    bool rejected=false;
    try { importAssetPackage(fresh,newer.packages.front()); }
    catch (const std::exception&) { rejected=true; }
    require(rejected && !fs::exists(fresh.asset(package.projectFolder())),
            "An import that fails after copying content must not expose a partial package");
}

}

int main(int argc,char** argv) {
    if (argc!=4) return 1;
    QApplication app(argc,argv);
    cn::studio::qt::applyStudioTheme(app);
    if (!SDL_Init(0)) return 1;
    int result=0;
    try { sceneUiWorkflow(argv[1],argv[2]); responsiveComponentsWorkflow(argv[1],argv[2]); workflow(argv[1],argv[2]); workspaceWorkflow(argv[1]); hierarchyWorkflow(argv[1]); assetsAndDrafts(argv[1],argv[2]); assetStoreWorkflow(argv[1],argv[3]); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; result=1; }
    SDL_Quit();
    return result;
}
