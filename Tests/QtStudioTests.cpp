#include "Core/Construction.hpp"
#include "Core/ItemContainers.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/ProjectCreationPage.hpp"
#include "Studio/Qt/AssetStorePanel.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/AssetPackage.hpp"
#include "Core/ProjectPreparation.hpp"
#include "Studio/NovelChapter.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/StudioTheme.hpp"
#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/Workspace.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QImage>
#include <QFileDialog>
#include <QInputDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QContextMenuEvent>
#include <QAbstractButton>
#include <QComboBox>
#include <QMouseEvent>
#include <QMenu>
#include <QMessageBox>
#include <QTabBar>
#include <QTimer>
#include <QLocale>
#include <QSettings>
#include <QToolBar>
#include <QToolButton>
#include <QLabel>
#include <QStatusBar>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QTextLayout>
#include <QPainter>
#include <QRawFont>
#include <QScopeGuard>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QMimeData>
#include <QDir>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsPixmapItem>
#include <QHeaderView>
#include <QTabWidget>
#include <QTableWidget>
#include <QSpinBox>
#include <QLineEdit>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QFileSystemModel>
#include <QTreeView>
#include <QWheelEvent>
#include <QListWidget>
#include <QListView>
#include <QPushButton>
#include <QSplitter>
#include <QScrollArea>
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

