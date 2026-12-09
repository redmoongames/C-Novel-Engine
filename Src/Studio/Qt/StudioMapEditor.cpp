#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/RoomPanel.hpp"
#include "Studio/Qt/Workspace.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/SceneEditing.hpp"

#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QToolBar>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
constexpr std::uint32_t tileIndexMask=0x0fffffffu;
constexpr int toolbarIconSize=18, toolbarButtonSize=24;

enum class Icon { Hand, Select, Brush, Erase, Fill, Rectangle, Sample, Palette, Frame, Undo, Redo, Save };

void drawIcon(QPainter& painter,Icon icon) {
    switch (icon) {
    case Icon::Hand: {
        QPainterPath hand;
        hand.moveTo(6,15.5);
        hand.lineTo(3,10.5);
        hand.quadTo(2.4,9.1,3.6,8.7);
        hand.quadTo(4.4,8.6,5.3,10.2);
        hand.lineTo(5.3,4.5);
        hand.quadTo(5.3,2.5,7.4,3);
        hand.lineTo(7.4,7.2);
        hand.lineTo(7.4,2.8);
        hand.quadTo(8.6,1,9.6,2.8);
        hand.lineTo(9.6,7.2);
        hand.lineTo(9.6,3.8);
        hand.quadTo(10.7,2.1,11.8,3.8);
        hand.lineTo(11.8,7.5);
        hand.lineTo(11.8,5.7);
        hand.quadTo(13.1,4.1,14.1,5.7);
        hand.lineTo(14.1,11);
        hand.quadTo(14.1,13.3,12.4,15.5);
        hand.closeSubpath();
        painter.drawPath(hand);
        break;
    }
    case Icon::Select: {
        auto pen=painter.pen();
        pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.drawRect(QRectF(3,3,12,12));
        break;
    }
    case Icon::Brush: {
        painter.drawPolygon(QPolygonF{{7.5,9},{12.7,2.7},{14.5,2.5},{15.5,3.5},{15.3,5.3},{9,10.5}});
        QPainterPath bristles;
        bristles.moveTo(9,10.5);
        bristles.cubicTo(5.8,7.8,4,10.4,4,12.2);
        bristles.quadTo(3.9,14,2,14.7);
        bristles.cubicTo(5,16.9,11.8,14.2,9,10.5);
        painter.drawPath(bristles);
        break;
    }
    case Icon::Erase:
        painter.translate(9,9);
        painter.rotate(-45);
        painter.drawRoundedRect(QRectF(-6.5,-3.6,13,7.2),1.2,1.2);
        painter.drawLine(QPointF(-.5,-3.6),QPointF(-.5,3.6));
        break;
    case Icon::Fill: {
        painter.drawPolygon(QPolygonF{{7,3},{13,9},{8,14},{2,8}});
        painter.drawLine(QPointF(3.1,9.1),QPointF(12.9,9.1));
        painter.drawLine(QPointF(5.7,2),QPointF(8.7,5));
        QPainterPath drop;
        drop.moveTo(14.5,10.5);
        drop.cubicTo(16.2,12.8,17.4,14.8,14.5,15.5);
        drop.cubicTo(11.6,14.8,12.8,12.8,14.5,10.5);
        painter.drawPath(drop);
        break;
    }
    case Icon::Rectangle:
        painter.drawRect(QRectF(3,4,12,10));
        break;
    case Icon::Sample:
        painter.drawPolygon(QPolygonF{{3,12},{10.5,4.5},{13.5,7.5},{6,15},{3,15}});
        painter.drawRoundedRect(QRectF(11,2,4.5,4.5),1.2,1.2);
        painter.drawLine(QPointF(8.7,4.2),QPointF(13.8,9.3));
        break;
    case Icon::Palette:
        for (const int x : {3,10}) for (const int y : {3,10})
            painter.drawRoundedRect(QRectF(x,y,5,5),.6,.6);
        break;
    case Icon::Frame:
        painter.drawPolyline(QPolygonF{{3,7},{3,3},{7,3}});
        painter.drawPolyline(QPolygonF{{11,3},{15,3},{15,7}});
        painter.drawPolyline(QPolygonF{{15,11},{15,15},{11,15}});
        painter.drawPolyline(QPolygonF{{7,15},{3,15},{3,11}});
        break;
    case Icon::Undo:
    case Icon::Redo: {
        if (icon==Icon::Redo) {
            painter.translate(toolbarIconSize,0);
            painter.scale(-1,1);
        }
        painter.drawPolyline(QPolygonF{{6,3.5},{2.5,7.5},{6,11.5}});
        QPainterPath arrow(QPointF(2.5,7.5));
        arrow.lineTo(10.5,7.5);
        arrow.cubicTo(15,7.5,16.5,11.2,13.5,14.5);
        painter.drawPath(arrow);
        break;
    }
    case Icon::Save:
        painter.drawPolygon(QPolygonF{{3,3},{12.5,3},{15,5.5},{15,15},{3,15}});
        painter.drawPolyline(QPolygonF{{5.5,3},{5.5,7.5},{11,7.5},{11,3}});
        painter.drawPolyline(QPolygonF{{5.5,15},{5.5,11},{12.5,11},{12.5,15}});
        break;
    }
}

