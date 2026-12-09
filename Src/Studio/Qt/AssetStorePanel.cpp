#include "Studio/Qt/AssetStorePanel.hpp"
#include <QCheckBox>
#include <QDirIterator>

#include <QDesktopServices>
#include <QFont>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QUrl>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString string(const std::string& text) { return QString::fromStdString(text); }
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }
}

AssetStorePanel::AssetStorePanel(fs::path bundled,fs::path local,QWidget* parent)
    :QWidget(parent),bundled_(std::move(bundled)),local_(std::move(local)) {
    setObjectName("assetStore");
    auto* layout=new QVBoxLayout(this);
    auto* tools=new QHBoxLayout;
    auto* refreshButton=new QPushButton(tr("Обновить список"),this);
    auto* library=new QPushButton(tr("Папка пакетов…"),this);
    layout->addLayout(tools);
    tools->addWidget(refreshButton);
    tools->addWidget(library);
    tilesetsOnly_=new QCheckBox(tr("Пакеты с тайлами"),this);
    tilesetsOnly_->setObjectName("assetStoreTilesOnly");
    tools->addWidget(tilesetsOnly_);
    tools->addStretch();
    auto* split=new QSplitter(Qt::Horizontal,this);
    layout->addWidget(split,1);

    entries_=new QListWidget(split);
    entries_->setObjectName("assetStorePackages");
    entries_->setMinimumWidth(140);
    auto* scroll=new QScrollArea(split);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* info=new QWidget(scroll);
    scroll->setWidget(info);
    auto* body=new QVBoxLayout(info);

    title_=new QLabel(info);
    auto heading=title_->font();
    heading.setBold(true);
    heading.setPointSize(heading.pointSize()+3);
    title_->setFont(heading);
    summary_=new QLabel(info);
    details_=new QLabel(info);
    preview_=new QLabel(info);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    preview_->setMinimumHeight(124);
    preview_->setMaximumHeight(150);
    preview_->setAutoFillBackground(true);
    preview_->setBackgroundRole(QPalette::Base);
    status_=new QLabel(info);
    for (auto* label : {title_,summary_,details_,status_}) {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
    }
    body->addWidget(title_);
    body->addWidget(preview_);
    body->addWidget(summary_);
    body->addWidget(details_);
    body->addWidget(status_);
    auto* buttons=new QHBoxLayout;
    import_=new QPushButton(tr("Импортировать в проект"),info);
    import_->setObjectName("assetStoreImport");
    reveal_=new QPushButton(tr("Показать в ассетах"),info);
    buttons->addWidget(import_);
    buttons->addWidget(reveal_);
    buttons->addStretch();
    body->addLayout(buttons);
    body->addStretch();
    split->setStretchFactor(1,1);
    split->setSizes({200,390});
    library->setEnabled(!local_.empty());
    connect(refreshButton,&QPushButton::clicked,this,[this]{ refresh(); });
    connect(tilesetsOnly_,&QCheckBox::toggled,this,[this]{ refresh(); });
    connect(library,&QPushButton::clicked,this,[this]{
        try {
            fs::create_directories(local_);
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(local_))))
                status_->setText(tr("Не удалось открыть папку пакетов"));
        } catch (const std::exception& failure) { status_->setText(QString::fromUtf8(failure.what())); }
    });
    connect(entries_,&QListWidget::currentRowChanged,this,[this]{ showSelection(); });
    connect(import_,&QPushButton::clicked,this,[this]{ importSelected(); });
    connect(reveal_,&QPushButton::clicked,this,[this]{
        const int row=entries_->currentRow();
        if (row>=0 && revealInProject) revealInProject(catalog_.packages.at(row).projectFolder());
    });
}

void AssetStorePanel::setProject(const Project* project) {
    project_=project;
    showSelection();
}

void AssetStorePanel::showTilesets() {
    tilesetsOnly_->setChecked(true);
}

void AssetStorePanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refresh();
}

void AssetStorePanel::refresh() {
    const int old=entries_->currentRow();
    const auto selected=old>=0?catalog_.packages.at(old).projectFolder():std::string{};
    catalog_=assetCatalog(bundled_,local_);
    if (tilesetsOnly_->isChecked()) std::erase_if(catalog_.packages,[](const auto& entry){
        QDirIterator paths(pathString(entry.directory/"Content"),{"*.tsj"},QDir::Files,QDirIterator::Subdirectories);
        return !paths.hasNext();
    });
    {
        const QSignalBlocker blocker(entries_);
        entries_->clear();
        int index=0;
        for (const auto& entry : catalog_.packages) {
            entries_->addItem(string(entry.title));
            if (entry.projectFolder()==selected) index=entries_->count()-1;
        }
        if (!catalog_.packages.empty()) entries_->setCurrentRow(index);
    }
    showSelection();
    auto errors=QStringList{};
    for (const auto& error : catalog_.errors) errors.push_back(string(error));
    entries_->setToolTip(errors.join('\n'));
}

void AssetStorePanel::showSelection() {
    import_->setEnabled(false);
    reveal_->setEnabled(false);
    const int row=entries_->currentRow();
    if (row<0) {
        title_->setText(tilesetsOnly_->isChecked()?tr("Пакеты с тайлами не найдены"):tr("Пакеты не найдены"));
        preview_->clear();
        summary_->clear();
        details_->clear();
        status_->setText(catalog_.errors.empty()?QString{}:string(catalog_.errors.front()));
        return;
    }
    const auto& package=catalog_.packages.at(row);
    title_->setText(string(package.title));
    summary_->setText(string(package.description));
    details_->setText(tr("%1 · %2 · %3\nРесурсов: %4 · %5")
        .arg(string(package.publisher),string(package.version),string(package.license))
        .arg(package.itemCount)
        .arg(package.bundled?tr("В комплекте Studio"):tr("Локальная библиотека")));
    const QPixmap picture(pathString(package.preview));
    preview_->setPixmap(picture.scaled(250,142,Qt::KeepAspectRatio,Qt::FastTransformation));
    if (!project_) {
        status_->setText(tr("Откройте проект для импорта."));
        return;
    }
    try {
        switch (packageState(*project_,package)) {
        case PackageState::Available:
            status_->setText(tr("Папка проекта · %1").arg(string(package.projectFolder())));
            import_->setEnabled(true);
            break;
        case PackageState::Imported:
            status_->setText(tr("Импортирован в текущий проект"));
            reveal_->setEnabled(true);
            break;
        case PackageState::Conflict:
            status_->setText(tr("Папка уже занята другой версией или файлами проекта."));
            break;
        }
    } catch (const std::exception& failure) { status_->setText(QString::fromUtf8(failure.what())); }
}

void AssetStorePanel::importSelected() {
    const int row=entries_->currentRow();
    if (!project_ || row<0) return;
    try {
        if (importAssetPackage(*project_,catalog_.packages.at(row)) && onImported) onImported();
        showSelection();
    } catch (const std::exception& failure) { status_->setText(QString::fromUtf8(failure.what())); }
}

}
