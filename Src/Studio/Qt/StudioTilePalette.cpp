#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/Qt/AssetStorePanel.hpp"
#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/TileAtlasModel.hpp"
#include "Studio/Qt/Workspace.hpp"
#include "Studio/SceneEditing.hpp"

#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QUrl>

namespace cn::studio::qt {
namespace {
QString text(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }
constexpr std::uint32_t tileIndexMask=0x0fffffffu;
constexpr int pathRole=Qt::UserRole+1;
}

void StudioWindow::setupTilePalette() {
    tilePanel_=new QWidget(workspace_);
    tilePanel_->setObjectName("projectTilePalette");
    tileForm_=new QFormLayout(tilePanel_);
    tileLayer_=new QComboBox(tilePanel_);
    tileLayer_->setObjectName("tileLayerPicker");
    tileSearch_=new QLineEdit(tilePanel_);
    tileSearch_->setObjectName("tilePaletteSearch");
    tileSearch_->setPlaceholderText(tr("Поиск по набору, папке и размеру"));
    tileSearch_->setClearButtonEnabled(true);
    tileset_=new QComboBox(tilePanel_);
    tileset_->setObjectName("projectTilesetPicker");
    tileList_=new QListView(tilePanel_);
    tileList_->setObjectName("projectTileVariants");
    tileList_->setViewMode(QListView::IconMode);
    tileList_->setMovement(QListView::Static);
    tileList_->setResizeMode(QListView::Adjust);
    tileList_->setUniformItemSizes(true);
    tileList_->setGridSize(QSize(44,44));
    tileList_->setMinimumHeight(65);
    tileModel_=new TileAtlasModel(tileList_);
    tileList_->setModel(tileModel_);
    tileGid_=new QSpinBox(tilePanel_);
    tileGid_->setObjectName("tileBrushGid");
    tileGid_->setRange(0,int(tileIndexMask));
    tileGid_->setValue(1);
    tilePaletteStatus_=new QLabel(tilePanel_);
    tilePaletteStatus_->setWordWrap(true);
    auto* store=new QPushButton(tr("Ассет стор"),tilePanel_);
    store->setObjectName("tilePaletteAssetStore");
    auto* openTileset=new QPushButton(tr("Открыть файл Tileset…"),tilePanel_);
    openTileset->setObjectName("openSelectedTileset");

    tileForm_->addRow(tileSearch_);
    tileForm_->addRow(tr("Набор тайлов"),tileset_);
    tileForm_->addRow(tileList_);
    tileForm_->addRow(tilePaletteStatus_);
    tileForm_->addRow(store,openTileset);
    tileForm_->addRow(tr("Слой тайлов"),tileLayer_);
    tileForm_->addRow(tr("ID тайла"),tileGid_);
    connect(store,&QPushButton::clicked,this,[this]{
        assetStore_->showTilesets();
        openPanel("asset-store");
    });
    connect(openTileset,&QPushButton::clicked,this,[this]{
        if (const auto index=tileset_->currentIndex();index>=0) run([&]{
            const auto& file=paletteAtlases_.at(index).atlas.definition;
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(text(file))))
                throw std::runtime_error("Система не открыла исходный Tileset: "+file.filename().string());
        });
    });
    connect(tileSearch_,&QLineEdit::textChanged,this,[this]{ refreshTilePalette(); });
    connect(tileset_,&QComboBox::currentIndexChanged,this,[this]{
        paletteAtlasPath_=tileset_->currentData(pathRole).toString();
        chooseAtlas();
    });
    connect(tileGid_,&QSpinBox::valueChanged,this,[this](int gid){ setTileBrush(std::uint32_t(gid)); });
    const auto pick=[this](const QModelIndex& tile){
        run([&]{
            const auto index=tileset_->currentIndex();
            if (index<0 || !tile.isValid() || !project_ || !document_ || !canvas_ || !canvas_->world()) return;
            const auto atlas=paletteAtlases_.at(index).atlas;
            const auto local=std::uint32_t(tile.row());
            if (!atlas.first) {
                if (attachTileset(*project_,*document_,atlas.definition.lexically_relative(project_->root()).generic_string()))
                    refreshMap();
                for (const auto& attached:canvas_->world()->atlases)
                    if (attached.definition==atlas.definition) { setTileBrush(attached.first+local); return; }
            } else setTileBrush(atlas.first+local);
        });
    };
    connect(tileList_,&QListView::clicked,this,pick);
    connect(tileList_,&QListView::activated,this,pick);
    workspace_->registerTab("tiles",tr("Палитра тайлов"),tilePanel_,Workspace::TabType::Panel);
}