fs::path activePlaySnapshot(const cn::Project& project) {
    fs::path result;
    for (const auto& entry:fs::directory_iterator(project.root()/".cnovels/QtPlaytest")) {
        if (!entry.is_directory()) continue;
        const auto candidate=entry.path()/"Project";
        if (!fs::is_regular_file(candidate/project.manifest.filename())) continue;
        require(result.empty(),"Play must use a single project snapshot");
        result=candidate;
    }
    require(!result.empty(),"Play must stage a project snapshot");
    return result;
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

QPoint hierarchyEye(QTreeWidget& tree,QTreeWidgetItem* item) {
    require(item,"The visibility control needs a hierarchy row");
    const auto column=tree.header()->logicalIndex(0);
    require(column!=0 && tree.headerItem()->text(column).contains("Видимость"),
            "The visibility control must occupy the first visual column");
    tree.scrollToItem(item);
    return {tree.columnViewportPosition(column)+tree.columnWidth(column)/2,tree.visualItemRect(item).center().y()};
}

void clickHierarchyEye(QTreeWidget& tree,QTreeWidgetItem* item) {
    const auto point=hierarchyEye(tree,item);
    QTest::mouseMove(tree.viewport(),point);
    QTest::mouseClick(tree.viewport(),Qt::LeftButton,Qt::NoModifier,point);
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
    auto* origin=studio.findChild<QPushButton*>("showSceneOrigin");
    require(origin && origin->isVisible(),"A UI-only scene must offer Show Origin");
    origin->click();
    require(!documents->isVisible() && studio.findChild<QWidget*>("mapCanvas")->isVisible(),
            "Show Origin must open the spatial view even when the scene contains only UI");
    tree->setCurrentItem(canvasRoot());
    require(documents->isVisible(),"Selecting Canvas must return to the UI layout");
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
    const auto active=[&]{ return inspector->currentWidget()->findChild<QCheckBox*>("inspector..enabled"); };
    require(tree->columnCount()==2 && active() && active()->isChecked(),
            "The hierarchy must leave gameplay activation in the inspector");
    clickHierarchyEye(*tree,canvasRoot());
    require(!documents->isVisible() && active() && active()->isChecked() && canvasRoot()->childCount()==1,
            "Hiding Canvas must hide its scene preview and preserve the gameplay flag and layout hierarchy");
    clickHierarchyEye(*tree,canvasRoot());
    require(documents->isVisible(),"Showing Canvas must restore its scene preview");
    active()->click();
    require(QTest::qWaitFor([&]{ return studio.findChild<QAction*>("saveScene")->isEnabled(); },1000) &&
            active() && !active()->isChecked() && canvasRoot()->childCount()==1,
            "Disabling the Canvas in gameplay must keep its elements available for layout editing");
    tree->setFocus();
    studio.findChild<QAction*>("undoScene")->trigger();
    require(active() && active()->isChecked() && cn::readText(project.asset(menu))==original,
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
    const auto buttons=studio.findChildren<QPushButton*>("hierarchyAdd");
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
    QImage atlas(28,28,QImage::Format_RGBA8888);
    atlas.fill(QColor(48,88,102));
    for (int i=0;i<24;++i) {
        atlas.setPixelColor(i,0,QColor(153,219,178));
        atlas.setPixelColor(0,i,QColor(214,176,112));
    }
    require(atlas.save(QString::fromStdU16String(project.asset("Assets/UI/component-atlas.png").u16string())),
            "The test atlas must be saved in the temporary project");
    const auto stylesheet=project.asset("Assets/UI/component-shared.rcss");
    const std::string originalStyle=".panel-shared { background-color: #203529; }\n";
    cn::writeText(stylesheet,originalStyle);
    const auto original=R"(<rml version="2" role="rpg"><head><link type="text/rcss" href="component-shared.rcss"/></head>
        <body style="width: 100%; height: 100%; font-family: cnovel;">
        <div id="panel" class="panel-shared" data-cn-image="Assets/UI/component-atlas.png" data-cn-region="0 0 24 24"
            style="display: block; width: 120px; height: 80px;"><p id="label">Hello</p></div>
        </body></rml>)";
    cn::writeText(asset,original);
    auto* source=new QPlainTextEdit;
    source->setPlainText(QString::fromUtf8(original));
    cn::studio::qt::UiEditor editor(asset,project,font,source);
    std::string updatedStyle;
    editor.editStyle=[&](const fs::path& path,const std::string& before,const std::string& after){
        if (fs::equivalent(path,stylesheet) && before==originalStyle) updatedStyle=after;
    };
    editor.show();
    editor.selectElement("1/0");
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
    auto* visualSlices=editor.findChild<QPushButton*>("ui.nineSlice.edit");
    require(visualSlices,"The 9-slice editor must be available from the Inspector");
    bool checkedSlices=false;
    QTimer::singleShot(0,&editor,[&]{
        auto* dialog=editor.findChild<QDialog*>("ui.nineSlice.dialog");
        auto* field=dialog?dialog->findChild<QSpinBox*>("ui.nineSlice.dialog.0"):nullptr;
        auto* accept=dialog?dialog->findChild<QDialogButtonBox*>():nullptr;
        auto* density=dialog?dialog->findChild<QComboBox*>():nullptr;
        if (!field || !accept || !density) {
            if (dialog) dialog->reject();
            return;
        }
        if (const auto output=qEnvironmentVariable("CNOVELS_UI_VERIFICATION"); !output.isEmpty())
            dialog->grab().save(output+"/nine-slice-1x.png");
        field->setValue(22);
        checkedSlices=!accept->button(QDialogButtonBox::Ok)->isEnabled();
        density->setCurrentIndex(1);
        field->setValue(8);
        checkedSlices=checkedSlices && accept->button(QDialogButtonBox::Ok)->isEnabled();
        if (const auto output=qEnvironmentVariable("CNOVELS_UI_VERIFICATION"); !output.isEmpty())
            dialog->grab().save(output+"/nine-slice-2x.png");
        accept->button(QDialogButtonBox::Ok)->click();
    });
    visualSlices->click();
    require(checkedSlices && source->toPlainText().contains("data-cn-slices=\"8 4 4 4\""),
            "Visual 9-slice must validate atlas edges at 2x and commit the corrected draft");
    bool reviewedPresets=false;
    QTimer::singleShot(0,&editor,[&]{
        if (auto* dialog=editor.findChild<QDialog*>("uiCanvasSizeReview")) {
            const auto labels=dialog->findChildren<QLabel*>();
            reviewedPresets=std::ranges::count_if(labels,[](const QLabel* label){ return label->property("presetFrame").toBool(); })==4;
            if (const auto output=qEnvironmentVariable("CNOVELS_UI_VERIFICATION"); !output.isEmpty())
                dialog->grab().save(output+"/studio-presets.png");
            dialog->reject();
        }
    });
    editor.findChild<QPushButton*>("uiCanvasReviewSizes")->click();
    require(reviewedPresets,"All responsive presets must be accessible from the layout editor");
    auto* sharedStyle=editor.findChild<QPushButton*>("uiEditSharedStyle");
    require(sharedStyle && sharedStyle->menu() && !sharedStyle->menu()->actions().isEmpty(),
            "The computed stylesheet property must expose its shared rule");
    QTimer::singleShot(0,&editor,[&]{
        if (auto* change=editor.findChild<QInputDialog*>()) {
            change->setTextValue("#355b71");
            change->accept();
        }
    });
    sharedStyle->menu()->actions().front()->trigger();
    require(updatedStyle==".panel-shared { background-color: #355b71; }\n" && cn::readText(stylesheet)==originalStyle,
            "Editing the computed property must stage a targeted shared stylesheet edit");
    attach(QString::fromUtf8("Размытие"));
    require(QTest::qWaitFor([&]{ return editor.findChild<QDoubleSpinBox*>("ui.componentField.data-cn-blur-radius"); },1000) &&
            source->toPlainText().contains("data-cn-blur-mode=\"backdrop\""),
            "The Blur inspector must initialize a real backdrop filter in the document");
    editor.selectElement("1/0/0");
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

void checkProjectCreation(cn::studio::qt::StudioWindow& studio,cn::studio::qt::ProjectLauncher* launcher,const fs::path& projectParent) {
    launcher->findChild<QPushButton*>("launcherCreateProject")->click();
    auto* creation=static_cast<cn::studio::qt::ProjectCreationPage*>(studio.findChild<QWidget*>("projectCreationPage"));
    auto* name=creation->findChild<QLineEdit*>("newProjectName");
    auto* location=creation->findChild<QLineEdit*>("newProjectLocation");
    auto* folder=creation->findChild<QLineEdit*>("newProjectFolder");
    auto* submit=creation->findChild<QPushButton*>("submitProjectCreation");
    require(creation->isVisible() && launcher->isVisible() && launcher->isCreating() &&
            launcher->findChild<QWidget*>("launcherSidebar")->isVisible() && submit->isEnabled() && !name->text().isEmpty() &&
            name->text()==folder->text() && fs::path(location->text().toStdU16String())==cn::defaultProjectsDirectory(),
            "The next screen must offer a project title, matching folder name and default parent directory");
    name->setText(QString::fromUtf8("Ёжик  в роще"));
    require(folder->text()=="Yozhik-v-roshche","The folder should follow the transliterated title and collapse whitespace");
    const auto parent=projectParent/"Selected Parent";
    fs::create_directories(parent/"Taken");
    const auto selected=QString::fromStdU16String(parent.u16string());
    QTimer::singleShot(0,&studio,[&]{
        auto* picker=creation->findChild<QFileDialog*>("projectLocationDialog");
        if (!picker) return;
        picker->setDirectory(selected);
        picker->selectFile(selected);
        QMetaObject::invokeMethod(picker,"accept",Qt::DirectConnection);
        if (picker->isVisible()) picker->reject();
    });
    creation->findChild<QPushButton*>("browseProjectLocation")->click();
    require(fs::path(location->text().toStdU16String())==parent&&name->text()=="Yozhik-v-roshche",
            "Leaving the title field should transliterate it and the ellipsis should update the parent directory");
    folder->selectAll();
    QTest::keyClicks(folder,"Taken");
    require(!submit->isEnabled()&&creation->findChild<QLabel*>("projectCreationError")->isVisible(),
            "An occupied path must be shown inline and disable Create");
    folder->selectAll();
    QTest::keyClicks(folder,"custom-folder");
    name->setText(QString::fromUtf8("Ночная история II"));
    require(folder->text()=="custom-folder" && submit->isEnabled() &&
            creation->findChild<QLabel*>("newProjectDestination")->text()==QDir::toNativeSeparators(QDir(selected).filePath("custom-folder/project.cnproj")),
            "A custom folder must survive title edits and appear in the preview path");
    bool submitted=false;
    auto* templateCard=creation->findChild<QPushButton*>("projectTemplateTurnBasedBattle");
    require(templateCard && templateCard->isVisible(),"The creation page must list the battle template");
    templateCard->click();
    auto originalSubmit=std::exchange(creation->onCreate,[&](const fs::path& root,const std::string& title,const fs::path& child,auto source){
        submitted=root==parent&&title=="Nochnaya-istoriya-II"&&child=="custom-folder"&&
                  source==cn::studio::qt::ProjectTemplate::Battle;
    });
    submit->click();
    creation->onCreate=std::move(originalSubmit);
    require(submitted,"Creation must submit the title and folder as separate values");
    creation->findChild<QPushButton*>("backFromProjectCreation")->click();
    require(launcher->isVisible()&&!creation->isVisible()&&!fs::exists(parent/"custom-folder"),
            "Back must return to the launcher without creating the project");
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
    cn::normalizeMechanicObjects(original.at("objects"));
    cn::writeJson(scene,original);

    cn::studio::qt::StudioWindow studio;
    studio.show();
    auto* launcher=static_cast<cn::studio::qt::ProjectLauncher*>(studio.findChild<QWidget*>("projectLauncher"));
    require(launcher && launcher->isVisible(),"Studio must display the project chooser on empty launch");
    launcher->setCatalog({});
    require(launcher->findChild<QPushButton*>("launcherEmptyCreateProject")->isVisible() &&
            launcher->findChild<QPushButton*>("launcherEmptyBrowseProject")->isVisible() &&
            !launcher->findChild<QLineEdit*>("projectSearch")->isVisible(),
            "The empty library should expose its Create and Browse actions instead of search");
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

    checkProjectCreation(studio,launcher,project.root().parent_path());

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
    auto expectedDraft=cn::readJson(scene);
    (*cn::findNode(expectedDraft.at("objects"),"camera"))["width"]=504.0;
    const auto stagedScene=activePlaySnapshot(project)/scene.lexically_relative(project.root());
    require(cn::readText(stagedScene)==expectedDraft.dump(2)+'\n',
            "The staged scene must contain exactly the camera draft in authoring format");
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

std::pair<QString,QIcon> workspaceTab(Workspace& workspace,const std::string& id) {
    const auto* bar=groupView(workspace,workspace.layout().groupWith(id))->findChild<QTabBar*>();
    for (int i=0;i<bar->count();++i)
        if (bar->tabData(i).toString().toStdString()==id) return {bar->tabText(i),bar->tabIcon(i)};
    throw std::runtime_error("Workspace tab was not rendered");
}

void dragTab(Workspace& workspace,std::string_view tab,const QPoint& endGlobal) {
    auto* source=groupView(workspace,workspace.layout().groupWith(tab))->findChild<QTabBar*>();
    int tabIndex=0;
    while (tabIndex<source->count() && source->tabData(tabIndex).toString().toStdString()!=tab) ++tabIndex;
    require(tabIndex<source->count(),"The source tab must be present");
    const auto start=source->tabRect(tabIndex).center();
    const auto end=source->mapFromGlobal(endGlobal);
    QTest::mousePress(source,Qt::LeftButton,Qt::NoModifier,start);
    QMouseEvent move(QEvent::MouseMove,QPointF(end),QPointF(endGlobal),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(source,&move);
    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(end),QPointF(endGlobal),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(source,&release);
    QTest::qWait(10);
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
    dragTab(workspace,tab,group->mapToGlobal(point));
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
    require(menu && menu->actions().size()==4,"Each tab should have a dock command and both close commands");
    auto* command=menu->actions().at(all?3:2);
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
    require(panels==std::set<QString>{"assets","hierarchy","inspector","console","tiles","asset-store","game","rooms","visual-map","build"} &&
            actions.size()==10 && requested,"Open Window must offer every registered tool panel once");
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
    const auto menus=browser.findChildren<QMenu*>("projectAssetMenu");
    const auto visible=std::ranges::find_if(menus,[](const auto* menu){ return menu->isVisible(); });
    auto* menu=visible==menus.end()?nullptr:*visible;
    require(menu && browser.currentIndex()==index,"Right-click must act on the clicked asset");
    return menu;
}

QTreeWidgetItem* hierarchyItem(QTreeWidget& tree,const std::string& id);

void assetFilesWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary assets project directory must be available");
    const auto parent=fs::path(directory.path().toStdU16String());
    const auto project=cn::Project::create(parent,"Qt Asset Files Test",starter);
    const auto root=project.root()/"Assets";
    const auto source=root/"original.txt";
    const auto folder=root/"New Props";
    const auto renamed=root/"renamed.txt";
    const auto moved=folder/renamed.filename();
    const auto boundMap=root/"bound.map";
    const auto scenePath=project.scenePath("interactions");
    auto scene=cn::readJson(scenePath);
    auto& map=scene.at("objects").front();
    const auto mapFile=cn::studio::mapFileData(map,scene);
    cn::writeJson(boundMap,mapFile);
    map={{"id","map"},{"name","Bound Map"},{"type","Map2D"},{"mapFile","Assets/bound.map"}};
    cn::writeJson(scenePath,scene);
    cn::writeText(source,"asset contents");
    StudioWindow studio;
    studio.openProject(project.manifest,"interactions");
    studio.show();
    auto* browser=studio.findChild<QTreeView*>("projectAssets");
    require(browser && browser->isVisible(),"The Assets pane must be visible");
    studio.activateWindow();
    browser->setFocus();
    QCoreApplication::processEvents();

    const auto enterName=[](const QString& name){
        QTimer::singleShot(0,[name]{
            auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->setTextValue(name);
            dialog->accept();
        });
    };
    const auto runMenu=[&](QMenu* menu,const char* command){
        require(menu,"The Assets pane must show a context menu");
        auto* action=menu->findChild<QAction*>(command);
        require(action,"The Assets context menu must expose the expected command");
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center());
        QCoreApplication::processEvents();
    };
    const auto shortcut=[&](const QKeySequence& sequence){
        require(QTest::qWaitFor([&]{ return browser->hasFocus(); },1000),"File shortcuts need focus in Assets");
        QTest::keySequence(browser,sequence);
        QCoreApplication::processEvents();
    };

    const auto blank=browser->viewport()->rect().bottomRight()-QPoint(2,2);
    require(!browser->indexAt(blank).isValid(),"There must be blank space for the Assets root menu");
    QContextMenuEvent create(QContextMenuEvent::Mouse,blank,browser->viewport()->mapToGlobal(blank));
    QApplication::sendEvent(browser->viewport(),&create);
    enterName("New Props");
    runMenu(browser->findChild<QMenu*>("projectAssetMenu"),"newAssetFolder");
    require(fs::is_directory(folder),"Creating an Assets folder must create a physical directory");
    shortcut(QKeySequence::Undo);
    require(!fs::exists(folder),"Undo must remove a newly created folder from Assets");
    shortcut(QKeySequence::Redo);
    require(fs::is_directory(folder),"Redo must restore a newly created folder");

    enterName("renamed.txt");
    runMenu(assetMenu(*browser,source),"renameAsset");
    require(!fs::exists(source) && cn::readText(renamed)=="asset contents","Renaming must change the file on disk");
    shortcut(QKeySequence::Undo);
    require(!fs::exists(renamed) && cn::readText(source)=="asset contents","Undo must restore the original name");
    shortcut(QKeySequence::Redo);

    const auto transfer=[&](const fs::path& file) {
        assetMenu(*browser,folder)->close();
        const auto point=browser->visualRect(browser->currentIndex()).center();
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
#if QT_VERSION >= QT_VERSION_CHECK(6,12,0)
        QDragEnterEvent enter(QPointF(point),Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
#else
        QDragEnterEvent enter(point,Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
#endif
        QApplication::sendEvent(browser->viewport(),&enter);
        QDropEvent drop(point,Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(browser->viewport(),&drop);
        require(enter.isAccepted() && drop.isAccepted(),"Assets must accept local file drops onto folders");
        QCoreApplication::processEvents();
    };
    transfer(renamed);
    require(!fs::exists(renamed) && cn::readText(moved)=="asset contents","Dropping an asset must move it on disk");
    const auto incoming=parent/"import.txt";
    const auto imported=folder/incoming.filename();
    cn::writeText(incoming,"source outside the project");
    transfer(incoming);
    require(cn::readText(imported)==cn::readText(incoming),"Dropping an external file must copy it into Assets");
    shortcut(QKeySequence::Undo);
    require(!fs::exists(imported) && fs::is_regular_file(incoming),"Undo import must preserve the external source");

    cn::writeText(folder/"nested"/"child.txt","nested contents");
    runMenu(assetMenu(*browser,folder),"deleteAssets");
    if (fs::exists(folder)) throw std::runtime_error("Delete folder: "+studio.statusBar()->currentMessage().toStdString());
#ifdef Q_OS_MACOS
    shortcut(QKeySequence(Qt::META|Qt::Key_Z));
#else
    shortcut(QKeySequence::Undo);
#endif
    require(cn::readText(moved)=="asset contents" && cn::readText(folder/"nested"/"child.txt")=="nested contents",
            "Undo delete must restore the entire directory and its contents");
    cn::writeText(renamed,"external replacement");
    shortcut(QKeySequence::Undo);
    require(cn::readText(moved)=="asset contents" && cn::readText(renamed)=="external replacement",
            "Undo must preserve both files when another file has claimed the original path");
    fs::remove(renamed);
    shortcut(QKeySequence::Undo);
    require(!fs::exists(moved) && cn::readText(renamed)=="asset contents",
            "Undo must still restore the moved file after the name conflict is cleared");
    auto* menu=assetMenu(*browser,renamed);
    menu->close();
    browser->setFocus();
    shortcut(QKeySequence(Qt::Key_Delete));
    require(!fs::exists(renamed),"Delete must also remove an individual file");
    shortcut(QKeySequence::Undo);
    require(cn::readText(renamed)=="asset contents","Undo must restore a deleted individual file");

    runMenu(assetMenu(*browser,boundMap),"deleteAssets");
    auto* save=studio.findChild<QAction*>("saveScene");
    require(save && save->isEnabled(),"A missing Map 2D file must exercise scene saving");
    save->trigger();
    require(!fs::exists(boundMap),"Saving a scene must not recreate its intentionally removed Map 2D file");
    shortcut(QKeySequence::Undo);
    require(cn::readJson(boundMap)==mapFile,"Undo must restore a referenced map exactly as it was");

    const auto newMap=root/"Kitchen.map";
    enterName("Kitchen");
    runMenu(assetMenu(*browser,boundMap),"newAssetMap");
    const auto kitchen=cn::readJson(newMap);
    const auto& mapObject=kitchen.at("object");
    require(mapObject.at("name")=="Kitchen" && cn::loadMap2D(project,mapObject).tileWidth==16,
            "The asset menu must write a loadable Map 2D with the chosen file name in the clicked file's folder");

    enterName("Kitchen.map");
    runMenu(assetMenu(*browser,boundMap),"newAssetMap");
    require(cn::readJson(newMap)==kitchen,"Creating a map with a conflicting name must preserve the existing file");
    shortcut(QKeySequence::Undo);
    require(!fs::exists(newMap),"The asset history must undo creating a Map 2D file");
    shortcut(QKeySequence::Redo);
    require(cn::readJson(newMap)==kitchen,"Redo must restore the original Map 2D file and object ID");

    const auto newUi=folder/"Inventory.ui";
    enterName("Inventory.UI");
    runMenu(assetMenu(*browser,folder),"newAssetUi");
    const auto layout=cn::readText(newUi);
    require(cn::interfaceElements(newUi,cn::UiRole::Rpg).empty(),
            "The asset menu must write an empty, valid UI document in the clicked folder");
    shortcut(QKeySequence::Undo);
    require(!fs::exists(newUi),"The asset history must undo creating a UI document");
    shortcut(QKeySequence::Redo);
    require(cn::readText(newUi)==layout,"Redo must restore the UI document without changes");

    runMenu(assetMenu(*browser,newMap),"useAssetOnMap");
    runMenu(assetMenu(*browser,newMap),"useAssetOnMap");
    const auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
    auto* points=inspector?inspector->findChild<QPushButton*>("editMapSpawnPoints"):nullptr;
    require(points,"The selected map instance must expose its spawn points");
    QTimer::singleShot(0,&studio,[&]{
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* table=dialog->findChild<QTableWidget*>("mapSpawnPoints");
        auto* buttons=dialog->findChild<QDialogButtonBox*>();
        if (!table || !buttons) { dialog->reject(); return; }
        table->insertRow(0);
        table->setItem(0,0,new QTableWidgetItem("entry"));
        table->setItem(0,1,new QTableWidgetItem("48"));
        table->setItem(0,2,new QTableWidgetItem("64"));
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    points->click();
    save->trigger();
    const auto savedScene=project.readScene("interactions");
    int instances=0,withSpawn=0;
    std::vector<std::string> floors;
    for (const auto& map:savedScene.at("objects")) {
        if (map.value("mapFile","")!="Assets/Kitchen.map") continue;
        ++instances;
        floors.push_back(map.at("children").front().at("id").get<std::string>());
        if (map.value("spawnPoints",Json::object()).value("entry",Json::array())==Json::array({48,64})) ++withSpawn;
    }
    require(instances==2 && withSpawn==1 && cn::readJson(newMap)==kitchen,
            "Adding the same map twice must share one asset and save an edited spawn only on the selected instance");
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* layer=tree?hierarchyItem(*tree,floors.back()):nullptr;
    require(layer,"The second map must expose its shared layer in the hierarchy");
    tree->setCurrentItem(layer);
    auto* layerName=inspector->findChild<QLineEdit*>("inspector..name");
    require(layerName,"The shared layer must expose its name");
    layerName->setText("Shared floor");
    layerName->setModified(true);
    QMetaObject::invokeMethod(layerName,"editingFinished",Qt::DirectConnection);
    save->trigger();
    const auto* refreshed=hierarchyItem(*tree,floors.front());
    require(refreshed && refreshed->text(0).contains("Shared floor"),
            "Saving a shared resource edit must refresh the other instance in the open scene");
}

MapCanvas* sceneCanvas(StudioWindow& studio,std::string_view id) {
    for (auto* child : studio.findChildren<QWidget*>("mapCanvas"))
        if (child->property("sceneId").toString().toStdString()==id) return static_cast<MapCanvas*>(child);
    throw std::runtime_error("Scene canvas is missing");
}

void projectAudioWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Audio settings need a temporary project");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Audio Settings Test",starter);
    StudioWindow studio;
    studio.openProject(project.manifest,"medical-ward");
    studio.show();
    QCoreApplication::processEvents();
    auto* action=studio.findChild<QAction*>("projectAudio");
    require(action && action->isEnabled(),"An open project must offer audio settings");
    bool edited=false;
    QTimer::singleShot(0,&studio,[&]{
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* volume=dialog->findChild<QSpinBox*>("projectAudio.music");
        if (volume && volume->value()==100) {
            volume->setValue(37);
            edited=true;
        }
        dialog->accept();
    });
    action->trigger();
    require(edited && cn::readJson(project.manifest).at("audio").at("buses").at("music")==.37,
            "The project mixer must save the Music bus volume");

    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* root=tree?hierarchyItem(*tree,"scene"):nullptr;
    require(root,"The hierarchy must display the scene root");
    tree->setCurrentItem(root);
    QCoreApplication::processEvents();
    auto* mode=studio.findChild<QComboBox*>("inspector.music.mode");
    require(mode && mode->currentIndex()==0,"Scene root must default to continuing music");
    mode->setCurrentIndex(1);
    QMetaObject::invokeMethod(mode,"activated",Qt::DirectConnection,Q_ARG(int,1));
    QCoreApplication::processEvents();
    auto* track=studio.findChild<QLineEdit*>("inspector.music.asset");
    require(track,"Scene root must let the author select a replacement WAV");
    track->setText("Assets/Audio/medical-radio.wav");
    track->setModified(true);
    QMetaObject::invokeMethod(track,"editingFinished",Qt::DirectConnection);
    QCoreApplication::processEvents();
    auto* fade=studio.findChild<QDoubleSpinBox*>("inspector.music.fadeSeconds");
    require(fade,"Scene root must expose fade duration");
    fade->setValue(.75);
    QMetaObject::invokeMethod(fade,"editingFinished",Qt::DirectConnection);
    studio.findChild<QAction*>("saveScene")->trigger();
    const auto music=cn::readJson(project.scenePath("medical-ward")).at("music");
    require(music.at("mode")=="replace" && music.at("asset")=="Assets/Audio/medical-radio.wav" && music.at("fadeSeconds")==.75,
            "Saving a scene must preserve its selected music and fade");
}

void sceneOriginWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary scene project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Scene Origin Test",starter);
    const auto path=project.scenePath("interactions");
    const auto before=cn::readText(path);
    StudioWindow studio;
    studio.openProject(project.manifest,"interactions");
    studio.show();
    QCoreApplication::processEvents();
    auto* canvas=sceneCanvas(studio,"interactions");
    const QPointF middle{canvas->width()/2.,canvas->height()/2.};
    require(canvas->world() && canvas->mapToCanvas({})!=middle,
            "The fixture map must start framed away from its coordinate origin");
    QWheelEvent wheel(middle,canvas->mapToGlobal(middle.toPoint()),{},QPoint(0,120),Qt::NoButton,
                      Qt::NoModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(canvas,&wheel);
    const auto tile=canvas->mapToCanvas({16,16})-canvas->mapToCanvas({});
    require(tile.x()>16. && tile.y()>16.,"The canvas must be zoomed before showing the origin");
    auto* button=studio.findChild<QPushButton*>("showSceneOrigin");
    require(button && button->isVisible(),"The Scene component must offer Show Origin");
    button->click();
    require(canvas->mapToCanvas({})==middle &&
            (canvas->mapToCanvas({16,16})-middle-tile).manhattanLength()<0.001,
            "Show Origin must center (0,0) at the current zoom");
    require(!studio.findChild<QAction*>("saveScene")->isEnabled() && cn::readText(path)==before,
            "Showing the origin must be a viewport action without a scene edit");
}

void buildProfilesWorkflow(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Build Profiles Test",starter);
    const auto settings=project.root()/".cnovels/build-profiles.json";
    QImage icon(64,64,QImage::Format_RGBA8888);
    icon.fill(Qt::cyan);
    const auto iconFile=project.root()/"Assets/test-icon.png";
    require(icon.save(QString::fromStdU16String(iconFile.u16string()),"PNG"),"Application appearance test needs a PNG");
    cn::writeJson(settings,{{"selected","macos"},{"platforms",{{"macos",{{"config","Debug"},{"version","1.2.3"}}}}}});
    cn::writeJson(project.root()/"build-profiles.json",{{"schema",1},{"profiles",Json::array({{
        {"id","4e852071-b332-45fc-9ca4-c3c0736b73af"},{"name","Windows Demo"},
        {"platform","windows"},{"version","2.3.4"},{"startupScene","battle"}}})}});
    const auto check=[&](StudioWindow& studio,bool edit) {
        studio.openProject(project.manifest);
        studio.show();
        auto* startup=studio.findChild<QAction*>("projectStartup");
        require(startup && startup->isEnabled(),"An open project must offer startup settings");
        bool logoSettingRead=false;
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* logo=dialog->findChild<QCheckBox*>("showEngineLogo");
            if (logo && logo->isChecked()==edit) {
                logoSettingRead=true;
                logo->setChecked(!edit);
            }
            if (edit) dialog->accept();
            else dialog->reject();
        });
        startup->trigger();
        require(logoSettingRead && cn::readJson(project.manifest).at("startup").at("showEngineLogo")==false,
                "Startup settings must default to enabled, persist disabling, and discard changes on Cancel");
        auto* appearance=studio.findChild<QAction*>("projectAppearance");
        require(appearance && appearance->isEnabled(),"An open project must offer application appearance settings");
        bool previewShown=false,iconRejected=false;
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* iconField=dialog->findChild<QLineEdit*>("applicationIcon");
            auto* name=dialog->findChild<QLineEdit*>("applicationDisplayName");
            auto* number=dialog->findChild<QSpinBox*>("applicationBuildNumber");
            auto* preview=dialog->findChild<QLabel*>("applicationIconPreview");
            auto* buttons=dialog->findChild<QDialogButtonBox*>();
            if (!iconField || !name || !number || !preview || !buttons) { dialog->reject(); return; }
            if (edit) {
                iconField->setText("Assets/missing.png");
                buttons->button(QDialogButtonBox::Ok)->click();
                iconRejected=dialog->isVisible() && preview->pixmap().isNull();
                iconField->setText("Assets/test-icon.png");
                name->setText("Finished Game");
                number->setValue(23);
            }
            previewShown=!preview->pixmap().isNull() && iconField->text()=="Assets/test-icon.png";
            if (edit) buttons->button(QDialogButtonBox::Ok)->click();
            else dialog->reject();
        });
        appearance->trigger();
        const auto active=cn::Project::open(project.manifest);
        const auto metadata=active.applicationSettings();
        require(previewShown && (!edit || iconRejected) && metadata.displayName=="Finished Game" && metadata.buildNumber==23,
                "Application appearance must reject a missing icon, save valid settings and restore the preview");
        require(active.data.value("packageName","")==project.data.value("packageName","") && active.name()==project.name(),
                "Changing the display name must preserve the identity of the project and its saves");
        auto* action=studio.findChild<QAction*>("buildProject");
        require(action,"File > Build action must exist");
        action->trigger();
        auto* panel=studio.findChild<QWidget*>("buildPanel");
        require(panel && panel->isVisible(),"File > Build must open a workspace tab");
        auto* platforms=panel->findChild<QListWidget*>("buildPlatforms");
        auto* version=panel->findChild<QLineEdit*>("buildVersion");
        auto* config=panel->findChild<QComboBox*>("buildConfig");
        auto* named=panel->findChild<QComboBox*>("namedBuildProfile");
        auto* archive=panel->findChild<QComboBox*>("buildLinuxArchive");
        auto* scene=panel->findChild<QComboBox*>("buildStartupScene");
        auto* bundle=panel->findChild<QLineEdit*>("buildBundleId");
        auto* build=panel->findChild<QPushButton*>("buildStart");
        const auto select=[&](const QString& platform) {
            for (int i=0;i<platforms->count();++i)
                if (platforms->item(i)->data(Qt::UserRole).toString()==platform) {
                    platforms->setCurrentRow(i);
                    return;
                }
            throw std::runtime_error("Missing Build platform");
        };
        if (!edit)
            require(platforms->currentItem()->data(Qt::UserRole).toString()=="linux" &&
                    archive->currentData().toString()=="xz" && scene->currentData().toString()=="battle",
                    "Build tab must restore the selected platform and its stored settings");
        select("macos");
        require(version->text()=="1.2.3" && config->currentText()=="Debug" && bundle->isVisible() && !archive->isVisible(),
                "The macOS page must load the old profile format and show macOS-specific options");
        select("web");
        require(!build->isVisible(),"A platform without an exporter must not offer a build");
        select("linux");
        require(archive->isVisible() && !bundle->isVisible() && version->text()!="1.2.3",
                "Linux must expose its own settings and version");
        if (edit) {
            archive->setCurrentIndex(archive->findData("xz"));
            scene->setCurrentIndex(scene->findData("battle"));
            const auto profiles=cn::readJson(settings);
            require(profiles.at("platforms").at("linux").at("linuxArchive")=="xz" &&
                    profiles.at("platforms").at("macos").at("version")=="1.2.3",
                    "Editing a platform must preserve the other profile");
            require(named && named->count()==2,"Named profile must be visible in Build");
            named->setCurrentIndex(1);
            require(platforms->currentItem()->data(Qt::UserRole).toString()=="windows" &&
                    version->text()=="2.3.4" && !version->isEnabled(),"Named profile settings must be shown as shared settings");
            require(cn::readJson(settings).at("activeProfile")=="4e852071-b332-45fc-9ca4-c3c0736b73af",
                    "Named profile selection must be local");
            auto* playProject=studio.findChild<QAction*>("playProject");
            auto* stop=studio.findChild<QAction*>("stopPlayer");
            require(playProject && stop,"Studio needs preview controls");
            playProject->trigger();
            const auto stateFile=project.root()/".cnovels/QtPlaytest/player.json";
            require(QTest::qWaitFor([&]{
                try { return fs::is_regular_file(stateFile) && cn::readJson(stateFile).value("scene","")=="battle"; }
                catch (const std::exception&) { return false; }
            },10000),"Play Project must start in the selected build profile scene");
            stop->trigger();
            require(QTest::qWaitFor([&]{return playProject->isEnabled();},5000),"Profile preview must stop");
            named->setCurrentIndex(0);
            select("linux");
        }
        require(studio.close(),"Closing Build profiles should not leave a dirty project");
    };
    { StudioWindow studio; check(studio,true); }
    { StudioWindow studio; check(studio,false); }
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
        const auto [firstTitle,firstIcon]=workspaceTab(workspace,first);
        require(firstTitle==QString::fromStdU16String(firstScene.filename().u16string()) && firstIcon.isNull(),
                "A saved scene tab shows its filename and extension without a modified marker");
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
        const auto [dirtyTitle,dirtyIcon]=workspaceTab(workspace,first);
        const auto dot=dirtyIcon.pixmap(QSize(8,8)).toImage();
        require(dirtyTitle==firstTitle && !dot.isNull() && dot.pixelColor(dot.width()/2,dot.height()/2)==QColor(Qt::white) &&
                !workspaceTab(workspace,second).second.isNull(),
                "Unsaved scene tabs keep the filename and show a white marker for each pending document");
        require(cn::findNode(cn::readJson(firstScene).at("objects"),moveId)->at("x")==288 &&
                cn::findNode(cn::readJson(secondScene).at("objects"),moveId)->at("x")==288,
                "Both edits must still be unsaved");

        const auto outside=studio.mapToGlobal(QPoint(studio.width()+45,studio.height()/2));
        dragTab(workspace,second,outside);
        auto* floating=secondCanvas->window();
        require(floating!=&studio && floating->isWindow() && floating->isVisible() &&
                workspace.layout().windowWith(workspace.layout().groupWith(second)),
                "A scene dragged outside Studio must become a native floating window with its original canvas");
        require(!workspaceTab(workspace,second).second.isNull(),"The modified marker follows a detached scene tab");
        bool cancelled=false;
        QTimer cancelClose;
        cancelClose.setInterval(5);
        QObject::connect(&cancelClose,&QTimer::timeout,&studio,[&]{
            if (auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                cancelled=true;
                message->button(QMessageBox::Cancel)->click();
            }
        });
        cancelClose.start();
        floating->close();
        QTest::qWait(15);
        cancelClose.stop();
        require(cancelled && floating->isVisible() && secondCanvas->window()==floating,
                "Cancelling the close of a floating dirty scene must keep its window and draft");
        floating->move(studio.geometry().topRight()+QPoint(35,0));
        drop(workspace,second,workspace.layout().groupWith(first),DropZone::Center);
        require(secondCanvas->window()==&studio && workspace.layout().floating.empty() &&
                workspace.layout().groupWith(first)==workspace.layout().groupWith(second),
                "Dragging a floating tab back to the main workspace must dock it and close the empty window");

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
        require(inspectorPosition(studio)==QPointF(288,160) && workspaceTab(workspace,first).second.isNull(),
                "Undoing the last edit clears the modified marker");
        redo->trigger();
        require(!workspaceTab(workspace,first).second.isNull(),"Redo restores the modified marker");
        save->trigger();
        require(workspaceTab(workspace,first).second.isNull() && !workspaceTab(workspace,second).second.isNull(),
                "Saving one scene clears its marker independently of another scene");
        secondCanvas->onSelect(moveId);
        require(inspectorPosition(studio)==QPointF(320,192),"Second scene must retain its independent edit");
        save->trigger();
        dragTab(workspace,"console",outside);
        auto* consoleWindow=groupView(workspace,workspace.layout().groupWith("console"))->window();
        require(consoleWindow!=&studio && consoleWindow->isWindow(),"Tool panels can also be detached");
        consoleWindow->move(90,85);
        consoleWindow->resize(480,380);
        QTest::qWait(20);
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
    require(layout.save().at("windows")==savedLayout.at("windows") &&
            groupView(*static_cast<Workspace*>(restarted.findChild<QWidget*>("studioWorkspace")),layout.groupWith("console"))->window()!=&restarted,
            "Restart must restore detached panels and their window geometry");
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

void canvasCreationWorkflow() {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto root=fs::path(directory.path().toStdU16String());
    const auto sceneFile=root/"Assets/Scenes/startup.scene";
    const Json original={{"schema",1},{"id","startup"},{"name","Startup"},{"objects",Json::array()}};
    cn::writeJson(sceneFile,original);
    cn::writeJson(root/"project.cnproj",{{"schema",1},{"name","Canvas Creation"},{"runtime","cnovels"},
        {"startup",{{"scene","startup"}}},{"scenes",{{"startup","Assets/Scenes/startup.scene"}}}});

    StudioWindow studio;
    studio.openProject(root);
    studio.show();
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
    tree->setCurrentItem(tree->topLevelItem(0));
    auto* add=inspector->widget()->findChild<QPushButton*>("addInspectorCanvas");
    require(add && add->isEnabled() && !fs::exists(root/"Assets/UI"),"Canvas creation can start without a UI folder");
    add->click();
    const auto first=root/"Assets/UI/Canvas.ui";
    require(fs::is_regular_file(first) && cn::readJson(sceneFile)==original,
            "The Canvas file and its folder must be created immediately while the scene is still a draft");
    const auto* row=tree->currentItem();
    require(row && row->text(0)=="Canvas · Canvas.ui","The new Canvas must be selected and display its asset");
    const auto created=row->data(0,Qt::UserRole).toString().toStdString();
    tree->setFocus();
    studio.findChild<QAction*>("undoScene")->trigger();
    require(!hierarchyItem(*tree,created) && fs::is_regular_file(first),"Canvas undo must preserve the file for redo");
    studio.findChild<QAction*>("redoScene")->trigger();
    require(hierarchyItem(*tree,created),"Canvas redo must restore the scene object");

    const auto existing=root/"Assets/UI/Canvas-1.ui";
    const auto existingSource=cn::readText(first)+"<!-- Existing UI -->\n";
    cn::writeText(existing,existingSource);
    tree->setCurrentItem(tree->topLevelItem(0));
    auto* menu=studio.findChild<QPushButton*>("hierarchyAdd")->menu();
    QMetaObject::invokeMethod(menu,"aboutToShow");
    auto* action=menu->findChild<QAction*>("createSceneCanvas");
    require(action && action->isEnabled(),"The scene hierarchy must offer direct Canvas creation");
    action->trigger();
    require(fs::is_regular_file(root/"Assets/UI/Canvas-2.ui") && cn::readText(existing)==existingSource,
            "Canvas creation must choose an unused filename and preserve existing assets");

    studio.findChild<QAction*>("saveScene")->trigger();
    const auto scene=cn::readJson(sceneFile);
    const auto& nodes=scene.at("objects");
    require(nodes.size()==2 && nodes.front().at("id")==created && nodes.front().at("asset")=="Assets/UI/Canvas.ui" &&
            nodes.back().at("type")=="Interface" && nodes.back().at("asset")=="Assets/UI/Canvas-2.ui" &&
            cn::Project::open(root).validate().empty(),"Both saved Canvas objects must link to their new UI documents");

    tree->setCurrentItem(tree->topLevelItem(0));
    QMetaObject::invokeMethod(menu,"aboutToShow");
    auto* createCamera=menu->findChild<QAction*>("createSceneCamera");
    require(createCamera && createCamera->isEnabled(),"A scene without a map must offer a camera");
    createCamera->trigger();
    const auto cameraId=tree->currentItem()->data(0,Qt::UserRole).toString().toStdString();
    auto* addComponent=inspector->widget()->findChild<QPushButton*>("inspectorAddComponent");
    require(addComponent,"The scene camera must support components");
    QTimer::singleShot(0,&studio,[addComponent]{
        if (auto* popup=addComponent->findChild<QMenu*>()) {
            auto* add=popup->findChild<QAction*>("addCrtScanlines");
            popup->close();
            if (add) add->trigger();
        }
    });
    addComponent->click();
    auto* pitch=inspector->widget()->findChild<QDoubleSpinBox*>("inspector.crtScanlines.pitch");
    require(pitch && pitch->value()==12.,"Adding CRT Scanlines must show the reference pitch");
    pitch->setValue(3.);
    QMetaObject::invokeMethod(pitch,"editingFinished");
    studio.findChild<QAction*>("saveScene")->trigger();
    const auto savedScene=cn::readJson(sceneFile);
    const auto* camera=cn::findNode(savedScene.at("objects"),cameraId);
    const auto scanlines=camera?cn::readCrtScanlines(*camera):std::nullopt;
    require(scanlines && scanlines->pitch==3. && camera->at("crtScanlines").at("thickness")==3. &&
            cn::Project::open(root).validate().empty(),
            "The scene must save the camera effect and fit its thickness to the new pitch");

    tree->setCurrentItem(tree->topLevelItem(0));
    auto* remove=inspector->widget()->findChild<QToolButton*>("gameScreenRemove.1");
    require(remove && !savedScene.contains("gameScreen"),"The root inspector should show inherited Game Screen layers");
    remove->click();
    require(hierarchyItem(*tree,created),"Removing a screen layer must leave its Canvas in the hierarchy");
    auto* canvasRow=hierarchyItem(*tree,created);
    const auto index=tree->indexFromItem(canvasRow);
    tree->scrollToItem(canvasRow);
    const auto rowCenter=tree->visualItemRect(canvasRow).center();
    QTest::mousePress(tree->viewport(),Qt::LeftButton,Qt::NoModifier,rowCenter);
    require(tree->currentItem()==tree->topLevelItem(0),"Starting a reference drag must leave the Scene inspector visible");
    auto* field=inspector->widget()->findChild<QLineEdit*>("gameScreenAdd");
    require(field,"The screen must offer available cameras and Canvas objects");
    auto* dropTarget=field->parentWidget();
    std::unique_ptr<QMimeData> source(tree->model()->mimeData({index}));
    const auto point=dropTarget->rect().center();
#if QT_VERSION >= QT_VERSION_CHECK(6,12,0)
    QDragEnterEvent enter(QPointF(point),Qt::CopyAction,source.get(),Qt::LeftButton,Qt::NoModifier);
#else
    QDragEnterEvent enter(point,Qt::CopyAction,source.get(),Qt::LeftButton,Qt::NoModifier);
#endif
    QApplication::sendEvent(dropTarget,&enter);
    require(enter.isAccepted(),"A compatible Canvas must be accepted by the scene screen");
    QDropEvent drop(point,Qt::CopyAction,source.get(),Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(dropTarget,&drop);
    QTest::mouseRelease(tree->viewport(),Qt::LeftButton,Qt::NoModifier,QPoint(0,0));
    require(drop.isAccepted(),"Dropping a Canvas must add a reference to the screen");
    auto* moveUp=inspector->widget()->findChild<QToolButton*>("gameScreenUp.2");
    require(moveUp && moveUp->isEnabled(),"Screen layers should support keyboard-accessible reordering");
    moveUp->click();
    tree->setFocus();
    studio.findChild<QAction*>("undoScene")->trigger();
    studio.findChild<QAction*>("redoScene")->trigger();
    studio.findChild<QAction*>("saveScene")->trigger();
    const auto screen=cn::readJson(sceneFile).at("gameScreen").at("layers");
    require(screen.size()==3 && screen.at(0).at("object")==cameraId && screen.at(1).at("object")==created,
            "The screen should save camera and Canvas references in the edited order");
    require(cn::Project::open(root).validate().empty(),"The saved Game Screen must validate");
}

void deleteMapAfterFirstClick(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Map Deletion Test",starter);
    const auto path=project.scenePath("interactions");
    cn::writeJson(path,{{"schema",1},{"id","interactions"},{"name","Map and Canvas"},
        {"objects",Json::array({
            {{"id","room"},{"name","Room"},{"type","Map2D"},
             {"tileGrid",{{"tileSize",16},{"width",30},{"height",17},{"walls",Json::array()}}}},
            {{"id","hud"},{"name","HUD"},{"type","Interface"},{"asset","Assets/UI/hud.ui"}}
        })}});

    StudioWindow studio;
    studio.openProject(project.manifest,"interactions");
    studio.show();
    require(QTest::qWaitFor([&]{ return studio.isActiveWindow(); },1000),"The Studio window must receive input");

    auto* workspace=static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    require(workspace && tree && !workspace->layout().groupWith("tiles"),
            "The hierarchy must be available with the tile palette initially closed");
    auto* map=hierarchyItem(*tree,"room");
    require(map && hierarchyItem(*tree,"hud") && sceneCanvas(studio,"interactions")->world(),
            "The scene must start with a map and a Canvas");
    QTest::mouseClick(tree->viewport(),Qt::LeftButton,Qt::NoModifier,tree->visualItemRect(map).center());
    const auto* selected=hierarchyItem(*tree,"room");
    require(workspace->layout().groupWith("tiles") && selected && selected->isSelected(),
            "The first click must select the map and open the tile palette");

    auto* focused=QApplication::focusWidget();
    require(focused,"The workspace must retain a keyboard target");
    QTimer::singleShot(0,&studio,[] {
        auto* confirm=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (confirm && confirm->objectName()=="deleteSceneReferences") confirm->button(QMessageBox::Yes)->click();
    });
    QTest::keyClick(focused,Qt::Key_Delete);
    require(!hierarchyItem(*tree,"room") && hierarchyItem(*tree,"hud"),
            "Delete after the first click must remove Map 2D and keep Canvas");

    auto* save=studio.findChild<QAction*>("saveScene");
    require(save && save->isEnabled(),"Deleting Map 2D must mark the scene as modified");
    save->trigger();
    const auto saved=cn::readJson(path);
    require(saved.at("objects").size()==1 && saved.at("objects").front().at("id")=="hud",
            "Saving must keep Canvas as the only object");
}

QMenu* openHierarchyMenu(QTreeWidget& tree,const std::string& target) {
    auto* item=hierarchyItem(tree,target);
    require(item,"The context menu target must be present in its hierarchy");
    tree.scrollToItem(item);
    const auto point=tree.visualItemRect(item).center();
    QContextMenuEvent open(QContextMenuEvent::Mouse,point,tree.viewport()->mapToGlobal(point));
    QApplication::sendEvent(tree.viewport(),&open);
    auto* menu=tree.findChild<QMenu*>("hierarchyObjectMenu");
    require(menu,"A right click must open the hierarchy context menu");
    return menu;
}

void hierarchyAction(QTreeWidget& tree,const std::string& target,const char* command) {
    auto* menu=openHierarchyMenu(tree,target);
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

void mechanicCameraOwnership() {
    QTemporaryDir directory;
    require(directory.isValid(),"Camera ownership needs a temporary project");
    const auto root=fs::path(directory.path().toStdU16String());
    const auto manifest=root/"project.cnproj";
    const auto sceneFile=root/"camera.scene";
    cn::writeJson(manifest,{{"schema",1},{"name","Mechanic Cameras"},{"runtime","cnovels"},
        {"startup",{{"scene","camera"}}},{"scenes",{{"camera","camera.scene"}}}});
    const auto camera=[](const char* id,const char* name) {
        return Json{{"id",id},{"name",name},{"type","Object"},{"camera",{{"width",640},{"height",360}}}};
    };
    const auto mechanic=[](const char* id,const char* map) {
        return cn::studio::makeTopDownMechanic(id,cn::studio::newEditableMapAsset(map).at("object"),16);
    };
    cn::writeJson(sceneFile,{{"schema",1},{"id","camera"},{"name","Mechanic Cameras"},{"objects",Json::array({
        mechanic("borrower","borrower-map"),mechanic("owner","owner-map"),camera("scene-camera","Root Camera"),
        {{"id","rig"},{"name","Rig"},{"type","Group"},{"children",Json::array({camera("rig-camera","Shared Camera")})}}
    })}});

    StudioWindow studio;
    studio.openProject(manifest);
    studio.show();
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
    const auto item=[&](const std::string& id){ return hierarchyItem(*tree,id); };
    const auto mainCamera=[&] {
        return inspector->widget()->findChild<QLineEdit*>("inspector..mainCamera");
    };
    tree->setCurrentItem(item("borrower"));
    auto* picker=inspector->widget()->findChild<QToolButton*>("inspector..mainCamera.pick");
    require(picker && mainCamera() && mainCamera()->text()=="Camera","The mechanic initially uses its owned child");
    bool picked=false;
    QTimer::singleShot(0,&studio,[&]{
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* search=dialog->findChild<QLineEdit*>("objectReferenceSearch");
        auto* results=dialog->findChild<QListWidget*>("objectReferenceResults");
        auto* confirm=dialog->findChild<QPushButton*>("objectReferenceAdd");
        if (search && results && confirm) {
            search->setText("Root Camera");
            const auto rootCameraOffered=results->count()==1;
            search->setText("Rig / Shared Camera");
            if (rootCameraOffered && results->count()==1 && confirm->isEnabled()) {
                picked=true;
                confirm->click();
                return;
            }
        }
        dialog->reject();
    });
    picker->click();
    require(picked && mainCamera() && mainCamera()->text()=="Rig / Shared Camera" &&
            item("rig-camera") && item("rig-camera")->parent()==item("rig"),
            "The picker offers root and grouped cameras and borrowing preserves the camera's parent");
    studio.findChild<QAction*>("saveScene")->trigger();
    const auto saved=cn::readJson(sceneFile);
    const auto* borrower=cn::findNode(saved.at("objects"),"borrower");
    require(borrower && borrower->at("mainCamera")=="rig-camera" && borrower->at("children").size()==4 &&
            !cn::findNode(borrower->at("children"),"rig-camera"),
            "The scene persists only a reference to the borrowed camera");

    auto* undo=studio.findChild<QAction*>("undoScene");
    auto* redo=studio.findChild<QAction*>("redoScene");
    const auto verifyDeletion=[&](const std::string& id,const QString& previousCamera) {
        QTimer::singleShot(0,&studio,[] {
            auto* dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (dialog && dialog->objectName()=="deleteSceneReferences") dialog->button(QMessageBox::Yes)->click();
        });
        hierarchyAction(*tree,id,"deleteSceneObjects");
        const auto verifyRemoved=[&]{
            require(!item(id) && !item(id+"/camera") && item("scene-camera") && item("rig-camera"),
                    "Deleting a mechanic removes its owned camera and keeps scene cameras");
        };
        verifyRemoved();
        undo->trigger();
        require(item(id) && item(id+"/camera") && item("rig-camera") && item("rig-camera")->parent()==item("rig"),
                "Undo restores the mechanic and its own children");
        tree->setCurrentItem(item(id));
        require(mainCamera() && mainCamera()->text()==previousCamera,"Undo restores the original Main Camera role");
        redo->trigger();
        verifyRemoved();
        undo->trigger();
    };
    verifyDeletion("borrower","Rig / Shared Camera");
    verifyDeletion("owner","Camera");
    hierarchyAction(*tree,"rig-camera","deleteSceneObjects");
    tree->setCurrentItem(item("borrower"));
    require(!item("rig-camera") && mainCamera() && mainCamera()->text().isEmpty(),
            "Deleting the borrowed camera clears the surviving mechanic's reference");
    undo->trigger();
    tree->setCurrentItem(item("borrower"));
    require(item("rig-camera") && mainCamera() && mainCamera()->text()=="Rig / Shared Camera",
            "Undo restores both the borrowed camera and the link to it");
    redo->trigger();
    tree->setCurrentItem(item("borrower"));
    require(!item("rig-camera") && mainCamera() && mainCamera()->text().isEmpty(),
            "Redo removes the camera and its reference together");
    undo->trigger();
    require(studio.close(),"Undoing the removal checks leaves the saved project clean");
}

void deleteMapWithReferences(const fs::path& starter) {
    QTemporaryDir directory;
    require(directory.isValid(),"Temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Linked Map Deletion",starter);
    const auto sourcePath=project.scenePath("interactions");
    const auto dependentPath=project.scenePath("mansion");
    const std::string mapFile="Assets/Maps/referenced.map";
    auto mapAsset=cn::studio::newEditableMapAsset("room");
    mapAsset["object"]["tileGrid"]["layers"]=Json::array({
        {{"name","spawns"},{"type","objectgroup"},{"objects",Json::array({
            {{"id",1},{"name","dock"},{"x",48},{"y",64}}
        })}}
    });
    cn::writeJson(project.asset(mapFile),mapAsset);
    auto mechanic=cn::studio::makeTopDownMechanic("top-down",{{"id","room"},{"name","Room"},{"type","Map2D"},{"mapFile",mapFile}},16);
    mechanic.at("children").at(0).at("camera")["width"]=640;
    mechanic.at("children").at(0).at("camera")["height"]=360;
    const Json source={{"schema",1},{"id","interactions"},{"name","Map and Canvas"},{"defaultMap","room"},
        {"objects",Json::array({
            mechanic,
            {{"id","hud"},{"name","HUD"},{"type","Interface"},{"asset","Assets/UI/hud.ui"}}
        })}};
    auto withoutMap=source;
    withoutMap.erase("defaultMap");
    auto& members=withoutMap.at("objects").front().at("children");
    for (auto member=members.begin();member!=members.end();++member)
        if (member->at("id")=="room") { members.erase(member); break; }
    const Json unrelated={{"type","set_variable"},{"variable",{{"scope","game"},{"name","medical_door_open"}}},{"value",true}};
    Json dependent={{"schema",1},{"id","mansion"},{"name","Dependent"},{"backgroundScene","interactions"},
        {"backgroundMap","room"},{"backgroundSpawn","dock"},{"objects",Json::array({
            {{"id","arrival"},{"name","Arrival"},{"type","Trigger"},{"on_enter",Json::array({
                unrelated,{{"type","load_scene"},{"target","interactions"},{"map","room"},{"spawn","dock"}}
            })}}
        })}};
    constexpr auto linkUi="Assets/UI/map-links.ui";
    constexpr auto linkNovel="Assets/Novels/map-links.novel";
    const auto novelFile=project.asset(linkNovel);
    const std::string novelSource="label start:\n    \"Go to the map.\"\n    load_scene \"interactions\"\n";
    cn::writeText(project.asset(linkUi),
        "<rml version=\"2\" role=\"rpg\"><head></head><body>"
        "<button id=\"go\" data-action=\"load_scene interactions\">Go</button></body></rml>");
    cn::writeText(novelFile,novelSource);
    dependent["objects"].push_back({{"id","links-ui"},{"type","Interface"},{"asset",linkUi}});
    dependent["objects"].push_back({{"id","links-story"},{"type","VisualNovel"},{"asset",linkNovel},{"mode","fullscreen"}});
    cn::writeJson(sourcePath,source);
    cn::writeJson(dependentPath,dependent);

    StudioWindow studio;
    studio.openProject(project.manifest,"interactions");
    studio.show();
    require(QTest::qWaitFor([&]{ return studio.isActiveWindow(); },1000),"The Studio window must receive input");
    auto* workspace=static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* undo=studio.findChild<QAction*>("undoScene");
    require(workspace && tree && undo && !workspace->layout().groupWith("scene:mansion"),
            "The referring scene must start closed");

    int sequence=0;
    const auto agent=[&](const Json& payload) {
        const auto bridge=project.root()/".cnovels/QtAgent";
        const auto status=bridge/"studio.json";
        require(QTest::qWaitFor([&]{ return fs::is_regular_file(status); },2000),"Studio must publish its Agent session");
        const auto root=bridge/"Sessions"/cn::readJson(status).at("session").get<std::string>();
        const auto name="delete-test-"+std::to_string(++sequence)+".json";
        const auto reply=root/"Responses"/name;
        cn::writeJson(root/"Requests"/name,payload);
        require(QTest::qWaitFor([&]{ return fs::is_regular_file(reply); },2000),"Studio must answer the Agent request");
        return cn::readJson(reply);
    };
    const auto preview=[&]{ return agent({{"action","delete"},{"scene","interactions"},{"node","room"}}); };
    const auto apply=[&](const Json& plan){
        return agent({{"action","delete"},{"scene","interactions"},{"node","room"},{"confirm",plan.at("confirmation")}});
    };
    const auto document=[&](const char* id){ return agent({{"action","document"},{"scene",id}}).at("document"); };
    {
        QDialog modal(&studio);
        modal.setModal(true);
        modal.show();
        require(QTest::qWaitFor([&]{ return QApplication::activeModalWidget()==&modal; },2000),
                "The Agent busy test needs an active modal dialog");
        const auto busy=agent({{"action","document"},{"scene","interactions"}});
        require(busy.at("ok")==false && busy.at("code")=="studio.busy","Agent must report modal Studio instead of timing out");
        modal.accept();
    }
    const auto plan=preview();
    const auto& references=plan.at("references");
    const auto tracksDefault=[&](const char* file) {
        return std::ranges::any_of(references,[&](const Json& edge) {
            return edge.value("file","")==file && edge.value("effect","")=="use_default_map" && edge.at("target")=="room";
        });
    };
    require(plan.at("ok")==true && plan.at("applied")==false &&
            plan.at("affectedScenes")==Json::array({"interactions","mansion"}) &&
            std::ranges::count_if(references,[](const Json& edge){ return !edge.contains("file"); })==5 &&
            tracksDefault(linkUi) && tracksDefault(linkNovel) && hierarchyItem(*tree,"room"),
            "Agent preview must report the default map, background and links from the closed scene, Canvas and novel");
    dependent["name"]="Changed on disk";
    cn::writeJson(dependentPath,dependent);
    const auto stale=apply(plan);
    require(stale.at("ok")==false && stale.at("applied")==false && hierarchyItem(*tree,"room"),
            "The token must expire when a referring document changes");

    const auto review=[&](const char* dialogName,QMessageBox::StandardButton answer,const auto& command) {
        QString shown;
        QTimer prompt;
        prompt.setSingleShot(true);
        QObject::connect(&prompt,&QTimer::timeout,&studio,[&]{
            auto* dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!dialog) return;
            if (dialog->objectName()==dialogName) shown=dialog->informativeText();
            if (auto* button=dialog->button(answer)) button->click();
            else dialog->reject();
        });
        prompt.start(0);
        command();
        return shown;
    };
    const auto deletionReview=review("deleteSceneReferences",QMessageBox::No,[&]{ hierarchyAction(*tree,"room","deleteSceneObjects"); });
    require(deletionReview.contains("mansion") && deletionReview.contains("backgroundMap") && deletionReview.contains("on_enter[1]"),
            "The deletion dialog must list the closed scene's background and transition");
    require(hierarchyItem(*tree,"room") && !workspace->layout().groupWith("scene:mansion") &&
            cn::readJson(dependentPath)==dependent,"Canceling from the menu must leave both scenes unchanged");
    studio.activateWindow();
    require(QTest::qWaitFor([&]{ return studio.isActiveWindow(); },1000),"Return input to Studio after the menu closes");
    auto* map=hierarchyItem(*tree,"room");
    QTest::mouseClick(tree->viewport(),Qt::LeftButton,Qt::NoModifier,tree->visualItemRect(map).center());
    review("deleteSceneReferences",QMessageBox::Yes,[&]{
        auto* focused=QApplication::focusWidget();
        require(focused,"Delete must have a keyboard target");
        QTest::keyClick(focused,Qt::Key_Delete);
    });
    require(!hierarchyItem(*tree,"room") && hierarchyItem(*tree,"hud") && cn::readJson(sourcePath)==source &&
            cn::readJson(dependentPath)==dependent,"Delete must edit drafts, preserve Canvas and leave the files until save");
    require(document("interactions")==withoutMap && !sceneCanvas(studio,"interactions")->world(),
            "Deleting the mechanic's map must preserve its camera, player and map items as authored");

    auto cleared=dependent;
    for (const auto* field:{"backgroundScene","backgroundMap","backgroundSpawn"}) cleared.erase(field);
    cleared.at("objects").front()["on_enter"]=Json::array({unrelated});
    require(document("mansion")==cleared,"The referring scene must retain actions unrelated to the deleted map");
    tree->setFocus();
    undo->trigger();
    require(document("mansion")==dependent,"One Studio Undo from the referring scene must restore every link");
    const auto restored=document("interactions");
    require(restored.at("defaultMap")=="room" && cn::findNode(restored.at("objects"),"room"),
            "The same Undo must restore the map and its default binding");

    const auto accepted=apply(preview());
    require(accepted.at("ok")==true && accepted.at("applied")==true && !hierarchyItem(*tree,"room"),
            "Confirmed Agent deletion must run the same operation");
    auto* browser=studio.findChild<QTreeView*>("projectAssets");
    require(browser,"Studio must expose the project assets");
    const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
    const auto novels=QString::fromStdU16String(novelFile.parent_path().u16string());
    require(model && QTest::qWaitFor([&]{ return model->index(novels).isValid(); },3000),
            "The Assets view must list the Novels folder");
    browser->expand(model->index(novels));
    auto* menu=assetMenu(*browser,novelFile);
    auto* open=menu?menu->findChild<QAction*>("openProjectAsset"):nullptr;
    require(open,"The dependent novel must be editable");
    menu->close();
    open->trigger();
    cn::studio::qt::AssetEditor* novelEditor=nullptr;
    for (auto* editor:studio.findChildren<QWidget*>("assetEditor")) {
        auto* asset=dynamic_cast<cn::studio::qt::AssetEditor*>(editor);
        if (asset && asset->path==novelFile) novelEditor=asset;
    }
    auto* novelText=novelEditor?novelEditor->findChild<QPlainTextEdit*>("assetSource"):nullptr;
    auto* saveAll=studio.findChild<QAction*>("saveAll");
    require(novelText && saveAll,"Save All must include the open novel");
    novelText->moveCursor(QTextCursor::End);
    novelText->insertPlainText("\nlabel bad:\n    unknown-statement\n");
    saveAll->trigger();
    require(cn::readJson(dependentPath)==dependent && cn::readJson(sourcePath)==source && cn::readText(novelFile)==novelSource,
            "Save All must leave both scenes and the novel untouched when one draft is invalid");
    novelText->undo();
    novelText->moveCursor(QTextCursor::End);
    novelText->insertPlainText("\n# Saved together with the linked scene edits.\n");
    const auto savedNovel=novelText->toPlainText().toStdString();
    saveAll->trigger();
    require(!novelEditor->dirty() && cn::readText(novelFile)==savedNovel &&
            cn::readJson(dependentPath)==cleared && cn::readJson(sourcePath)==withoutMap &&
            cn::readJson(project.asset(mapFile))==mapAsset && project.validate().empty(),
            "Save All must commit the linked scenes and novel while preserving the map asset");
    require(agent({{"action","undo"},{"scene","interactions"}}).at("ok")==true &&
            document("mansion")==dependent && document("interactions")==restored,
            "One Agent Undo after saving must restore the map and all links in the drafts");
    require(agent({{"action","redo"},{"scene","mansion"}}).at("ok")==true &&
            document("mansion")==cleared && !hierarchyItem(*tree,"room"),
            "One Agent Redo from the other scene must reapply the linked edit");
    const auto finalSource=document("interactions");
    require(finalSource==withoutMap,"Redo must remove the map and its bindings again");

    const auto alternative="Assets/Maps/alternative.map";
    cn::writeJson(project.asset(alternative),cn::studio::newEditableMapAsset("alternative"));
    const auto setBinding=[&](const char* target){
        tree->setCurrentItem(hierarchyItem(*tree,target));
        auto* binding=studio.findChild<QScrollArea*>("studioInspector")->widget()->findChild<QLineEdit*>("inspector..mapFile");
        require(binding,"A map or an empty mechanic must offer a map file binding");
        binding->setText(QString::fromUtf8(alternative));
        binding->setModified(true);
        QMetaObject::invokeMethod(binding,"editingFinished");
    };
    setBinding("top-down");
    const auto attached=document("interactions");
    const auto* attachedMap=cn::findNode(attached.at("objects"),"top-down/map");
    require(attachedMap && attachedMap->at("mapFile")==alternative && sceneCanvas(studio,"interactions")->world(),
            "Choosing an asset on the empty mechanic must attach a map and restore the world view");
    require(agent({{"action","undo"},{"scene","interactions"}}).at("ok")==true && document("interactions")==withoutMap,
            "One Undo must detach the newly attached map");
    require(agent({{"action","undo"},{"scene","interactions"}}).at("ok")==true && document("interactions")==restored,
            "The deletion must still be undoable after undoing the attachment");

    const auto replacementReview=review("replaceMapReferences",QMessageBox::Yes,[&]{ setBinding("room"); });
    require(replacementReview.contains("backgroundSpawn") && replacementReview.contains("on_enter[1].spawn") &&
            replacementReview.contains(linkUi) && replacementReview.contains(linkNovel),
            "Replacement must report missing spawns and both assets that use the default map");
    auto rebound=document("interactions");
    auto* replaced=cn::findNode(rebound.at("objects"),"room");
    require(replaced && replaced->at("mapFile")==alternative && rebound.at("defaultMap")=="room",
            "Replacing the source must preserve the instance identity and scene's default map");
    *replaced=*cn::findNode(restored.at("objects"),"room");
    require(rebound==restored,"The replacement must preserve the camera, player, map items and Canvas");
    auto redirected=dependent;
    redirected.erase("backgroundSpawn");
    redirected.at("objects").front().at("on_enter").back().erase("spawn");
    require(document("mansion")==redirected,"The background and transition must keep targeting the replaced map");
    tree->setFocus();
    undo->trigger();
    require(document("mansion")==dependent && document("interactions")==restored,
            "One Undo from a referring scene must restore the previous map and both spawn links");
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
    cn::normalizeMechanicObjects(scene.at("objects"));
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
    auto* viewport=tree->viewport();
    const auto eye=hierarchyEye(*tree,hierarchyItem(*tree,"source-group"));
    const auto selected=tree->currentItem()->data(0,Qt::UserRole);
    const auto spot=QRect(eye-QPoint(8,6),QSize(17,13));
    const auto iconPixels=[&]{
        const auto image=viewport->grab(spot).toImage();
        int light=0;
        for (int y=0;y<image.height();++y)
            for (int x=0;x<image.width();++x)
                if (qGray(image.pixel(x,y))>110) ++light;
        return light;
    };
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(viewport,&leave);
    require(iconPixels()==0,"A visible object must have an empty eye column outside hover");
    QTest::mouseMove(viewport,eye);
    require(iconPixels()>0,"Hover must reveal the eye icon");

    auto* canvas=sceneCanvas(studio,"interactions");
    const auto lampVisible=[&]{
        return canvas->world() && std::ranges::any_of(canvas->world()->lights,[](const auto& light){ return light.id=="lamp-node"; });
    };
    const auto stateFile=project.root()/".cnovels/QtEditor/interactions.json";
    require(lampVisible(),"The fixture lamp must be visible initially");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"source-group"));
    require(!lampVisible() && tree->currentItem()->data(0,Qt::UserRole)==selected && !save->isEnabled(),
            "Hiding a group must hide descendants in the scene without changing selection or marking the scene dirty");
    QApplication::sendEvent(viewport,&leave);
    require(iconPixels()>0,"The crossed eye must remain visible for hidden objects");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"lamp-node"));
    require(cn::readJson(stateFile).at("hidden")==Json::array({"source-group"}),
            "A child hidden by its parent must keep its own visibility flag");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"source-group"));
    require(lampVisible(),"Showing the group must restore visible descendants");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"lamp-node"));
    clickHierarchyEye(*tree,hierarchyItem(*tree,"source-group"));
    clickHierarchyEye(*tree,hierarchyItem(*tree,"source-group"));
    require(!lampVisible() && cn::readJson(stateFile).at("hidden")==Json::array({"lamp-node"}),
            "Showing a group must preserve independently hidden children");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"lamp-node"));
    clickHierarchyEye(*tree,hierarchyItem(*tree,"map"));
    require(!canvas->world(),"Hiding Map 2D must hide the whole map");
    clickHierarchyEye(*tree,hierarchyItem(*tree,"map"));
    clickHierarchyEye(*tree,tree->topLevelItem(0));
    require(!canvas->world(),"Hiding the scene root must also hide its Map 2D");
    clickHierarchyEye(*tree,tree->topLevelItem(0));
    require(lampVisible() && cn::readJson(sceneFile)==scene,"Visibility changes must preserve the authored scene");

    auto authoredMap=cn::studio::newEditableMapAsset("tile-root").at("object");
    auto& floor=authoredMap.at("children").front();
    floor.at("children").push_back({{"id","tile-test"},{"type","Tile2D"},{"tile",{{"x",0},{"y",0},{"gid",1}}}});
    require(cn::loadMap2D(project,authoredMap).back.front().cells.front()==1 &&
            cn::loadMap2D(project,authoredMap,{},{"tile-test"}).back.front().cells.front()==0 &&
            std::ranges::none_of(cn::loadMap2D(project,authoredMap,{},{"tile-root/floor"}).back,
                                [](const auto& layer){ return layer.name=="tile-root/floor"; }),
            "Editor visibility must suppress individual tiles and entire authored layers");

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
    auto* add=studio.findChild<QPushButton*>("hierarchyAdd");
    require(add&&add->menu()&&!studio.findChild<QPushButton*>("hierarchyMaps"),"The hierarchy uses a single contextual Add menu");
    auto* search=studio.findChild<QLineEdit*>("hierarchySearch");
    require(search && !studio.findChild<QComboBox*>("hierarchyScope") && add->x()>search->x() &&
            std::abs(add->geometry().center().y()-search->geometry().center().y())<=2,
            "The hierarchy places Add to the right of search and removes the scope picker");
    auto* addMenu=add->menu();
    const auto menuAction=[&](const char* id){ return addMenu->findChild<QAction*>(id); };
    const auto refreshAdd=[&]{ QMetaObject::invokeMethod(addMenu,"aboutToShow"); };
    refreshAdd();
    require(addMenu->actions().size()==2&&menuAction("assignNovelUi")&&menuAction("assignRadioUi"),
            "The selected novel should only offer assignment of its own layouts");
    const auto chooseFile=[&](const char* command,const char* file) {
        auto* action=menuAction(command);
        require(action&&action->isEnabled(),"The chosen action must be offered for the current selection");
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
        action->trigger();
        fallback.stop();
        require(selected,"The selected asset action must open its picker");
    };
    chooseFile("assignRadioUi","Assets/UI/dialogue.rml");
    result=saved();
    const auto* radio=cn::findNode(result.at("objects"),"radio-response");
    require(radio && radio->at("layout")=="Assets/UI/dialogue.rml" && radio->at("mode")=="overlay",
            "Radio UI must assign layout and overlay mode to the selected novel");
    auto* radioRow=hierarchyItem(*ui,"radio-response");
    require(radioRow,"The scene must show the novel object in the hierarchy");
    ui->setCurrentItem(radioRow);
    auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
    const auto active=[&]{ return inspector->widget()->findChild<QCheckBox*>("inspector..enabled"); };
    require(active() && active()->isChecked(),"The novel object must expose activation in the inspector");
    active()->click();
    QTest::qWait(30);
    require(cn::findNode(saved().at("objects"),"radio-response")->at("enabled")==false,
            "The inspector must disable the scene instance");
    undo->trigger();
    require(active() && active()->isChecked(),
            "Scene Undo must restore the enabled UI instance");
    tree->setCurrentItem(tree->topLevelItem(0));
    refreshAdd();
    require(addMenu->actions().size()==3&&menuAction("createTopDownMechanic")&&menuAction("createSceneCanvas")&&menuAction("createSceneNovel"),
            "The scene root should offer Top Down Mechanic, Canvas and Visual Novel");
    chooseFile("createSceneNovel","Assets/Novels/prologue.novel");
    result=saved();
    require(std::ranges::any_of(result.at("objects"),[](const Json& node){
        return node.value("type","")=="VisualNovel"&&node.value("asset","")=="Assets/Novels/prologue.novel";
    }),"Adding a novel must create a scene-level VisualNovel linked to the selected asset");

    const auto oldMap=*cn::findSceneMap(result.at("objects"),"map");
    tree->setCurrentItem(hierarchyItem(*tree,"map"));
    refreshAdd();
    require(menuAction("createTileMap2D")&&menuAction("createMapObject")&&!menuAction("createSceneCanvas"),
            "A selected Map 2D should offer tile maps and map objects");
    tree->setCurrentItem(tree->topLevelItem(0));
    auto* context=openHierarchyMenu(*tree,"map");
    auto* contextAdd=context->findChild<QMenu*>("hierarchyContextAdd");
    require(contextAdd && !contextAdd->findChild<QAction*>("createSceneCanvas"),
            "The Add submenu must use the right-clicked map even when the scene root is selected");
    auto* tileAction=contextAdd->findChild<QAction*>("createTileMap2D");
    require(tileAction && tileAction->isEnabled(),"The map submenu must offer Tile Map 2D");
    QTest::mouseMove(context,context->actionGeometry(contextAdd->menuAction()).center());
    require(QTest::qWaitFor([&]{ return contextAdd->isVisible(); },1000),"Hovering Add opens the submenu");
    QTest::mouseClick(contextAdd,Qt::LeftButton,Qt::NoModifier,contextAdd->actionGeometry(tileAction).center());
    result=saved();
    const auto expanded=project.readScene("interactions");
    const auto* convertedMap=cn::findSceneMap(expanded.at("objects"),"map");
    require(convertedMap && convertedMap->contains("mapFile") && cn::mapTileSource(*convertedMap).at("asset")==oldMap.at("asset") &&
            convertedMap->at("children").back().at("type")=="Object" &&
            cn::isTileLayerObject(convertedMap->at("children").back()) && canvas->world()->columns==cn::loadMap2D(project,oldMap).columns,
            "Adding a layer must preserve the existing imported source and use one map file");
    const auto tileId=convertedMap->at("children").back().at("id").get<std::string>();
    require(hierarchyItem(*tree,tileId)->parent()==hierarchyItem(*tree,"map"),"The tile map must be a child of the selected map");
    refreshAdd();
    require(menuAction("createMapObject")&&!menuAction("createTileMap2D")&&!menuAction("createSceneNovel")&&project.validate().empty(),
            "An Object with Tile Map 2D retains the regular Object hierarchy commands");

    workspace.activate("hierarchy");
    auto* sceneMenu=studio.findChild<QMenu*>("scenePicker");
    QAction* mansion=nullptr;
    for (auto* action:sceneMenu->actions()) if (action->data().toString()=="mansion") mansion=action;
    require(mansion,"Scene navigation must still expose the mansion scene");
    mansion->trigger();
    require(workspace.layout().groupWith("scene:mansion"),"Selecting a map must open its scene tab");

}