QIcon toolbarIcon(Icon icon,const QPalette& palette) {
    QIcon result;
    for (const auto& [mode,group] : {std::pair{QIcon::Normal,QPalette::Active},
                                    std::pair{QIcon::Disabled,QPalette::Disabled}}) {
        QPixmap pixmap(toolbarIconSize*2,toolbarIconSize*2);
        pixmap.setDevicePixelRatio(2);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette.color(group,QPalette::ButtonText),1.35,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        drawIcon(painter,icon);
        painter.end();
        result.addPixmap(pixmap,mode);
    }
    return result;
}

std::vector<RoomCell> cellsIn(QRect bounds) {
    std::vector<RoomCell> cells;
    if (bounds.isEmpty()) return cells;
    cells.reserve(std::size_t(bounds.width())*bounds.height());
    for (int y=bounds.top();y<=bounds.bottom();++y)
        for (int x=bounds.left();x<=bounds.right();++x) cells.push_back({x,y});
    return cells;
}
}

void StudioWindow::setupVisualMapEditor() {
    auto* body=new QWidget(workspace_);
    visualEditor_=body;
    body->setObjectName("visualMapEditor");
    auto* layout=new QVBoxLayout(body);
    layout->setContentsMargins(8,8,8,8);
    auto* modes=new QHBoxLayout;
    auto* group=new QButtonGroup(body);
    const auto addMode=[&](const QString& name,const char* id) {
        auto* button=new QPushButton(name,body);
        button->setObjectName(id);
        button->setCheckable(true);
        group->addButton(button);
        modes->addWidget(button);
        return button;
    };
    visualPlanButton_=addMode(tr("Планировщик помещений"),"visualPlanMode");
    visualPaintButton_=addMode(tr("Покрас тайлов"),"visualPaintMode");
    visualPaintButton_->setChecked(true);
    modes->addStretch();
    layout->addLayout(modes);
    const auto setMode=[this](bool planning){
        visualPlanning_=planning;
        visualCanvas_->setTileSelection({});
        visualCanvas_->cancelInteraction();
        refreshVisualMapTools();
        visualCanvas_->setFocus();
    };
    connect(visualPlanButton_,&QPushButton::clicked,this,[setMode]{setMode(true);});
    connect(visualPaintButton_,&QPushButton::clicked,this,[setMode]{setMode(false);});

    auto* toolbar=visualToolbar_=new QToolBar(body);
    toolbar->setObjectName("visualMapToolbar");
    toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    toolbar->setIconSize(QSize(toolbarIconSize,toolbarIconSize));
    visualTools_=new QActionGroup(body);
    const auto addButton=[toolbar](QAction* action){
        toolbar->addAction(action);
        if (auto* button=toolbar->widgetForAction(action)) {
            button->setFixedSize(toolbarButtonSize,toolbarButtonSize);
            button->setAccessibleName(action->text());
        }
    };
    const auto tool=[&](MapTool mode,Icon icon,const QString& label,const char* name){
        auto* action=new QAction(toolbarIcon(icon,body->palette()),label,visualTools_);
        action->setObjectName(name);
        action->setToolTip(label);
        action->setCheckable(true);
        action->setData(int(mode));
        addButton(action);
        return action;
    };
    tool(MapTool::Hand,Icon::Hand,tr("Рука"),"visualToolHand");
    tool(MapTool::Select,Icon::Select,tr("Выделение"),"visualToolSelect");
    tool(MapTool::Brush,Icon::Brush,tr("Кисть"),"visualToolBrush")->setChecked(true);
    tool(MapTool::Erase,Icon::Erase,tr("Ластик"),"visualToolErase");
    tool(MapTool::Fill,Icon::Fill,tr("Заливка"),"visualToolFill");
    tool(MapTool::Rectangle,Icon::Rectangle,tr("Прямоугольник"),"visualToolRectangle");
    tool(MapTool::Sample,Icon::Sample,tr("Пипетка"),"visualToolSample");
    toolbar->addSeparator();
    const auto command=[&](Icon icon,const QString& label){
        auto* action=new QAction(toolbarIcon(icon,body->palette()),label,toolbar);
        action->setToolTip(label);
        addButton(action);
        return action;
    };
    auto* palette=command(Icon::Palette,tr("Палитра тайлов"));
    palette->setObjectName("visualOpenTilePalette");
    auto* fit=command(Icon::Frame,tr("Вся карта"));
    fit->setObjectName("visualMapFit");
    toolbar->addSeparator();
    for (const auto& [action,icon]:{std::pair{undo_,Icon::Undo},std::pair{redo_,Icon::Redo},std::pair{save_,Icon::Save}}) {
        body->addAction(action);
        auto* buttonAction=command(icon,action->text());
        buttonAction->setEnabled(action->isEnabled());
        connect(action,&QAction::changed,buttonAction,[action,buttonAction]{ buttonAction->setEnabled(action->isEnabled()); });
        connect(buttonAction,&QAction::triggered,action,&QAction::trigger);
    }
    layout->addWidget(toolbar);
    auto* status=new QHBoxLayout;
    status->setSpacing(6);
    visualMapWarning_=new QLabel(body);
    visualMapWarning_->setObjectName("visualMapWarning");
    const auto warningIcon=body->style()->standardIcon(QStyle::SP_MessageBoxWarning);
    visualMapWarning_->setPixmap(warningIcon.pixmap(QSize(16,16),body->devicePixelRatioF()));
    status->addWidget(visualMapWarning_,0,Qt::AlignTop);
    visualMapInfo_=new QLabel(body);
    visualMapInfo_->setObjectName("visualMapInfo");
    visualMapInfo_->setTextFormat(Qt::PlainText);
    visualMapInfo_->setWordWrap(true);
    status->addWidget(visualMapInfo_,1);
    layout->addLayout(status);
    visualCanvas_=new MapCanvas(body);
    visualCanvas_->setObjectName("visualMapCanvas");
    visualCanvas_->showCombatGuides(false);
    auto* main=new QHBoxLayout;
    main->addWidget(visualCanvas_,1);
    auto* roomScroll=visualRoomTools_=new QScrollArea(body);
    roomScroll->setObjectName("visualRoomsTools");
    roomScroll->setWidgetResizable(true);
    roomScroll->setMinimumWidth(220);
    roomScroll->setMaximumWidth(280);
    visualRoomPanel_=new RoomPanel(roomScroll,RoomPanel::Presentation::Visual);
    for (const auto& [tool,icon]:{std::pair{RoomPanel::Rectangle,Icon::Rectangle},std::pair{RoomPanel::Brush,Icon::Brush},
         std::pair{RoomPanel::Erase,Icon::Erase},std::pair{RoomPanel::Fill,Icon::Fill},std::pair{RoomPanel::Select,Icon::Select}})
        visualRoomPanel_->setToolIcon(tool,toolbarIcon(icon,body->palette()));
    roomScroll->setWidget(visualRoomPanel_);
    roomScroll->hide();
    main->addWidget(roomScroll);
    layout->addLayout(main,1);
    visualRoomPanel_->onNewRoom=[this]{run([this]{addRoomRoot({},true);});};
    visualRoomPanel_->onNewZone=[this]{run([this]{
        if (addRoomZone()) {
            visualRoomPanel_->setTool(RoomPanel::ZoneRectangle);
            visualCanvas_->setFocus();
        }
    });};
    visualRoomPanel_->onEdit=[this](const std::string& key,const Json& value){
        run([&]{roomSetting(key,value,visualRoomPanel_->zone());});
    };
    visualRoomPanel_->onTargetChanged=[this]{
        roomWall_.reset();
        roomZone_=visualRoomPanel_->zone();
        refreshRoomPanel();
    };
    connect(fit,&QAction::triggered,visualCanvas_,&MapCanvas::frameMap);
    connect(palette,&QAction::triggered,this,[this]{ openTilePalette(true); });
    connect(visualTools_,&QActionGroup::triggered,this,[this]{
        visualCanvas_->cancelInteraction();
        refreshVisualMapTools();
        visualCanvas_->setFocus();
    });
    workspace_->registerTab(visualMapTab,tr("Визуальный редактор карты"),body,Workspace::TabType::Panel);
}

