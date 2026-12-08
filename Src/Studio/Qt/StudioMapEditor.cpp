#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/RoomPanel.hpp"

#include <QAction>
#include <QComboBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>

namespace cn::studio::qt {

void StudioWindow::setupVisualMapEditor() {
    visualDock_=new QDockWidget(tr("Визуальный редактор карты"),this);
    visualDock_->setObjectName("visualMapEditor");
    visualDock_->setFeatures(QDockWidget::DockWidgetMovable|QDockWidget::DockWidgetFloatable|QDockWidget::DockWidgetClosable);
    auto* body=new QWidget(visualDock_);
    auto* layout=new QVBoxLayout(body);
    layout->setContentsMargins(8,8,8,8);
    auto* toolbar=new QHBoxLayout;
    visualMapInfo_=new QLabel(body);
    toolbar->addWidget(visualMapInfo_,1);
    for (auto* action:{undo_,redo_,save_}) {
        body->addAction(action);
        auto* button=new QToolButton(body);
        button->setDefaultAction(action);
        toolbar->addWidget(button);
    }
    auto* fit=new QToolButton(body);
    fit->setObjectName("visualMapFit");
    fit->setText(tr("Вся карта"));
    toolbar->addWidget(fit);
    auto* dock=new QToolButton(body);
    dock->setObjectName("toggleVisualMapDock");
    toolbar->addWidget(dock);
    layout->addLayout(toolbar);

    auto* split=new QSplitter(Qt::Horizontal,body);
    split->setChildrenCollapsible(false);
    auto* layers=new QWidget(split);
    auto* layerLayout=new QVBoxLayout(layers);
    layerLayout->setContentsMargins(0,0,4,0);
    layerLayout->addWidget(new QLabel(tr("Слои"),layers));
    visualLayers_=new QListView(layers);
    visualLayers_->setObjectName("visualMapLayers");
    visualLayers_->setModel(tileLayer_->model());
    visualLayers_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layerLayout->addWidget(visualLayers_,1);
    layers->setMinimumWidth(128);
    split->addWidget(layers);

    auto* center=new QWidget(split);
    auto* centerLayout=new QVBoxLayout(center);
    centerLayout->setContentsMargins(0,0,0,0);
    visualTool_=new QComboBox(center);
    visualTool_->setObjectName("visualMapTool");
    visualTool_->addItems({tr("Выделение объектов"),tr("Кисть"),tr("Ластик"),tr("Прямоугольник"),tr("Пипетка")});
    visualTool_->setCurrentIndex(int(MapTool::Brush));
    centerLayout->addWidget(visualTool_,0,Qt::AlignLeft);
    visualCanvas_=new MapCanvas(center);
    visualCanvas_->setObjectName("visualMapCanvas");
    visualCanvas_->showCombatGuides(false);
    centerLayout->addWidget(visualCanvas_,1);
    split->addWidget(center);

    auto* scroll=new QScrollArea(split);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(255);
    auto* controls=new QWidget(scroll);
    visualControls_=new QVBoxLayout(controls);
    visualControls_->setContentsMargins(2,0,2,0);
    visualControls_->addStretch();
    scroll->setWidget(controls);
    split->addWidget(scroll);
    split->setStretchFactor(1,1);
    split->setSizes({152,600,300});
    layout->addWidget(split,1);
    visualDock_->setWidget(body);
    addDockWidget(Qt::BottomDockWidgetArea,visualDock_);
    visualDock_->hide();

    visualRoomLink_=new QPushButton(tr("Открыть визуальный редактор"));
    visualTileLink_=new QPushButton(tr("Открыть визуальный редактор"));
    roomPanelHome_->addWidget(visualRoomLink_,0,Qt::AlignTop);
    tilePanelHome_->addWidget(visualTileLink_,0,Qt::AlignTop);
    for (auto* link:{visualRoomLink_,visualTileLink_}) {
        link->hide();
        connect(link,&QPushButton::clicked,this,[this]{ run([this]{ openVisualMapEditor(); }); });
    }
    connect(fit,&QToolButton::clicked,visualCanvas_,&MapCanvas::frameMap);
    connect(dock,&QToolButton::clicked,this,[this]{ visualDock_->setFloating(!visualDock_->isFloating()); });
    const auto updateDockLabel=[dock](bool floating){ dock->setText(floating?tr("Закрепить"):tr("Отсоединить")); };
    connect(visualDock_,&QDockWidget::topLevelChanged,this,updateDockLabel);
    updateDockLabel(false);
    connect(visualLayers_->selectionModel(),&QItemSelectionModel::currentChanged,this,[this](const QModelIndex& item){
        if (item.row()>0) tileLayer_->setCurrentIndex(item.row());
    });
    connect(tileLayer_,&QComboBox::currentIndexChanged,this,[this](int index){
        if (index>0 && visualLayers_->currentIndex().row()!=index)
            visualLayers_->setCurrentIndex(tileLayer_->model()->index(index,0));
    });
    connect(visualDock_,&QDockWidget::visibilityChanged,this,[this](bool visible){
        visualRoomLink_->setVisible(visible);
        visualTileLink_->setVisible(visible);
        tileForm_->setRowVisible(tileLayer_,!visible);
        if (visible) {
            visualControls_->insertWidget(0,roomPanel_);
            visualControls_->insertWidget(1,tilePanel_);
            refreshVisualMap();
        } else {
            roomPanelHome_->insertWidget(0,roomPanel_);
            tilePanelHome_->insertWidget(0,tilePanel_);
            roomPanel_->show();
            tilePanel_->show();
            visualCanvas_->setMap(std::nullopt,Json::array(),false);
            visualMapId_.clear();
        }
        refreshVisualMapTools();
    });
}

void StudioWindow::openVisualMapEditor() {
    if (!document_ || !canvas_ || !canvas_->world()) throw std::runtime_error("Откройте сцену с 2D-картой");
    if (activeAsset_) openScene(sceneId_);
    if (!visualDock_->property("opened").toBool()) {
        visualDock_->setProperty("opened",true);
        visualDock_->setFloating(true);
        visualDock_->resize(1080,660);
    }
    visualDock_->show();
    visualDock_->raise();
    if (visualDock_->isFloating()) visualDock_->activateWindow();
    visualCanvas_->setFocus();
}

void StudioWindow::refreshVisualMap() {
    if (visualDock_->isHidden()) return;
    const auto* node=document_&&!activeAsset_?editingMap(*document_):nullptr;
    const auto mapId=node?node->at("id").get<std::string>():std::string{};
    const bool switched=visualSceneId_!=sceneId_ || visualMapId_!=mapId;
    if (visualSceneId_!=sceneId_) bindMapCanvas(sceneId_,visualCanvas_);
    visualSceneId_=sceneId_;
    visualMapId_=mapId;
    if (node && canvas_->world()) {
        visualCanvas_->setMap(canvas_->world(),node->value("children",Json::array()),switched,
                            document_->editorHidden,document_->editorLocked);
        visualCanvas_->selectObjects(document_->selection());
        if (switched) QTimer::singleShot(0,visualCanvas_,&MapCanvas::frameMap);
    } else visualCanvas_->setMap(std::nullopt,Json::array(),false);
    refreshVisualMapTools();
}

void StudioWindow::refreshVisualMapTools() {
    if (visualDock_->isHidden()) return;
    const auto& world=visualCanvas_->world();
    const bool rooms=world && world->room.has_value();
    const bool tiles=world && tileLayer_->count()>1;
    const bool finish=rooms && roomPanel_->mode()==RoomPanel::Finish && roomPanel_->manual();
    roomPanel_->setVisible(rooms);
    tilePanel_->setVisible(tiles && (!rooms || finish));
    visualTool_->setVisible(tiles && !rooms);
    visualLayers_->setEnabled(tiles && !rooms);
    visualLayers_->setRowHidden(0,true);
    if (tiles && tileLayer_->currentIndex()<=0) tileLayer_->setCurrentIndex(1);
    if (tiles && visualLayers_->currentIndex().row()!=tileLayer_->currentIndex())
        visualLayers_->setCurrentIndex(tileLayer_->model()->index(tileLayer_->currentIndex(),0));
    if (!world) { visualMapInfo_->setText(tr("Откройте 2D-карту")); return; }
    const auto* map=document_?editingMap(*document_):nullptr;
    if (!map) return;
    visualMapInfo_->setText(tr("%1%2  ·  %3 × %4 px").arg(QString::fromStdString(map->value("name",visualMapId_)),document_->dirty()?" *":"")
        .arg(world->tileWidth).arg(world->tileHeight));
    const bool palette=tiles && (!rooms || finish);
    tileLayer_->setEnabled(palette);
    tileset_->setEnabled(palette);
    tileList_->setEnabled(palette);
    tileGid_->setEnabled(palette);
    visualCanvas_->setRoomHighlight(rooms && roomPanel_->mode()==RoomPanel::Plan,
        rooms && roomPanel_->mode()==RoomPanel::Finish && !roomPanel_->manual(),roomWall_,roomZone_);
    visualCanvas_->selectObjects(document_->selection());
}

}