void novelDraftWorkflow(const fs::path& starter,const fs::path& font) {
    using namespace cn::studio::qt;
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary project directory must be available");
    const auto project=cn::Project::create(fs::path(directory.path().toStdU16String()),"Novel Draft",starter);
    fs::create_directories(project.asset("Assets/Fonts"));
    fs::copy_file(font,project.asset("Assets/Fonts/Montserrat-Regular.ttf"));
    const auto script=project.asset("Assets/Novels/medical.novel");
    const auto original=cn::readText(script);
    StudioWindow studio;
    studio.openProject(project.manifest,"medical-ward");
    studio.show();
    auto* browser=studio.findChild<QTreeView*>("projectAssets");
    require(browser,"Studio must expose the project asset browser");
    const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
    require(model,"The Assets view must use the project file model");
    const auto folder=QString::fromStdU16String(script.parent_path().u16string());
    require(QTest::qWaitFor([&]{ return model->index(folder).isValid(); },3000),"Studio must list the Novels folder");
    browser->expand(model->index(folder));
    auto* menu=assetMenu(*browser,script);
    require(menu,"The novel must be present in Assets");
    auto* open=menu->findChild<QAction*>("openProjectAsset");
    require(open,"Opening a novel must show its text editor");
    menu->close();
    open->trigger();
    auto* play=studio.findChild<QPushButton*>("playNovelFromLabel");
    auto* editor=play?dynamic_cast<AssetEditor*>(play->parentWidget()):nullptr;
    auto* source=editor?editor->findChild<QPlainTextEdit*>("assetSource"):nullptr;
    require(source && play,"The novel editor must expose Play from label");
    source->moveCursor(QTextCursor::End);
    const auto invalidLine=source->textCursor().blockNumber()+3;
    source->insertPlainText("\nlabel bad_draft:\n    invalid-directive\n");
    auto* diagnostic=editor->findChild<QPushButton*>("novelSourceDiagnostic");
    require(diagnostic && QTest::qWaitFor([&]{return diagnostic->isVisible();},1500),
            "The editor must show a clickable compiler diagnostic");
    diagnostic->click();
    require(source->textCursor().blockNumber()+1==invalidLine,"The diagnostic must select the compiler's line");
    studio.findChild<QAction*>("playScene")->trigger();
    const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
    require(console && console->toPlainText().contains(QString("[novel.invalid] Assets/Novels/medical.novel:%1:").arg(invalidLine)) &&
            cn::readText(script)==original,"Play must report a novel draft error at its project path and leave the saved source intact");
    source->undo();
    source->moveCursor(QTextCursor::End);
    source->insertPlainText("\n# chapter: Draft chapter\nlabel only_in_draft:\n    \"This line has not been saved.\"\n    return\n"
                            "label reference_in_draft:\n    jump only_in_draft\n");
    auto* labels=editor->findChild<QComboBox*>("novelLabels");
    auto* chapters=editor->findChild<QComboBox*>("novelChapters");
    auto* references=editor->findChild<QComboBox*>("novelLabelReferences");
    auto* definition=editor->findChild<QPushButton*>("novelGoToLabel");
    require(labels && chapters && references && definition && QTest::qWaitFor([&]{
        return labels->findText("only_in_draft")>=0 && chapters->findText("Draft chapter")>=0;
    },1500),"The chapter and label index must include unsaved edits");
    chapters->setCurrentText("Draft chapter");
    labels->setCurrentText("only_in_draft");
    require(labels->count()==2 && references->count()==2,"The chapter filter and incoming jump must use the compiled source");
    definition->click();
    require(source->textCursor().block().text()=="label only_in_draft:","The editor must jump to the selected declaration");
    bool choseLabel=false;
    QTimer chooser;
    QObject::connect(&chooser,&QTimer::timeout,&studio,[&]{
        auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        if (auto* items=dialog->findChild<QComboBox*>()) {
            const auto draft=items->findText("only_in_draft");
            if (draft>=0) {
                items->setCurrentIndex(draft);
                choseLabel=true;
            }
        }
        dialog->accept();
    });
    chooser.start(10);
    play->click();
    chooser.stop();
    if (!choseLabel) {
        const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
        throw std::runtime_error("The entry picker must show labels added in the unsaved draft. "+
                                 (console?console->toPlainText().toStdString():std::string{}));
    }
    const auto stateFile=project.root()/".cnovels/QtPlaytest/player.json";
    require(QTest::qWaitFor([&]{
        if (!fs::is_regular_file(stateFile)) return false;
        const auto state=cn::readJson(stateFile);
        return state.value("novelText","")=="This line has not been saved." && state.value("novelBlock","")=="only_in_draft";
    },3500),"Studio must launch the actual Player at the selected unsaved label");
    require(cn::readText(activePlaySnapshot(project)/script.lexically_relative(project.root()))==source->toPlainText().toStdString(),
            "The staged novel must preserve the editor draft byte for byte");
    require(source->document()->isModified() && cn::readText(script)==original,
            "Play must keep both the draft and the file on disk intact");
    auto* stop=studio.findChild<QAction*>("stopPlayer");
    require(stop,"Studio must expose Stop for the draft preview");
    stop->trigger();
    require(QTest::qWaitFor([&]{ return !stop->isEnabled(); },2000),"The draft preview must stop");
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
        require(hud && tree->columnCount()==1,"The UI tree must show elements without a gameplay column");
        tree->setCurrentItem(hud);
        QCheckBox* activeField=nullptr;
        require(QTest::qWaitFor([&]{ return (activeField=ui->findChild<QCheckBox*>("ui.property.enabled")); },1000) &&
                activeField->isChecked(),"A UI element must expose gameplay activation in its inspector");
        activeField->click();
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
        require(preview->sceneRect().width()==390,"Interactive mode must retain the current responsive size");
        QTest::mouseClick(preview->viewport(),Qt::LeftButton,Qt::NoModifier,preview->mapFromScene({355,26}));
        require(status->text().contains("main_menu"),
                "Interactive preview must run the UI click handler with authored visibility restored");
        interactive->setChecked(false);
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
        require(QTest::qWaitFor([&]{return !status->text().isEmpty();},2500) && !preview->scene()->items().empty(),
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

        const auto bridgeStatus=agent/"studio.json";
        require(QTest::qWaitFor([&]{ return fs::is_regular_file(bridgeStatus); },2000),"Studio must publish its Agent session");
        const auto session=agent/"Sessions"/cn::readJson(bridgeStatus).at("session").get<std::string>();
        const auto request=session/"Requests/add.json";
        const auto response=session/"Responses/add.json";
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

void newMapAssetWorkflow(const cn::Project& project,const std::string& atlas) {
    constexpr auto first="Assets/Map/Map2D.map";
    constexpr auto second="Assets/Map/Map2D-1.map";
    const auto sceneFile=project.scenePath("interactions");
    const auto image=project.asset(atlas).parent_path()/cn::readJson(project.asset(atlas)).at("image").get<std::string>();
    const auto relativeImage=image.lexically_relative(project.root()).generic_string();
    const auto original=cn::readJson(sceneFile);
    std::string mapId;
    {
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        QTest::qWait(35);
        auto* hierarchy=studio.findChild<QTreeWidget*>("sceneHierarchy");
        auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
        auto* canvas=sceneCanvas(studio,"interactions");
        const auto button=[&](const char* id){ return inspector->widget()->findChild<QPushButton*>(id); };
        const auto add=[&]{
            hierarchy->setCurrentItem(hierarchy->topLevelItem(0));
            auto* create=button("addInspectorTopDownMechanic");
            require(create&&create->isEnabled(),"The scene inspector must offer direct creation of a map");
            create->click();
            require(!QApplication::activeModalWidget(),"Adding a map must not open a file selector");
        };
        const auto sizeField=[&](const char* name){
            return inspector->widget()->findChild<QDoubleSpinBox*>(QStringLiteral("inspector..")+QString::fromLatin1(name));
        };
        const auto resizeMap=[&](const char* name,int value){
            auto* field=sizeField(name);
            require(field && field->isEnabled(),"Top Down Mechanic must expose editable map dimensions");
            field->setValue(value);
            QMetaObject::invokeMethod(field,"editingFinished");
        };
        require(!fs::exists(project.asset("Assets/Map")),"Start with no default map asset directory");
        add();
        QTest::qWait(25);
        const auto firstMap=cn::readJson(project.asset(first));
        const auto firstMapId=firstMap.at("object").at("id").get<std::string>();
        auto* mapRow=hierarchyItem(*hierarchy,firstMapId);
        auto* mechanicRow=hierarchy->currentItem();
        require(mapRow && mechanicRow && mapRow->parent()==mechanicRow &&
                mechanicRow->text(0)=="Top Down Mechanic" && mechanicRow->childCount()==4 &&
                mechanicRow->child(0)->text(0)=="Camera" && mechanicRow->child(1)->text(0)=="Player" &&
                mechanicRow->child(3)->text(0)=="Map Items",
                "Creating an RPG mechanic should select it and show exactly its four branches");
        require(!canvas->world()->playerObjectId.empty(),"The new map world uses the mechanic's explicit player");
        const auto cameraId=mechanicRow->child(0)->data(0,Qt::UserRole).toString().toStdString();
        require(sizeField("mapWidth")->value()==32 && sizeField("mapHeight")->value()==24,
                "The inspector starts at the actual size of the map source");
        resizeMap("mapWidth",36);
        resizeMap("mapHeight",28);
        require(canvas->world()->columns==36 && canvas->world()->rows==28,
                "Editing each dimension must resize the canvas world");
        auto* undoSize=studio.findChild<QAction*>("undoScene");
        undoSize->trigger();
        undoSize->trigger();
        require(canvas->world()->columns==32 && canvas->world()->rows==24,
                "Both map dimension changes should be undoable");
        canvas->frameMap();
        const auto cameraHandle=canvas->mapToCanvas({240,0}).toPoint();
        require(canvas->rect().contains(cameraHandle),"The camera handle should be visible at the top of its view");
        QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,cameraHandle);
        auto* cameraIcon=inspector->widget()->findChild<QComboBox*>("inspector..editorIcon");
        require(hierarchy->currentItem()==hierarchyItem(*hierarchy,cameraId) && cameraIcon &&
                cameraIcon->currentText()==QStringLiteral("Камера") && !cameraIcon->itemIcon(cameraIcon->currentIndex()).isNull(),
                "The camera gizmo must select its camera and the inspector must show its default icon");
        require(inspector->widget()->findChild<QDoubleSpinBox*>("inspector.camera.width") &&
                button("inspectorAddComponent"),"Camera settings belong to a component on a regular Object");
        const auto followField=[&]{ return inspector->widget()->findChild<QLineEdit*>("inspector.followObject.target"); };
        require(followField() && followField()->text()=="Player","The default camera follows its sibling Player");
        auto* currentMechanic=hierarchyItem(*hierarchy,firstMapId)->parent();
        const auto firstMechanicId=currentMechanic->data(0,Qt::UserRole).toString().toStdString();
        hierarchy->setCurrentItem(currentMechanic->child(1));
        require(button("inspectorSection.player") && button("inspectorSection.sprite") &&
            inspector->widget()->findChild<QDoubleSpinBox*>("inspector.movement.speed"),
            "The player must expose its Player, Sprite and Movement components");
        currentMechanic=hierarchyItem(*hierarchy,firstMechanicId);
        hierarchy->setCurrentItem(currentMechanic->child(3));
        require(button("inspectorSection.mapItems"),"Map Items must be a component on an editable Object");
        auto* cameraMenu=studio.findChild<QPushButton*>("hierarchyAdd")->menu();
        QMetaObject::invokeMethod(cameraMenu,"aboutToShow");
        auto* addCamera=cameraMenu->findChild<QAction*>("createMapCamera");
        require(addCamera,"A mechanic can create another camera in Map Items");
        addCamera->trigger();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,firstMechanicId));
        const auto cameraField=[&]{ return inspector->widget()->findChild<QLineEdit*>("inspector..mainCamera"); };
        const auto lock=[&]{ return inspector->widget()->findChild<QToolButton*>("inspectorLock"); };
        auto* picker=inspector->widget()->findChild<QToolButton*>("inspector..mainCamera.pick");
        require(cameraField() && cameraField()->text()=="Camera" && picker &&
                lock() && !lock()->isChecked(),"Main Camera must show the default and offer an object picker");
        bool pickerWorked=false;
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=QApplication::activeModalWidget();
            if (!dialog) return;
            auto* search=dialog->findChild<QLineEdit*>("objectReferenceSearch");
            auto* results=dialog->findChild<QListWidget*>("objectReferenceResults");
            auto* confirm=dialog->findChild<QPushButton*>("objectReferenceAdd");
            if (search && results && confirm) {
                search->setText(QStringLiteral("Map Items / Камера"));
                if (results->count()==1 && confirm->isEnabled()) {
                    pickerWorked=true;
                    confirm->click();
                    return;
                }
            }
            dialog->close();
        });
        picker->click();
        require(pickerWorked && cameraField()->text()==QStringLiteral("Map Items / Камера"),
                "Searching for a nested camera and confirming must update Main Camera");
        lock()->click();
        require(lock()->isChecked(),"The inspector lock should be set");
        const auto dropReference=[&](QTreeWidgetItem* item){
            hierarchy->setCurrentItem(item);
            require(lock()->isChecked() && cameraField() && cameraField()->text()==QStringLiteral("Map Items / Камера"),
                "Selecting a drag source must keep the original mechanic pinned");
            std::unique_ptr<QMimeData> source(hierarchy->model()->mimeData({hierarchy->currentIndex()}));
            require(bool(source),"The hierarchy must provide drag data for scene objects");
            const auto actions=hierarchy->model()->supportedDragActions();
            auto* field=cameraField()->parentWidget();
            const auto point=field->rect().center();
#if QT_VERSION >= QT_VERSION_CHECK(6,12,0)
            QDragEnterEvent enter(QPointF(point),actions,source.get(),Qt::LeftButton,Qt::NoModifier);
#else
            QDragEnterEvent enter(point,actions,source.get(),Qt::LeftButton,Qt::NoModifier);
#endif
            QApplication::sendEvent(field,&enter);
            if (!enter.isAccepted()) return false;
            QDropEvent drop(point,actions,source.get(),Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(field,&drop);
            return drop.isAccepted() && drop.dropAction()==Qt::CopyAction;
        };
        require(!dropReference(hierarchyItem(*hierarchy,firstMechanicId)->child(1)),
                "The Main Camera field must reject objects without a Camera component");
        require(dropReference(hierarchyItem(*hierarchy,cameraId)) && cameraField()->text()=="Camera" &&
                hierarchyItem(*hierarchy,cameraId)->parent()==hierarchyItem(*hierarchy,firstMechanicId),
                "Dropping a camera should set the reference without moving it in the hierarchy");
        lock()->click();
        require(!lock()->isChecked() && !cameraField() && followField(),
                "Unlocking must switch the inspector to the currently selected camera");
        undoSize->trigger();
        undoSize->trigger();
        undoSize->trigger();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,firstMapId));
        auto legacy=firstMap;
        legacy.erase("assetId");
        auto& legacyLayer=legacy["object"]["children"].front();
        legacyLayer["type"]="TileMap2D";
        legacyLayer["tileLayer"].erase("orderInLayers");
        legacyLayer["tileLayer"]["foreground"]=true;
        cn::writeJson(project.asset("Assets/Map/Legacy Layers.map"),legacy);
        const auto compatible=cn::readMapFile(project,"Assets/Map/Legacy Layers.map").at("object");
        require(compatible.at("children").front().at("type")=="Object" &&
                cn::loadMap2D(project,compatible).front.front().name==legacyLayer.at("id"),
                "Old map files must adopt the component and preserve foreground placement");
        auto* summary=inspector->widget()->findChild<QFrame*>("inspectorSummary");
        require(summary && !summary->findChild<QPushButton*>("openMapTools") &&
                !summary->findChild<QPushButton*>("openVisualMapEditor") && !button("storeComponentAs") &&
                !button("inspectorSection.tileMap") && !button("saveMapAsset") &&
                !inspector->widget()->findChild<QLabel*>("mapAssetSaveStatus") &&
                !inspector->widget()->findChild<QLineEdit*>("inspector..ambient"),
                "The Map 2D main component should show map settings without editor shortcuts or save controls");
        auto* autoEditor=button("inspectorSection.autoEditor");
        auto* visualEditorButton=button("openVisualMapEditor");
        require(autoEditor && visualEditorButton && !button("openMapTools") && !button("openTilePalette"),
                "Auto Editor should have one entry point for the visual editor");
        autoEditor->click();
        require(visualEditorButton->parentWidget()->isHidden(),"The Auto Editor component can be collapsed");
        autoEditor->click();
        require(!visualEditorButton->parentWidget()->isHidden(),"The Auto Editor component can be expanded");
        require(canvas->world()->columns==32,"A new map must open immediately");
        add();
        auto secondMap=cn::readJson(project.asset(second));
        mapId=secondMap.at("object").at("id");
        require(cn::readJson(project.asset(first))==firstMap&&hierarchyItem(*hierarchy,mapId),
                "The suffix must advance and preserve the existing map");
        const auto secondMechanicId=hierarchy->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        const auto itemsId=hierarchyItem(*hierarchy,mapId)->parent()->child(3)->data(0,Qt::UserRole).toString().toStdString();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,mapId));
        button("openVisualMapEditor")->click();
        studio.findChild<QAction*>("visualOpenTilePalette")->trigger();
        auto* search=studio.findChild<QLineEdit*>("tilePaletteSearch");
        auto* sets=studio.findChild<QComboBox*>("projectTilesetPicker");
        auto* variants=studio.findChild<QListView*>("projectTileVariants");
        require(search && sets && variants && sets->count()>1 && canvas->world()->atlases.empty(),
                "The palette must list project tilesets before the map attaches them");
        search->setText(QString::fromStdString(fs::path(atlas).parent_path().filename().generic_string()+"/terrain.tsj"));
        require(sets->count()==1 && variants->model()->rowCount()>1,
                "Search should narrow the catalog to the matching atlas and show its tile variants");
        require(QMetaObject::invokeMethod(variants,"clicked",Qt::DirectConnection,Q_ARG(QModelIndex,variants->model()->index(0,0))) &&
                canvas->world()->atlases.size()==1 && canvas->world()->atlases.front().definition==project.asset(atlas),
                "Picking a tile should attach its project atlas");
        search->clear();
        auto* addMenu=studio.findChild<QPushButton*>("hierarchyAdd")->menu();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,itemsId));
        QMetaObject::invokeMethod(addMenu,"aboutToShow");
        addMenu->findChild<QAction*>("createMapObject")->trigger();
        const auto worldItemId=hierarchy->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        require(hierarchyItem(*hierarchy,worldItemId)->parent()==hierarchyItem(*hierarchy,itemsId),
                "A regular object appears under Map Items");
        selectInspectorMenuAction(*button("inspectorAddComponent"),QStringLiteral("Collider 2D"));
        require(canvas->world()->furniture.contains(worldItemId),
                "The map renderer and placement system load items from the sibling branch");
        auto* statesButton=button("editObjectStates");
        require(statesButton,"A map object exposes the state editor");
        bool editedState=false;
        QTimer::singleShot(0,&studio,[&] {
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* editor=dialog->findChild<QPlainTextEdit*>();
            auto* controls=dialog->findChild<QDialogButtonBox*>();
            if (!editor || !controls) { dialog->reject(); return; }
            editor->setPlainText(R"({"state":"hidden","states":[{"id":"visible"},{"id":"hidden","visibility":false}]})");
            editedState=true;
            controls->button(QDialogButtonBox::Save)->click();
        });
        statesButton->click();
        require(editedState && !canvas->world()->furniture.contains(worldItemId),
                "The state inspector previews hidden objects without their collider");
        studio.findChild<QAction*>("undoScene")->trigger();
        require(canvas->world()->furniture.contains(worldItemId),"Undo restores the initial object state");
        studio.findChild<QAction*>("redoScene")->trigger();
        require(!canvas->world()->furniture.contains(worldItemId),"Redo restores the hidden state preview");
        studio.findChild<QAction*>("undoScene")->trigger();
        bool alignmentEdited=false;
        QTimer::singleShot(0,&studio,[&] {
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* editor=dialog->findChild<QPlainTextEdit*>();
            auto* anchor=dialog->findChild<QLineEdit*>("stateSprite.anchorX");
            auto* preview=dialog->findChild<QLabel*>("stateSpritePreview");
            auto* controls=dialog->findChild<QDialogButtonBox*>();
            if (!editor || !anchor || !preview || !controls) { dialog->reject(); return; }
            editor->setPlainText(QString::fromStdString(Json{{"state","broken"},{"states",Json::array({
                {{"id","broken"},{"sprite",{{"asset",relativeImage},{"width",160},{"height",180}}},
                 {"interaction",Json::array({{{"type","set_state"},{"target",worldItemId},{"state","repaired"}}})}},
                {{"id","repaired"},{"sprite",{{"asset",relativeImage},{"width",213},{"height",240}}}}
            })}}.dump()));
            alignmentEdited=!preview->pixmap().isNull() && anchor->isEnabled();
            anchor->setText("80");
            controls->button(QDialogButtonBox::Save)->click();
        });
        button("editObjectStates")->click();
        require(alignmentEdited && canvas->world()->furniture.at(worldItemId).artwork.w==160,
                "The state inspector renders artwork and accepts a numeric anchor");
        studio.findChild<QAction*>("undoScene")->trigger();
        require(canvas->world()->furniture.at(worldItemId).artwork.w!=160,"Undo removes the state artwork edit");
        studio.findChild<QAction*>("redoScene")->trigger();
        require(canvas->world()->furniture.at(worldItemId).artwork.w==160,"Redo restores the state artwork edit");
        const auto itemAt=inspectorPosition(studio);
        selectInspectorMenuAction(*button("inspectorAddComponent"),QStringLiteral("Sprite"));
        auto* anchorMode=inspector->widget()->findChild<QCheckBox*>("inspector.sprite.anchorAtPosition");
        require(anchorMode && !anchorMode->isChecked(),"A regular Sprite can opt into anchored coordinates");
        anchorMode->click();
        const auto anchored=canvas->world()->furniture.at(worldItemId);
        require(anchored.artwork.x==itemAt.x()-80 && anchored.artwork.y==itemAt.y()-180 &&
                anchored.feet().x==itemAt.x() && anchored.feet().y==itemAt.y(),
                "The map canvas previews the authored state about the new Sprite anchor");
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            const double bounds[]{-8,-6,16,8};
            for (int i=0;i<4;++i) {
                auto* field=dialog->findChild<QDoubleSpinBox*>(QStringLiteral("colliderBound%1").arg(i));
                if (!field) { dialog->reject(); return; }
                field->setValue(bounds[i]);
            }
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        });
        button("editColliderBounds")->click();
        const auto edited=canvas->world()->furniture.at(worldItemId);
        require(edited.footprint.x==itemAt.x()-8 && edited.footprint.y==itemAt.y()-6 &&
                edited.footprint.w==16 && edited.footprint.h==8 && edited.artwork.x==anchored.artwork.x,
                "The collider editor changes contact geometry independently of the Sprite anchor");
        studio.findChild<QAction*>("undoScene")->trigger();
        require(canvas->world()->furniture.at(worldItemId).footprint.w==anchored.footprint.w,
                "Undo restores automatic collider bounds");
        studio.findChild<QAction*>("redoScene")->trigger();
        require(canvas->world()->furniture.at(worldItemId).footprint.h==8,"Redo reapplies custom collider bounds");
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,secondMechanicId));
        auto* mechanicGrid=inspector->widget()->findChild<QComboBox*>("inspector..tileSize");
        require(mechanicGrid,"The mechanic exposes the shared grid");
        const auto grid48=mechanicGrid->findText(QStringLiteral("48 × 48"));
        require(grid48>=0,"The mechanic offers a 48 px grid");
        mechanicGrid->setCurrentIndex(grid48);
        QMetaObject::invokeMethod(mechanicGrid,"activated",Qt::DirectConnection,Q_ARG(int,grid48));
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,worldItemId));
        require(canvas->world()->tileWidth==48 && inspectorPosition(studio)==itemAt*3,
                "Map Items keep their cell positions when the parent grid changes");
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,itemsId));
        QMetaObject::invokeMethod(addMenu,"aboutToShow");
        addMenu->findChild<QAction*>("createMapObject")->trigger();
        const auto objectId=hierarchy->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        auto* addComponent=button("inspectorAddComponent");
        require(addComponent,"A regular map object must offer Add Component");
        selectInspectorMenuAction(*addComponent,"Tile Map 2D");
        require(hierarchyItem(*hierarchy,objectId)->isSelected() &&
                hierarchyItem(*hierarchy,objectId)->parent()==hierarchyItem(*hierarchy,mapId) &&
                inspector->widget()->findChild<QDoubleSpinBox*>("inspector.tileLayer.orderInLayers"),
                "Attaching Tile Map 2D must preserve the existing object and expose the component order");
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,mapId));
        button("openVisualMapEditor")->click();
        auto* toolbar=studio.findChild<QToolBar*>("visualMapToolbar");
        require(toolbar,"The visual map editor must expose a toolbar");
        for (auto* action:toolbar->actions()) {
            if (action->isSeparator()) continue;
            auto* control=qobject_cast<QToolButton*>(toolbar->widgetForAction(action));
            require(control && control->toolButtonStyle()==Qt::ToolButtonIconOnly && !action->icon().isNull() &&
                    !action->toolTip().isEmpty() && control->size()==QSize(24,24) && control->iconSize()==QSize(18,18),
                    "Visual map commands must use compact icon-only buttons with tooltips");
        }
        auto* visual=static_cast<MapCanvas*>(studio.findChild<QWidget*>("visualMapCanvas"));
        auto* brushTool=studio.findChild<QAction*>("visualToolBrush");
        auto* mapStatus=studio.findChild<QLabel*>("visualMapInfo");
        auto* mapWarning=studio.findChild<QLabel*>("visualMapWarning");
        require(visual && brushTool && !brushTool->isEnabled() && !studio.findChild<QTreeWidget*>("visualMapLayers"),
                "The editor should show tools and a canvas, with painting disabled on the map root");
        require(mapStatus && mapWarning && !mapWarning->isHidden() && !mapWarning->pixmap().isNull() &&
                mapStatus->text()==QStringLiteral("Выберите в иерархии объект с компонентом Tile Map 2D, чтобы начать на нем рисовать"),
                "The visual editor must display the warning icon and instructions without a selected layer");
        QMetaObject::invokeMethod(addMenu,"aboutToShow");
        addMenu->findChild<QAction*>("createTileMap2D")->trigger();
        QTest::qWait(35);
        const auto layerId=hierarchy->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        require(hierarchyItem(*hierarchy,layerId)->parent()==hierarchyItem(*hierarchy,mapId) &&
                brushTool->isEnabled() &&
                !inspector->widget()->findChild<QLineEdit*>("inspector..asset") &&
                !inspector->widget()->findChild<QLineEdit*>("inspector..mapFile"),
                "The visual editor must use the layer created and selected in the hierarchy");
        const auto layerName=inspector->widget()->findChild<QLineEdit*>("inspector..name")->text();
        require(mapWarning->isHidden() && mapStatus->text()==QStringLiteral("Выбран слой: %1").arg(layerName),
                "The status displays the selected layer name without a warning icon");
        const auto setOrder=[&](int value){
            auto* order=inspector->widget()->findChild<QDoubleSpinBox*>("inspector.tileLayer.orderInLayers");
            require(order,"The layer component must expose Order In Layers");
            order->setValue(value);
            QMetaObject::invokeMethod(order,"editingFinished");
        };
        setOrder(25);
        require(canvas->world()->front.back().name==layerId,"A positive order must render above the earlier foreground layer");
        setOrder(-5);
        require(canvas->world()->back.at(canvas->world()->back.size()-2).name==layerId,
                "Editing the order must immediately sort the layer below the existing zero-order layer");
        inspector->widget()->findChild<QCheckBox*>("inspector.tileLayer.collision")->click();
        auto* brush=studio.findChild<QSpinBox*>("tileBrushGid");
        auto* undo=studio.findChild<QAction*>("undoScene");
        const auto chooseTool=[&](const char* name){
            auto* action=studio.findChild<QAction*>(name);
            require(action && action->isEnabled(),"The selected layer must enable its visual tools");
            action->trigger();
        };
        brush->setValue(1);
        const QPointF cellCenter{72,72},adjacentCenter{120,72};
        const auto target=visual->mapToCanvas(cellCenter).toPoint();
        require(visual->rect().contains(target),"The new map's target tile should be visible");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,target);
        const auto tileId=layerId+"/1,1";
        require(hierarchyItem(*hierarchy,tileId) &&
                canvas->world()->back.at(canvas->world()->back.size()-2).cells[33]==1 && canvas->world()->wallCollision.size()==1 &&
                canvas->world()->wallCollision.front().x==48 && canvas->world()->wallCollision.front().w==48 &&
                cn::readJson(sceneFile)==original && cn::readJson(project.asset(second))==secondMap,
                "A brush stroke creates an unsaved Tile 2D in the hierarchy and the rendered layer");
        const auto adjacent=visual->mapToCanvas(adjacentCenter).toPoint();
        chooseTool("visualToolRectangle");
        QTest::mousePress(visual,Qt::LeftButton,Qt::NoModifier,target);
        QTest::mouseMove(visual,adjacent);
        QTest::mouseRelease(visual,Qt::LeftButton,Qt::NoModifier,adjacent);
        require(hierarchyItem(*hierarchy,layerId+"/2,1"),"A rectangle must add the adjacent tile");
        brush->setValue(2);
        chooseTool("visualToolFill");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,target);
        const auto& filled=canvas->world()->back.at(canvas->world()->back.size()-2).cells;
        require(filled[33]==2 && filled[34]==2 && filled[32]==0,"Fill replaces a connected region of matching tiles");
        brush->setValue(1);
        chooseTool("visualToolSample");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,target);
        require(brush->value()==2,"The eyedropper must pick the tile from the active layer");
        undo->trigger();
        undo->trigger();
        require(!hierarchyItem(*hierarchy,layerId+"/2,1"),"Undo must restore the fill and rectangle independently");
        chooseTool("visualToolSelect");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,target);
        QTest::keyClick(visual,Qt::Key_Delete);
        require(!hierarchyItem(*hierarchy,tileId) && hierarchyItem(*hierarchy,layerId),"Delete removes selected cells, preserving the layer");
        undo->trigger();
        chooseTool("visualToolErase");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,target);
        require(!hierarchyItem(*hierarchy,tileId)&&canvas->world()->back.at(canvas->world()->back.size()-2).cells[33]==0,
                "The eraser removes the Tile 2D object");
        undo->trigger();
        require(hierarchyItem(*hierarchy,tileId),"One undo restores the erased tile");
        chooseTool("visualToolHand");
        QTest::mousePress(visual,Qt::LeftButton,Qt::NoModifier,target);
        QTest::mouseMove(visual,target+QPoint(15,12));
        QTest::mouseRelease(visual,Qt::LeftButton,Qt::NoModifier,target+QPoint(15,12));
        require(visual->mapToCanvas(cellCenter).toPoint()!=target && hierarchyItem(*hierarchy,tileId),
                "The hand tool pans the view independently of map edits");
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,tileId));
        require(inspector->widget()->findChild<QPushButton*>("inspectorTileTexture"),
                "A painted object exposes its Tile 2D component");
        selectInspectorMenuAction(*button("inspectorAddComponent"),QStringLiteral("Smart Tile 2D"));
        bool configured=false;
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* add=dialog->findChild<QPushButton*>("smartTileAddRule");
            auto* right=dialog->findChild<QPushButton*>("smartTileNeighbor4");
            auto* frames=dialog->findChild<QListWidget*>("smartTileFrames");
            if (!add || !right || !frames) { dialog->reject(); return; }
            add->click();
            right->click();
            bool picked=false;
            QTimer::singleShot(0,dialog,[&]{
                auto* picker=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!picker || picker==dialog) return;
                auto* tiles=picker->findChild<QListView*>("smartTileAtlasTiles");
                if (!tiles || tiles->model()->rowCount()<2) { picker->reject(); return; }
                tiles->setCurrentIndex(tiles->model()->index(1,0));
                picked=true;
                picker->accept();
            });
            QMetaObject::invokeMethod(frames,"itemDoubleClicked",Qt::DirectConnection,Q_ARG(QListWidgetItem*,frames->item(0)));
            configured=picked;
            dialog->accept();
        });
        auto* rulesButton=button("inspectorSmartTileRules");
        require(rulesButton,"Smart Tile 2D can be added from the inspector");
        rulesButton->click();
        require(configured,"The smart tile editor supports neighbor conditions and the atlas picker");
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,layerId));
        chooseTool("visualToolSample");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,visual->mapToCanvas(cellCenter).toPoint());
        chooseTool("visualToolBrush");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,visual->mapToCanvas(adjacentCenter).toPoint());
        require(canvas->world()->back.at(canvas->world()->back.size()-2).displayedTile(33,0)==2,
                "The visual editor updates the original tile after painting its neighbor");
        undo->trigger();
        require(canvas->world()->back.at(canvas->world()->back.size()-2).displayedTile(33,0)==1,
                "Undoing a neighbor stroke restores the base appearance");
        studio.findChild<QAction*>("redoScene")->trigger();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,secondMechanicId));
        resizeMap("mapWidth",36);
        resizeMap("mapHeight",28);
        studio.findChild<QAction*>("saveScene")->trigger();
        const auto saved=cn::readJson(sceneFile);
        const auto* map=cn::findMap2D(saved.at("objects"),mapId);
        if (!map || map->at("mapFile")!=second || map->contains("children") ||
            cn::sceneMap(saved)->at("id")!=cn::sceneMap(original)->at("id")) {
            const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
            throw std::runtime_error("Scene save should store the map reference without duplicating its hierarchy\n"+
                                     (console?console->toPlainText().right(2000).toStdString():std::string{}));
        }
        const auto stored=cn::readMapFile(project,second).at("object");
        const auto resized=cn::loadMap2D(project,stored);
        require(resized.columns==36 && resized.rows==28,"Saving stores the final map dimensions in its asset");
        const auto* savedItems=cn::findNode(saved.at("objects"),itemsId);
        require(savedItems && cn::findNode(savedItems->at("children"),worldItemId) &&
                !cn::findNode(stored.at("children"),worldItemId),
                "Map Items are persisted in the scene outside the tile map file");
        const auto* layer=cn::findNode(stored.at("children"),layerId);
        const auto* tile=cn::findNode(stored.at("children"),tileId);
        const auto* sampled=cn::findNode(stored.at("children"),layerId+"/2,1");
        require(tile && tile->at("type")=="Object" && tile->contains("tile") &&
                sampled && sampled->at("smartTile")==tile->at("smartTile") &&
                layer && layer->at("type")=="Object" && layer->at("tileLayer").at("orderInLayers")==-5,
                "The map stores tile components on regular objects and the eyedropper copies smart rules");
        const auto loaded=project.readScene("interactions");
        const auto world=cn::loadSceneMap2D(project,loaded.at("objects"),*cn::findSceneMap(loaded.at("objects"),mapId));
        const auto& loadedLayer=world.back.at(world.back.size()-2);
        const auto tileSlot=world.columns+1;
        const auto diskScene=cn::readText(sceneFile);
        const auto editReference=[&](bool visible,int opacity,bool chooseImage) {
            QTimer::singleShot(0,&studio,[&,visible,opacity,chooseImage]{
                auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog) return;
                if (chooseImage)
                    dialog->findChild<QLineEdit*>("referenceSourcePath")->setText(QString::fromStdString(image.string()));
                dialog->findChild<QSpinBox*>("referenceOpacity")->setValue(opacity);
                dialog->findChild<QCheckBox*>("referenceVisible")->setChecked(visible);
                dialog->findChild<QCheckBox*>("referenceShowTiles")->setChecked(false);
                auto* grid=dialog->findChild<QComboBox*>("referenceGrid");
                grid->setCurrentIndex(grid->findData(48));
                dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            });
            studio.findChild<QPushButton*>("visualMapReference")->click();
        };
        editReference(true,60,true);
        studio.findChild<QAction*>("saveScene")->trigger();
        const auto sidecar=project.root()/".cnovels/MapReferences/interactions.json";
        const auto reference=cn::readJson(sidecar).at(mapId);
        require(reference.at("opacity")==.6 && reference.at("visible")==true &&
                cn::fs::is_regular_file(project.asset(reference.at("referenceImage"))) && cn::readText(sceneFile)==diskScene,
                "The reference image and its settings save exclusively to Studio data");
        editReference(false,30,false);
        undo->trigger();
        studio.findChild<QAction*>("saveScene")->trigger();
        require(cn::readJson(sidecar).at(mapId)==reference,"One Undo restores reference visibility and opacity");
        studio.findChild<QAction*>("redoScene")->trigger();
        studio.findChild<QAction*>("saveScene")->trigger();
        require(cn::readJson(sidecar).at(mapId).at("visible")==false && cn::readText(sceneFile)==diskScene,
                "Redo and saving reference settings leave the game scene bytes intact");

        visual->frameMap();
        hierarchy->setCurrentItem(hierarchyItem(*hierarchy,worldItemId));
        studio.findChild<QPushButton*>("visualObjectBrush")->click();
        auto* objectTool=studio.findChild<QComboBox*>("visualObjectTool");
        const auto selectObjectTool=[&](int index){
            objectTool->setCurrentIndex(index);
            QMetaObject::invokeMethod(objectTool,"activated",Qt::DirectConnection,Q_ARG(int,index));
        };
        const auto stroke=[&](QPointF from,QPointF to) {
            const auto start=visual->mapToCanvas(from).toPoint(),finish=visual->mapToCanvas(to).toPoint();
            require(visual->rect().contains(start) && visual->rect().contains(finish),"The object gesture fits on the canvas");
            QTest::mousePress(visual,Qt::LeftButton,Qt::NoModifier,start);
            QTest::mouseMove(visual,finish);
            QTest::mouseRelease(visual,Qt::LeftButton,Qt::NoModifier,finish);
        };
        const auto objectsBefore=canvas->world()->furniture.size();
        selectObjectTool(2);
        stroke({72,120},{504,120});
        require(canvas->world()->furniture.size()==objectsBefore+10,"One gesture adds a row of ten objects");
        undo->trigger();
        require(canvas->world()->furniture.size()==objectsBefore,"One Undo removes the entire row");
        studio.findChild<QAction*>("redoScene")->trigger();
        selectObjectTool(5);
        stroke({72,120},{120,120});
        studio.findChild<QPushButton*>("visualObjectCopy")->click();
        stroke({72,264},{72,264});
        studio.findChild<QPushButton*>("visualObjectPaste")->click();
        require(canvas->world()->furniture.size()==objectsBefore+12,"Paste adds the two objects copied in the zone");
        studio.findChild<QAction*>("saveScene")->trigger();
        const auto placedScene=project.readScene("interactions");
        const auto& placed=placedScene.at("objects");
        const auto newId=worldItemId+"-stamp-1-2-copy-copy";
        const auto* pasted=cn::findNode(placed,newId);
        require(pasted && pasted->at("states").front().at("interaction").front().at("target")==newId &&
                cn::findNode(placed,worldItemId),"Copying a zone keeps originals and remaps internal action targets");
        require(loadedLayer.cells[tileSlot]==1 && loadedLayer.displayedTile(tileSlot,0)==2 && world.furniture.contains(worldItemId),
                "Reloading composes saved tiles and the separate scene items into one playable world");
        auto preview=loaded;
        auto* previewMap=cn::findNode(preview.at("objects"),mapId);
        (*previewMap)["backgroundColor"]="#FF123456";
        cn::loadSceneMapFiles(project,preview);
        require(cn::findNode(preview.at("objects"),mapId)->at("backgroundColor")=="#FF123456",
                "Play can use an edited map snapshot inside the mechanic without reloading its saved map");
        require(studio.close(),"The saved map and scene should close cleanly");
    }
    StudioWindow reopened;
    reopened.openProject(project.manifest,"interactions");
    auto* tree=reopened.findChild<QTreeWidget*>("sceneHierarchy");
    tree->setCurrentItem(hierarchyItem(*tree,mapId));
    const auto& reopenedWorld=*sceneCanvas(reopened,"interactions")->world();
    require(reopenedWorld.columns==36 && reopenedWorld.rows==28 && reopenedWorld.tileWidth==48 &&
        reopenedWorld.back.at(reopenedWorld.back.size()-2).cells[reopenedWorld.columns+1]==1,
            "Opening the saved scene should reload the native map contents");
}

