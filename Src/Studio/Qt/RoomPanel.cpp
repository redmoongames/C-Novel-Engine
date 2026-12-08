#include "Studio/Qt/RoomPanel.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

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
}

RoomPanel::RoomPanel(QWidget* parent):QWidget(parent) {
    setObjectName("roomsPanel");
    auto* layout=new QVBoxLayout(this);
    hint_=new QLabel(tr("Создайте карту комнат или выберите существующую."),this);
    hint_->setWordWrap(true);
    layout->addWidget(hint_);
    auto* create=new QPushButton(tr("Новая карта комнат…"),this);
    create->setObjectName("roomCreate");
    layout->addWidget(create);
    connect(create,&QPushButton::clicked,this,[this]{if (onNewRoom) onNewRoom();});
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
    common->addRow(tr("Режим"),mode_);
    common->addRow(tr("Зона"),zones_);
    common->addRow(tr("Клетка"),grid_);
    body->addLayout(common);

    planPage_=new QWidget(editor_);
    auto* plan=new QFormLayout(planPage_);
    plan->setContentsMargins(0,0,0,0);
    tool_=new QComboBox(planPage_);
    tool_->setObjectName("roomTool");
    tool_->addItems({tr("Кисть пола"),tr("Прямоугольник"),tr("Ластик"),tr("Проём"),tr("Каменная преграда")});
    height_=new QSpinBox(planPage_);
    height_->setObjectName("roomWallHeight");
    height_->setRange(1,24);
    auto* addZone=new QPushButton(tr("Добавить зону…"),planPage_);
    plan->addRow(tr("Инструмент"),tool_);
    plan->addRow(tr("Высота стен"),height_);
    plan->addRow(addZone);
    body->addWidget(planPage_);

    finishPage_=new QWidget(editor_);
    auto* finish=new QFormLayout(finishPage_);
    finish->setContentsMargins(0,0,0,0);
    const auto combo=[&](const QString& name,const char* id) {
        auto* box=new QComboBox(finishPage_);
        box->setObjectName(id);
        finish->addRow(name,box);
        return box;
    };
    floor_=combo(tr("Материал пола"),"roomFloorMaterial");
    wall_=combo(tr("Материал стены"),"roomWallMaterial");
    floorTrim_=combo(tr("Напольный плинтус"),"roomFloorTrim");
    wallTrim_=combo(tr("Настенный плинтус"),"roomWallTrim");
    ceilingTrim_=combo(tr("Потолочный плинтус"),"roomCeilingTrim");
    frame_=new QCheckBox(tr("Рамка"),finishPage_);
    shadows_=new QCheckBox(tr("Тени"),finishPage_);
    manual_=new QCheckBox(tr("Потайловая кисть"),finishPage_);
    manual_->setObjectName("roomManualTiles");
    auto* palette=new QPushButton(tr("Открыть палитру тайлов"),finishPage_);
    finish->addRow(frame_);
    finish->addRow(shadows_);
    finish->addRow(manual_);
    finish->addRow(palette);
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
    connect(addZone,&QPushButton::clicked,this,[this]{if (onNewZone) onNewZone();});
    for (const auto& [key,box]:std::initializer_list<std::pair<const char*,QComboBox*>>{
         {"floor",floor_},{"wall",wall_},{"floorTrim",floorTrim_},{"wallTrim",wallTrim_},{"ceilingTrim",ceilingTrim_}}) {
        connect(box,&QComboBox::activated,this,[this,key,box]{
            const auto id=value(box);
            if (!painting_&&onEdit) onEdit(key,id.empty()?Json(nullptr):Json(id));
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
RoomPanel::Tool RoomPanel::tool() const { return Tool(tool_->currentIndex()); }
bool RoomPanel::manual() const { return manual_->isChecked(); }
std::string RoomPanel::zone() const { return value(zones_); }
void RoomPanel::setMode(Mode mode) { mode_->setCurrentIndex(mode); }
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
    for (const auto& [id,data]:kit_->data.at("floors").items())
        floor_->addItem(text(data.at("name")),text(id));
    for (const auto& data:kit_->data.at("walls").at("stamps"))
        wall_->addItem(text(data.at("name")),text(data.at("id")));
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
                         const std::string& selectedZone,std::size_t conflicts,std::size_t orphaned) {
    if (!project || !node || !node->contains("roomLayout")) {
        editing_=false;
        editor_->hide();
        hint_->setText(tr("Создайте карту комнат или выберите существующую."));
        return;
    }
    const auto& layout=node->at("roomLayout");
    const int size=layout.at("cellSize");
    const bool updateFurniture=!kit_||kitPath_!=project->asset(node->at("asset"))||size!=cellSize_;
    painting_=true;
    cellSize_=size;
    try { setKit(*project,node->at("asset")); }
    catch (...) { painting_=false; throw; }
    editor_->show();
    editing_=true;
    planPage_->setEnabled(true);
    finishPage_->setEnabled(true);
    grid_->setText(tr("%1 × %1 px").arg(size));
    auto label=conflicts?tr("Конфликтов зазора: %1. Нужен зазор %2 клетки.")
        .arg(qulonglong(conflicts)).arg(layout.at("wallHeight").get<int>()+1):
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
    height_->setValue(layout.at("wallHeight"));
    select(floor_,effective("floor",false));
    select(wall_,effective("wall",true));
    select(floorTrim_,effective("floorTrim",true));
    select(wallTrim_,effective("wallTrim",true));
    select(ceilingTrim_,effective("ceilingTrim",true));
    frame_->setChecked(decor.value("frame",defaults.value("frameEnabled",true)));
    shadows_->setChecked(decor.value("shadows",true));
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