void StudioWindow::scanProjectTilesets() {
    projectAtlases_.clear();
    if (!project_) return;
    const auto root=project_->root();
    std::error_code error;
    fs::recursive_directory_iterator item(root/"Assets",fs::directory_options::skip_permission_denied,error),end;
    for (;item!=end && !error;item.increment(error)) {
        const auto& file=item->path();
        if (file.extension()!=".tsj" || !item->is_regular_file()) continue;
        try {
            if (!containsPath(root,file)) continue;
            const auto value=readJson(file);
            const auto image=(file.parent_path()/fs::path(value.at("image").get<std::string>())).lexically_normal();
            TileAtlas atlas{0,value.at("tilecount"),value.at("columns"),value.at("tilewidth"),value.at("tileheight"),
                            value.value("spacing",0),value.value("margin",0),image,file};
            if (atlas.count<=0 || atlas.columns<=0 || atlas.width<=0 || atlas.height<=0 ||
                !containsPath(root,image) || !fs::is_regular_file(image)) continue;
            const auto path=text(file.lexically_relative(root/"Assets"));
            const auto parts=path.toLower().split(u'/');
            QString kind;
            if (parts.contains("floors")) kind=tr("Пол");
            else if (parts.contains("walls")) kind=tr("Стены");
            else if (parts.contains("trim")) kind=tr("Плинтусы");
            const auto name=QString::fromStdString(value.value("name",file.stem().string()));
            const auto size=QStringLiteral("%1×%2").arg(atlas.width).arg(atlas.height);
            const auto title=kind.isEmpty()?name+QStringLiteral(" · ")+size:kind+QStringLiteral(" · ")+name+QStringLiteral(" · ")+size;
            projectAtlases_.push_back({std::move(atlas),title,path+u' '+title});
        } catch (const std::exception&) {
            // Invalid or image-collection tilesets cannot be picked as atlas cells.
        }
    }
    std::ranges::sort(projectAtlases_,{},[](const auto& entry){ return entry.atlas.definition; });
}

void StudioWindow::refreshTilePalette() {
    const QSignalBlocker blocker(tileset_);
    const auto query=tileSearch_->text().simplified().split(u' ',Qt::SkipEmptyParts);
    auto catalog=projectAtlases_;
    if (!brushAtlasPath_.isEmpty()) tileBrush_=0;
    if (canvas_ && canvas_->world()) for (const auto& atlas:canvas_->world()->atlases) {
        if (text(atlas.definition)==brushAtlasPath_ && brushTileIndex_<std::uint32_t(atlas.count))
            tileBrush_=(atlas.first+brushTileIndex_)|brushFlags_;
        const auto entry=std::ranges::find_if(catalog,[&](const auto& value){ return value.atlas.definition==atlas.definition; });
        if (entry!=catalog.end()) entry->atlas=atlas;
        else {
            const auto path=text(atlas.definition.lexically_relative(project_->root()/"Assets"));
            const auto title=QStringLiteral("%1 · %2×%3").arg(text(atlas.definition.stem())).arg(atlas.width).arg(atlas.height);
            catalog.push_back({atlas,title,path+u' '+title});
        }
    }
    const bool empty=catalog.empty();
    paletteAtlases_.clear();
    tileset_->clear();
    for (auto& entry:catalog) {
        if (!std::ranges::all_of(query,[&](const QString& word){ return entry.search.contains(word,Qt::CaseInsensitive); }))
            continue;
        const auto index=tileset_->count();
        tileset_->addItem(entry.title,entry.atlas.first);
        tileset_->setItemData(index,text(entry.atlas.definition),pathRole);
        tileset_->setItemData(index,entry.search,Qt::ToolTipRole);
        paletteAtlases_.push_back(std::move(entry));
    }
    const auto selected=tileset_->findData(paletteAtlasPath_,pathRole);
    if (selected>=0) tileset_->setCurrentIndex(selected);
    tileset_->setEnabled(!paletteAtlases_.empty());
    tileList_->setVisible(!paletteAtlases_.empty());
    tileSearch_->setEnabled(!empty);
    auto* picker=tilePanel_->findChild<QPushButton*>("openSelectedTileset");
    picker->setEnabled(!paletteAtlases_.empty());
    {
        const QSignalBlocker brushSignals(tileGid_);
        tileGid_->setValue(int(tileBrush_&tileIndexMask));
    }
    chooseAtlas();
    if (paletteAtlases_.empty()) tilePaletteStatus_->setText(empty?tr("В проекте пока нет наборов тайлов."):
                                                            tr("Наборы по этому запросу не найдены."));
}

void StudioWindow::chooseAtlas() {
    const auto index=tileset_->currentIndex();
    const auto* atlas=index>=0?&paletteAtlases_.at(index).atlas:nullptr;
    tileModel_->setAtlas(atlas);
    if (!atlas) return;
    const auto base=tileBrush_&tileIndexMask;
    if (atlas->first && base>=atlas->first && base-atlas->first<std::uint32_t(atlas->count))
        tileList_->setCurrentIndex(tileModel_->index(int(base-atlas->first),0));
    else tileList_->setCurrentIndex({});
    tilePaletteStatus_->setText(atlas->first?QString{}:canvas_ && canvas_->world()?
        tr("Выбор тайла подключит набор к открытой карте."):tr("Откройте карту, чтобы выбрать тайл для рисования."));
}

void StudioWindow::setTileBrush(std::uint32_t gid) {
    tileBrush_=gid;
    smartTileBrush_=nullptr;
    brushAtlasPath_.clear();
    brushFlags_=gid&~tileIndexMask;
    const auto base=gid&tileIndexMask;
    const QSignalBlocker blocker(tileGid_);
    tileGid_->setValue(int(base));
    if (canvas_ && canvas_->world()) for (const auto& atlas:canvas_->world()->atlases) {
        if (base<atlas.first || base-atlas.first>=std::uint32_t(atlas.count)) continue;
        brushTileIndex_=base-atlas.first;
        paletteAtlasPath_=brushAtlasPath_=text(atlas.definition);
        const auto index=tileset_->findData(paletteAtlasPath_,pathRole);
        if (index>=0) tileset_->setCurrentIndex(index);
        break;
    }
    chooseAtlas();
    refreshVisualMapTools();
}

} // namespace cn::studio::qt