void componentFilesWorkflow(const fs::path& starter) {
    using cn::studio::qt::StudioWindow;
    QTemporaryDir directory;
    require(directory.isValid(),"Component transfer requires a temporary project");
    const auto root=fs::path(directory.path().toStdU16String());
    const auto project=cn::Project::create(root,"Components",starter);
    const auto sceneId=project.data.at("startup").at("scene").get<std::string>();
    StudioWindow studio;
    studio.openProject(project.manifest,sceneId);
    studio.show();
    QTest::qWait(35);
    auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
    auto* inspector=studio.findChild<QScrollArea*>("studioInspector");
    const auto base=[&]{ return inspector->widget()->findChild<QFrame*>("inspectorSummary"); };
    tree->setCurrentItem(tree->topLevelItem(0));
    auto* icons=base()->findChild<QComboBox*>("inspector..editorIcon");
    require(icons && icons->count()==10 && base()->findChild<QLineEdit*>("inspector..name") &&
            base()->findChild<QCheckBox*>("inspector..enabled"),"Scene places its common controls in the first component");
    inspector->widget()->findChild<QPushButton*>("addInspectorTopDownMechanic")->click();
    const auto owner=cn::readMapFile(project,"Assets/Map/Map2D.map").at("object").at("id").get<std::string>();
    auto* grid=base()->findChild<QComboBox*>("inspector..tileSize");
    require(grid && grid->count()==cn::maxTileSize-cn::minTileSizeOverride+2,
            "Top Down Mechanic exposes the supported sizes and the map default");
    const auto grid64=grid->findText(QStringLiteral("64 × 64"));
    require(grid64>=0,"The mechanic offers a 64 px grid");
    grid->setCurrentIndex(grid64);
    QMetaObject::invokeMethod(grid,"activated",Qt::DirectConnection,Q_ARG(int,grid64));
    auto* world=sceneCanvas(studio,sceneId);
    require(world->world() && world->world()->tileWidth==64,"Changing the mechanic's grid updates the map");
    auto* color=base()->findChild<QLineEdit*>("inspector..gridColor");
    color->setText("#80224466");
    color->setModified(true);
    QMetaObject::invokeMethod(color,"editingFinished");
    require(world->world()->gridColor.a==128 && world->world()->gridColor.g==68,"Grid color preserves alpha");
    tree->setCurrentItem(hierarchyItem(*tree,owner));
    require(!base()->findChild<QComboBox*>("inspector..tileSize"),"Map 2D inherits the grid from the mechanic");

    auto* lighting=inspector->widget()->findChild<QCheckBox*>("inspector..lighting");
    if (lighting->isChecked()) lighting->click();
    auto* save=studio.findChild<QAction*>("saveScene");
    save->trigger();
    inspector->widget()->findChild<QPushButton*>("openVisualMapEditor")->click();
    QTest::qWait(25);
    auto* visual=static_cast<cn::studio::qt::MapCanvas*>(studio.findChild<QWidget*>("visualMapCanvas"));
    const auto pixel=[&](auto& canvas) {
        return canvas.grab().toImage().pixelColor(canvas.mapToCanvas({104,104}).toPoint());
    };
    const auto original=pixel(*world);
    const auto visualOriginal=pixel(*visual);
    const auto chooseColor=[&](bool confirm) {
        auto* background=base()->findChild<QLineEdit*>("inspector..backgroundColor");
        auto* swatch=background->parentWidget()->findChild<QPushButton*>("inspectorColor");
        bool live=false;
        QTimer::singleShot(0,swatch,[&]{
            auto* dialog=qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->setCurrentColor(QColor("#de4321"));
            const bool first=pixel(*world)==QColor("#de4321") && pixel(*visual)==QColor("#de4321");
            dialog->setCurrentColor(QColor("#80407ca8"));
            live=first && pixel(*world)!=original && pixel(*world)!=QColor("#de4321") &&
                pixel(*visual)!=visualOriginal && pixel(*visual)!=QColor("#de4321") && !save->isEnabled();
            if (confirm) {
                QTimer::singleShot(500,dialog,&QDialog::reject);
                QTest::keyClick(dialog,Qt::Key_Return);
            }
            else dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
        });
        swatch->click();
        require(live,"Both canvases must preview successive colors without modifying the document");
    };
    chooseColor(false);
    require(pixel(*world)==original && pixel(*visual)==visualOriginal && !save->isEnabled(),
            "Cancelling must restore the original colors and keep the scene clean");
    chooseColor(true);
    require(world->world()->floor.a==128 && world->world()->floor.b==168 && save->isEnabled(),
            "Enter must commit the selected color and alpha");
    studio.findChild<QAction*>("undoScene")->trigger();
    require(pixel(*world)==original && pixel(*visual)==visualOriginal && !save->isEnabled(),
            "A single Undo must restore the color before the picker opened");
    static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"))->close({"visual-map"});

    const auto saveAs=[&](const fs::path& file,const std::function<void()>& invoke) {
        fs::create_directories(file.parent_path());
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->setDirectory(QString::fromStdU16String(file.parent_path().u16string()));
            dialog->selectFile(QString::fromStdU16String(file.filename().u16string()));
            QMetaObject::invokeMethod(dialog,"accept");
        });
        invoke();
        if (!fs::is_regular_file(file)) {
            const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
            throw std::runtime_error("Save As did not write "+file.filename().string()+
                                     (console?"\n"+console->toPlainText().right(2000).toStdString():std::string{}));
        }
    };
    const auto savedMap=project.asset("Assets/Map/Test.map");
    tree->setCurrentItem(tree->topLevelItem(0));
    saveAs(savedMap,[&]{ hierarchyAction(*tree,owner,"saveMapAs"); });
    require(cn::readMapFile(project,"Assets/Map/Test.map").at("object").at("id")==owner &&
            cn::readJson(savedMap).at("object").contains("tileGrid"),
            "Map Save As must write a single map with its complete grid and hierarchy");

    auto alternative=cn::readMapFile(project,"Assets/Map/Test.map");
    alternative["assetId"]=cn::studio::newMapAssetId();
    alternative["object"]["children"].push_back({{"id","from-map-file"},{"type","Object"},{"name","Object from the map file"}});
    cn::writeJson(project.asset("Assets/Map/Alternative.map"),alternative);
    tree->setCurrentItem(hierarchyItem(*tree,owner));
    auto* background=base()->findChild<QLineEdit*>("inspector..backgroundColor");
    background->setText("#FF123456");
    background->setModified(true);
    QMetaObject::invokeMethod(background,"editingFinished");
    const auto switchMap=[&](QMessageBox::StandardButton decision) {
        bool confirmed=false;
        auto* binding=base()->findChild<QLineEdit*>("inspector..mapFile");
        require(binding,"Only Map 2D exposes the file binding");
        QTimer::singleShot(0,&studio,[&]{
            if (auto* warning=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                confirmed=true;
                warning->button(decision)->click();
            }
        });
        binding->setText("Assets/Map/Alternative.map");
        binding->setModified(true);
        QMetaObject::invokeMethod(binding,"editingFinished");
        require(confirmed,"Replacing a map with unsaved edits asks before discarding them");
    };
    switchMap(QMessageBox::Cancel);
    require(!hierarchyItem(*tree,"from-map-file") && world->world()->floor.r==0x12,
            "Cancelling a map replacement preserves the previous file and draft");
    switchMap(QMessageBox::Discard);
    require(hierarchyItem(*tree,"from-map-file") && world->world()->floor.r==0,
            "Replacing the Map 2D file rebuilds its object tree and restores saved settings");
    studio.findChild<QAction*>("undoScene")->trigger();
    require(!hierarchyItem(*tree,"from-map-file") && world->world()->floor.r==0x12,
            "Undo restores the previous map binding with its unsaved changes");

    const auto transfer=[&](const fs::path& file) {
        QMimeData data;
        data.setUrls({QUrl::fromLocalFile(QString::fromStdU16String(file.u16string()))});
        const auto point=tree->visualItemRect(tree->topLevelItem(0)).center();
#if QT_VERSION >= QT_VERSION_CHECK(6,12,0)
        QDragEnterEvent enter(QPointF(point),Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
#else
        QDragEnterEvent enter(point,Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
#endif
        QApplication::sendEvent(tree->viewport(),&enter);
        QDropEvent drop(point,Qt::CopyAction,&data,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(),&drop);
        require(enter.isAccepted() && drop.isAccepted(),"Hierarchy must accept a component file drop");
    };
    const auto external=root/"Transfer.map2d.json";
    constexpr auto missing="Assets/Map/absent.tmj";
    cn::writeJson(external,{{"schema",1},{"component","Map2D"},
        {"object",{{"id","transferred-map"},{"type","Map2D"},{"name","Imported room"},{"asset",missing},
                   {"children",Json::array({{{"id","transferred-chest"},{"type","Object"},{"name","Chest"}}})}}},
        {"editorFolders",{{"transferred-storage",{{"owner","transferred-map"},{"parent","transferred-map"},
                     {"members",Json::array({"transferred-chest"})},{"name","Storage"}}}}}});
    transfer(external);
    auto* broken=hierarchyItem(*tree,"transferred-map");
    auto* chest=hierarchyItem(*tree,"transferred-chest");
    const auto* warning=inspector->widget()->findChild<QLabel*>("inspectorMissingFiles");
    require(broken && chest && chest->parent()->text(0)=="Storage" && !broken->icon(0).isNull() &&
            broken->toolTip(0).contains(missing) && warning && warning->text().contains(missing) &&
            studio.findChild<QPlainTextEdit*>("studioConsole")->toPlainText().contains(missing),
            "Missing map files must leave the hierarchy intact and report the path in all three views");
    transfer(external);
    auto* copiedChest=hierarchyItem(*tree,"transferred-chest-copy");
    require(hierarchyItem(*tree,"transferred-map-copy") && copiedChest && copiedChest->parent()->text(0)=="Storage",
            "Importing a second copy remaps the object and folder references");

    const auto canvasFile=root/"Transfer.canvas.json";
    constexpr auto layout="Assets/UI/Restored.rml";
    cn::writeJson(canvasFile,{{"schema",1},{"component","Interface"},
        {"object",{{"id","transferred-canvas"},{"type","Interface"},{"name","Imported canvas"},{"asset",layout}}},
        {"primary",{{"path",layout},{"source","<rml><head></head><body><div id=\"sample\">Text</div></body></rml>"}}}});
    transfer(canvasFile);
    require(hierarchyItem(*tree,"transferred-canvas") && fs::is_regular_file(project.asset(layout)) &&
            base()->findChild<QLineEdit*>("inspector..asset"),"A Canvas drop restores the embedded layout and its inspector");
    tree->setCurrentItem(tree->topLevelItem(0));
    const auto sceneFile=project.asset("Assets/Scenes/Renamed.scene");
    saveAs(sceneFile,[&]{
        auto* button=base()->findChild<QPushButton*>("storeComponentAs");
        require(button,"Scene offers Save As in its main component");
        button->click();
    });
    require(cn::Project::open(project.manifest).scenePath(sceneId)==sceneFile &&
            cn::findNode(cn::readJson(sceneFile).at("objects"),"transferred-canvas"),
            "Scene Save As binds the manifest to the file containing the hierarchy");
    auto& workspace=*static_cast<Workspace*>(studio.findChild<QWidget*>("studioWorkspace"));
    const auto [sceneTitle,sceneIcon]=workspaceTab(workspace,"scene:"+sceneId);
    require(sceneTitle=="Renamed.scene" && sceneIcon.isNull(),"Save As updates the filename and clears the modified marker");
}

void createCatalogFixture(const fs::path& packages,const fs::path& novel,const fs::path& font) {
    const auto writeImage=[](const fs::path& path,int width,int height) {
        QImage image(width,height,QImage::Format_ARGB32);
        image.fill(QColor(84,146,173));
        require(image.save(QString::fromStdU16String(path.u16string())),"Write a catalog fixture image");
    };
    const auto makePackage=[&](const std::string& publisher,const std::string& id,const std::string& title) {
        const auto version=packages/publisher/id/"1.0.0";
        const auto content=version/"Content";
        fs::create_directories(content);
        cn::writeJson(version/"package.json",{{"schema",1},{"publisher",publisher},{"id",id},
            {"version","1.0.0"},{"title",title},{"description","Test package"},{"license","Test fixture"},
            {"itemCount",1},{"preview","preview.png"}});
        cn::writeText(version/"LICENSE.txt","Synthetic assets for engine tests.");
        writeImage(content/"preview.png",32,32);
        return content;
    };
    const auto tiles=makePackage("Fixture","Tiles","Test Tiles");
    for (const auto* name:{"Base","Sample"}) {
        const auto folder=tiles/name;
        fs::create_directories(folder);
        writeImage(folder/"terrain.png",32,32);
        cn::writeJson(folder/"terrain.tsj",{{"name",name},{"tilewidth",16},{"tileheight",16},
            {"image","terrain.png"},{"imagewidth",32},{"imageheight",32},{"tilecount",4},{"columns",2}});
    }
    const auto furniture=makePackage("Fixture","Furniture","Test Furniture");
    writeImage(furniture/"bed.png",48,64);
    cn::writeJson(furniture/"bed.furniture",{{"schema",1},{"name","Test Bed"},{"placement","floor"},
        {"defaultView","front"},{"footprint",{3,3}},{"solid",true},
        {"views",{{"front",{{"image","Assets/Asset-Store/Fixture/Furniture/bed.png"},
            {"width",48},{"height",64},{"footprint",{3,3}},{"offset",{0,-16}}}}}}});
    const auto fonts=makePackage("Fixture","Font","Test Font");
    fs::copy_file(font,fonts/"Fixture.ttf");
    fs::copy_file(font.parent_path()/"Montserrat-OFL.txt",fonts.parent_path()/"LICENSE.txt",fs::copy_options::overwrite_existing);
    makePackage("C-Novel","Steam-Publishing","Test Steam");
    const auto achievements=makePackage("C-Novel","Achievements","Test Achievements");
    auto achievementsManifest=cn::readJson(achievements.parent_path()/"package.json");
    achievementsManifest["components"]={{"achievements",1}};
    cn::writeJson(achievements.parent_path()/"package.json",achievementsManifest);

    const auto versionRoot=packages/"C-Novel/Visual-Novel";
    const auto preview=versionRoot/"0.4.0";
    fs::create_directories(versionRoot);
    fs::create_directory(preview);
    fs::copy(novel,preview/"Content",fs::copy_options::recursive);
    fs::rename(preview/"Content/LICENSE.txt",preview/"LICENSE.txt");
    fs::remove(preview/"Content/package.json");
    auto manifest=cn::readJson(novel/"package.json");
    const auto content=preview/"Content";
    const std::string script="Chapter/interactive.novel.in";
    cn::writeText(content/script,"label start:\n    input scene.player_name \"Your name?\"\n    \"Welcome.\"\n");
    std::vector<std::string> additions{script};
    for (const auto& [source,destination]:{
            std::pair{"UI/story.ui","UI/interactive-story.ui"},
            std::pair{"Prefabs/portraits-novel-screen.prefab","Prefabs/interactive-portraits-screen.prefab"},
            std::pair{"Prefabs/phone-novel-screen.prefab","Prefabs/interactive-phone-screen.prefab"}}) {
        fs::copy_file(content/source,content/destination);
        additions.emplace_back(destination);
    }
    manifest["title"]="Test Visual Novel";
    manifest["additions"]["0.3.0"]=Json::array();
    const auto previousVersions=manifest.at("additions");
    for (auto& paths:manifest["additions"])
        for (const auto& addition:additions) paths.push_back(addition);
    manifest["version"]="0.4.0";
    cn::writeJson(preview/"package.json",manifest);

    for (const auto& [version,paths]:previousVersions.items()) {
        const auto previous=versionRoot/version;
        fs::copy(preview,previous,fs::copy_options::recursive);
        const auto previousContent=previous/"Content";
        const auto removeFixtureFile=[&](const std::string& file) {
            const auto path=previousContent/file;
            fs::remove(path);
            for (auto directory=path.parent_path();directory!=previousContent && fs::is_empty(directory);
                 directory=directory.parent_path())
                fs::remove(directory);
        };
        for (const auto& file:paths) removeFixtureFile(file.get<std::string>());
        for (const auto& addition:additions) removeFixtureFile(addition);
        auto previousManifest=manifest;
        previousManifest["version"]=version;
        previousManifest.erase("additions");
        cn::writeJson(previous/"package.json",previousManifest);
    }
}

void assetStoreWorkflow(const fs::path& starter,const fs::path& font,const fs::path& engineStarter) {
    using namespace cn::studio;
    QTemporaryDir directory;
    require(directory.isValid(),"Asset Store test directory must be available");
    const auto root=fs::path(directory.path().toStdU16String());
    const auto project=cn::Project::create(root,"Catalog Project",starter);
    const auto packages=root/"Packages";
    fs::create_directory(packages);
    const auto emptyCatalog=assetCatalog({},packages);
    require(emptyCatalog.packages.empty() && emptyCatalog.errors.empty(),"An empty local catalog is valid");
    const auto novel=cn::studio::qt::resourceRoot()/"Tutorials/VisualNovel/Assets/Asset-Store/C-Novel/Visual-Novel";
    createCatalogFixture(packages,novel,font);
    const auto gameplayFixtures=engineStarter.parent_path().parent_path()/"Tests/Fixtures/Gameplay-Packages";
    for (const auto* name:{"Inventory","Container-World","Construction"})
        fs::copy(gameplayFixtures/name,packages/"C-Novel"/name,fs::copy_options::recursive);
    const auto previousCatalog=qgetenv("CNOVELS_ASSET_CATALOG");
    qputenv("CNOVELS_ASSET_CATALOG",QString::fromStdU16String(packages.u16string()).toUtf8());
    const auto restoreCatalog=qScopeGuard([&]{
        if (previousCatalog.isNull()) qunsetenv("CNOVELS_ASSET_CATALOG");
        else qputenv("CNOVELS_ASSET_CATALOG",previousCatalog);
    });
    const auto catalog=assetCatalog({},packages);
    require(catalog.errors.empty() && catalog.packages.size()==9,"Discover all test packages in the local catalog");
    const auto inventory=std::ranges::find(catalog.packages,std::string("Inventory"),&AssetPackage::id);
    require(inventory!=catalog.packages.end(),"The Inventory sample should appear in Asset Store");
    const auto before=cn::readText(project.manifest);

    {
        const auto empty=cn::Project::create(root,"Empty Tiles",starter);
        require(importAssetPackage(empty,*inventory) && cn::readContainerCatalog(empty).items.contains("cne.inventory.token"),
                "Installing Inventory should register its Item assets in a new project");
        StudioWindow studio;
        studio.openProject(empty.manifest,"interactions");
        studio.show();
        studio.findChild<QPushButton*>("addInspectorTopDownMechanic")->click();
        auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
        tree->setCurrentItem(tree->currentItem()->child(2));
        studio.findChild<QPushButton*>("openVisualMapEditor")->click();
        studio.findChild<QAction*>("visualOpenTilePalette")->trigger();
        auto* sets=studio.findChild<QComboBox*>("projectTilesetPicker");
        auto* openStore=studio.findChild<QPushButton*>("tilePaletteAssetStore");
        require(sets && sets->count()==0 && openStore && openStore->isVisible(),
                "An empty palette must offer a path to the Asset Store");
        openStore->click();
        const auto* filter=studio.findChild<QCheckBox*>("assetStoreTilesOnly");
        auto* packs=studio.findChild<QListWidget*>("assetStorePackages");
        require(filter && filter->isChecked() && packs && packs->isVisible(),
                "The empty palette must open the Asset Store with its tile filter selected");
        const auto package=std::ranges::find(catalog.packages,std::string("Tiles"),&AssetPackage::id);
        require(package!=catalog.packages.end() && importAssetPackage(empty,*package),
                "The local package must import into the empty project");
        studio.findChild<QAction*>("visualOpenTilePalette")->trigger();
        require(sets->count()>0 && sceneCanvas(studio,"interactions")->world()->atlases.empty(),
                "Imported atlases should appear in the project palette without attaching them all to the map");

        qt::AssetStorePanel cleanStore({},packages);
        cleanStore.setProject(&empty);
        cleanStore.show();
        auto* cleanCards=cleanStore.findChild<QListWidget*>("assetStorePackages");
        const auto cards=cleanCards->findItems("Container World",Qt::MatchExactly);
        require(cards.size()==1 && !cn::hasContainerWorldPackage(empty),"A new project offers the Container World package");
        cleanCards->setCurrentItem(cards.front());
        cleanStore.findChild<QPushButton*>("assetStoreImport")->click();
        require(cn::hasContainerWorldPackage(empty),"Asset Store must enable Container World in the current project");
        cleanStore.hide();

        auto* mechanic=tree->currentItem()->parent();
        tree->setCurrentItem(mechanic->child(3));
        auto* creation=studio.findChild<QPushButton*>("hierarchyAdd")->menu();
        QMetaObject::invokeMethod(creation,"aboutToShow");
        creation->findChild<QAction*>("createMapObject")->trigger();
        const auto chestId=tree->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        selectInspectorMenuAction(*studio.findChild<QPushButton*>("inspectorAddComponent"),"Container");
        selectInspectorMenuAction(*studio.findChild<QPushButton*>("inspectorAddComponent"),"Container World");
        require(studio.findChild<QDoubleSpinBox*>("inspector.container.capacity") &&
                studio.findChild<QDoubleSpinBox*>("inspector.containerWorld.reach"),
                "Installed components must appear with editable parameters in the Inspector");
        studio.findChild<QAction*>("saveScene")->trigger();
        auto authored=empty.readScene("interactions");
        const auto* chest=cn::findNode(authored.at("objects"),chestId);
        require(chest && chest->contains("container") && chest->contains("containerWorld"),
                "Studio must round-trip both components through the scene format");

        const auto prefab=empty.asset("Assets/StorageChest.prefab");
        cn::writeJson(prefab,cn::prefabFromObject(*chest));
        auto* browser=studio.findChild<QTreeView*>("projectAssets");
        const auto instantiate=[&]{
            auto* menu=assetMenu(*browser,prefab);
            auto* command=menu->findChild<QAction*>("useAssetOnMap");
            require(command && command->isEnabled(),"A Container prefab must be placeable on the map");
            menu->close();
            command->trigger();
            return tree->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        };
        const auto first=instantiate(),second=instantiate();
        require(first!=second,"Prefab placements must receive unique object IDs");
        studio.findChild<QAction*>("saveScene")->trigger();
        authored=empty.readScene("interactions");
        const auto catalog=cn::readWorldContainerCatalog(empty);
        const auto containerId=[&](const std::string& id) {
            return cn::objectContainerId("interactions",*cn::findNode(authored.at("objects"),id));
        };
        require(containerId(first)!=containerId(second) && catalog.containers.contains(containerId(first)) &&
                catalog.containers.contains(containerId(second)),
                "Two placements of the same prefab must create independent Containers");
    }

    {
        const auto example=cn::Project::create(root,"Construction Example",starter);
        const auto construction=std::ranges::find(catalog.packages,std::string("Construction"),&AssetPackage::id);
        require(construction!=catalog.packages.end() && !cn::hasConstructionPackage(example),
                "A clean project can select Construction separately");
        const auto library=root/"Construction Library";
        qt::AssetStorePanel store({},packages);
        store.setProject(&example);
        store.show();
        auto* cards=store.findChild<QListWidget*>("assetStorePackages");
        auto* install=store.findChild<QPushButton*>("assetStoreImport");
        cards->setCurrentItem(cards->findItems("Construction",Qt::MatchExactly).front());
        install->click();
        require(cn::hasConstructionPackage(example) && !cn::hasContainerWorldPackage(example),
                "Construction installs without Container World");
        const auto folder=example.asset(construction->projectFolder());
        const auto blueprint=folder/"garden-bench.blueprint";
        auto authored=cn::readJson(blueprint);
        authored["name"]="Author's bench";
        cn::writeJson(blueprint,authored);

        const auto next=library/"C-Novel/Construction/0.1.1";
        fs::create_directories(next.parent_path());
        fs::copy(construction->directory,next,fs::copy_options::recursive);
        auto manifest=cn::readJson(next/"package.json");
        manifest["version"]="0.1.1";
        cn::writeJson(next/"package.json",manifest);
        cn::writeText(next/"Content/changes.txt","New example notes");
        qt::AssetStorePanel updateStore({},library);
        updateStore.setProject(&example);
        updateStore.show();
        auto* versions=updateStore.findChild<QListWidget*>("assetStorePackages");
        versions->setCurrentItem(versions->findItems("Construction",Qt::MatchExactly).front());
        auto* update=updateStore.findChild<QPushButton*>("assetStoreImport");
        require(update->isEnabled(),"A compatible Construction update must be available in the Store");
        update->click();
        require(cn::readJson(folder/"package.json").at("version")=="0.1.1" &&
                cn::readJson(blueprint)==authored && cn::readText(folder/"changes.txt")=="New example notes",
                "Construction updates add files and preserve author edits");
        require(!update->isEnabled(),"Installing the same version twice must be unnecessary");

        StudioWindow studio;
        studio.openProject(example.manifest,"interactions");
        studio.show();
        studio.findChild<QPushButton*>("addInspectorTopDownMechanic")->click();
        auto* tree=studio.findChild<QTreeWidget*>("sceneHierarchy");
        auto* items=tree->currentItem()->child(3);
        require(items,"A new Top Down Mechanic contains a Map Items branch");
        const auto itemsId=items->data(0,Qt::UserRole).toString().toStdString();
        auto* creation=studio.findChild<QPushButton*>("hierarchyAdd")->menu();
        const auto place=[&] {
            tree->setCurrentItem(hierarchyItem(*tree,itemsId));
            QMetaObject::invokeMethod(creation,"aboutToShow");
            auto* action=creation->findChild<QAction*>("createMapObject");
            require(action,"Map Items must offer a world object for Construction");
            action->trigger();
            return tree->currentItem()->data(0,Qt::UserRole).toString().toStdString();
        };
        const auto zoneId=place();
        selectInspectorMenuAction(*studio.findChild<QPushButton*>("inspectorAddComponent"),"Build Zone");
        const auto deskId=place();
        selectInspectorMenuAction(*studio.findChild<QPushButton*>("inspectorAddComponent"),"Build Desk");
        studio.findChild<QAction*>("saveScene")->trigger();
        const auto scene=example.readScene("interactions");
        const auto* zone=cn::findNode(scene.at("objects"),zoneId);
        const auto* desk=cn::findNode(scene.at("objects"),deskId);
        require(zone && desk && zone->at("buildZone").at("materials")=="" &&
                desk->at("buildDesk").at("zone")==zoneId,
                "The example can be authored with both installed components in a clean project");
    }

    qt::AssetStorePanel panel({},packages);
    panel.setProject(&project);
    panel.show();
    auto* list=panel.findChild<QListWidget*>("assetStorePackages");
    auto* import=panel.findChild<QPushButton*>("assetStoreImport");
    require(list && import && std::size_t(list->count())==catalog.packages.size(),
            "Qt must list all supplied packages");
    const auto tiles=std::ranges::find(catalog.packages,std::string("Tiles"),&AssetPackage::id);
    panel.showTilesets();
    require(tiles!=catalog.packages.end() &&
            list->findItems(QString::fromStdString(tiles->title),Qt::MatchExactly).size()==1 &&
            list->findItems("Test Font",Qt::MatchExactly).empty(),
            "The Store filter must show tile packages and exclude packages without atlases");
    auto* fontsOnly=panel.findChild<QCheckBox*>("assetStoreFontsOnly");
    require(fontsOnly,"The native Store must have a font filter");
    fontsOnly->setChecked(true);
    require(!panel.findChild<QCheckBox*>("assetStoreTilesOnly")->isChecked() &&
            list->count()==1 && list->findItems("Test Font",Qt::MatchExactly).size()==1,
            "The font filter must show only font packages");
    fontsOnly->setChecked(false);
    for (int row=0; row<list->count(); ++row) {
        list->setCurrentRow(row);
        require(import->isEnabled(),"A package that is absent should be importable");
        QTest::mouseClick(import,Qt::LeftButton);
        const auto& package=catalog.packages.at(row);
        require(!import->isEnabled() && packageState(project,package)==PackageState::Imported,
                "The Asset Store must record an imported package in the project");
        const auto destination=project.asset(package.projectFolder());
        require(fs::is_regular_file(destination/"LICENSE.txt"),"Every imported pack must carry its license");
        unsigned fonts=0;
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
            } else if (entry.path().extension()==".ttf" || entry.path().extension()==".otf") {
                ++fonts;
                const QRawFont face(QString::fromStdU16String(entry.path().u16string()),24);
                require(face.isValid(),"An imported project font must be readable");
                for (const auto ch : QStringLiteral("Пойдём домой. Let's go home."))
                    require(face.supportsCharacter(ch),"The imported font must cover both specimen lines");
            }
        }
        if (package.id=="Font") {
            require(fonts==1,"Each font package must import exactly one project font");
            require(cn::readText(destination/"LICENSE.txt")==cn::readText(package.directory/"LICENSE.txt"),
                    "The author license must accompany the imported font");
        }
        const auto userFile=destination/"My-Notes.txt";
        cn::writeText(userFile,"author edits");
        require(!importAssetPackage(project,package) && cn::readText(userFile)=="author edits",
                "Reimporting a pack should keep the existing author files");
    }
    require(cn::readText(project.manifest)==before,"Import must not rewrite the game project manifest");
    const auto inventoryItems=cn::readContainerCatalog(project);
    const auto& token=inventoryItems.items.at("cne.inventory.token");
    require(token.stackLimit==64 && token.icon==inventory->projectFolder()+"/token.png" && token.worldSprite==token.icon,
            "The same packaged Item should be available with its assets in an existing project");

    {
        const auto pack=std::ranges::find(catalog.packages,std::string("Steam-Publishing"),&AssetPackage::id);
        require(pack!=catalog.packages.end(),"The Steam Publishing package must be available locally");
        StudioWindow studio;
        studio.openProject(project.manifest,"interactions");
        studio.show();
        studio.findChild<QAction*>("openAssetStore")->trigger();
        auto* list=studio.findChild<QListWidget*>("assetStorePackages");
        const auto achievements=std::ranges::find(catalog.packages,std::string("Achievements"),&AssetPackage::id);
        require(achievements!=catalog.packages.end(),"The Achievements package must be available locally");
        const auto gameCards=list->findItems(QString::fromStdString(achievements->title),Qt::MatchExactly);
        require(gameCards.size()==1,"The Store must show the Achievements package");
        list->setCurrentItem(gameCards.front());
        auto* editAchievements=studio.findChild<QPushButton*>("assetStoreConfigureAchievements");
        require(editAchievements && editAchievements->isVisible(),"The imported package must offer game achievement settings");
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* table=dialog->findChild<QTableWidget*>("projectAchievements");
            if (table) {
                table->insertRow(0);
                table->setItem(0,0,new QTableWidgetItem("ending.first"));
                dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
            }
            if (dialog->isVisible()) dialog->reject();
        });
        editAchievements->click();
        const auto game=cn::Project::open(project.manifest).data;
        require(!game.contains("steam") && game.at("variables").at("achievement_ending_first")==false &&
                !game.at("modules").at("achievements").at("entries").at("ending.first").contains("steam"),
                "Game achievements must work without Steam settings");
        const auto cards=list->findItems(QString::fromStdString(pack->title),Qt::MatchExactly);
        require(cards.size()==1,"The Store must show the Steam Publishing package");
        list->setCurrentItem(cards.front());
        auto* configure=studio.findChild<QPushButton*>("assetStoreConfigureSteam");
        require(configure && configure->isVisible(),"The imported package must offer Steam settings");
        bool configured=false;
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* app=dialog->findChild<QLineEdit*>("steamAppId");
            auto* slug=dialog->findChild<QLineEdit*>("steamSaveProfileId");
            auto* table=dialog->findChild<QTableWidget*>("steamAchievements");
            if (app && slug && table && table->rowCount()==1) {
                app->setText("1234560");
                slug->setText("catalog-project");
                table->setItem(0,2,new QTableWidgetItem("ACH_FIRST_ENDING"));
                dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
                configured=!dialog->isVisible();
            }
            if (!configured) dialog->reject();
        });
        configure->click();
        const auto data=cn::Project::open(project.manifest).data;
        require(configured && data.at("steam").at("appId")==1234560 &&
                data.at("variables")==game.at("variables") && data.at("modules")==game.at("modules") &&
                data.at("steam").at("achievements").at("ending.first")=="ACH_FIRST_ENDING",
                "Studio must save the Steam mapping separately from the game achievement");
    }

    const auto selectNovelCard=[&](StudioWindow& studio){
        studio.findChild<QAction*>("openAssetStore")->trigger();
        auto* list=studio.findChild<QListWidget*>("assetStorePackages");
        const auto cards=list->findItems("Test Visual Novel",Qt::MatchExactly);
        require(cards.size()==1,"The Store must show the latest official Visual Novel package");
        list->setCurrentItem(cards.front());
    };
    const auto startChapter=[&](StudioWindow& studio,QMessageBox::StandardButton answer){
        selectNovelCard(studio);
        auto* create=studio.findChild<QPushButton*>("assetStoreCreateNovel");
        auto* install=studio.findChild<QPushButton*>("assetStoreImport");
        if (install->isEnabled()) install->click();
        require(create && create->isVisible(),"The installed Preview offers Create Novel");
        QTimer::singleShot(0,&studio,[answer]{
            if (auto* message=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                message->button(answer)->click();
        });
        create->click();
    };
    {
        StudioWindow studio;
        const auto previousScene=project.readScene("interactions");
        auto configured=cn::Project::open(project.manifest);
        const auto authorPause=configured.asset("Assets/UI/author-pause.ui");
        const auto authorMarkup="<rml version=\"2\" role=\"rpg\" input=\"modal\"><body>Author Pause</body></rml>";
        cn::writeText(authorPause,authorMarkup);
        configured.data["pauseMenu"]="Assets/UI/author-pause.ui";
        cn::writeJson(configured.manifest,configured.data);
        studio.openProject(project.manifest,"interactions");
        studio.show();
        startChapter(studio,QMessageBox::No);
        const auto after=cn::Project::open(project.manifest);
        require(after.startupScene()==project.startupScene() && after.readScene("interactions")==previousScene &&
                after.data.at("pauseMenu")==configured.data.at("pauseMenu") &&
                after.data.at("scenes").contains("visual_novel_menu") && cn::prepareProject(after).at("ok")==true,
                "Creating a chapter in a game must preserve its starting scene, menu binding, and existing scene");
        auto* browser=studio.findChild<QTreeView*>("projectAssets");
        const auto prefab=after.asset(cn::visualNovelPackage.folder()+"/Prefabs/pause-novel-menu.prefab");
        const auto folder=QString::fromStdU16String(prefab.parent_path().u16string());
        const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
        require(QTest::qWaitFor([&]{return model->index(folder).isValid();},3000),"Menu prefabs must be listed in Assets");
        browser->setRootIndex(model->index(folder));
        const auto usePause=[&](QMessageBox::StandardButton answer){
            auto* menu=assetMenu(*browser,prefab);
            auto* action=menu->findChild<QAction*>("useNovelMenuPrefab");
            require(action,"The Assets context menu must recognize a menu prefab");
            QTimer::singleShot(0,&studio,[answer]{
                if (auto* dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) dialog->button(answer)->click();
            });
            QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center());
        };
        usePause(QMessageBox::Cancel);
        require(cn::Project::open(project.manifest).data==after.data,"Cancel must preserve the bound author menu");
        usePause(QMessageBox::Yes);
        const auto replaced=cn::Project::open(project.manifest);
        auto expected=after.data;
        expected["pauseMenu"]="Assets/UI/Novel-Menus/novel_pause/screen.ui";
        require(replaced.data==expected && replaced.readScene("interactions")==previousScene &&
                cn::readText(authorPause)==authorMarkup && cn::prepareProject(replaced).at("ok")==true,
                "Only the requested binding may change, preserving Steam metadata, RPG scenes, and the original pause file");
        browser->setRootIndex(model->index(folder));
        auto* menu=assetMenu(*browser,prefab.parent_path()/"main-novel-menu.prefab");
        auto* action=menu->findChild<QAction*>("useNovelMenuPrefab");
        require(action,"The main menu prefab must expose its scene creation action");
        QTimer::singleShot(0,&studio,[]{
            if (auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                auto* start=dialog->findChild<QComboBox*>("novelMenuStart");
                if (start) { start->setCurrentText("visual_novel_phone"); dialog->accept(); }
                else dialog->reject();
            }
        });
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center());
        const auto created=cn::Project::open(project.manifest);
        require(created.startupScene()==after.startupScene() && created.data.at("scenes").contains("novel_main") &&
                cn::readText(created.asset("Assets/UI/Novel-Menus/novel_main/screen.ui")).find("new_game visual_novel_phone")!=std::string::npos,
                "A main menu prefab must create a separate scene using the selected story and preserve the current startup by default");
    }
    {
        const auto clean=cn::Project::create(root,"Preview Novel","Preview-Novel",engineStarter,true);
        StudioWindow studio;
        studio.openProject(clean.manifest);
        studio.show();
        startChapter(studio,QMessageBox::Yes);
        const auto first=cn::Project::open(clean.manifest);
        require(first.startupScene()=="visual_novel_menu" && first.data.contains("saveMenu") &&
                first.data.contains("packageName") && first.validate().empty() &&
                first.data.at("scenes").contains("visual_novel_portraits") &&
                first.data.at("scenes").contains("visual_novel_phone"),
                "A new Starter project must have all three screens and its save menus");
        for (const auto* id:{"visual_novel_phone","visual_novel_portraits"}) {
            const auto objects=first.readScene(id).at("objects");
            const auto* novel=cn::findNode(objects,"story");
            const auto* view=novel?cn::novelViewCanvas(objects,*novel):nullptr;
            require(view && novel->at("asset")=="Assets/Novels/visual_novel/story.novel" &&
                    view->at("novelView").at("cast")=="Assets/Novels/visual_novel/Casts/window.novel-cast.json",
                    "The alternate layouts must share the chapter's scenario and editable cast");
        }
        const auto story=first.asset("Assets/Novels/visual_novel/story.novel");
        cn::writeText(story,cn::readText(story)+"\n# An author edit.\n");
        startChapter(studio,QMessageBox::No);
        const auto second=cn::Project::open(clean.manifest);
        const auto prepared=cn::prepareProject(second);
        require(second.startupScene()==first.startupScene() && second.data.at("scenes").contains("visual_novel_2_ending") &&
                second.data.at("variables").contains("visual_novel_2_light_on") && prepared.at("ok")==true &&
                cn::readText(story).ends_with("# An author edit.\n"),
                "Creating another chapter must use distinct IDs and preserve the author's first chapter");
        const auto installed=second.asset(cn::visualNovelPackage.manifest());
        const auto savedPackage=cn::readText(installed);
        fs::remove(installed);
        const auto missing=cn::prepareProject(second);
        require(missing.at("ok")==true,"The new chapter must export by its resource links without a Store manifest");
        auto incompatible=Json::parse(savedPackage);
        incompatible["components"]["visualNovel"]=2;
        cn::writeJson(installed,incompatible);
        const auto wrongApi=cn::prepareProject(second);
        require(wrongApi.at("ok")==true,"Store compatibility is checked when creating a chapter, not when exporting it");
        cn::writeText(installed,savedPackage);

        auto standalone=cn::Project::open(clean.manifest);
        const auto addMenu=[&](const std::string& role,const NovelMenuTargets& targets){
            const auto file=standalone.asset(cn::visualNovelPackage.folder()+"/Prefabs/"+role+"-novel-menu.prefab");
            return installNovelMenu(standalone,cn::readNovelMenuPrefab(standalone.root(),file,cn::readJson(file)),targets,"unused-profile");
        };
        for (const auto& [role,field]:std::map<std::string,std::string>{{"pause","pauseMenu"},{"saves","saveMenu"},
                                                                     {"settings","settingsMenu"},{"history","historyMenu"}}) {
            const auto previous=standalone.data.at(field).get<std::string>();
            const auto old=cn::readText(standalone.asset(previous));
            const auto added=addMenu(role,{{},{},previous});
            require(added.scene.empty() && fs::is_regular_file(added.layout.parent_path()/"menus.rcss") &&
                    standalone.asset(standalone.data.at(field).get<std::string>())==added.layout &&
                    cn::readText(standalone.asset(previous))==old,
                    "Installing a project menu must create an editable layout with its stylesheet and preserve the old file");
        }
        const auto main=addMenu("main",{"visual_novel_phone",{},{},true});
        const auto ending=addMenu("ending",{"visual_novel_phone",main.scene,{}});
        require(main.scene=="novel_main" && ending.scene=="novel_ending" &&
                standalone.startupScene()==main.scene &&
                cn::readText(ending.layout).find("data-action=\"load_scene novel_main\"")!=std::string::npos &&
                standalone.data.at("packageName")==first.data.at("packageName") && cn::prepareProject(standalone).at("ok")==true,
                "Standalone screens must resolve their actions, preserve the profile, and validate for export");
    }
    {
        const auto previousRoot=root/"PreviewCatalog";
        const auto previous=previousRoot/"C-Novel/Visual-Novel/0.1.0";
        fs::create_directories(previous.parent_path());
        fs::copy(packages/"C-Novel/Visual-Novel/0.1.0",previous,fs::copy_options::recursive);
        const auto older=assetCatalog(previousRoot,{});
        const auto priorBetaRoot=root/"BetaCatalog";
        const auto priorBeta=priorBetaRoot/"C-Novel/Visual-Novel/0.2.0";
        fs::create_directories(priorBeta.parent_path());
        fs::copy(packages/"C-Novel/Visual-Novel/0.2.0",priorBeta,fs::copy_options::recursive);
        const auto previousBeta=assetCatalog(priorBetaRoot,{});
        const auto beta=std::ranges::find(catalog.packages,std::string("Visual-Novel"),&AssetPackage::id);
        require(older.errors.empty() && older.packages.size()==1 && previousBeta.errors.empty() && previousBeta.packages.size()==1 &&
                beta!=catalog.packages.end() && beta->version=="0.4.0","All package versions must be independently installable");
        const auto previewContent=previous/"Content";
        const auto betaContent=beta->directory/"Content";
        for (const auto& entry:fs::recursive_directory_iterator(previewContent)) if (entry.is_regular_file())
            require(cn::readText(entry.path())==cn::readText(betaContent/entry.path().lexically_relative(previewContent)),
                    "Beta cannot alter a file already shipped in Preview");
        for (const auto& entry:fs::recursive_directory_iterator(priorBeta/"Content")) if (entry.is_regular_file())
            require(cn::readText(entry.path())==cn::readText(betaContent/entry.path().lexically_relative(priorBeta/"Content")),
                    "The new version cannot replace files from the preceding Beta");

        auto legacy=cn::Project::create(root,"Preview Upgrade","Preview-Upgrade",
                                      engineStarter,true);
        require(importAssetPackage(legacy,older.packages.front()) && packageState(legacy,*beta)==PackageState::UpdateAvailable,
                "An installed Preview should offer an additive update");
        createNovelChapter(legacy,true,"preview-upgrade");
        const auto scenario=legacy.asset("Assets/Novels/visual_novel/story.novel");
        const auto markup=legacy.asset("Assets/Novels/visual_novel/UI/story.ui");
        const auto authorStory=cn::readText(scenario)+"\n# Author scenario.\n";
        const auto authorMarkup=cn::readText(markup)+"<!-- Author Canvas -->\n";
        const auto authorTemplate=legacy.asset(beta->projectFolder()+"/UI/story.ui");
        cn::writeText(scenario,authorStory);
        cn::writeText(markup,authorMarkup);
        cn::writeText(authorTemplate,authorMarkup);
        const auto manifest=cn::readText(legacy.manifest);
        const auto collision=legacy.asset(beta->projectFolder()+"/UI/phone.ui");
        cn::writeText(collision,"Author already owns this path");
        bool rejected=false;
        try { importAssetPackage(legacy,*beta); }
        catch (const std::exception& error) { rejected=std::string(error.what()).find("UI/phone.ui")!=std::string::npos; }
        require(rejected && packageState(legacy,*beta)==PackageState::UpdateAvailable &&
                cn::readText(collision)=="Author already owns this path" &&
                !fs::exists(legacy.asset(beta->projectFolder()+"/Casts")),
                "An occupied addition must leave every package file and its version untouched");
        fs::remove(collision);

        StudioWindow studio;
        studio.openProject(legacy.manifest);
        studio.show();
        selectNovelCard(studio);
        auto* install=studio.findChild<QPushButton*>("assetStoreImport");
        require(install && install->isEnabled(),"The Store should offer the update for Preview");
        install->click();
        require(packageState(legacy,*beta)==PackageState::Imported && !install->isEnabled() &&
                !importAssetPackage(legacy,*beta) && cn::readText(legacy.manifest)==manifest &&
                cn::readText(authorTemplate)==authorMarkup && cn::readText(markup)==authorMarkup &&
                cn::readText(scenario)==authorStory && cn::prepareProject(legacy).at("ok")==true,
                "Updating must keep edited files and the existing chapter, and a repeated import must be a no-op");
        for (const auto* name:{"phone","portraits"}) {
            const auto prefab=legacy.asset(beta->projectFolder()+"/Prefabs/"+name+"-novel-screen.prefab");
            const auto screen=cn::readNovelScreenPrefab(legacy.root(),prefab,cn::readJson(prefab));
            require(screen.layout==beta->projectFolder()+"/UI/"+name+".ui" &&
                    screen.cast==beta->projectFolder()+"/Casts/window.novel-cast.json",
                    "Additive updates must install both complete prefabs and their cast");
        }
        const auto betaProject=cn::Project::create(root,"Beta Menu Upgrade",starter);
        require(importAssetPackage(betaProject,previousBeta.packages.front()) &&
                packageState(betaProject,*beta)==PackageState::UpdateAvailable && importAssetPackage(betaProject,*beta) &&
                fs::is_regular_file(betaProject.asset(beta->projectFolder()+"/Prefabs/ending-novel-menu.prefab")),
                "The preceding Beta must update directly to the new menu prefabs");
        const auto menuBetaRoot=root/"MenuBetaCatalog";
        const auto menuBeta=menuBetaRoot/"C-Novel/Visual-Novel/0.3.0";
        fs::create_directories(menuBeta.parent_path());
        fs::copy(packages/"C-Novel/Visual-Novel/0.3.0",menuBeta,fs::copy_options::recursive);
        const auto menuCatalog=assetCatalog(menuBetaRoot,{});
        auto upgrade=cn::Project::create(root,"Interactive Beta Upgrade",starter);
        require(menuCatalog.errors.empty() && menuCatalog.packages.size()==1 &&
                importAssetPackage(upgrade,menuCatalog.packages.front()),"Visual Novel 0.3.0 must remain installable");
        createNovelChapter(upgrade,true,"interactive-upgrade");
        const auto generated=upgrade.asset("Assets/Novels/visual_novel/story.novel");
        const auto edited=cn::readText(generated)+"\n# This older chapter is already being edited.\n";
        cn::writeText(generated,edited);
        require(importAssetPackage(upgrade,*beta) && cn::readText(generated)==edited && cn::prepareProject(upgrade).at("ok")==true,
                "Updating 0.3.0 must preserve the older generated chapter and its resources");
        createNovelChapter(upgrade,false,"interactive-upgrade");
        require(cn::readText(upgrade.asset("Assets/Novels/visual_novel_2/story.novel")).find("input scene.player_name")!=std::string::npos &&
                cn::prepareProject(upgrade).at("ok")==true,"The upgraded package must generate another chapter in the same project");
    }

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
        store->revealInProject(inventory->projectFolder());
        const auto itemFile=project.asset(inventory->projectFolder()+"/sample-token.item");
        auto* itemMenu=assetMenu(*browser,itemFile);
        auto* openItem=itemMenu->findChild<QAction*>("openProjectAsset");
        require(openItem,"The asset menu must allow opening an Item");
        QTimer::singleShot(0,&studio,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            auto* name=dialog->findChild<QLineEdit*>("itemName");
            auto* stack=dialog->findChild<QSpinBox*>("itemStackLimit");
            auto* buttons=dialog->findChild<QDialogButtonBox*>();
            if (!name || !stack || !buttons) { dialog->reject(); return; }
            name->setText(QStringLiteral("Edited token"));
            stack->setValue(12);
            buttons->button(QDialogButtonBox::Save)->click();
        });
        QTest::mouseClick(itemMenu,Qt::LeftButton,Qt::NoModifier,itemMenu->actionGeometry(openItem).center());
        const auto edited=cn::readContainerCatalog(project).items.at("cne.inventory.token");
        require(edited.name=="Edited token" && edited.stackLimit==12,
                "Studio edits an imported Item while retaining its ID");
        QTest::mouseClick(all,Qt::LeftButton);
        require(model->fileName(browser->rootIndex())=="Assets" && !all->isVisible(),
                "The author must be able to return to the project's complete Assets folder");
    }


    const std::string atlas="Assets/Asset-Store/Fixture/Tiles/Sample/terrain.tsj";
    const std::string bed="Assets/Asset-Store/Fixture/Furniture/bed.furniture";
    const auto blank=project.asset("Assets/Maps/asset-store-test.tmj");
    cn::writeJson(blank,{{"width",32},{"height",18},{"tilewidth",16},{"tileheight",16},
                        {"tilesets",Json::array({{{"firstgid",1},
                            {"source","../Asset-Store/Fixture/Tiles/Base/terrain.tsj"}}})},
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
        auto* visualEditor=studio.findChild<QWidget*>("visualMapEditor");
        auto* visualBrush=studio.findChild<QAction*>("visualToolBrush");
        auto* hand=studio.findChild<QAction*>("visualToolHand");
        auto* visual=static_cast<MapCanvas*>(studio.findChild<QWidget*>("visualMapCanvas"));
        require(openVisual&&visualEditor&&visualBrush&&hand&&visual,"The manual map needs a visual editor");
        openVisual->click();
        QTest::qWait(40);
        require(visualEditor->window()==&studio && workspace.layout().groupWith("visual-map") &&
                !visualBrush->isEnabled() && hand->isEnabled() && !layer->isVisible(),
                "The visual editor requires an authored layer and retains navigation on legacy maps");
        const auto start=visual->mapToCanvas({136,72}).toPoint();
        require(visual->rect().contains(start),"Frame the manual map");
        QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,start);
        require(!save->isEnabled()&&visual->world()->front.front().cells[136]==0,
                "Clicking without a component selection cannot paint a legacy layer");
        dragTab(workspace,"visual-map",studio.mapToGlobal(QPoint(studio.width()+45,studio.height()/2)));
        auto* floating=visualEditor->window();
        require(floating!=&studio&&floating->isWindow()&&hand->isEnabled()&&visual->world(),
                "The visual editor must use the same detached window as any other tab");
        floating->move(studio.geometry().topRight()+QPoint(35,0));
        drop(workspace,"visual-map",workspace.layout().groupWith("scene:interactions"),DropZone::Center);
        require(visualEditor->window()==&studio&&visual->world()&&hand->isEnabled(),
                "Redocking the visual editor must preserve its map and tools");
        workspace.close({"visual-map"});

        tree->setCurrentItem(hierarchyItem(*tree,"test-bed"));
        require(!layer->isEnabled(),"Selecting an object must disable tile painting");
        QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,tile);
        require(!save->isEnabled() && canvas->world()->back.front().cells[136]==1,
                "An open palette must not paint in object mode");
    }

    newMapAssetWorkflow(project,atlas);
    const auto& package=*std::ranges::find(catalog.packages,std::string("Furniture"),&AssetPackage::id);
    const auto localRoot=root/"Library";
    const auto local=localRoot/package.publisher/package.id/"1.1.0";
    fs::create_directories(local.parent_path());
    fs::copy(package.directory,local,fs::copy_options::recursive);
    auto manifest=cn::readJson(local/"package.json");
    manifest["version"]="1.1.0";
    cn::writeJson(local/"package.json",manifest);
    const auto newer=assetCatalog(packages,localRoot);
    const auto selected=std::ranges::find(newer.packages,package.id,&AssetPackage::id);
    require(newer.errors.empty() && selected!=newer.packages.end() && selected->version=="1.1.0" && !selected->bundled,
            "A newer locally stored package should appear without keeping a duplicate entry");
    require(packageState(project,*selected)==PackageState::Conflict,
            "A different version should not replace files in an imported package");
    const auto fresh=cn::Project::create(root,"Fresh Project",starter);
    cn::writeText(local/"Content/package.json","conflicting package file");
    bool rejected=false;
    try { importAssetPackage(fresh,*selected); }
    catch (const std::exception&) { rejected=true; }
    require(rejected && !fs::exists(fresh.asset(package.projectFolder())),
            "An import that fails after copying content must not expose a partial package");
}

