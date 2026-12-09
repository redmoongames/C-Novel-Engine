#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/RoomPanel.hpp"
#include "Studio/Qt/StudioTheme.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/Qt/Workspace.hpp"
#include "Studio/SceneEditing.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QInputDialog>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QImage>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

#include <iostream>
#include <stdexcept>

namespace {
using cn::Json;
constexpr auto kitFolder="Assets/Asset-Store/Lazy-Bear-Games/Sweet-Home-Rooms/";

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void image(const cn::fs::path& path,int width,int height,QColor color=QColor(144,102,72)) {
    QImage pattern(width,height,QImage::Format_RGBA8888);
    pattern.fill(color);
    require(pattern.save(QString::fromStdString(path.string())),"Could not save room fixture image");
}

std::string writeKit(const cn::Project& project) {
    constexpr auto prefix=kitFolder;
    const auto root=project.asset(prefix);
    cn::fs::create_directories(root);
    Json variants=Json::object(),trim=Json::object(),crown=Json::object(),furnitureVariant={{"id","bed-a"},{"name","Bed A"}};
    Json furnitureAlt={{"id","bed-b"},{"name","Bed B"}};
    for (const int size:{16,32}) {
        const auto key=std::to_string(size);
        const auto picture="tiles-"+key+".png", tsj="tiles-"+key+".tsj";
        image(root/picture,size*3,size*3);
        cn::writeJson(root/tsj,{{"image",picture},{"imagewidth",size*3},{"imageheight",size*3},
            {"tilewidth",size},{"tileheight",size},{"columns",3},{"tilecount",9}});
        variants[key]={{"image",picture},{"tileset",tsj}};
        const auto trimImage="trim-"+key+".png",trimTiles="trim-"+key+".tsj";
        image(root/trimImage,size*3,size,QColor(131,70,21));
        cn::writeJson(root/trimTiles,{{"image",trimImage},{"imagewidth",size*3},{"imageheight",size},
            {"tilewidth",size},{"tileheight",size},{"columns",3},{"tilecount",3}});
        trim[key]={{"image",trimImage},{"tileset",trimTiles}};
        image(root/("crown-"+key+".png"),size,size*6/16);
        crown[key]="crown-"+key+".png";
        const auto sprite="bed-"+key+".png", definition="bed-"+key+".furniture";
        image(root/sprite,size*2,size*3);
        auto item=Json{{"schema",1},{"name","Bed"},{"footprint",{2,2}},
            {"views",{{"front",{{"image",std::string(prefix)+sprite},{"width",2*size},{"height",3*size},{"offset",{0,-size}}}}}}};
        cn::writeJson(root/definition,item);
        cn::writeJson(root/("alt-"+definition),item);
        furnitureVariant[key]={{"image",sprite},{"definition",definition}};
        furnitureAlt[key]={{"image",sprite},{"definition","alt-"+definition}};
    }
    image(root/"frame.png",96,32);
    Json pieces=Json::object();
    for (const auto* end:{"left-end","straight","right-end","both-ends"}) {
        pieces[end]=Json::array();
        for (int phase=0;phase<3;++phase) pieces[end].push_back({{"phase",phase},{"offset16",{0,0}},{"variants",crown}});
    }
    Json trimPieces=Json::array();
    for (int phase=0;phase<3;++phase) for (const bool wall:{false,true})
        trimPieces.push_back({{"id","edge-N-"+std::to_string(phase)+(wall?"-ne":"-se")},
            {"rect",{phase*16,0,16,16}},{"offset",{0,wall?-1:0}},{"role",wall?"wall":"floor"}});
    cn::writeJson(root/"trim.json",{{"sprites",trimPieces}});
    const Json stamp={{"id","paint"},{"name","Paint"},{"atlasRect16",{0,0,16,16}}};
    const Json second={{"id","paper"},{"name","Paper"},{"atlasRect16",{16,0,16,16}}};
    const Json floor={{"name","Boards"},{"repeatCells",{3,3}},{"variants",variants}};
    const Json shadow={{"color",{31,19,12}},{"sideOpacity",104},{"topReachCells",2},{"sideReachCells",2},
        {"narrow",{{"topReach16",12},{"sideReach16",5}}},{"topAlpha",std::vector<int>(32,120)},
        {"wallTrimAlpha",{58,32,4}},{"topOffset",Json::array()},{"wallTrimOffset",{0,0,0}},{"topGrain",Json::array()},
        {"dither",{{"alphaStep",24},{"thresholds",{{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}}}}}};
    const Json kit={{"schema",1},{"referenceCellPx",16},{"cellSizes",{16,32}},{"id","room-test"},
        {"geometry",{{"defaultWallHeightCells",3}}},
        {"floors",{{"wood",floor},{"stone",{{"name","Stone"},{"repeatCells",{1,1}},{"variants",variants}}}}},
        {"walls",{{"variants",variants},{"masonry",variants},{"stamps",Json::array({stamp,second})}}},
        {"defaults",{{"floor","wood"},{"wall","paint"},{"floorTrim",nullptr},{"wallTrim",nullptr},{"ceilingTrim","wood"}}},
        {"trim",{{"atlases",trim},{"index16","trim.json"},{"floor",{{"id","wood"}}},
            {"wall",{{"id","wood"},{"rise16",9}}},
            {"ceiling",{{"id","wood"},{"height16",6},{"pieces",pieces},
                {"styles",{{"dark",{{"name","Dark"},{"brightness",.7}}}}}}}}},
        {"frame",{{"width16",6},{"sideOverhang16",1},{"shade",.76},{"textureSheetSampleScale",2},
            {"textureSheets",{{"north","frame.png"},{"south","frame.png"},{"east","frame.png"},{"west","frame.png"}}}}},
        {"shadows",shadow},{"furniture",Json::array({{{"id","bed"},{"name","Bed"},{"footprint",{2,2}},
            {"variants",Json::array({furnitureVariant,furnitureAlt})}}})}};
    cn::writeJson(root/"sweet-home.room-kit.json",kit);
    return std::string(prefix)+"sweet-home.room-kit.json";
}

Json layout(int size) {
    auto plan=cn::newRoomPlan(size,3,12,16);
    plan["zones"]["other"]={{"name","Other room"}};
    plan["zones"]["hall"]={{"name","Hall"},{"floor","stone"}};
    auto& cells=plan["floor"];
    for (int y=0;y<16;++y) for (int x=0;x<12;++x) {
        if (x==0 || x==1) cells[y*12+x]="hall";
        else if (x<10 && y<5) cells[y*12+x]="room";
        else if (x<10 && y>=9) cells[y*12+x]="other";
    }
    for (int y=5;y<9;++y) cells[y*12+1]=""; // Recess at the side of the hall.
    return plan;
}

void world(const cn::Project& project,const std::string& kitPath,int size) {
    const auto data=layout(size);
    const Json node={{"id","room"},{"type","Map2D"},{"asset",kitPath},{"roomLayout",data}};
    auto map=cn::loadMap2D(project,node);
    const auto px=[&](int x,int y){return SDL_FRect{float((x+1)*size+2),float((y+cn::roomTopPadding)*size+2),4,4};};
    require(map.room&&map.room->conflicts.empty()&&map.tileWidth==size,"Room plan should load on both grids");
    const auto floorTile=[&](int x,int y){
        return map.back.front().cells[(y+cn::roomTopPadding)*map.columns+x+cn::roomSidePadding];
    };
    require(floorTile(2,0)==floorTile(5,0) && floorTile(2,0)==floorTile(2,3) &&
        floorTile(2,0)!=floorTile(3,0) && floorTile(2,0)!=floorTile(2,1),
        "Floor stamps should repeat every three cells horizontally and vertically");
    require(map.room->faces.size()>=4&&map.room->decor,"Room geometry and decor should be generated");
    require(cn::canWalk(map,px(0,7))&&cn::canWalk(map,px(8,10))&&!cn::canWalk(map,px(8,7)),
        "Hall and room floors should be walkable, while projected/empty cells stay closed");
    require(map.room->wallAt(8,cn::roomTopPadding+8,map.columns)==cn::RoomCell{7,9},
        "Wall selection should resolve to its floor anchor");
    auto invalid=data;
    invalid["floor"][6*12+4]="other";
    require(cn::roomConflicts(cn::readRoomPlan(invalid)).size()==2,"Both short intervals should be reported");
    invalid=data;
    invalid["masonry"]={{4,5}};
    require(cn::roomConflicts(cn::readRoomPlan(invalid)).front().blocker==cn::RoomCell{4,5},
        "Stone should block a reserved frame row");
    auto clearance=data;
    clearance.erase("clearanceAboveWall");
    require(cn::readRoomPlan(clearance).clearanceAboveWall==1,"Old plans should keep the one-cell clearance");
    clearance["clearanceAboveWall"]=2;
    require(cn::readRoomPlan(clearance).requiredClearance()==5 && !cn::roomConflicts(cn::readRoomPlan(clearance)).empty(),
        "Four empty rows cannot fit a three-cell wall and two clearance rows");
    clearance["clearanceAboveWall"]=0;
    clearance["floor"][5*12+4]="room";
    require(cn::roomConflicts(cn::readRoomPlan(clearance)).empty(),"Zero clearance lets the wall fill the whole gap");

    auto edited=node;
    edited["roomLayout"]["surfaces"]["7,9"]={{"wall","paper"},{"ceilingTrim","dark"}};
    const auto refinished=cn::loadMap2D(project,edited);
    require(refinished.back[1].cells!=map.back[1].cells&&refinished.room->decor->pixels!=map.room->decor->pixels,
        "Surface material and the optional decor profile should be applied");
    edited["roomLayout"]["decor"]={{"frame",false},{"shadows",false},{"ceilingTrim",nullptr}};
    edited["roomLayout"]["surfaces"]["7,9"]["ceilingTrim"]=nullptr;
    const auto bare=cn::loadMap2D(project,edited);
    require(bare.room->decor->pixels!=refinished.room->decor->pixels&&cn::canWalk(bare,px(0,7)),
        "Disabling decor should keep the corridor passable");

    for (int mask=0;mask<32;++mask) {
        auto candidate=node;
        candidate["roomLayout"]["decor"]={{"frame",(mask&1)!=0},{"shadows",(mask&2)!=0},
            {"floorTrim",mask&4?Json("wood"):Json(nullptr)},{"wallTrim",mask&8?Json("wood"):Json(nullptr)},
            {"ceilingTrim",mask&16?Json("wood"):Json(nullptr)}};
        const auto combined=cn::loadMap2D(project,candidate);
        const auto ink=[&](int x,int y) {
            const auto& raster=*combined.room->decor;
            return raster.pixels[(std::size_t(y)*raster.width+x)*4];
        };
        const int center=5*size+size/2, bottom=cn::roomTopPadding*size;
        require(ink(center,bottom+size/2)==(mask&4?131:144),"Floor trim must have its own render switch");
        require(ink(center,bottom-size/2)==(mask&8?131:144),"Wall trim must have its own render switch");
        require(cn::canWalk(combined,px(0,7))&&!cn::canWalk(combined,px(8,7)),
            "All decor visibility combinations must preserve collision");
    }

    const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
        SDL_CreateSurface(150,90,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
    require(bool(surface),SDL_GetError());
    const std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer);
    require(bool(renderer),SDL_GetError());
    cn::MapRenderer raster;
    map.drawPlayer=false;
    raster.draw(renderer.get(),map,{{3.f*size,(cn::roomTopPadding+1.f)*size},150,90,.63f},{},{0,1},false);
    SDL_RenderPresent(renderer.get());
    for (int x=2;x<int(6*size*.63f);++x) {
        Uint8 red=0,green=0,blue=0,alpha=0;
        require(SDL_ReadSurfacePixel(surface.get(),x,4,&red,&green,&blue,&alpha)&&red==144,
            "Adjacent generated tiles must meet at fractional camera scale");
    }
}

void studio(const cn::Project& project,const std::string& kitPath,int size) {
    const auto file=project.scenePath(project.startupScene());
    auto scene=cn::readJson(file);
    scene["objects"]=Json::array({{{"id","room"},{"type","Map2D"},{"name","Room"},{"asset",kitPath},
                                  {"roomLayout",layout(size)},{"children",Json::array()}}});
    scene["defaultMap"]="room";
    cn::writeJson(file,scene);
    const auto bed=std::string(kitFolder)+"bed-"+std::to_string(size)+".furniture";
    {
        cn::Document doc(file);
        doc.selectObject("room");
        const auto map=cn::loadMap2D(project,*cn::editingMap(doc));
        cn::studio::paintTile(project,doc,"floor",6,cn::roomTopPadding+3,map.atlases[0].first+1);
        require(cn::editingMap(doc)->at("roomLayout").at("floorTiles").contains("5,3"),
            "The palette should write a stable floor override");
        cn::studio::paintTile(project,doc,"walls",6,cn::roomTopPadding+8,map.atlases[0].first+2);
        require(cn::editingMap(doc)->at("roomLayout").at("wallTiles").contains("5,9,1"),
            "Wall tile overrides should be addressed from the foot of the facade");
        cn::studio::placeFurnitureAsset(project,doc,bed,"bed",SDL_FPoint{float(size*7),float(size*(cn::roomTopPadding+10))});
        require(doc.undo()&&doc.redo(),"Placed furniture must be undoable and redoable");
        doc.save();
    }
    cn::studio::qt::StudioWindow window;
    window.openProject(project.manifest,project.startupScene());
    window.show();
    QTest::qWait(50);
    const auto* panel=window.findChild<QWidget*>("roomsPanel");
    auto* workspace=static_cast<cn::studio::qt::Workspace*>(window.findChild<QWidget*>("studioWorkspace"));
    auto* mode=panel->findChild<QComboBox*>("roomMode");
    auto* undo=window.findChild<QAction*>("undoScene");
    auto* save=window.findChild<QAction*>("saveScene");
    auto* canvas=static_cast<cn::studio::qt::MapCanvas*>(window.findChild<QWidget*>("mapCanvas"));
    auto* hierarchy=window.findChild<QTreeWidget*>("sceneHierarchy");
    require(panel&&workspace&&mode&&undo&&save&&canvas&&canvas->world()&&hierarchy,"Rooms panel and canvas must be present");
    auto* roomItem=hierarchy->topLevelItem(0)->child(0);
    hierarchy->setCurrentItem(roomItem);
    QTest::qWait(30);
    const auto* group=workspace->layout().group(workspace->layout().groupWith("rooms"));
    require(group&&group->selected=="rooms"&&window.findChild<QPushButton*>("openVisualMapEditor"),
        "Selecting a room map should expose its room editing tools");
    const auto worldPoint=QPointF(size*3.5,(cn::roomTopPadding+5.5)*size);
    const auto screen=canvas->mapToCanvas(worldPoint).toPoint();
    require(canvas->rect().contains(screen),"Paint target must be visible");
    QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,screen);
    require(canvas->world()->room->plan.walkable({2,5}),"Painting the plan should rebuild the room");
    undo->trigger();
    require(!canvas->world()->room->plan.walkable({2,5}),"One undo should restore the plan");