StudioWindow::MapTool StudioWindow::visualTool() const {
    return visualTools_->checkedAction()?MapTool(visualTools_->checkedAction()->data().toInt()):MapTool::Hand;
}

void StudioWindow::openVisualMapEditor() {
    if (!document_ || !canvas_ || !canvas_->world()) throw std::runtime_error("Откройте сцену с 2D-картой");
    if (activeAsset_) openScene(sceneId_);
    workspace_->open(visualMapTab,workspace_->layout().editorGroup());
    visualCanvas_->setFocus();
}

void StudioWindow::syncVisualMapEditor() {
    if (!visualEditor_) return;
    const auto& layout=workspace_->layout();
    const auto* group=layout.group(layout.groupWith(visualMapTab));
    const bool active=group && group->selected==visualMapTab;
    if (visualMapActive_==active) return;
    visualMapActive_=active;
    tileForm_->setRowVisible(tileLayer_,!active);
    if (active) refreshVisualMap();
    else {
        visualCanvas_->setMap(std::nullopt,Json::array(),false);
        visualCanvas_->setTileSelection({});
        visualSelectionLayer_.clear();
        refreshInspector();
    }
}

void StudioWindow::refreshVisualMap() {
    if (!visualMapActive_) return;
    const auto* node=document_&&!activeAsset_?editingMap(*document_):nullptr;
    const auto mapId=node?node->at("id").get<std::string>():std::string{};
    const bool switched=visualSceneId_!=sceneId_ || visualMapId_!=mapId;
    const bool newGeometry=node && canvas_ && canvas_->world() && (!visualCanvas_->world() ||
        bool(canvas_->world()->room)!=bool(visualCanvas_->world()->room));
    if (visualSceneId_!=sceneId_) bindMapCanvas(sceneId_,visualCanvas_);
    visualSceneId_=sceneId_;
    visualMapId_=mapId;
    if (switched) {
        visualSelectionLayer_.clear();
        visualCanvas_->setTileSelection({});
        smartTileBrush_=nullptr;
        visualPlanning_=node && mapTileSource(*node).contains("roomLayout");
    }
    if (newGeometry) visualCanvas_->setTileSelection({});
    if (node && canvas_ && canvas_->world()) {
        visualCanvas_->setMap(canvas_->world(),sceneMapChildren(document_->data.at("objects"),*node),switched,
                            document_->editorHidden,document_->editorLocked);
        visualCanvas_->setRootGizmos(document_->data,node);
        if (switched || newGeometry) QTimer::singleShot(0,visualCanvas_,&MapCanvas::frameMap);
    } else visualCanvas_->setMap(std::nullopt,Json::array(),false);
    refreshVisualMapTools();
}