void frameProfilerWorkflow(const fs::path& starter,const fs::path& font) {
    using namespace cn::studio::qt;
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for profiling");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("Settings"));
    const auto root=fs::path(directory.path().toStdU16String());
    const auto project=cn::Project::create(root,"Frame Profiler Test",starter);
    const auto fontTarget=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
    fs::create_directories(fontTarget.parent_path());
    if (!fs::exists(fontTarget)) fs::copy_file(font,fontTarget);

    const auto scenePath=project.scenePath("medical-ward");
    auto scene=cn::readJson(scenePath);
    auto* hud=cn::findNode(scene.at("objects"),"hud");
    require(hud,"The medical ward must have a HUD");
    (*hud)["asset"]="Assets/UI/hud.ui";
    cn::writeJson(scenePath,scene);

    StudioWindow studio(root);
    studio.openProject(project.manifest,"medical-ward");
    studio.show();
    auto* play=studio.findChild<QAction*>("playScene");
    auto* stop=studio.findChild<QAction*>("stopPlayer");
    auto* open=studio.findChild<QAction*>("openFrameProfiler");
    auto* game=studio.findChild<QWidget*>("studioGameView");
    require(play && stop && open && game,"Studio must expose Play and the frame profiler");
    const auto wait=[](auto ready,int timeout) {
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
            if (ready()) loop.quit();
        });
        poll.start(15);
        QTimer::singleShot(timeout,&loop,&QEventLoop::quit);
        if (!ready()) loop.exec();
        return ready();
    };
    play->trigger();
    require(wait([&]{ return game->property("hasFrame").toBool(); },4000),
            "The lit medical ward must render in Game View");
    open->trigger();
    auto* panel=studio.findChild<QDialog*>("frameProfiler");
    require(panel && panel->isVisible(),"The frame profiler dialog must open");
    auto* record=panel->findChild<QPushButton*>("recordFrameProfile");
    auto* save=panel->findChild<QPushButton*>("saveFrameProfile");
    auto* load=panel->findChild<QPushButton*>("openFrameProfile");
    auto* graph=panel->findChild<QWidget*>("profilerFrameGraph");
    auto* peak=panel->findChild<QPushButton*>("selectProfilePeak");
    auto* timings=panel->findChild<QTableWidget*>("frameProfileTimings");
    require(record && save && load && graph && peak && timings && record->isEnabled(),
            "Game View must enable frame recording");
    record->click();
    require(!record->isEnabled() && wait([&]{ return save->isEnabled(); },10000),
            "Studio must receive the completed Game View recording");

    const auto fileDialog=[&](const fs::path& file,QPushButton* button) {
        QTimer::singleShot(0,panel,[&]{
            auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            dialog->setDirectory(QString::fromStdU16String(file.parent_path().u16string()));
            dialog->selectFile(QString::fromStdU16String(file.filename().u16string()));
            QMetaObject::invokeMethod(dialog,"accept");
        });
        button->click();
    };
    const auto embeddedPath=root/"game-view.json";
    fileDialog(embeddedPath,save);
    const auto embedded=cn::readJson(embeddedPath);
    const auto& frames=embedded.at("frames");
    require(embedded.at("source")=="game-view" && embedded.at("scene")=="medical-ward" && frames.size()>1,
            "Studio must save a multi-frame Game View recording for the selected scene");
    const auto measured=[](const Json& frame) {
        return frame.at("lightingMs").get<double>()>0. && frame.at("lights").get<int>()>0 &&
               frame.at("lightDrawMs").get<double>()>0. && frame.at("lightCompositeMs").get<double>()>0. &&
               frame.at("rmlLayoutMs").get<double>()>0. && frame.at("rmlRenderMs").get<double>()>0.;
    };
    require(std::ranges::any_of(frames,[&](const Json& frame) {
        return measured(frame) && frame.at("previewBytes").get<int>()>0 &&
               frame.at("readbackMs").get<double>()>0. && frame.at("encodeMs").get<double>()>0. &&
               frame.at("writeMs").get<double>()>0. && frame.value("decodeMs",0.)>0. &&
               frame.value("paintMs",0.)>0.;
    }),"The same Game View frame must contain light, UI, transfer, decode and paint timings");
    const auto checkGraph=[&](const Json& rows) {
        const auto peakFrame=std::ranges::max_element(rows,{},[](const Json& row){ return row.at("totalMs").get<double>(); });
        QTest::mouseClick(graph,Qt::LeftButton,Qt::NoModifier,QPoint(49,graph->height()/2));
        require(graph->property("selectedFrame").toULongLong()==rows.front().at("frame").get<qulonglong>(),
                "Clicking the graph must select the corresponding frame");
        peak->click();
        require(graph->property("selectedFrame").toULongLong()==peakFrame->at("frame").get<qulonglong>() &&
                timings->rowCount()>10 && timings->item(2,1),
                "Peak selection must display that frame's timing breakdown");
        return *peakFrame;
    };
    const auto embeddedPeak=checkGraph(frames);
    stop->trigger();
    require(wait([&]{ return !stop->isEnabled() && !game->property("hasFrame").toBool(); },4000),
            "Stopping Play must clear the Game View while retaining its recording");

    const auto playerPath=root/"standalone.json";
    QProcess player;
    auto program=QCoreApplication::applicationDirPath()+"/cnovels_player";