    auto* visualButton=window.findChild<QPushButton*>("openVisualMapEditor");
    auto* editor=window.findChild<QWidget*>("visualMapEditor");
    auto* visual=static_cast<cn::studio::qt::MapCanvas*>(window.findChild<QWidget*>("visualMapCanvas"));
    require(visualButton&&editor&&visual,"The map inspector must offer the visual editor");
    visualButton->click();
    QTest::qWait(50);
    auto* planMode=editor->findChild<QPushButton*>("visualPlanMode");
    auto* paintMode=editor->findChild<QPushButton*>("visualPaintMode");
    auto* roomTools=editor->findChild<QWidget*>("visualRoomsPanel");
    require(editor->isVisible()&&editor->window()==&window&&!editor->isAncestorOf(panel)&&visual->world()->room &&
        planMode && planMode->isChecked() && paintMode && roomTools && roomTools->isVisible(),
        "Procedural maps should open in the visual planner");
    const auto position=[&](int x,int y){
        return visual->mapToCanvas({size*(x+cn::roomSidePadding+.5),(cn::roomTopPadding+y+.5)*size}).toPoint();
    };
    const auto drag=[&](QPoint first,QPoint last){
        require(visual->rect().contains(first)&&visual->rect().contains(last),"Frame the plan on the visual canvas");
        QTest::mousePress(visual,Qt::LeftButton,Qt::NoModifier,first);
        QTest::mouseMove(visual,last);
        QTest::mouseRelease(visual,Qt::LeftButton,Qt::NoModifier,last);
    };
    auto* planTools=roomTools->findChild<QComboBox*>("roomTool");
    const auto setTool=[&](cn::studio::qt::RoomPanel::Tool tool) {
        planTools->setCurrentIndex(planTools->findData(int(tool)));
    };
    setTool(cn::studio::qt::RoomPanel::Rectangle);
    const auto decor=canvas->world()->room->decor;
    drag(position(10,5),position(11,5));
    require(visual->world()->room->plan.walkable({10,5})&&canvas->world()->room->plan.walkable({11,5})&&
            visual->world()->room->wallAt(11,cn::roomTopPadding+4,visual->world()->columns)&&
            visual->world()->room->decor!=decor,"The new floor must regenerate both walls and decoration on both canvases");
    QTimer::singleShot(0,&window,[&]{
        if (auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setTextValue("Kitchen");
            dialog->accept();
        }
    });
    roomTools->findChild<QPushButton*>("roomAddZone")->click();
    drag(position(10,5),position(10,6));
    const auto& plan=visual->world()->room->plan;
    const auto zone=std::string(plan.zone({10,5}));
    require(plan.zones.at(zone).at("name")=="Kitchen" && !plan.walkable({10,6}) && plan.zone({11,5})!=zone,
        "The room rectangle should assign existing floor only");
    paintMode->click();
    QTest::qWait(10);
    auto* floorMaterial=roomTools->findChild<QComboBox*>("roomFloorMaterial");
    floorMaterial->setCurrentIndex(floorMaterial->findData(QString("stone")));
    require(!floorMaterial->itemIcon(floorMaterial->currentIndex()).isNull(),"Floor material should show a stamp preview");
    QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,position(10,5));
    require(visual->world()->room->plan.zones.at(zone).value("floor","")=="stone",
        "Clicking floor applies the selected stamp to its zone");
    auto* wallMaterial=roomTools->findChild<QComboBox*>("roomWallMaterial");
    wallMaterial->setCurrentIndex(wallMaterial->findData(QString("paper")));
    const auto beforeWall=visual->world()->back[1].cells;
    QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,position(10,4));
    require(visual->world()->back[1].cells!=beforeWall && wallMaterial->currentData()==QString("paper"),
        "Clicking a wall changes its facade and keeps the selected material");
    for (const auto* key:{"roomShadows","floorTrimEnabled","wallTrimEnabled","ceilingTrimEnabled"}) {
        auto* toggle=roomTools->findChild<QCheckBox*>(key);
        require(toggle && toggle->isVisible(),"Generated decoration should have independent controls");
        const auto before=visual->world()->room->decor;
        toggle->setChecked(!toggle->isChecked());
        require(visual->world()->room->decor->pixels!=before->pixels &&
            visual->world()->room->plan.walkable({10,5}),"Decoration changes only the rendered map");
        undo->trigger();
        require(visual->world()->room->decor->pixels==before->pixels,"Undo restores the generated decoration");
    }
    undo->trigger(); // Wall material
    undo->trigger(); // Floor material
    undo->trigger(); // Assign area
    undo->trigger(); // Create zone
    const auto assets=workspace->layout().groupWith("assets");
    workspace->move("visual-map",assets,cn::studio::DropZone::Tabs,0);
    QTest::qWait(30);
    require(workspace->layout().groupWith("visual-map")==assets && visual->world()->room->plan.walkable({10,5}),
        "Moving the visual tab must keep the active room and edits");
    undo->trigger();
    require(!visual->world()->room->plan.walkable({10,5})&&!canvas->world()->room->plan.walkable({11,5}),
        "One undo should erase the entire plan rectangle on both canvases");
    workspace->close({"visual-map"});
    QTest::qWait(30);
    require(editor->isHidden()&&!editor->isAncestorOf(panel),"Closing the tab must return the original room tools");

    workspace->activate("scene:"+project.startupScene());
    workspace->activate("rooms");
    QTest::qWait(10);
    canvas->frameMap();
    mode->setCurrentIndex(1);
    const auto region=canvas->mapToCanvas({size*3.5,(cn::roomTopPadding+1.5)*size}).toPoint();
    QTest::mouseClick(canvas,Qt::LeftButton,Qt::NoModifier,region);
    require(panel->findChild<QComboBox*>("roomZone")->currentData()==QString("room"),
        "The standalone panel should select the clicked floor zone");
    auto* floor=panel->findChild<QComboBox*>("roomFloorMaterial");
    const auto stone=floor->findData(QString("stone"));
    floor->setCurrentIndex(stone);
    QMetaObject::invokeMethod(floor,"activated",Qt::DirectConnection,Q_ARG(int,stone));
    mode->setCurrentIndex(2);
    const cn::RoomCell drop{5,cn::roomTopPadding+1};
    const auto ghost=canvas->onRoomFurnitureGhost(project.asset(bed),drop);
    require(ghost && ghost->problem.empty(),"The furniture placement preview should accept a free floor cell");
    canvas->onRoomFurnitureDrop(project.asset(bed),drop);
    require(canvas->world()->furniture.size()==2,"Placing from the library should create a scene object");
    auto* styles=panel->findChild<QComboBox*>("roomFurnitureStyle");
    styles->setCurrentIndex(1);
    panel->findChild<QPushButton*>("roomReplaceFurniture")->click();
    save->trigger();
    const auto savedNode=cn::readJson(file).at("objects")[0];
    const auto& saved=savedNode.at("roomLayout");
    require(saved.at("zones").at("room").value("floor","")=="stone" && saved.at("floorTiles").contains("5,3"),
        "Changing a zone material must preserve the hand-painted floor tile");
    const auto& placed=savedNode.at("children").back();
    require(placed.at("sprite").at("asset").get<std::string>().ends_with("alt-bed-"+std::to_string(size)+".furniture") &&
            placed.at("x")==5*size&&placed.at("y")==drop.y*size&&placed.at("collider")==true,
        "Changing a furniture variant must preserve its position and collider");

    hierarchy->setCurrentItem(hierarchy->topLevelItem(0)->child(0));
    auto* addMenu=window.findChild<QPushButton*>("hierarchyAdd")->menu();
    QMetaObject::invokeMethod(addMenu,"aboutToShow");
    addMenu->findChild<QAction*>("createTileMap2D")->trigger();
    require(canvas->world()->room->plan.wallHeight==3&&canvas->world()->furniture.size()==2,
        "Nesting the room plan must preserve its geometry and furniture");
    mode->setCurrentIndex(0);
    panel->findChild<QSpinBox*>("roomWallHeight")->setValue(2);
    save->trigger();
    const auto nestedRoom=project.readScene(project.startupScene()).at("objects")[0];
    require(cn::mapTileSource(nestedRoom).at("roomLayout").at("wallHeight")==2&&
            cn::loadMap2D(project,nestedRoom).room->plan.floor==canvas->world()->room->plan.floor,
        "The nested room plan must remain editable and readable by the world loader");

    auto* create=panel->findChild<QPushButton*>("roomCreate");
    require(create,"Studio must expose the room creation command");
    bool configured=false;
    QTimer::singleShot(0,&window,[&] {
        auto* dialog=window.findChild<QDialog*>("roomCreateDialog");
        if (!dialog) return;
        auto* grid=dialog->findChild<QComboBox*>("roomCreateGrid");
        grid->setCurrentIndex(grid->findData(size));
        dialog->findChild<QSpinBox*>("roomCreateColumns")->setValue(48);
        dialog->findChild<QSpinBox*>("roomCreateRows")->setValue(50);
        dialog->findChild<QSpinBox*>("roomCreateWallHeight")->setValue(24);
        configured=true;
        dialog->accept();
    });
    create->click();
    require(configured&&canvas->world()->room->plan.columns==48&&canvas->world()->room->plan.rows==50&&
        canvas->world()->tileWidth==size&&canvas->world()->room->plan.wallHeight==24,
        "Room creation must honor grid, plan size and wall height");
    save->trigger();
    require(cn::readJson(file).at("defaultMap")=="room","Adding a room map must preserve the startup map");

    hierarchy->setCurrentItem(hierarchy->topLevelItem(0));
    window.findChild<QPushButton*>("addInspectorTopDownMechanic")->click();
    auto* mechanic=hierarchy->currentItem();
    auto* emptyMap=mechanic->child(2);
    require(emptyMap && !canvas->world()->room,"A new empty map starts in manual tile mode");
    const auto emptyId=emptyMap->data(0,Qt::UserRole).toString().toStdString();
    const auto sceneCount=hierarchy->topLevelItem(0)->childCount();
    hierarchy->setCurrentItem(emptyMap);
    window.findChild<QPushButton*>("openVisualMapEditor")->click();
    planMode->click();
    QTimer::singleShot(0,&window,[&]{
        if (auto* dialog=window.findChild<QDialog*>("roomCreateDialog")) {
            auto* grid=dialog->findChild<QComboBox*>("roomCreateGrid");
            grid->setCurrentIndex(grid->findData(size));
            dialog->accept();
        }
    });
    roomTools->findChild<QPushButton*>("roomCreate")->click();
    require(visual->world()->room && visual->world()->tileWidth==size &&
        hierarchy->currentItem()->data(0,Qt::UserRole).toString().toStdString()==emptyId &&
        hierarchy->topLevelItem(0)->childCount()==sceneCount,
        "Setting up rooms on a blank map should preserve its identity and update the inherited grid");
    QTest::qWait(10);
    visual->frameMap();
    using Tool=cn::studio::qt::RoomPanel;
    setTool(Tool::Brush);
    QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,position(2,2));
    require(visual->world()->room->plan.walkable({2,2}) &&
        visual->world()->room->wallAt(2+cn::roomSidePadding,1+cn::roomTopPadding,visual->world()->columns),
        "Brushing the floor should generate the wall above it");
    setTool(Tool::Select);
    drag(position(2,2),position(4,3));
    require(visual->tileSelection().size()==QSize(3,2),"The planner must select a rectangular area");
    setTool(Tool::Fill);
    QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,position(4,3));
    require(visual->world()->room->plan.walkable({4,3}) && !visual->world()->room->plan.walkable({5,3}),
        "The fill tool must respect the current selection");
    QTest::keyClick(visual,Qt::Key_Delete);
    require(!visual->world()->room->plan.walkable({2,2}) && !visual->world()->room->plan.walkable({4,3}),
        "Delete must clear floor inside the selection");
    undo->trigger();
    QTest::keyClick(visual,Qt::Key_Escape);
    setTool(Tool::Erase);
    QTest::mouseClick(visual,Qt::LeftButton,Qt::NoModifier,position(4,3));
    require(visual->world()->room->plan.walkable({2,2}) && !visual->world()->room->plan.walkable({4,3}),
        "The eraser must clear the targeted floor cell only");
    roomTools->findChild<QSpinBox*>("roomWallClearance")->setValue(3);
    require(visual->world()->room->plan.clearanceAboveWall==3,"The planner should apply the new clearance in cells");
    hierarchy->setCurrentItem(hierarchy->currentItem()->parent());
    auto* inspector=window.findChild<QScrollArea*>("studioInspector");
    auto* roomWidth=inspector->widget()->findChild<QDoubleSpinBox*>("inspector..mapWidth");
    require(roomWidth && roomWidth->value()==32,"The mechanic exposes the plan width without renderer padding");
    roomWidth->setValue(38);
    QMetaObject::invokeMethod(roomWidth,"editingFinished");
    require(visual->world()->room->plan.columns==38 && visual->world()->room->plan.walkable({2,2}),
        "Resizing a room plan preserves floor coordinates");
    save->trigger();
    const auto persisted=project.readScene(project.startupScene());
    const auto* persistedMap=cn::findNode(persisted.at("objects"),emptyId);
    require(persistedMap && persistedMap->contains("mapFile") &&
        persistedMap->at("asset")=="Assets/Room-Kits/Default/default.room-kit.json",
        "A procedural map should reference the built-in materials by default");
    const auto savedWorld=cn::loadSceneMap2D(project,persisted.at("objects"),*persistedMap);
    require(savedWorld.room && savedWorld.room->decor && savedWorld.room->plan.clearanceAboveWall==3 &&
        savedWorld.room->plan.columns==38 &&
        savedWorld.room->plan.walkable({2,2}),"The map file should restore geometry and built-in finishes");
}
}

int main(int argc,char** argv) {
    if (argc!=2) return 1;
    QApplication app(argc,argv);
    cn::studio::qt::applyStudioTheme(app);
    QTemporaryDir temporary;
    try {
        require(temporary.isValid(),"Could not create room test project");
        const cn::fs::path root(temporary.path().toStdU16String());
        for (const auto size:{16,32}) {
            const auto project=cn::Project::create(root,"Room Test "+std::to_string(size),argv[1]);
            const auto kit=writeKit(project);
            world(project,kit,size);
            studio(project,kit,size);
        }
        std::cout<<"Room generation, editing and saving verified on both grids\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