const TileLayer* StudioWindow::visualPaintLayer() const {
    if (!visualMapActive_ || !document_ || activeAsset_ || !visualCanvas_->world()) return nullptr;
    const auto* selected=selectedTileLayer();
    if (!selected || !selected->value("enabled",true) || document_->editorLocked.contains(document_->selected) ||
        document_->isEditorHidden(document_->selected)) return nullptr;
    const auto& world=*visualCanvas_->world();
    for (const auto* layers:{&world.back,&world.front})
        if (const auto layer=std::ranges::find(*layers,document_->selected,&TileLayer::name);
            layer!=layers->end() && layer->authored) return &*layer;
    return nullptr;
}

bool StudioWindow::visualBrushAvailable() const {
    if (!visualCanvas_->world()) return false;
    const auto gid=tileBrush_&tileIndexMask;
    return std::ranges::any_of(visualCanvas_->world()->atlases,[&](const TileAtlas& atlas){
        return gid>=atlas.first && gid-atlas.first<std::uint32_t(atlas.count);
    });
}

void StudioWindow::refreshVisualMapTools() {
    if (!visualMapActive_) return;
    const bool roomEditing=visualRoomEditing();
    const bool showRoomPanel=visualPlanning_ || roomEditing;
    visualPlanButton_->setChecked(visualPlanning_);
    visualPaintButton_->setChecked(!visualPlanning_);

    // Keep map navigation and history visible in both modes.
    for (auto* action:visualToolbar_->actions()) {
        if (!action->objectName().startsWith("visualTool") && action->objectName()!="visualOpenTilePalette") continue;
        action->setVisible(!showRoomPanel);
    }
    visualRoomTools_->setVisible(showRoomPanel);
    if (showRoomPanel) {
        const auto* world=visualCanvas_->world()?&*visualCanvas_->world():nullptr;
        const auto* map=document_&&!activeAsset_?editingMap(*document_):nullptr;
        const auto* room=roomEditing?&*world->room:nullptr;
        if (!room) visualRoomPanel_->setInitializeCurrentMap(canInitializeRoomPlan());
        visualRoomPanel_->setMode(visualPlanning_?RoomPanel::Plan:RoomPanel::Finish);
        visualRoomPanel_->showRoom(project_?&*project_:nullptr,room&&map?&mapTileSource(*map):nullptr,
            roomWall_,roomZone_,room?room->conflicts.size():0,room?room->orphanedFinish:0,world?world->tileWidth:0);
    }
    visualCanvas_->setRoomHighlight(visualPlanning_ && roomEditing,visualPlanning_ && roomEditing,
        std::nullopt,showRoomPanel?visualRoomPanel_->zone():std::string{});
    visualMapInfo_->setVisible(!showRoomPanel);
    const auto* layer=showRoomPanel?nullptr:visualPaintLayer();
    const auto layerId=layer?layer->name:std::string{};
    if (visualSelectionLayer_!=layerId) {
        visualSelectionLayer_=layerId;
        visualCanvas_->setTileSelection({});
        visualCanvas_->cancelInteraction();
    }
    const bool brush=layer && visualBrushAvailable();
    for (auto* action:visualTools_->actions()) {
        const auto mode=MapTool(action->data().toInt());
        const bool usesBrush=mode==MapTool::Brush || mode==MapTool::Fill || mode==MapTool::Rectangle;
        action->setEnabled(mode==MapTool::Hand || (layer && (!usesBrush || brush)));
    }
    visualCanvas_->setHandTool(!showRoomPanel && visualTool()==MapTool::Hand);
    visualMapWarning_->setVisible(!showRoomPanel && !layer);
    if (showRoomPanel) return;
    if (!layer) {
        visualMapInfo_->setText(tr("Выберите в иерархии объект с компонентом Tile Map 2D, чтобы начать на нем рисовать"));
        visualMapInfo_->setToolTip({});
        return;
    }
    const auto name=QString::fromStdString(objectEditorName(*selectedTileLayer()));
    visualMapInfo_->setText(tr("Выбран слой: %1").arg(name));
    if (!brush) visualMapInfo_->setToolTip(tr("Выберите тайл в палитре"));
    else visualMapInfo_->setToolTip(smartTileBrush_.is_null()?QString{}:tr("Кисть Smart Tile 2D"));
}