#ifdef Q_OS_WIN
    program+=".exe";
#endif
    player.start(program,{"--project",QString::fromStdU16String(project.manifest.u16string()),
        "--scene","medical-ward","--expect-scene","medical-ward",
        "--profile-output",QString::fromStdU16String(playerPath.u16string())});
    require(player.waitForFinished(9000) && player.exitStatus()==QProcess::NormalExit && player.exitCode()==0,
            "The standalone Player must complete a frame recording");
    const auto standalone=cn::readJson(playerPath);
    require(standalone.at("source")=="player" && standalone.at("scene")==embedded.at("scene") &&
            standalone.at("width")==embedded.at("width") && standalone.at("height")==embedded.at("height"),
            "Both captures must be of the same scene and output size");
    const auto& standaloneFrames=standalone.at("frames");
    require(std::ranges::any_of(standaloneFrames,measured) &&
            std::ranges::all_of(standaloneFrames,[](const Json& frame) {
                return frame.at("previewBytes")==0 && !frame.contains("decodeMs");
            }),"Standalone frames must contain light and UI timings with no preview transfer");
    fileDialog(playerPath,load);
    const auto summary=panel->findChild<QLabel*>("frameProfileSummary");
    require(summary && summary->text().startsWith(QStringLiteral("Отдельный Player")),
            "Studio must identify the imported Player capture");
    const auto standalonePeak=checkGraph(standaloneFrames);
    std::cout << "medical-ward, 960x540: Game View " << frames.size() << " frames, peak " << embeddedPeak.dump()
              << "; standalone " << standaloneFrames.size() << " frames, peak " << standalonePeak.dump() << '\n';
}

