#include "Studio/Qt/SmartTileEditor.hpp"
#include "Core/SmartTile.hpp"
#include "Studio/Qt/TileAtlasModel.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>

#include <algorithm>

namespace cn::studio::qt {
namespace {
QString text(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

QDialogButtonBox* addDialogButtons(QDialog& dialog,QVBoxLayout& layout) {
    auto* box=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    box->button(QDialogButtonBox::Ok)->setText(QObject::tr("Применить"));
    box->button(QDialogButtonBox::Cancel)->setText(QObject::tr("Отмена"));
    QObject::connect(box,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(box,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    layout.addWidget(box);
    return box;
}

QPushButton* addButton(QHBoxLayout& row,QWidget* parent,const QString& title,const QString& hint={}) {
    auto* button=new QPushButton(title,parent);
    button->setAutoDefault(false);
    if (!hint.isEmpty()) {
        button->setToolTip(hint);
        button->setAccessibleName(hint);
    }
    row.addWidget(button);
    return button;
}
}

std::optional<std::uint32_t> pickAtlasTile(QWidget* parent,const std::vector<TileAtlas>& atlases,std::uint32_t current) {
    if (atlases.empty()) return std::nullopt;
    QDialog dialog(parent);
    dialog.setObjectName("smartTileAtlasPicker");
    dialog.setWindowTitle(QObject::tr("Выбрать тайл из атласа"));
    dialog.resize(420,360);
    auto* layout=new QVBoxLayout(&dialog);
    auto* sets=new QComboBox(&dialog);
    int from=0;
    for (const auto& atlas:atlases) {
        const auto path=text(atlas.definition.empty()?atlas.image:atlas.definition);
        sets->addItem(QFileInfo(path).completeBaseName());
        sets->setItemData(sets->count()-1,path,Qt::ToolTipRole);
        if (current>=atlas.first && current-atlas.first<std::uint32_t(atlas.count)) from=sets->count()-1;
    }
    layout->addWidget(sets);
    auto* tiles=new QListView(&dialog);
    tiles->setObjectName("smartTileAtlasTiles");
    tiles->setViewMode(QListView::IconMode);
    tiles->setResizeMode(QListView::Adjust);
    tiles->setGridSize({44,44});
    tiles->setIconSize({32,32});
    tiles->setUniformItemSizes(true);
    auto* model=new TileAtlasModel(tiles);
    tiles->setModel(model);
    layout->addWidget(tiles,1);
    auto* buttons=addDialogButtons(dialog,*layout);
    const auto setAtlas=[&](int index){
        const auto& atlas=atlases.at(index);
        model->setAtlas(&atlas);
        const auto local=current>=atlas.first && current-atlas.first<std::uint32_t(atlas.count)?current-atlas.first:0;
        const auto item=model->index(int(local),0);
        tiles->setCurrentIndex(item);
        tiles->scrollTo(item);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(item.isValid());
    };
    sets->setCurrentIndex(from);
    setAtlas(from);
    QObject::connect(sets,&QComboBox::currentIndexChanged,&dialog,setAtlas);
    QObject::connect(tiles,&QListView::doubleClicked,&dialog,&QDialog::accept);
    if (dialog.exec()!=QDialog::Accepted || !tiles->currentIndex().isValid()) return std::nullopt;
    return tiles->currentIndex().data(Qt::UserRole).toUInt();
}

std::optional<Json> editSmartTile(QWidget* parent,const std::vector<TileAtlas>& atlases,std::uint32_t base,Json component) {
    QDialog dialog(parent);
    dialog.setObjectName("smartTileRuleEditor");
    dialog.setWindowTitle(QObject::tr("Правила Smart Tile 2D"));
    dialog.resize(630,430);
    auto* layout=new QVBoxLayout(&dialog);
    auto* groupRow=new QFormLayout;
    auto* group=new QLineEdit(QString::fromStdString(component.value("group",std::string{})),&dialog);
    group->setPlaceholderText(QObject::tr("Сравнивать базовый тайл"));
    group->setToolTip(QObject::tr("Тайлы с одинаковым названием группы считаются одинаковыми соседями."));
    groupRow->addRow(QObject::tr("Группа соседства"),group);
    layout->addLayout(groupRow);

    auto* columns=new QHBoxLayout;
    layout->addLayout(columns,1);
    auto* ruleColumn=new QVBoxLayout;
    auto* rulesList=new QListWidget(&dialog);
    rulesList->setObjectName("smartTileRules");
    ruleColumn->addWidget(new QLabel(QObject::tr("Правила сверху вниз"),&dialog));
    ruleColumn->addWidget(rulesList,1);
    auto* ruleButtons=new QHBoxLayout;
    ruleColumn->addLayout(ruleButtons);
    auto* add=addButton(*ruleButtons,&dialog,"+",QObject::tr("Добавить правило"));
    add->setObjectName("smartTileAddRule");
    auto* remove=addButton(*ruleButtons,&dialog,QStringLiteral("−"),QObject::tr("Удалить правило"));
    auto* up=addButton(*ruleButtons,&dialog,QStringLiteral("↑"),QObject::tr("Поднять правило"));
    auto* down=addButton(*ruleButtons,&dialog,QStringLiteral("↓"),QObject::tr("Опустить правило"));
    columns->addLayout(ruleColumn,2);

    auto* detail=new QWidget(&dialog);
    auto* editor=new QVBoxLayout(detail);
    editor->setContentsMargins(8,0,0,0);
    auto* mask=new QGridLayout;
    const QStringList conditions{QObject::tr("Любой"),QObject::tr("Такой же"),QObject::tr("Другой или пусто"),
                                 QObject::tr("Пусто"),QObject::tr("Занято")};
    const QStringList symbols{QStringLiteral("—"),"=",QStringLiteral("≠"),QStringLiteral("∅"),QStringLiteral("■")};
    const QStringList directions{QObject::tr("Сверху слева"),QObject::tr("Сверху"),QObject::tr("Сверху справа"),
        QObject::tr("Слева"),QObject::tr("Справа"),QObject::tr("Снизу слева"),QObject::tr("Снизу"),QObject::tr("Снизу справа")};
    std::array<QPushButton*,smartTileOffsets.size()> neighbors{};
    for (std::size_t i=0;i<neighbors.size();++i) {
        auto* button=new QPushButton(detail);
        button->setObjectName(QString("smartTileNeighbor%1").arg(i));
        button->setFixedSize(38,30);
        button->setAutoDefault(false);
        neighbors[i]=button;
        const auto [x,y]=smartTileOffsets[i];
        mask->addWidget(button,y+1,x+1);
    }
    auto* center=new QLabel(QStringLiteral("◆"),detail);
    center->setAlignment(Qt::AlignCenter);
    center->setToolTip(QObject::tr("Текущий тайл"));
    mask->addWidget(center,1,1);
    editor->addLayout(mask);
    const auto legendText=QObject::tr("— любой   = такой же   ≠ другой или пусто\n∅ пусто   ■ занято");
    auto* legend=new QLabel(legendText,detail);
    legend->setWordWrap(true);
    editor->addWidget(legend);

    auto* outputForm=new QFormLayout;
    auto* output=new QComboBox(detail);
    output->setObjectName("smartTileOutput");
    const QStringList outputs{QObject::tr("Один тайл"),QObject::tr("Случайный вариант"),QObject::tr("Анимация")};
    output->addItems(outputs);
    outputForm->addRow(QObject::tr("Результат"),output);
    auto* fps=new QSpinBox(detail);
    fps->setRange(1,maxSmartFps);
    outputForm->addRow(QObject::tr("Кадров в секунду"),fps);
    editor->addLayout(outputForm);
    auto* frames=new QListWidget(detail);
    frames->setObjectName("smartTileFrames");
    editor->addWidget(frames,1);
    auto* frameButtons=new QHBoxLayout;
    editor->addLayout(frameButtons);
    auto* addFrame=addButton(*frameButtons,detail,"+",QObject::tr("Добавить вариант или кадр"));
    auto* changeFrame=addButton(*frameButtons,detail,QObject::tr("Выбрать…"),QObject::tr("Заменить выбранный тайл"));
    auto* removeFrame=addButton(*frameButtons,detail,QStringLiteral("−"),QObject::tr("Удалить кадр"));
    auto* frameUp=addButton(*frameButtons,detail,QStringLiteral("↑"),QObject::tr("Поднять кадр"));
    auto* frameDown=addButton(*frameButtons,detail,QStringLiteral("↓"),QObject::tr("Опустить кадр"));
    columns->addWidget(detail,3);
    addDialogButtons(dialog,*layout);

    if (!component.contains("rules")) component["rules"]=Json::array();
    auto& rules=component.at("rules");
    const auto rule=[&]() -> Json& { return rules.at(rulesList->currentRow()); };
    const auto frameButtonsState=[&]{
        const auto count=frames->count(), index=frames->currentRow();
        addFrame->setEnabled(output->currentIndex()!=int(SmartOutput::Fixed) && count<maxSmartFrames && !atlases.empty());
        changeFrame->setEnabled(index>=0 && !atlases.empty());
        removeFrame->setEnabled(index>=0 && count>1);
        frameUp->setEnabled(index>0);
        frameDown->setEnabled(index>=0 && index+1<count);
    };
    std::unordered_map<std::uint32_t,QIcon> thumbnails;
    TileAtlasModel thumbnailModel;
    const auto thumbnail=[&](std::uint32_t gid) {
        if (const auto found=thumbnails.find(gid);found!=thumbnails.end()) return found->second;
        const auto atlas=std::ranges::find_if(atlases,[gid](const TileAtlas& entry){
            return gid>=entry.first && gid-entry.first<std::uint32_t(entry.count);
        });
        QIcon icon;
        if (atlas!=atlases.end()) {
            thumbnailModel.setAtlas(&*atlas);
            icon=QIcon(thumbnailModel.index(int(gid-atlas->first),0).data(Qt::DecorationRole).value<QPixmap>());
        }
        thumbnails.emplace(gid,icon);
        return icon;
    };
    const auto refreshFrames=[&](int index){
        frames->clear();
        for (const auto& frame:rule().at("frames")) {
            const auto gid=frame.get<std::uint32_t>();
            frames->addItem(new QListWidgetItem(thumbnail(gid),QObject::tr("Тайл %1").arg(gid)));
        }
        frames->setCurrentRow(std::min(index,frames->count()-1));
        frameButtonsState();
    };
    const auto refreshRule=[&](int index){
        detail->setEnabled(index>=0);
        remove->setEnabled(index>=0);
        up->setEnabled(index>0);
        down->setEnabled(index>=0 && index+1<rulesList->count());
        if (index<0) return;
        const auto state=readSmartTile(Json{{"rules",Json::array({rule()})}}).rules.front();
        const QSignalBlocker blockOutput(output),blockFps(fps);
        output->setCurrentIndex(int(state.output));
        fps->setValue(int(state.fps));
        outputForm->setRowVisible(fps,state.output==SmartOutput::Animation);
        for (std::size_t i=0;i<neighbors.size();++i) {
            const auto label=directions.at(i)+QStringLiteral(" · ")+conditions.at(int(state.neighbors[i]));
            neighbors[i]->setText(symbols.at(int(state.neighbors[i])));
            neighbors[i]->setToolTip(label);
            neighbors[i]->setAccessibleName(label);
        }
        refreshFrames(0);
    };
    const auto refreshList=[&](int index){
        const QSignalBlocker blocked(rulesList);
        rulesList->clear();
        for (int i=0;i<int(rules.size());++i) {
            const auto kind=rules.at(i).at("output").get<std::string>();
            const auto position=std::ranges::find(smartOutputNames,kind)-smartOutputNames.begin();
            rulesList->addItem(QStringLiteral("%1. %2").arg(i+1).arg(outputs.at(position)));
        }
        add->setEnabled(int(rules.size())<maxSmartRules);
        rulesList->setCurrentRow(index);
        refreshRule(index);
    };
    QObject::connect(rulesList,&QListWidget::currentRowChanged,&dialog,refreshRule);
    QObject::connect(add,&QPushButton::clicked,&dialog,[&]{
        rules.push_back({{"neighbors",std::vector<std::string>(smartTileOffsets.size(),"any")},
                         {"output","fixed"},{"frames",Json::array({base})}});
        refreshList(int(rules.size())-1);
    });
    QObject::connect(remove,&QPushButton::clicked,&dialog,[&]{
        const int index=rulesList->currentRow();
        rules.erase(index);
        refreshList(std::min(index,int(rules.size())-1));
    });
    const auto moveRule=[&](int delta){
        const int row=rulesList->currentRow();
        std::swap(rules.at(row),rules.at(row+delta));
        refreshList(row+delta);
    };
    QObject::connect(up,&QPushButton::clicked,&dialog,[&]{ moveRule(-1); });
    QObject::connect(down,&QPushButton::clicked,&dialog,[&]{ moveRule(1); });
    for (std::size_t i=0;i<neighbors.size();++i)
        QObject::connect(neighbors[i],&QPushButton::clicked,&dialog,[&,i]{
            auto& current=rule().at("neighbors").at(i);
            const auto index=std::ranges::find(smartNeighborNames,current.get<std::string>())-smartNeighborNames.begin();
            current=smartNeighborNames.at((index+1)%smartNeighborNames.size());
            refreshRule(rulesList->currentRow());
        });
    QObject::connect(output,&QComboBox::currentIndexChanged,&dialog,[&](int index){
        if (index==int(SmartOutput::Fixed) && rule().at("frames").size()>1) {
            const auto frame=rule().at("frames").at(0);
            rule()["frames"]=Json::array({frame});
        }
        rule()["output"]=smartOutputNames.at(index);
        refreshList(rulesList->currentRow());
    });
    QObject::connect(fps,&QSpinBox::valueChanged,&dialog,[&](int speed){ rule()["fps"]=speed; });
    QObject::connect(frames,&QListWidget::currentRowChanged,&dialog,frameButtonsState);
    QObject::connect(addFrame,&QPushButton::clicked,&dialog,[&]{
        if (const auto gid=pickAtlasTile(&dialog,atlases,base)) {
            rule().at("frames").push_back(*gid);
            refreshFrames(frames->count());
        }
    });
    const auto replaceFrame=[&]{
        const auto index=frames->currentRow();
        auto& frame=rule().at("frames").at(index);
        if (const auto gid=pickAtlasTile(&dialog,atlases,frame.get<std::uint32_t>())) {
            frame=*gid;
            refreshFrames(index);
        }
    };
    QObject::connect(changeFrame,&QPushButton::clicked,&dialog,replaceFrame);
    QObject::connect(frames,&QListWidget::itemDoubleClicked,&dialog,replaceFrame);
    QObject::connect(removeFrame,&QPushButton::clicked,&dialog,[&]{
        const auto index=frames->currentRow();
        rule().at("frames").erase(index);
        refreshFrames(index);
    });
    const auto moveFrame=[&](int delta){
        const int row=frames->currentRow();
        auto& data=rule().at("frames");
        std::swap(data.at(row),data.at(row+delta));
        refreshFrames(row+delta);
    };
    QObject::connect(frameUp,&QPushButton::clicked,&dialog,[&]{ moveFrame(-1); });
    QObject::connect(frameDown,&QPushButton::clicked,&dialog,[&]{ moveFrame(1); });
    refreshList(rules.empty()?-1:0);
    if (dialog.exec()!=QDialog::Accepted) return std::nullopt;
    component["group"]=group->text().trimmed().toStdString();
    return component;
}

}