bool StudioWindow::visualRoomEditing() const {
    return visualMapActive_ && visualCanvas_->world() && visualCanvas_->world()->room &&
        (visualPlanning_ || !selectedTileLayer());
}

void StudioWindow::paintVisualTiles(std::span<const RoomCell> cells,std::uint32_t gid) {
    const auto* layer=visualPaintLayer();
    if (!layer || cells.empty()) return;
    const auto id=layer->name;
    paintTiles(*project_,*document_,id,cells,gid,smartTileBrush_);
    refreshMap();
}

void StudioWindow::finishVisualStroke(const std::vector<RoomCell>& cells,Qt::KeyboardModifiers modifiers) {
    const auto* layer=visualPaintLayer();
    if (!layer || cells.empty()) return;
    const auto tool=visualTool();
    const bool erase=modifiers.testFlag(Qt::AltModifier) || tool==MapTool::Erase;
    if (tool!=MapTool::Select && !erase && !visualBrushAvailable()) return;
    const auto gid=erase?0u:tileBrush_;
    if (tool==MapTool::Brush || tool==MapTool::Erase) {
        paintVisualTiles(cells,gid);
        return;
    }
    const auto a=cells.front(),b=cells.back();
    const auto area=QRect(QPoint(a.x,a.y),QPoint(b.x,b.y)).normalized().intersected(QRect(0,0,layer->width,layer->height));
    if (tool==MapTool::Select) visualCanvas_->setTileSelection(area);
    else if (tool==MapTool::Rectangle) paintVisualTiles(cellsIn(area),gid);
}

