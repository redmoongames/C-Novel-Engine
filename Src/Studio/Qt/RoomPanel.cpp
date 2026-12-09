#include "Studio/Qt/RoomPanel.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>

namespace cn::studio::qt {
namespace {
QString text(const std::string& value) { return QString::fromStdString(value); }
std::string value(const QComboBox* box) { return box->currentData().toString().toStdString(); }
void select(QComboBox* box,const std::string& id) {
    const auto index=box->findData(text(id));
    if (index>=0) box->setCurrentIndex(index);
}
const Json empty=Json::object();
const Json& object(const Json& data,std::string_view key) {
    const auto it=data.find(key);
    return it==data.end()?empty:*it;
}
constexpr std::array trimKeys{"floorTrim","wallTrim","ceilingTrim"};
constexpr std::array trimFlags{"floorTrimEnabled","wallTrimEnabled","ceilingTrimEnabled"};
}

RoomPanel::RoomPanel(QWidget* parent,Presentation presentation):QWidget(parent),
    visual_(presentation==Presentation::Visual) {
    setObjectName(visual_?"visualRoomsPanel":"roomsPanel");
    auto* layout=new QVBoxLayout(this);
    hint_=new QLabel(tr("Создайте карту комнат или выберите существующую."),this);
    hint_->setWordWrap(true);
    layout->addWidget(hint_);
    create_=new QPushButton(tr("Новая карта комнат…"),this);
    create_->setObjectName("roomCreate");
    layout->addWidget(create_);
    connect(create_,&QPushButton::clicked,this,[this]{if (onNewRoom) onNewRoom();});
    editor_=new QWidget(this);
    auto* body=new QVBoxLayout(editor_);
    body->setContentsMargins(0,0,0,0);
    auto* common=new QFormLayout;
    mode_=new QComboBox(editor_);
    mode_->setObjectName("roomMode");
    mode_->addItems({tr("План"),tr("Отделка"),tr("Мебель")});
    zones_=new QComboBox(editor_);
    zones_->setObjectName("roomZone");
    grid_=new QLabel(editor_);
    if (visual_) mode_->hide();
    else common->addRow(tr("Режим"),mode_);
    if (!visual_) common->addRow(tr("Зона"),zones_);
    common->addRow(tr("Клетка"),grid_);
    body->addLayout(common);

    planPage_=new QWidget(editor_);
    auto* plan=new QFormLayout(planPage_);
    plan->setContentsMargins(0,0,0,0);
    tool_=new QComboBox(planPage_);
    tool_->setObjectName("roomTool");
    const auto addTool=[&](Tool tool,const QString& name){tool_->addItem(name,int(tool));};
    if (visual_) {
        addTool(Rectangle,tr("Прямоугольная область"));
        addTool(Brush,tr("Кисть пола"));
        addTool(Erase,tr("Ластик"));
        addTool(Fill,tr("Заливка"));
        addTool(Select,tr("Выделение"));
        addTool(ZoneRectangle,tr("Область комнаты"));
        tool_->setItemData(tool_->findData(Fill),tr("Заполняет связанную область. Выделение ограничивает заливку."),Qt::ToolTipRole);
        tool_->setItemData(tool_->findData(Select),tr("Выделите прямоугольник. Delete удаляет пол, Esc снимает выделение."),Qt::ToolTipRole);
    } else {
        addTool(Brush,tr("Кисть пола"));
        addTool(Rectangle,tr("Прямоугольник"));
        addTool(Erase,tr("Ластик"));
    }
    addTool(Opening,tr("Проём"));
    addTool(Stone,tr("Каменная преграда"));
    setTool(Brush);
    height_=new QSpinBox(planPage_);
    height_->setObjectName("roomWallHeight");
    height_->setRange(1,maxRoomWallHeight);
    clearance_=new QSpinBox(planPage_);
    clearance_->setObjectName("roomWallClearance");
    clearance_->setRange(0,roomTopPadding-1);
    clearance_->setToolTip(tr("Пустые клетки между верхом стены и полом выше"));
    auto* addZone=new QPushButton(visual_?tr("Новая комната…"):tr("Добавить зону…"),planPage_);
    addZone->setObjectName("roomAddZone");
    plan->addRow(tr("Инструмент"),tool_);
    plan->addRow(tr("Высота стен"),height_);
    plan->addRow(tr("Пустота над стеной"),clearance_);
    if (visual_) plan->addRow(tr("Комната"),zones_);
    plan->addRow(addZone);
    body->addWidget(planPage_);

    finishPage_=new QWidget(editor_);
    auto* finish=new QFormLayout(finishPage_);
    finish->setContentsMargins(0,0,0,0);
    const auto combo=[&](const QString& name,const char* id,bool show=true) {
        auto* box=new QComboBox(finishPage_);
        box->setObjectName(id);
        if (show) finish->addRow(name,box);
        else box->hide();
        return box;
    };
    floor_=combo(tr("Материал пола"),"roomFloorMaterial");
    wall_=combo(tr("Материал стены"),"roomWallMaterial");
    if (visual_) for (auto* box:{floor_,wall_}) box->setIconSize(QSize(40,28));
    floorTrim_=combo(tr("Напольный плинтус"),"roomFloorTrim",!visual_);
    wallTrim_=combo(tr("Настенный плинтус"),"roomWallTrim",!visual_);
    ceilingTrim_=combo(tr("Потолочный плинтус"),"roomCeilingTrim",!visual_);
    frame_=new QCheckBox(tr("Деревянная рамка"),finishPage_);
    shadows_=new QCheckBox(tr("Тени стен"),finishPage_);
    shadows_->setObjectName("roomShadows");
    manual_=new QCheckBox(tr("Потайловая кисть"),finishPage_);
    manual_->setObjectName("roomManualTiles");
    auto* palette=new QPushButton(tr("Открыть палитру тайлов"),finishPage_);
    finish->addRow(frame_);
    finish->addRow(shadows_);
    if (visual_) {
        manual_->hide();
        palette->hide();
        const std::array labels{tr("Напольный плинтус"),tr("Настенный плинтус"),tr("Потолочный плинтус")};
        for (std::size_t i=0;i<trimFlags.size();++i) {
            auto* control=new QCheckBox(labels[i],finishPage_);
            control->setObjectName(QString::fromLatin1(trimFlags[i]));
            finish->addRow(control);
            trimEnabled_[i]=control;
            connect(control,&QCheckBox::toggled,this,[this,i](bool on){
                if (!painting_ && onEdit) onEdit(trimFlags[i],on);
            });
        }
    } else {
        finish->addRow(manual_);
        finish->addRow(palette);
    }
    body->addWidget(finishPage_);

    furniturePage_=new QWidget(editor_);
    auto* furniture=new QFormLayout(furniturePage_);
    furniture->setContentsMargins(0,0,0,0);
    furniture_=new QComboBox(furniturePage_);
    styles_=new QComboBox(furniturePage_);
    styles_->setObjectName("roomFurnitureStyle");
    auto* place=new QPushButton(tr("Поставить на карту"),furniturePage_);
    auto* replace=new QPushButton(tr("Заменить оформление выделенного"),furniturePage_);
    place->setObjectName("roomPlaceFurniture");
    replace->setObjectName("roomReplaceFurniture");
    furniture->addRow(tr("Предмет"),furniture_);
    furniture->addRow(tr("Вариант"),styles_);
    furniture->addRow(place);
    furniture->addRow(replace);
    body->addWidget(furniturePage_);
    layout->addWidget(editor_);
    layout->addStretch();
    editor_->hide();
    connect(mode_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this]{
        updatePage();
        if (!painting_ && onModeChanged) onModeChanged();
    });
    connect(manual_,&QCheckBox::toggled,this,[this]{ if (!painting_ && onModeChanged) onModeChanged(); });
    connect(zones_,&QComboBox::activated,this,[this]{if (onTargetChanged) onTargetChanged();});
    connect(height_,&QSpinBox::valueChanged,this,[this](int h){if (!painting_&&onEdit) onEdit("wallHeight",h);});
    connect(clearance_,&QSpinBox::valueChanged,this,[this](int h){if (!painting_&&onEdit) onEdit("clearanceAboveWall",h);});
    connect(addZone,&QPushButton::clicked,this,[this]{if (onNewZone) onNewZone();});
    for (const auto& [key,box]:std::initializer_list<std::pair<const char*,QComboBox*>>{
         {"floor",floor_},{"wall",wall_},{"floorTrim",floorTrim_},{"wallTrim",wallTrim_},{"ceilingTrim",ceilingTrim_}}) {
        connect(box,&QComboBox::activated,this,[this,key,box]{
            const auto id=value(box);
            if (!visual_ && !painting_ && onEdit) onEdit(key,id.empty()?Json(nullptr):Json(id));
        });
    }
    connect(frame_,&QCheckBox::toggled,this,[this](bool on){if (!painting_&&onEdit) onEdit("frame",on);});
    connect(shadows_,&QCheckBox::toggled,this,[this](bool on){if (!painting_&&onEdit) onEdit("shadows",on);});
    connect(palette,&QPushButton::clicked,this,[this]{manual_->setChecked(true); if (onTiles) onTiles();});
    connect(furniture_,qOverload<int>(&QComboBox::currentIndexChanged),this,[this]{updateStyles();});
    connect(place,&QPushButton::clicked,this,[this]{if (editing_&&onPlace) onPlace();});
    connect(replace,&QPushButton::clicked,this,[this]{if (editing_&&onReplace) onReplace();});
    updatePage();
}