void gameplayTutorialWorkflow(const fs::path& font) {
    using namespace cn::studio::qt;
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for the tutorial");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("Settings"));
    const auto projects=fs::path(directory.path().toStdU16String())/"Projects";
    StudioWindow studio(projects);
    studio.show();
    auto* tutorial=studio.findChild<QAction*>("openTurnBasedBattleTutorial");
    require(tutorial,"Studio must expose the turn-based tutorial");
    tutorial->trigger();
    studio.findChild<QPushButton*>("submitProjectCreation")->click();
    const auto project=cn::Project::open(projects/"Turn-Based-Battle");
    require(project.validate().empty(),"The tutorial project must validate");
    const auto target=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
    fs::create_directories(target.parent_path());
    fs::copy_file(font,target);

    const auto script=project.asset("Assets/Scripts/duel.lua");
    const auto original=cn::readText(script);
    auto* browser=studio.findChild<QTreeView*>("projectAssets");
    const auto* model=browser?qobject_cast<QFileSystemModel*>(browser->model()):nullptr;
    require(model,"The Assets view must expose the Lua file");
    const auto folder=QString::fromStdU16String(script.parent_path().u16string());
    require(QTest::qWaitFor([&]{ return model->index(folder).isValid(); },3000),"Studio must list the Scripts folder");
    browser->expand(model->index(folder));
    auto* menu=assetMenu(*browser,script);
    auto* open=menu->findChild<QAction*>("openProjectAsset");
    require(open,"Opening a Lua asset must show its editor");
    menu->close();
    open->trigger();
    auto* editor=studio.findChild<QWidget*>("assetEditor");
    auto* source=editor?editor->findChild<QPlainTextEdit*>("assetSource"):nullptr;
    auto* check=editor?editor->findChild<QPushButton*>("validateLuaGameplay"):nullptr;
    require(source && check,"The Lua editor must expose gameplay validation");
    require(source->find(QStringLiteral("The guard prepares a heavy thrust.")),"The Lua fixture must contain the initial intent");
    auto draft=source->textCursor();
    draft.insertText(QStringLiteral("Draft intent"));
    check->click();
    require(editor->findChild<QLabel*>("luaBehaviorStatus")->text().startsWith("Player"),
            "The Lua gameplay draft must pass Studio validation");

    auto* play=studio.findChild<QAction*>("playScene");
    auto* stop=studio.findChild<QAction*>("stopPlayer");
    auto* game=studio.findChild<QWidget*>("studioGameView");
    require(play && play->isEnabled() && stop && game,"Studio must expose the embedded Player");
    source->moveCursor(QTextCursor::End);
    const auto invalidLine=source->textCursor().blockNumber()+2;
    source->insertPlainText("\nlocal @\n");
    play->trigger();
    const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
    require(console && console->toPlainText().contains(QString("[script.invalid] Assets/Scripts/duel.lua:%1:").arg(invalidLine)) &&
            !game->isVisible() && cn::readText(script)==original,
            "Play must report the Lua draft error before starting Player");
    source->undo();
    play->trigger();
    const auto stateFile=project.root()/".cnovels/QtPlaytest/player.json";
    const auto wait=[&](auto condition,const char* message) {
        Json state;
        const auto check=[&]{
            if (!fs::is_regular_file(stateFile)) return false;
            state=cn::readJson(stateFile);
            return condition(state);
        };
        bool ready=check();
        if (!ready) {
            QEventLoop loop;
            QTimer poll;
            QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
                if ((ready=check())) loop.quit();
            });
            poll.start(20);
            QTimer::singleShot(3500,&loop,&QEventLoop::quit);
            loop.exec();
        }
        if (!ready) {
            const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
            throw std::runtime_error(std::string(message)+"\n"+state.dump()+"\n"+
                                     (console?console->toPlainText().right(1500).toStdString():std::string{}));
        }
    };
    const auto key=[&](Qt::Key value){ QTest::keyClick(game,value); };
    const auto enterBattle=[&]{
        wait([&](const Json& s){ return game->property("hasFrame").toBool() && s.at("frame")>0 &&
            s.at("novelText").get<std::string>().starts_with("The guard lowered"); },
             "The embedded Player must show the opening line");
        game->setFocus();
        key(Qt::Key_Return);
        wait([](const Json& s){ return s.at("novelText").get<std::string>().starts_with("One duel"); },
             "The dialogue must advance to the guard's challenge");
        key(Qt::Key_Return);
        wait([](const Json& s){ return s.at("scene")=="battle" && s.at("map")=="" &&
            s.at("sceneVariables").at("intent")=="Draft intent"; },
             "The dialogue must enter the mapless battle and load the unsaved Lua draft");
    };
    enterBattle();
    require(game->isVisible() && game->property("hasFrame").toBool(),"The battle must render in the Game tab");
    key(Qt::Key_2);
    wait([](const Json& s){ return s.at("sceneVariables").at("hero_hp")==5; },
         "Guard must absorb most of the opening attack");
    key(Qt::Key_1);
    wait([](const Json& s){ return s.at("sceneVariables").at("guard_hp")==4; },
         "The next attack must use the charged damage");
    key(Qt::Key_2);
    key(Qt::Key_1);
    wait([](const Json& s){ return s.at("sceneVariables").at("finished")==true &&
        s.at("gameVariables").at("battle_won")==true; },"Careful moves must win the duel");
    key(Qt::Key_Return);
    wait([](const Json& s){ return s.at("novelText").get<std::string>().starts_with("The crossing is yours"); },
         "Victory must choose the winning line in the novel");
    key(Qt::Key_Return);
    wait([](const Json& s){ return s.at("novelText").get<std::string>().starts_with("The guard stepped aside"); },
         "The winning story branch must continue");
    key(Qt::Key_Return);
    wait([](const Json& s){ return s.at("scene")=="aftermath" && s.at("novel")==""; },
         "The restart button must become available after the novel ends");
    key(Qt::Key_Return);
    enterBattle();
    for (int strike=0;strike<3;++strike) key(Qt::Key_1);
    wait([](const Json& s){ return s.at("sceneVariables").at("finished")==true &&
        s.at("gameVariables").at("battle_won")==false; },"Ignoring the heavy attack must lose the duel");
    key(Qt::Key_Return);
    wait([](const Json& s){ return s.at("novelText").get<std::string>().starts_with("The bridge is closed today"); },
         "Defeat must choose a different line in the novel");
    require(cn::readText(script)==original,"Play must leave the saved Lua file intact");
    stop->trigger();
    require(QTest::qWaitFor([&]{ return !stop->isEnabled(); },3000),"The gameplay preview must stop");
}

void mapPropsTutorialWorkflow(const fs::path& font) {
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for the tutorial");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("Settings"));
    const auto projects=fs::path(directory.path().toStdU16String())/"Projects";
    StudioWindow studio(projects);
    studio.show();
    auto* tutorial=studio.findChild<QAction*>("openCratesAndBarricadesTutorial");
    require(tutorial,"Studio must expose the map props tutorial");
    tutorial->trigger();
    studio.findChild<QPushButton*>("submitProjectCreation")->click();
    const auto project=cn::Project::open(projects/"Crates-and-Barricades");
    require(project.validate().empty(),"The map props tutorial must validate");
    const auto target=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
    fs::create_directories(target.parent_path());
    fs::copy_file(font,target);
    const auto mapFile=project.asset("Assets/Maps/yard.map");
    const auto authoredMap=cn::readText(mapFile);
    const auto stateFile=project.root()/".cnovels/QtPlaytest/player.json";

    auto* play=studio.findChild<QAction*>("playScene");
    auto* stop=studio.findChild<QAction*>("stopPlayer");
    auto* game=studio.findChild<QWidget*>("studioGameView");
    require(play && play->isEnabled() && stop && game,"Studio must expose the embedded Player");
    const auto wait=[&](auto condition,const char* message) {
        Json state;
        const auto check=[&]{
            if (!fs::is_regular_file(stateFile)) return false;
            state=cn::readJson(stateFile);
            return condition(state);
        };
        bool ready=check();
        if (!ready) {
            QEventLoop loop;
            QTimer poll;
            QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
                if ((ready=check())) loop.quit();
            });
            poll.start(20);
            QTimer::singleShot(3500,&loop,&QEventLoop::quit);
            loop.exec();
        }
        if (!ready) throw std::runtime_error(std::string(message)+"\n"+state.dump());
        return state;
    };
    const auto key=[&](Qt::Key value){ QTest::keyClick(game,value); };
    const auto crate=[](const Json& s,int x){ return s.at("mapObjects").at("crate")==Json::array({x,176}); };
    const auto route=[](const Json& s)->const Json& { return s.at("combat").at("actors").at("patrol").at("route"); };
    const auto detour=[&](const Json& s){
        return std::ranges::any_of(route(s),[](const Json& point){
            return point.at(0)>=224 && point.at(0)<=256 && point.at(1)>128;
        });
    };
    const auto start=[&]{
        play->trigger();
        wait([&](const Json& s){ return game->property("hasFrame").toBool() && s.at("frame")>0 &&
            crate(s,112) && !s.at("mapObjects").contains("barricade") && route(s)==Json::array({{400,120}}); },
            "A new playtest must render the original map and straight patrol route");
        game->setFocus();
    };
    const auto stopPlayer=[&]{
        stop->trigger();
        require(QTest::qWaitFor([&]{ return play->isEnabled(); },3000),"The preview must stop");
    };
    const auto walkIntoCrate=[&](double edge) {
        QTest::keyPress(game,Qt::Key_D);
        const auto atEdge=wait([&](const Json& s){
            const auto x=s.at("player").at(0).get<double>();
            return x>edge-4 && x<=edge+.01;
        },"The player must reach the crate");
        const auto frame=atEdge.at("frame").get<int>();
        const auto blocked=wait([&](const Json& s){ return s.at("frame")>=frame+10; },
                                "The Player must keep simulating with movement held");
        QTest::keyRelease(game,Qt::Key_D);
        require(blocked.at("player").at(0).get<double>()<=edge+.01,"The player's collider must stop at the crate");
        return blocked;
    };

    start();
    key(Qt::Key_2);
    wait([&](const Json& s){
        const auto& objects=s.at("mapObjects");
        return objects.value("barricade",Json{})==Json::array({224,96}) && detour(s);
    },"The placed prefab must immediately reroute the patrol around its collider");
    walkIntoCrate(108);
    key(Qt::Key_1);
    wait([&](const Json& s){ return crate(s,128); },"Lua must move the crate one cell");
    walkIntoCrate(124);
    key(Qt::Key_2);
    wait([](const Json& s){ return s.at("sceneVariables").at("notice")=="Баррикада уже установлена."; },
         "Repeating the action must leave exactly one barricade");
    key(Qt::Key_Escape);
    wait([](const Json& s){ return s.at("pauseMenuOpen")==true; },"The pause menu must open");
    key(Qt::Key_S);
    wait([](const Json& s){ return s.at("menu")=="save"; },"A map must support saving to a slot");
    key(Qt::Key_1);
    const auto saved=wait([](const Json& s){ return s.at("menuNotice")=="Game saved"; },
                          "The first slot must save the map");
    stopPlayer();

    start();
    key(Qt::Key_Escape);
    wait([](const Json& s){ return s.at("pauseMenuOpen")==true; },"A new Play session must open the pause menu");
    key(Qt::Key_L);
    wait([](const Json& s){ return s.at("menu")=="load"; },"The load menu must open");
    key(Qt::Key_1);
    const auto restored=wait([&](const Json& s){
        return s.at("menu")=="" && crate(s,128) && s.at("mapObjects").contains("barricade") && detour(s);
    },"Loading in a new Player must restore object positions, collision and patrol navigation");
    require(restored.at("mapObjects")==saved.at("mapObjects") && restored.at("player")==saved.at("player"),
            "The save must preserve prefab IDs and the player's position");
    walkIntoCrate(124);
    require(cn::readText(mapFile)==authoredMap,"Runtime edits must leave the authoring map intact");
    stopPlayer();
}

void topDownRpgTutorialWorkflow() {
    using namespace cn::studio::qt;
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for the tutorial");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("Settings"));
    const auto projects=fs::path(directory.path().toStdU16String())/"Projects";
    const auto bin=fs::path(QCoreApplication::applicationDirPath().toStdU16String());
    const auto original=bin/"Resources/Tutorials/TopDownRPG";
    const auto originalManifest=cn::readText(original/"project.cnproj");
    StudioWindow studio(projects);
    studio.show();
    auto* launcher=static_cast<ProjectLauncher*>(studio.findChild<QWidget*>("projectLauncher"));
    launcher->findChild<QPushButton*>("launcherLearningNav")->click();
    auto* tutorial=launcher->findChild<QPushButton*>("launcherTopDownRpgTutorialLearn");
    require(tutorial && tutorial->isVisible(),"Top Down RPG must have a card in Learn");
    auto* creation=launcher->creationPage();
    tutorial->click();
    require(creation->isVisible() && !creation->findChild<QPushButton*>("projectTemplateStarter")->isVisible() &&
            !fs::exists(projects/"Top-Down-RPG"),"The card must preselect the tutorial without creating a project");
    creation->findChild<QPushButton*>("backFromProjectCreation")->click();
    require(tutorial->isVisible() && !creation->isVisible(),"Back must return to the tutorial cards");

    studio.openProject(original);
    require(creation->isVisible() && !fs::exists(original/".cnovels"),
            "Opening the bundled project directly must show the copy form without editing the template");
    auto* name=creation->findChild<QLineEdit*>("newProjectName");
    const auto title=QStringLiteral("Лунная долина");
    name->setText(title);
    auto* folder=creation->findChild<QLineEdit*>("newProjectFolder");
    require(folder->text()=="Lunnaya-dolina","The folder name must follow the title");
    const auto alternate=projects.parent_path()/"Selected Parent";
    fs::create_directories(alternate);
    const auto selected=QString::fromStdU16String(alternate.u16string());
    QTimer::singleShot(0,&studio,[&]{
        auto* picker=creation->findChild<QFileDialog*>("projectLocationDialog");
        if (!picker) return;
        picker->setDirectory(selected);
        picker->selectFile(selected);
        QMetaObject::invokeMethod(picker,"accept",Qt::DirectConnection);
        if (picker->isVisible()) picker->reject();
    });
    creation->findChild<QPushButton*>("browseProjectLocation")->click();
    creation->findChild<QPushButton*>("submitProjectCreation")->click();
    const auto copy=cn::Project::open(alternate/"Lunnaya-dolina");
    require(!launcher->isVisible() && copy.name()==title.toStdString() && copy.validate().empty(),
            "The named tutorial copy must be editable from the selected directory");
    const auto package=copy.asset("Assets/Asset-Store/C-Novel/Top-Down-RPG/package.json");
    require(cn::readJson(package).at("id")=="Top-Down-RPG" &&
            cn::readText(original/"project.cnproj")==originalManifest && !fs::exists(original/".cnovels"),
            "The copy must have Top Down RPG installed and preserve the embedded source");

    const auto stateFile=copy.root()/"player.json";
    QProcess player;
    auto program=QCoreApplication::applicationDirPath()+"/cnovels_player";
#ifdef Q_OS_WIN
    program+=".exe";
#endif
    player.start(program,{"--project",QString::fromStdU16String(copy.manifest.u16string()),
        "--expect-scene","valley","--frames","2","--state",QString::fromStdU16String(stateFile.u16string()),
        "--input","key:E","--input","move:215,0","--input","key:E","--input","move:-215,0","--input","key:E"});
    if (!player.waitForFinished(9000) || player.exitStatus()!=QProcess::NormalExit || player.exitCode()!=0)
        throw std::runtime_error("The Top Down RPG project must play: "+player.readAllStandardError().toStdString());
    const auto state=cn::readJson(stateFile);
    require(state.at("map")=="moonleaf-valley" && state.at("openCanvases")==Json::array({"quest-hud"}) &&
            state.at("gameVariables")==Json{{"errand_started",true},{"herb_found",true},{"errand_done",true}},
            "The player must walk across the map, pick the herb, and finish the quest");
}