void StudioWindow::visualTileClick(RoomCell cell,Qt::KeyboardModifiers modifiers) {
    const auto* layer=visualPaintLayer();
    if (!layer || cell.x<0 || cell.y<0 || cell.x>=layer->width || cell.y>=layer->height) return;
    if (visualTool()==MapTool::Sample || modifiers.testFlag(Qt::ShiftModifier)) {
        const auto gid=layer->cells[std::size_t(cell.y)*layer->width+cell.x];
        if (!gid) return;
        const auto* selected=selectedTileLayer();
        setTileBrush(gid);
        if (!selected) return;
        if (const auto children=selected->find("children");children!=selected->end()) {
            const auto tile=std::ranges::find_if(*children,[cell](const Json& object){
                if (!isTileObject(object)) return false;
                const auto& position=object.at("tile");
                return position.at("x")==cell.x && position.at("y")==cell.y;
            });
            if (tile!=children->end() && tile->contains("smartTile")) {
                smartTileBrush_=tile->at("smartTile");
                refreshVisualMapTools();
            }
        }
    } else if (visualTool()==MapTool::Fill && visualBrushAvailable()) fillVisualTiles(cell);
}

void StudioWindow::fillVisualTiles(RoomCell cell) {
    const auto* layer=visualPaintLayer();
    if (!layer) return;
    const auto index=[width=layer->width](RoomCell at){ return std::size_t(at.y)*width+at.x; };
    const auto from=layer->cells[index(cell)];
    if (from==tileBrush_ && smartTileBrush_.is_null()) return;
    const QRect bounds(0,0,layer->width,layer->height);
    std::vector<bool> visited(layer->cells.size());
    std::vector<RoomCell> cells{cell};
    visited[index(cell)]=true;
    for (std::size_t i=0;i<cells.size();++i) {
        const auto at=cells[i];
        for (const auto next:{RoomCell{at.x-1,at.y},RoomCell{at.x+1,at.y},RoomCell{at.x,at.y-1},RoomCell{at.x,at.y+1}}) {
            if (!bounds.contains(next.x,next.y)) continue;
            const auto offset=index(next);
            if (visited[offset] || layer->cells[offset]!=from) continue;
            visited[offset]=true;
            cells.push_back(next);
        }
    }
    paintVisualTiles(cells,tileBrush_);
}

void StudioWindow::eraseVisualSelection() {
    paintVisualTiles(cellsIn(visualCanvas_->tileSelection()),0);
}

} // namespace cn::studio::qt