RoomPanel::Mode RoomPanel::mode() const { return Mode(mode_->currentIndex()); }
RoomPanel::Tool RoomPanel::tool() const { return Tool(tool_->currentData().toInt()); }
bool RoomPanel::manual() const { return manual_->isChecked(); }
std::string RoomPanel::zone() const { return value(zones_); }
std::string RoomPanel::floorMaterial() const { return value(floor_); }
std::string RoomPanel::wallMaterial() const { return value(wall_); }
void RoomPanel::setMode(Mode mode) { mode_->setCurrentIndex(mode); }
void RoomPanel::setTool(Tool tool) { tool_->setCurrentIndex(tool_->findData(int(tool))); }
void RoomPanel::setToolIcon(Tool tool,const QIcon& icon) {
    if (const auto index=tool_->findData(int(tool));index>=0) tool_->setItemIcon(index,icon);
}
void RoomPanel::setInitializeCurrentMap(bool current) {
    create_->setText(current?tr("Настроить план этой карты…"):tr("Новая карта комнат…"));
}
std::string RoomPanel::furnitureAsset() const { return value(styles_); }

void RoomPanel::updatePage() {
    planPage_->setVisible(mode()==Plan);
    finishPage_->setVisible(mode()==Finish);
    furniturePage_->setVisible(mode()==Furniture);
}