void tutorialProjectWorkflow(const fs::path& font) {
    using namespace cn::studio::qt;
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for the tutorial");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.filePath("Settings"));
    const auto projects=fs::path(directory.path().toStdU16String())/"Projects";
    const auto root=projects/"Visual-Novel";
    const auto openTutorial=[](StudioWindow& studio) {
        studio.show();
        auto* launcher=studio.findChild<QWidget*>("projectLauncher");
        require(launcher,"Studio should show the launcher");
        launcher->findChild<QPushButton*>("launcherLearningNav")->click();
        auto* tutorial=launcher->findChild<QPushButton*>("launcherVisualNovelTutorialLearn");
        require(tutorial && tutorial->isVisible() && tutorial->accessibleName()=="Visual Novel",
                "The launcher must show an accessible Visual Novel card");
        const auto headings=launcher->findChildren<QLabel*>("launcherSection");
        require(std::ranges::any_of(headings,[](const auto* heading){ return heading->text()==QStringLiteral("Учебные проекты"); }),
                "The tutorial card must be in the Tutorial Projects section");
        QTest::mouseClick(tutorial,Qt::LeftButton);
        require(launcher->isVisible() && launcher->findChild<QWidget*>("projectCreationPage")->isVisible(),
                "Selecting a tutorial must show the copy form in the launcher");
    };

    fs::path script;
    std::string edited;
    {
        StudioWindow studio(projects);
        openTutorial(studio);
        require(!fs::exists(root),"Selecting Visual Novel must leave project creation pending");
        studio.findChild<QPushButton*>("submitProjectCreation")->click();
        const auto project=cn::Project::open(root);
        auto* launcher=studio.findChild<QWidget*>("projectLauncher");
        const auto packageRoot=project.asset("Assets/Asset-Store");
        require(!launcher->isVisible() && fs::is_regular_file(project.asset(cn::visualNovelPackage.manifest())) &&
                std::distance(fs::directory_iterator(packageRoot),fs::directory_iterator{})==1 &&
                std::distance(fs::directory_iterator(packageRoot/"C-Novel"),fs::directory_iterator{})==1,
                "The editor must open a project with only the Visual Novel package installed");
        require(project.startupScene()=="menu","The tutorial must start in its Canvas main menu");
        const auto scene=project.readScene("startup");
        const auto& objects=scene.at("objects");
        const auto* storyCanvas=cn::novelViewCanvas(objects,objects.front());
        require(project.name()=="Visual Novel" && project.validate().empty() && objects.size()==2 &&
                objects.front().at("type")=="VisualNovel" && objects.front().at("mode")=="fullscreen" &&
                storyCanvas && storyCanvas->at("id")=="story-canvas",
                "The launcher must copy a valid fullscreen novel with its own Canvas");
        script=project.asset(objects.front().at("asset"));
        edited=cn::readText(script)+"\n# Keep changes between launches.\n";

        const auto target=project.asset("Assets/Fonts/Montserrat-Regular.ttf");
        fs::create_directories(target.parent_path());
        fs::copy_file(font,target);
        const auto savedManifest=cn::readText(project.manifest)+" \n";
        cn::writeText(project.manifest,savedManifest);
        cn::writeText(project.root()/"Output/local-build","Temporary build output");
        auto* play=studio.findChild<QAction*>("playScene");
        require(play && play->isEnabled(),"The tutorial must be ready to play in Studio");
        play->trigger();
        const auto stateFile=root/".cnovels/QtPlaytest/player.json";
        const auto wait=[&](auto condition,const char* message) {
            Json state;
            const auto check=[&]{
                if (!fs::is_regular_file(stateFile)) return false;
                state=cn::readJson(stateFile);
                return condition(state);
            };
            bool ready=check();
            if (!ready) {
                QEventLoop loop;
                QTimer poll;
                QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
                    if ((ready=check())) loop.quit();
                });
                poll.start(20);
                QTimer::singleShot(3000,&loop,&QEventLoop::quit);
                loop.exec();
            }
            if (!ready) {
                const auto* console=studio.findChild<QPlainTextEdit*>("studioConsole");
                throw std::runtime_error(std::string(message)+": "+state.dump()+"\n"+
                                         (console?console->toPlainText().right(1500).toStdString():std::string{}));
            }
            return state;
        };
        auto* game=studio.findChild<QWidget*>("studioGameView");
        require(game && game->isVisible(),"Play must open the tutorial in the Game tab");
        require(QTest::qWaitFor([&]{ return game->property("hasFrame").toBool(); },3000),
                "The tutorial must render in the Game tab");
        const auto snapshot=activePlaySnapshot(project);
        const auto assetFiles=[](const fs::path& projectRoot) {
            std::set<fs::path> files;
            for (const auto& asset:fs::recursive_directory_iterator(projectRoot/"Assets"))
                if (asset.is_regular_file()) files.insert(asset.path().lexically_relative(projectRoot));
            return files;
        };
        const auto savedAssets=assetFiles(project.root());
        require(!fs::exists(snapshot/"Output") && cn::readText(snapshot/"project.cnproj")==savedManifest &&
                assetFiles(snapshot)==savedAssets &&
                std::ranges::all_of(savedAssets,[&](const auto& asset) {
                    return cn::readText(snapshot/asset)==cn::readText(project.root()/asset);
                }),"A saved tutorial must stage the original manifest and complete asset tree byte for byte");
        game->setFocus();
        wait([](const Json& s){ return s.at("scene")=="menu" && s.at("frame")>0; },
             "The main menu must render before starting the story");
        QTest::keyClick(game,Qt::Key_Return);
        const auto first=wait([](const Json& s){ return s.at("novel")=="story" && s.at("frame")>0; },
                              "The tutorial must start and render successive frames");
        require(first.at("map")=="" && !first.at("novelBackground").get<std::string>().empty(),
                "The tutorial must stage the story without loading a map");
        const auto pauseAndResume=[&](const Json& current,Qt::Key resume) {
            const auto samePosition=[&](const Json& state) {
                return state.at("novelLine")==current.at("novelLine") &&
                       state.at("novelChoices")==current.at("novelChoices") &&
                       state.at("novelSprites")==current.at("novelSprites") &&
                       state.at("gameVariables")==current.at("gameVariables");
            };
            QTest::keyClick(game,Qt::Key_Escape);
            require(samePosition(wait([](const Json& s){ return s.at("pauseMenuOpen")==true; },
                                      "Escape must open the tutorial Canvas")),
                    "Opening the Canvas must preserve the story position");
            QTest::keyClick(game,resume);
            require(samePosition(wait([](const Json& s){ return s.at("pauseMenuOpen")==false; },
                                      "The tutorial Canvas must close")),
                    "Closing the Canvas must preserve the same line and choices");
        };
        pauseAndResume(first,Qt::Key_Return);
        const auto advance=[&](const Json& last) {
            QTest::keyClick(game,Qt::Key_Return);
            return wait([&](const Json& s){ return s.at("novelLine")!=last.at("novelLine"); },
                        "Continue must advance the tutorial");
        };
        const auto choice=advance(advance(first));
        require(choice.at("novelChoices").size()==2,"The tutorial must offer both story choices");
        pauseAndResume(choice,Qt::Key_Escape);
        QTest::keyClick(game,Qt::Key_2);
        const auto branch=wait([](const Json& s){ return s.at("gameVariables").at("light_on")==false; },
                               "Choosing the second branch must change the story flag");
        require(branch.at("novelSprites").at(2)==cn::visualNovelPackage.folder()+"/Art/nika-surprised.png",
                "The second branch must change Nika's pose in her original slot");
        const auto ending=project.scenePath("ending");
        const auto savedEnding=cn::readText(ending);
        cn::writeText(ending,"{");
        advance(branch);
        QTest::keyClick(game,Qt::Key_Return);
        wait([](const Json& s){ return s.at("scene")=="ending"; },
             "Play must reach the captured ending even if its authoring file changes during the session");
        require(cn::readText(ending)=="{","Play must leave the authoring file untouched");
        cn::writeText(ending,savedEnding);
        QTest::keyClick(game,Qt::Key_Return);
        wait([](const Json& s){ return s.at("scene")=="startup" && s.at("gameVariables").at("light_on")==true; },
             "Restart must return to the beginning and reset the choice");

        auto* stop=studio.findChild<QAction*>("stopPlayer");
        auto* playProject=studio.findChild<QAction*>("playProject");
        require(stop && playProject,"Studio must expose the Stop and Play Project actions");
        stop->trigger();
        require(QTest::qWaitFor([&]{ return playProject->isEnabled(); },3000),"Studio must stop the previous run");
        auto* hierarchy=studio.findChild<QTreeWidget*>("sceneHierarchy");
        auto* scenes=studio.findChild<QMenu*>("scenePicker");
        require(hierarchy && scenes,"Studio must expose the scene hierarchy and scene menu");
        const auto openScene=[&](const std::string& id) {
            for (auto* action:scenes->actions()) if (action->data().toString().toStdString()==id) {
                action->trigger();
                return;
            }
            throw std::runtime_error("Missing tutorial scene: "+id);
        };
        const auto phoneLayout=project.asset("Assets/UI/phone.ui");
        const auto savedPhoneLayout=cn::readText(phoneLayout);
        std::string phoneDraft;
        for (const auto& [id,canvasId] : std::array<std::pair<std::string,std::string>,3>{
                 {{"startup","story-canvas"},{"portraits","portraits-canvas"},{"phone","phone-canvas"}}}) {
            openScene(id);
            QTreeWidgetItem* canvas=nullptr;
            require(QTest::qWaitFor([&]{
                canvas=hierarchyItem(*hierarchy,canvasId);
                return canvas && canvas->childCount()>0;
            },3000),"Each view must expose editable Canvas elements in the hierarchy");
            hierarchy->setCurrentItem(canvas);
            QTabWidget* documents=nullptr;
            const auto openEditors=studio.findChildren<QTabWidget*>("sceneUiDocuments");
            for (auto* editor:openEditors) if (editor->isVisible()) documents=editor;
            auto* preview=documents && documents->isVisible() && documents->currentWidget()?
                documents->currentWidget()->findChild<QGraphicsView*>("uiPreview"):nullptr;
            if (!preview || !preview->isVisible() ||
                !QTest::qWaitFor([&]{ return !preview->scene()->items().empty(); },1500)) {
                const auto* editor=documents?documents->currentWidget():nullptr;
                const auto* status=editor?editor->findChild<QLabel*>("uiEditorStatus"):nullptr;
                auto message="Selecting the Canvas must open the visual editor in scene "+id;
                if (status && !status->text().isEmpty()) message+=": "+status->text().toStdString();
                throw std::runtime_error(message);
            }
            if (id=="phone") {
                QTreeWidgetItem* title=nullptr;
                for (QTreeWidgetItemIterator it(canvas);*it;++it)
                    if ((*it)->text(0).endsWith("#chat-title")) { title=*it; break; }
                auto* source=documents->currentWidget()->findChild<QPlainTextEdit*>("assetSource");
                require(title && source,"The phone header must be exposed as an editable Canvas element");
                const auto before=source->toPlainText();
                hierarchy->setCurrentItem(title);
                auto* inspector=studio.findChild<QStackedWidget*>("sceneInspectorDock");
                require(inspector,"Studio must expose the Canvas inspector dock");
                QCheckBox* active=nullptr;
                require(QTest::qWaitFor([&]{
                    active=inspector->currentWidget()->findChild<QCheckBox*>("ui.property.enabled");
                    return active && active->isChecked();
                },1500),"Selecting a Canvas element must show its visual inspector");
                active->click();
                require(QTest::qWaitFor([&]{ return source->toPlainText().contains("data-cn-enabled=\"false\""); },1500),
                        "Changing the Canvas inspector must edit the original View asset");
                studio.findChild<QAction*>("undoScene")->trigger();
                require(source->toPlainText()==before,"Canvas layout edits must support Undo");
                source->redo();
                phoneDraft=source->toPlainText().toStdString();
                require(phoneDraft!=savedPhoneLayout,"The visual editor must retain the unsaved Canvas draft");
            }
        }
        openScene("startup");
        auto* browser=studio.findChild<QTreeView*>("projectAssets");
        require(browser,"Studio must expose the project assets");
        const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
        require(model,"The Assets view must use the project file model");
        browser->expand(model->index(QString::fromStdU16String(script.parent_path().u16string())));
        auto* menu=assetMenu(*browser,script);
        auto* open=menu->findChild<QAction*>("openProjectAsset");
        require(open,"The script must open from the Assets view");
        menu->close();
        open->trigger();
        auto* cursorPlay=studio.findChild<QPushButton*>("playNovelFromCursor");
        auto* editor=cursorPlay?dynamic_cast<AssetEditor*>(cursorPlay->parentWidget()):nullptr;
        auto* source=editor?editor->findChild<QPlainTextEdit*>("assetSource"):nullptr;
        auto* frameButton=editor?editor->findChild<QPushButton*>("previewNovelFromCursor"):nullptr;
        auto* view=editor?editor->findChild<QGraphicsView*>():nullptr;
        require(source && frameButton && view && cursorPlay->isVisible(),"The script editor must expose both cursor actions");
        require(QTest::qWaitFor([&]{ return !source->document()->findBlockByNumber(1).layout()->formats().empty(); },1000),
                "The script editor must highlight the character declaration");
        require(source->find(QStringLiteral("Пойдём. Расскажешь мне по дороге.")),"The branch must be editable");
        auto cursor=source->textCursor();
        cursor.insertText(QStringLiteral("Пойдём. Это черновик."));
        const auto line=cursor.blockNumber()+1;
        QTest::mouseClick(frameButton,Qt::LeftButton);
        require(QTest::qWaitFor([&]{
            return std::ranges::any_of(view->scene()->items(),[](const auto* item){
                return item->type()==QGraphicsPixmapItem::Type;
            });
        },5000),"Studio must render a Canvas frame at the draft cursor");
        QTest::mouseClick(cursorPlay,Qt::LeftButton);
        const auto draft=wait([&](const Json& s){ return s.at("novelLine")==line; },
                              "Play from cursor must enter the selected draft line");
        const auto stagedPhoneLayout=activePlaySnapshot(project)/phoneLayout.lexically_relative(project.root());
        require(cn::readText(stagedPhoneLayout)==phoneDraft && cn::readText(phoneLayout)==savedPhoneLayout,
                "Play must stage the open Canvas draft alongside the novel draft without saving either one");
        require(draft.at("novelText")=="Пойдём. Это черновик." && draft.at("gameVariables").at("light_on")==false &&
                draft.at("novelSprites").at(2)==cn::visualNovelPackage.folder()+"/Art/nika-surprised.png" &&
                cn::readText(script).find("Это черновик")==std::string::npos,
                "Playing from the cursor must reconstruct the branch and keep the draft unsaved");
    }

    cn::writeText(script,edited);
    StudioWindow reopened(projects);
    reopened.show();
    reopened.openProject(root);
    require(cn::readText(script)==edited,"Reopening the saved copy must keep existing author edits");

    auto* launcher=static_cast<ProjectLauncher*>(reopened.findChild<QWidget*>("projectLauncher"));
    reopened.findChild<QAction*>("newProject")->trigger();
    auto* creation=launcher->creationPage();
    require(creation->isVisible(),"The New Project command should open the template chooser from the editor");
    creation->findChild<QPushButton*>("projectTemplateVisualNovel")->click();
    creation->findChild<QLineEdit*>("newProjectName")->setText("My Novel");
    creation->findChild<QPushButton*>("submitProjectCreation")->click();
    const auto copy=cn::Project::open(projects/"My-Novel");
    require(copy.name()=="My-Novel" && copy.startupScene()=="menu" &&
            copy.data.value("packageName",std::string{}).starts_with("my-novel-") && copy.validate().empty() &&
            !launcher->isVisible() && cn::readText(script)==edited,
            "Creating a new project from a tutorial must copy the bundled template and preserve the author's tutorial");

    const auto prefab=copy.asset("Assets/Prefabs/classic-novel-screen.prefab");
    const auto phonePrefab=copy.asset("Assets/Prefabs/phone-novel-screen.prefab");
    const auto phoneScreen=cn::readNovelScreenPrefab(copy.root(),phonePrefab,cn::readJson(phonePrefab));
    require(phoneScreen.layout=="Assets/UI/phone.ui" && phoneScreen.cast=="Assets/Novels/window.novel-cast.json",
            "The chat prefab must resolve its layout and cast inside the new project");
    const auto story=copy.asset("Assets/Novels/story.novel");
    const auto alternate=copy.asset("Assets/Novels/alternate.novel");
    cn::writeText(alternate,"label start:\n    \"This screen uses its own scenario.\"\n    return\n");
    auto* browser=reopened.findChild<QTreeView*>("projectAssets");
    require(browser && fs::is_regular_file(prefab),"The new project must include the classic screen prefab");
    const auto* model=qobject_cast<QFileSystemModel*>(browser->model());
    require(model,"The Assets view must use the project file model");
    const auto folder=QString::fromStdU16String(prefab.parent_path().u16string());
    require(QTest::qWaitFor([&]{ return model->index(folder).isValid(); },3000),"Studio must list the Prefabs folder");
    browser->expand(model->index(folder));
    const auto insert=[&](const fs::path& scenario) {
        auto* menu=assetMenu(*browser,prefab);
        auto* action=menu->findChild<QAction*>("insertNovelScreenPrefab");
        require(action && action->isEnabled(),"A screen prefab must be insertable into a scene without a map");
        bool choseStory=false;
        QTimer picker;
        QObject::connect(&picker,&QTimer::timeout,&reopened,[&]{
            auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) return;
            picker.stop();
            const auto directory=QString::fromStdU16String(scenario.parent_path().u16string());
            const auto name=QString::fromStdU16String(scenario.filename().u16string());
            dialog->setDirectory(directory);
            dialog->selectFile(name);
            QTimer::singleShot(60,dialog,[dialog,name,&choseStory]{
                if (auto* input=dialog->findChild<QLineEdit*>("fileNameEdit")) input->setText(name);
                static_cast<QDialog*>(dialog)->accept();
                choseStory=true;
            });
        });
        QTimer cancel;
        cancel.setSingleShot(true);
        QObject::connect(&cancel,&QTimer::timeout,&reopened,[]{
            if (auto* dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) dialog->reject();
        });
        picker.start(20);
        cancel.start(2000);
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center());
        require(choseStory,"Inserting the screen must ask for the scenario");
    };
    const auto savedMenu=[&]{
        reopened.findChild<QAction*>("saveScene")->trigger();
        return copy.readScene("menu").at("objects");
    };
    const auto originalMenu=copy.readScene("menu").at("objects");
    insert(story);
    const auto firstScreen=savedMenu();
    insert(alternate);
    const auto twoScreens=savedMenu();
    require(firstScreen.size()==originalMenu.size()+2 && twoScreens.size()==originalMenu.size()+4 &&
            twoScreens.front()==originalMenu.front(),"Each prefab must add only a new Canvas and its controller");
    std::map<std::string,std::string> canvasIds;
    for (const auto& node:twoScreens) if (node.at("type")=="VisualNovel") {
        const auto* view=cn::novelViewCanvas(twoScreens,node);
        require(view && view->at("asset")=="Assets/UI/story.ui" && view->contains("novelView") && node.at("mode")=="fullscreen" &&
                !node.value("autoplay",false),
                "The inserted controller must use the chosen story and the prefab layout");
        canvasIds.emplace(node.at("asset"),view->at("id"));
    }
    require(canvasIds.contains("Assets/Novels/story.novel") && canvasIds.contains("Assets/Novels/alternate.novel") &&
            canvasIds.at("Assets/Novels/story.novel")!=canvasIds.at("Assets/Novels/alternate.novel") && copy.validate().empty(),
            "Screen instances must bind their own scenarios and Canvas IDs");
    reopened.findChild<QAction*>("undoScene")->trigger();
    require(savedMenu()==firstScreen,"One Undo must remove both objects of the last inserted screen");
    reopened.findChild<QAction*>("redoScene")->trigger();
    require(savedMenu()==twoScreens,"One Redo must restore both original IDs and their binding");

    auto* tree=reopened.findChild<QTreeWidget*>("sceneHierarchy");
    require(tree,"Studio must expose the inserted Canvas objects in the scene hierarchy");
    const auto selectCanvas=[&](const char* scenario) {
        auto* item=hierarchyItem(*tree,canvasIds.at(scenario));
        require(item,"The inserted Canvas must be selectable");
        tree->setCurrentItem(item);
    };
    const auto previewFrame=[&]() -> QImage {
        for (auto* view:reopened.findChildren<QGraphicsView*>("uiPreview")) if (view->isVisible()) {
            for (auto* item:view->scene()->items())
                if (auto* pixmap=qgraphicsitem_cast<QGraphicsPixmapItem*>(item)) return pixmap->pixmap().toImage();
        }
        return {};
    };
    selectCanvas("Assets/Novels/story.novel");
    require(QTest::qWaitFor([&]{ return !previewFrame().isNull(); },1500),"The first Canvas must show a preview");
    QTest::qWait(100);
    const auto firstPreview=previewFrame();
    selectCanvas("Assets/Novels/alternate.novel");
    require(QTest::qWaitFor([&]{
        const auto frame=previewFrame();
        return !frame.isNull() && frame!=firstPreview;
    },1500),"Canvases sharing a prefab must preview their own scenarios");
    selectCanvas("Assets/Novels/story.novel");
    require(QTest::qWaitFor([&]{ return previewFrame()==firstPreview; },1500),
            "Switching back must restore the first scenario preview");
}

void firstLaunchWorkflow(QApplication& app) {
    QTemporaryDir directory;
    require(directory.isValid(),"A temporary directory is required for Studio settings");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.path());
    const auto settingsFile=directory.filePath("studio.ini");
    QSettings settings(settingsFile,QSettings::IniFormat);
    QLocale::setDefault(QLocale("fr_FR"));

    const auto visibleLauncher=[] {
        for (auto* window : QApplication::topLevelWidgets()) {
            if (auto* launcher=window->findChild<QWidget*>("projectLauncher"); launcher && launcher->isVisible())
                return launcher;
        }
        throw std::runtime_error("Studio should show the project launcher");
    };
    const auto schedule=[&](auto check) {
        QTimer::singleShot(0,&app,[check=std::move(check),&app] {
            try { check(); }
            catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                app.exit(1);
            }
        });
    };
    schedule([&] {
        auto* launcher=visibleLauncher();
        auto* heading=launcher->findChild<QLabel*>("launcherWelcomeTitle");
        auto* english=launcher->findChild<QPushButton*>("launcherLanguage_en");
        auto* russian=launcher->findChild<QPushButton*>("launcherLanguage_ru");
        auto* next=launcher->findChild<QPushButton*>("launcherContinue");
        const auto* art=launcher->findChild<QWidget*>("launcherRedmoonIllustration");
        require(art && art->isVisible() && art->accessibleName()=="Redmoon-tan",
                "The language screen should show the illustrated mascot with an English accessible name");
        std::vector<QImage> poses;
        const auto checkPose=[&](const QString& code) {
            const QImage pose(QStringLiteral(":/studio/Onboarding/Redmoon/%1.png").arg(code));
            require(art->property("skinLanguage").toString()==code && pose.size()==QSize(256,256) && pose.hasAlphaChannel() &&
                    std::ranges::find(poses,pose)==poses.end(),
                    "Each language must show its own bundled 256×256 transparent mascot pose");
            poses.push_back(pose);
        };
        checkPose(QStringLiteral("en"));
        require(heading && english && russian && next,"First launch should show the greeting and language choices");
        require(heading->text()=="Welcome to C Novel!" && english->isChecked() && next->text()=="Continue",
                "English should be selected regardless of the previous locale");
        require(cn::studio::qt::studioDiagnostic("Выберите .prefab внутри проекта")=="Choose a .prefab file inside the project" &&
                cn::studio::qt::studioDiagnostic("Файл сцены изменился на диске: Assets/Scenes/intro.scene")==
                    "The scene file changed on disk: Assets/Scenes/intro.scene",
                "English diagnostics must preserve details such as file paths");
        require(!english->icon().pixmap(32,24).isNull() && !russian->icon().pixmap(32,24).isNull(),
                "Both flag icons must be available as app resources");
        QTest::mouseClick(russian,Qt::LeftButton);
        require(russian->isChecked() && next->text()==QStringLiteral("Продолжить") &&
                art->accessibleName()==QStringLiteral("Рэдмун-тян"),
                "Changing languages should update the welcome screen immediately");
        checkPose(QStringLiteral("ru"));
        QTest::mouseClick(english,Qt::LeftButton);
        require(next->text()=="Continue" && art->property("skinLanguage")=="en",
                "The welcome screen should switch back to English and restore its default pose");
        const std::pair<const char*,const char*> additionalLanguages[]={
            {"es","Continuar"},{"fr","Continuer"},{"de","Weiter"},
        };
        for (const auto& [code,caption] : additionalLanguages) {
            auto* button=launcher->findChild<QPushButton*>(QString("launcherLanguage_")+code);
            require(button && !button->icon().pixmap(32,24).isNull(),
                    "Every additional language needs a visible choice and a bundled flag");
            QTest::mouseClick(button,Qt::LeftButton);
            require(button->isChecked() && next->text()==caption && QLocale().name().startsWith(QString(code)+"_"),
                    "Changing languages should update both the welcome text and the locale");
            checkPose(QString::fromLatin1(code));
        }
        QTest::mouseClick(russian,Qt::LeftButton);
        require(!settings.contains("studioLanguage"),"A tentative selection should only be saved after Continue");
        QTest::mouseClick(next,Qt::LeftButton);
        schedule([&] {
            auto* launcher=visibleLauncher();
            auto* create=launcher->findChild<QPushButton*>("launcherCreateProject");
            require(create && create->accessibleName()==QStringLiteral("Создать проект"),
                    "Continue should open the project chooser in the selected language");
            require(settings.value("studioLanguage")=="ru","Continue should remember the selected language");
            auto* start=launcher->findChild<QWidget*>("launcherQuickStart");
            const auto* illustration=start?start->findChild<QWidget*>("launcherRedmoonIllustration"):nullptr;
            require(start && start->isVisible() && illustration && illustration->isVisible() &&
                    !QPixmap(":/studio/Onboarding/Redmoon/ru.png").isNull() &&
                    start->findChild<QPushButton*>("launcherVisualNovelTutorial")->isVisible() &&
                    start->findChild<QPushButton*>("launcherBattleTutorial")->isVisible() &&
                    start->findChild<QPushButton*>("launcherBarricadesTutorial")->isVisible() &&
                    !create->isVisible(),
                    "The first launcher should show the mascot and three tutorials without the Create command");
            start->findChild<QPushButton*>("launcherDismissQuickStart")->click();
            require(!start->isVisible() && settings.value("hideQuickStart").toBool(),
                    "Dismissing Quick Start should open Projects and remember the preference");
            app.exit(0);
        });
    });
    require(cn::studio::qt::runStudio(app,settings,{},{})==0,"First-launch flow should succeed");

    QSettings reopened(settingsFile,QSettings::IniFormat);
    schedule([&] {
        auto* launcher=visibleLauncher();
        auto* create=launcher->findChild<QPushButton*>("launcherCreateProject");
        require(!launcher->findChild<QWidget*>("launcherWelcome") && create &&
                create->accessibleName()==QStringLiteral("Создать проект"),
                "The next launch should open directly on the Russian project chooser");
        auto* start=launcher->findChild<QWidget*>("launcherQuickStart");
        require(!start->isVisible() && launcher->findChild<QPushButton*>("launcherQuickStartNav")->isHidden(),
                "The next launch should honor the hidden Quick Start preference");
        launcher->findChild<QPushButton*>("launcherLearningNav")->click();
        launcher->findChild<QPushButton*>("launcherLearningQuickStart")->click();
        require(start->isVisible(),"Learn should allow reopening Quick Start after dismissal");
        app.exit(0);
    });
    require(cn::studio::qt::runStudio(app,reopened,{},{})==0,"Studio should reopen using the saved language");

    QSettings englishSettings(directory.filePath("english.ini"),QSettings::IniFormat);
    schedule([&] {
        auto* next=visibleLauncher()->findChild<QPushButton*>("launcherContinue");
        require(next,"Fresh Studio settings should show the welcome screen");
        QTest::mouseClick(next,Qt::LeftButton);
        schedule([&] {
            auto* launcher=visibleLauncher();
            auto* create=launcher->findChild<QPushButton*>("launcherCreateProject");
            require(create && create->accessibleName()=="Create Project" && englishSettings.value("studioLanguage")=="en",
                    "Continuing with the default should open the English project chooser and persist English");
            auto* french=launcher->window()->findChild<QAction*>("studioLanguage_fr");
            require(french,"Returning users should be able to select a new language in the Edit menu");
            french->trigger();
            require(QSettings().value("studioLanguage")=="fr" && create->accessibleName()=="Create Project",
                    "Selecting a language in the editor should save the preference for the next launch");
            app.exit(0);
        });
    });
    require(cn::studio::qt::runStudio(app,englishSettings,{},{})==0,"Studio should accept the default English");

    QSettings preference;
    schedule([&] {
        auto* create=visibleLauncher()->findChild<QPushButton*>("launcherCreateProject");
        require(create && create->accessibleName()==QStringLiteral("Créer un projet"),
                "The next launch should use the language chosen in the editor");
        app.exit(0);
    });
    require(cn::studio::qt::runStudio(app,preference,{},{})==0,"Studio should apply language changes after restart");
}

}

int main(int argc,char** argv) {
    const bool novelOnly=argc==4 && std::string_view(argv[3])=="--novel-draft-only";
    const bool assetStoreOnly=argc==5 && std::string_view(argv[1])=="--asset-store-only";
    const bool firstLaunchOnly=argc==2 && std::string_view(argv[1])=="--first-launch-only";
    const bool canvasCreationOnly=argc==2 && std::string_view(argv[1])=="--canvas-creation-only";
    const bool tutorialOnly=argc==3 && std::string_view(argv[1])=="--tutorial-only";
    const bool topDownRpgOnly=argc==2 && std::string_view(argv[1])=="--top-down-rpg-only";
    const bool gameplayOnly=argc==3 && std::string_view(argv[1])=="--gameplay-only";
    const bool mapPropsOnly=argc==3 && std::string_view(argv[1])=="--map-props-only";
    const bool projectAudioOnly=argc==3 && std::string_view(argv[1])=="--project-audio-only";
    const bool frameProfilerOnly=argc==4 && std::string_view(argv[1])=="--frame-profiler-only";
    const bool buildProfilesOnly=argc==3 && std::string_view(argv[1])=="--build-profiles-only";
    if (argc!=4 && !assetStoreOnly && !novelOnly && !firstLaunchOnly && !canvasCreationOnly && !tutorialOnly &&
        !topDownRpgOnly && !gameplayOnly && !mapPropsOnly && !projectAudioOnly && !buildProfilesOnly) return 1;
    if (frameProfilerOnly) QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);
    cn::studio::qt::applyStudioTheme(app);
    if (!SDL_Init(0)) return 1;
    int result=0;
    try {
        if (firstLaunchOnly) firstLaunchWorkflow(app);
        else if (novelOnly) novelDraftWorkflow(argv[1],argv[2]);
        else if (assetStoreOnly) assetStoreWorkflow(argv[2],argv[3],argv[4]);
        else if (canvasCreationOnly) canvasCreationWorkflow();
        else if (tutorialOnly) tutorialProjectWorkflow(argv[2]);
        else if (topDownRpgOnly) topDownRpgTutorialWorkflow();
        else if (gameplayOnly) gameplayTutorialWorkflow(argv[2]);
        else if (mapPropsOnly) mapPropsTutorialWorkflow(argv[2]);
        else if (projectAudioOnly) projectAudioWorkflow(argv[2]);
        else if (frameProfilerOnly) frameProfilerWorkflow(argv[2],argv[3]);
        else if (buildProfilesOnly) buildProfilesWorkflow(argv[2]);
        else {
            mechanicCameraOwnership();
            deleteMapAfterFirstClick(argv[1]); deleteMapWithReferences(argv[1]); assetFilesWorkflow(argv[1]); sceneOriginWorkflow(argv[1]); sceneUiWorkflow(argv[1],argv[2]); responsiveComponentsWorkflow(argv[1],argv[2]); workflow(argv[1],argv[2]); workspaceWorkflow(argv[1]); hierarchyWorkflow(argv[1]); assetsAndDrafts(argv[1],argv[2]); componentFilesWorkflow(argv[1]); assetStoreWorkflow(argv[1],argv[2],argv[3]);
        }
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; result=1; }
    SDL_Quit();
    return result;
}