void RoomPanel::setKit(const Project& project,const std::string& path) {
    const auto file=project.asset(path);
    if (kit_ && kitPath_==file) return;
    kit_=readRoomKit(project,path);
    kitPath_=file;
    installedPrefix_=kit_->root.lexically_relative(project.root()).generic_string()+"/";
    floor_->clear();
    wall_->clear();
    furniture_->clear();
    const auto addMaterial=[&](QComboBox* box,const Json& data,const std::string& id,
                               const std::string& image,const QRect& stamp){
        const auto label=text(data.at("name"));
        if (!visual_) { box->addItem(label,text(id)); return; }
        const QPixmap atlas(QString::fromStdU16String(kit_->file(image).u16string()));
        const auto preview=atlas.copy(stamp).scaled(box->iconSize(),Qt::KeepAspectRatio,Qt::FastTransformation);
        box->addItem(QIcon(preview),label,text(id));
    };
    for (const auto& [id,data]:kit_->data.at("floors").items()) {
        const auto& repeat=data.at("repeatCells");
        addMaterial(floor_,data,id,data.at("variants").at("16").at("image"),
            {0,0,repeat[0].get<int>()*16,repeat[1].get<int>()*16});
    }
    const auto& walls=kit_->data.at("walls");
    for (const auto& data:walls.at("stamps")) {
        const auto& stamp=data.at("atlasRect16");
        addMaterial(wall_,data,data.at("id"),walls.at("variants").at("16").at("image"),
            {stamp[0],stamp[1],stamp[2],stamp[3]});
    }
    for (const auto& [kind,box]:std::initializer_list<std::pair<const char*,QComboBox*>>{
         {"floor",floorTrim_},{"wall",wallTrim_},{"ceiling",ceilingTrim_}}) {
        box->clear();
        box->addItem(tr("Без плинтуса"),QString{});
        const auto id=kit_->data.at("trim").at(kind).at("id").get<std::string>();
        box->addItem(id=="wood"?tr("Дерево"):text(id),text(id));
        for (const auto& [style,data]:object(kit_->data.at("trim").at(kind),"styles").items())
            box->addItem(text(data.at("name")),text(style));
    }
    for (const auto& type:kit_->data.at("furniture"))
        furniture_->addItem(text(type.at("name")),text(type.at("id")));
}

void RoomPanel::inspectKit(const Project& project,const std::string& path) {
    setKit(project,path);
    editing_=false;
    cellSize_=16;
    updateStyles();
    editor_->show();
    hint_->setText(tr("Набор %1 · материалы, декор и мебель. Для редактирования создайте карту комнат.")
        .arg(text(kit_->data.at("id"))));
    QStringList grids;
    for (const int size:kit_->data.at("cellSizes")) grids.push_back(tr("%1 × %1 px").arg(size));
    grid_->setText(grids.join(" · "));
    planPage_->setEnabled(false);
    finishPage_->setEnabled(false);
    painting_=true;
    setMode(Furniture);
    painting_=false;
}

void RoomPanel::showRoom(const Project* project,const Json* node,const std::optional<RoomCell>& wall,
                         const std::string& selectedZone,std::size_t conflicts,std::size_t orphaned,int gridSize) {
    const bool hasRoom=project && node && node->contains("roomLayout");
    create_->setVisible(!visual_ || !hasRoom);
    if (!hasRoom) {
        editing_=false;
        editor_->hide();
        hint_->setText(tr("Создайте карту комнат или выберите существующую."));
        return;
    }
    const auto& layout=node->at("roomLayout");
    const int size=gridSize;
    const bool kitChanged=!kit_ || kitPath_!=project->asset(node->at("asset"));
    const bool updateFurniture=kitChanged || size!=cellSize_;
    painting_=true;
    cellSize_=size;
    try { setKit(*project,node->at("asset")); }
    catch (...) { painting_=false; throw; }
    editor_->show();
    editing_=true;
    planPage_->setEnabled(true);
    finishPage_->setEnabled(true);
    grid_->setText(tr("%1 × %1 px").arg(size));
    const int height=layout.at("wallHeight"),clearance=layout.value("clearanceAboveWall",defaultRoomClearance);
    auto label=conflicts?tr("Конфликтов зазора: %1. Нужно свободных клеток по вертикали: %2.")
        .arg(qulonglong(conflicts)).arg(height+clearance):
        visual_?(mode()==Plan?tr("Рисуйте пол или выделите область комнаты на существующем полу."):
            tr("Выберите материал и щёлкните по полу комнаты или по стене.")):
        wall?tr("Выбран фасад у клетки %1, %2").arg(wall->x+1).arg(wall->y+1):tr("Выбрана зона пола");
    if (orphaned) label+=tr("\nПравки отделки без поверхности: %1").arg(qulonglong(orphaned));
    hint_->setText(label);
    zones_->clear();
    for (const auto& [id,zone]:layout.at("zones").items()) zones_->addItem(text(zone.at("name")),text(id));
    select(zones_,selectedZone);
    const auto& zone=layout.at("zones").at(value(zones_));
    const auto& defaults=kit_->data.at("defaults");
    const auto& decor=object(layout,"decor");
    const auto& surface=wall?object(object(layout,"surfaces"),roomKey(*wall)):empty;
    const auto effective=[&](const char* key,bool local) {
        const auto& entry=local&&surface.contains(key)?surface.at(key):zone.contains(key)?zone.at(key):
            decor.contains(key)?decor.at(key):defaults.at(key);
        return entry.is_string()?entry.get<std::string>():std::string{};
    };
    height_->setMaximum(std::min(maxRoomWallHeight,roomTopPadding-clearance));
    clearance_->setMaximum(roomTopPadding-height);
    height_->setValue(height);
    clearance_->setValue(clearance);
    if (!visual_ || kitChanged) {
        select(floor_,effective("floor",false));
        select(wall_,effective("wall",true));
    }
    select(floorTrim_,effective("floorTrim",true));
    select(wallTrim_,effective("wallTrim",true));
    select(ceilingTrim_,effective("ceilingTrim",true));
    frame_->setChecked(decor.value("frame",defaults.value("frameEnabled",true)));
    shadows_->setChecked(decor.value("shadows",true));
    if (visual_) for (std::size_t i=0;i<trimFlags.size();++i) {
        const auto key=trimKeys[i];
        const auto& global=decor.contains(key)?decor.at(key):defaults.at(key);
        const auto hasProfile=[&](const Json& entries){
            return std::ranges::any_of(entries,[&](const Json& entry){return entry.contains(key) && !entry.at(key).is_null();});
        };
        trimEnabled_[i]->setChecked(decor.value(trimFlags[i],
            !global.is_null() || hasProfile(layout.at("zones")) || hasProfile(object(layout,"surfaces"))));
    }
    if (updateFurniture) updateStyles();
    painting_=false;
}

void RoomPanel::updateStyles() {
    styles_->clear();
    if (!kit_) return;
    const auto key=std::to_string(cellSize_);
    for (const auto& type:kit_->data.at("furniture")) {
        if (type.at("id")!=value(furniture_)) continue;
        for (const auto& style:type.at("variants"))
            if (style.contains(key))
                styles_->addItem(text(style.at("name")),text(installedPrefix_+style.at(key).at("definition").get<std::string>()));
    }
}

bool RoomPanel::sameFurnitureKind(const std::string& asset) const {
    if (!kit_) return false;
    for (const auto& type:kit_->data.at("furniture")) {
        if (type.at("id")!=value(furniture_)) continue;
        for (const auto& style:type.at("variants")) for (const auto* key:{"16","32"})
            if (style.contains(key) && asset==installedPrefix_+style.at(key).at("definition").get<std::string>()) return true;
    }
    return false;
}
}
