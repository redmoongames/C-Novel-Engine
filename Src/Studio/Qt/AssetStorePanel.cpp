#include "Studio/Qt/AssetStorePanel.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Core/AssetPackage.hpp"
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

#ifdef Q_OS_MACOS
#include "Studio/Qt/AssetStoreWebView.hpp"
#include <QBuffer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QSet>
#include <utility>
#endif

namespace cn::studio::qt {
namespace {
QString string(const std::string& text) { return QString::fromStdString(text); }
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

bool isSteamPackage(const AssetPackage& package) {
    return package.publisher=="C-Novel" && package.id=="Steam-Publishing";
}

bool isAchievementsPackage(const AssetPackage& package) {
    return package.publisher==achievementsPackage.publisher && package.id==achievementsPackage.package;
}

bool hasContentFiles(const AssetPackage& entry,const QStringList& patterns) {
    QDirIterator paths(pathString(entry.directory/"Content"),patterns,QDir::Files|QDir::NoSymLinks,
                       QDirIterator::Subdirectories);
    return paths.hasNext();
}

#ifdef Q_OS_MACOS
QString packageKey(const AssetPackage& package) {
    return string(package.publisher+"/"+package.id+"@"+package.version);
}

QString thumbnail(const fs::path& path,const QSize& limit=QSize(480,320)) {
    QImageReader reader(pathString(path));
    const auto size=reader.size();
    if (size.isValid() && (size.width()>limit.width() || size.height()>limit.height()))
        reader.setScaledSize(size.scaled(limit,Qt::KeepAspectRatio));
    QBuffer bytes;
    if (!reader.read().save(&bytes,"PNG")) return {};
    return QStringLiteral("data:image/png;base64,")+QString::fromLatin1(bytes.data().toBase64());
}

QJsonObject packageDetails(const AssetPackage& package) {
    const QDir root(pathString(package.directory/"Content"));
    QDirIterator entries(root.absolutePath(),QDir::Files|QDir::Hidden|QDir::NoSymLinks,QDirIterator::Subdirectories);
    QStringList paths;
    QSet<QString> formats;
    qint64 bytes=0;
    while (entries.hasNext()) {
        entries.next();
        const auto info=entries.fileInfo();
        bytes+=info.size();
        if (!info.suffix().isEmpty()) formats.insert(info.suffix().toLower());
        paths.append(root.relativeFilePath(info.filePath()));
    }
    paths.sort(Qt::CaseInsensitive);
    auto extensions=formats.values();
    extensions.sort();
    return {{"key",packageKey(package)},{"fileCount",paths.size()},{"bytes",bytes},
        {"files",QJsonArray::fromStringList(paths)},{"formats",QJsonArray::fromStringList(extensions)},
        {"preview",package.bundled?QString{}:thumbnail(package.preview,QSize(1000,700))}};
}
#endif
}

AssetStorePanel::AssetStorePanel(fs::path bundled,fs::path local,QWidget* parent)
    :QWidget(parent),bundled_(std::move(bundled)),local_(std::move(local)) {
    setObjectName("assetStore");
    auto* container=new QVBoxLayout(this);
    container->setContentsMargins(0,0,0,0);
    nativePanel_=new QWidget(this);
    container->addWidget(nativePanel_);
    auto* layout=new QVBoxLayout(nativePanel_);
    auto* tools=new QHBoxLayout;
    auto* refreshButton=new QPushButton(tr("Обновить список"),this);
    auto* library=new QPushButton(tr("Папка пакетов…"),this);
    layout->addLayout(tools);
    tools->addWidget(refreshButton);
    tools->addWidget(library);
    tilesetsOnly_=new QCheckBox(tr("Пакеты с тайлами"),this);
    tilesetsOnly_->setObjectName("assetStoreTilesOnly");
    tools->addWidget(tilesetsOnly_);
    fontsOnly_=new QCheckBox(tr("Шрифты"),this);
    fontsOnly_->setObjectName("assetStoreFontsOnly");
    tools->addWidget(fontsOnly_);
    tools->addStretch();
    auto* split=new QSplitter(Qt::Horizontal,nativePanel_);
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
    createNovel_=new QPushButton(tr("Создать новеллу"),info);
    createNovel_->setObjectName("assetStoreCreateNovel");
    configureSteam_=new QPushButton(tr("Настроить Steam"),info);
    configureSteam_->setObjectName("assetStoreConfigureSteam");
    configureAchievements_=new QPushButton(tr("Настроить достижения"),info);
    configureAchievements_->setObjectName("assetStoreConfigureAchievements");
    buttons->addWidget(import_);
    buttons->addWidget(reveal_);
    buttons->addWidget(createNovel_);
    buttons->addWidget(configureSteam_);
    buttons->addWidget(configureAchievements_);
    buttons->addStretch();
    body->addLayout(buttons);
    body->addStretch();
    split->setStretchFactor(1,1);
    split->setSizes({200,390});
    library->setEnabled(!local_.empty());
    connect(refreshButton,&QPushButton::clicked,this,[this]{ refresh(); });
    connect(tilesetsOnly_,&QCheckBox::toggled,this,[this](bool checked){
        if (checked) {
            const QSignalBlocker blocker(fontsOnly_);
            fontsOnly_->setChecked(false);
        }
        refresh();
    });
    connect(fontsOnly_,&QCheckBox::toggled,this,[this](bool checked){
        if (checked) {
            const QSignalBlocker blocker(tilesetsOnly_);
            tilesetsOnly_->setChecked(false);
        }
        refresh();
    });
    connect(library,&QPushButton::clicked,this,&AssetStorePanel::openPackageFolder);
    connect(entries_,&QListWidget::currentRowChanged,this,[this]{ showSelection(); });
    connect(import_,&QPushButton::clicked,this,[this]{ importSelected(); });
    connect(createNovel_,&QPushButton::clicked,this,&AssetStorePanel::createSelectedNovel);
    connect(configureSteam_,&QPushButton::clicked,this,&AssetStorePanel::configureSelectedSteam);
    connect(configureAchievements_,&QPushButton::clicked,this,&AssetStorePanel::configureSelectedAchievements);
    connect(reveal_,&QPushButton::clicked,this,[this]{
        const int row=entries_->currentRow();
        if (row>=0 && revealInProject) revealInProject(catalog_.packages.at(row).projectFolder());
    });
}

void AssetStorePanel::setProject(const Project* project) {
    project_=project;
    showSelection();
#ifdef Q_OS_MACOS
    presentWebStore();
#endif
}

void AssetStorePanel::showTilesets() {
#ifdef Q_OS_MACOS
    webTiles_=true;
    presentWebStore();
#endif
    tilesetsOnly_->setChecked(true);
}

void AssetStorePanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
#ifdef Q_OS_MACOS
    showWebStore();
#endif
    refresh();
}

void AssetStorePanel::refresh() {
    const int old=entries_->currentRow();
    const auto selected=old>=0?catalog_.packages.at(old).projectFolder():std::string{};
    catalog_=assetCatalog(bundled_,local_);
    bool nativeFilter=true;
#ifdef Q_OS_MACOS
    nativeFilter=!webStore_ || webFailed_;
#endif
    if (nativeFilter && tilesetsOnly_->isChecked())
        std::erase_if(catalog_.packages,[](const auto& entry){ return !hasContentFiles(entry,{"*.tsj"}); });
    if (nativeFilter && fontsOnly_->isChecked())
        std::erase_if(catalog_.packages,[](const auto& entry){ return !hasContentFiles(entry,{"*.ttf","*.otf"}); });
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
#ifdef Q_OS_MACOS
    presentWebStore();
#endif
}

void AssetStorePanel::showSelection() {
    import_->setEnabled(false);
    import_->setText(tr("Импортировать в проект"));
    reveal_->setEnabled(false);
    createNovel_->hide();
    configureSteam_->hide();
    configureAchievements_->hide();
    const int row=entries_->currentRow();
    if (row<0) {
        title_->setText(fontsOnly_->isChecked()?tr("Пакеты со шрифтами не найдены"):
                       tilesetsOnly_->isChecked()?tr("Пакеты с тайлами не найдены"):tr("Пакеты не найдены"));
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
        import_->setText(tr("Импортировать в проект"));
        switch (packageState(*project_,package)) {
        case PackageState::Available:
            status_->setText(tr("Папка проекта · %1").arg(string(package.projectFolder())));
            import_->setEnabled(true);
            break;
        case PackageState::UpdateAvailable:
            import_->setText(tr("Обновить пакет"));
            import_->setEnabled(true);
            [[fallthrough]];
        case PackageState::Imported:
            status_->setText(import_->isEnabled()?tr("Обновление добавит новые файлы и сохранит существующие."):
                                                  tr("Импортирован в текущий проект"));
            reveal_->setEnabled(true);
            createNovel_->setVisible(onCreateNovel && package.publisher==visualNovelPackage.publisher &&
                                     package.id==visualNovelPackage.package);
            configureSteam_->setVisible(onConfigureSteam && isSteamPackage(package));
            configureAchievements_->setVisible(onConfigureAchievements && isAchievementsPackage(package));
            break;
        case PackageState::Conflict:
            status_->setText(tr("Папка уже занята другой версией или файлами проекта."));
            break;
        }
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

void AssetStorePanel::importSelected() {
    const int row=entries_->currentRow();
    if (!project_ || row<0) return;
    try {
        const auto& package=catalog_.packages.at(row);
        const bool changed=onInstall?onInstall(package):importAssetPackage(*project_,package);
        if (changed && onImported) onImported();
        showSelection();
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

void AssetStorePanel::createSelectedNovel() {
    const int row=entries_->currentRow();
    if (!project_ || !onCreateNovel || row<0) return;
    const auto& package=catalog_.packages.at(row);
    try {
        const auto state=packageState(*project_,package);
        if (package.publisher==visualNovelPackage.publisher && package.id==visualNovelPackage.package &&
            (state==PackageState::Imported || state==PackageState::UpdateAvailable)) onCreateNovel();
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

void AssetStorePanel::configureSelectedSteam() {
    const int row=entries_->currentRow();
    if (!project_ || !onConfigureSteam || row<0) return;
    const auto& package=catalog_.packages.at(row);
    try {
        const auto state=packageState(*project_,package);
        if (isSteamPackage(package) && (state==PackageState::Imported || state==PackageState::UpdateAvailable)) onConfigureSteam();
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

void AssetStorePanel::configureSelectedAchievements() {
    const int row=entries_->currentRow();
    if (!project_ || !onConfigureAchievements || row<0) return;
    const auto& package=catalog_.packages.at(row);
    try {
        const auto state=packageState(*project_,package);
        if (isAchievementsPackage(package) && (state==PackageState::Imported || state==PackageState::UpdateAvailable))
            onConfigureAchievements();
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

void AssetStorePanel::openPackageFolder() {
    if (local_.empty()) return;
    try {
        fs::create_directories(local_);
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(local_))))
            status_->setText(tr("Не удалось открыть папку пакетов"));
    } catch (const std::exception& failure) { status_->setText(studioDiagnostic(failure.what())); }
}

#ifdef Q_OS_MACOS
void AssetStorePanel::showWebStore() {
    const auto entry=pathString(bundled_/"index.html");
    if (webStore_ || QGuiApplication::platformName()!="cocoa" || !QFileInfo::exists(entry)) return;
    webStore_=new AssetStoreWebView(QUrl::fromLocalFile(entry),this);
    webStore_->onAction=[this](const QString& action,const QString& key){ handleWebAction(action,key); };
    webStore_->onLoadFailed=[this]{
        webReady_=false;
        webFailed_=true;
        webStore_->hide();
        nativePanel_->show();
        refresh();
    };
    layout()->addWidget(webStore_);
    nativePanel_->hide();
    webStore_->load();
}

void AssetStorePanel::presentWebStore(const QString& notice,const QString& messageKey,const QString& message) {
    if (!webReady_) return;
    QJsonArray packages;
    for (const auto& package : catalog_.packages) {
        QString state="noProject", status=tr("Откройте проект для импорта.");
        if (project_) {
            try {
                switch (packageState(*project_,package)) {
                case PackageState::Available:
                    state="available";
                    status.clear();
                    break;
                case PackageState::Imported:
                    state="imported";
                    status=tr("Импортирован в текущий проект");
                    break;
                case PackageState::UpdateAvailable:
                    state="update";
                    status=tr("Обновление добавит новые файлы и сохранит существующие.");
                    break;
                case PackageState::Conflict:
                    state="conflict";
                    status=tr("Папка уже занята другой версией или файлами проекта.");
                    break;
                }
            } catch (const std::exception& failure) {
                state="error";
                status=studioDiagnostic(failure.what());
            }
        }
        packages.append(QJsonObject{
            {"id",string(package.id)},{"title",string(package.title)},{"publisher",string(package.publisher)},
            {"description",string(package.description)},{"version",string(package.version)},{"license",string(package.license)},
            {"count",static_cast<qint64>(package.itemCount)},{"bundled",package.bundled},
            {"tiles",hasContentFiles(package,{"*.tsj"})},{"fonts",hasContentFiles(package,{"*.ttf","*.otf"})},
            {"novel",package.publisher==visualNovelPackage.publisher && package.id==visualNovelPackage.package},
            {"steam",isSteamPackage(package)},
            {"achievements",isAchievementsPackage(package)},
            {"state",state},{"status",status},{"preview",thumbnail(package.preview)}
        });
    }
    QJsonArray errors;
    for (const auto& error : catalog_.errors) errors.append(string(error));
    const auto language=QLocale().name().section('_',0,0);
    webStore_->present({{"packages",packages},{"errors",errors},{"localLibrary",!local_.empty()},{"language",language},
        {"showTiles",std::exchange(webTiles_,false)},{"notice",notice},{"messageKey",messageKey},{"message",message}});
}

void AssetStorePanel::handleWebAction(const QString& action,const QString& key) {
    if (webFailed_) return;
    if (action=="ready") {
        webReady_=true;
        presentWebStore();
        return;
    }
    if (!webReady_) return;
    if (action=="refresh") {
        refresh();
        return;
    }
    if (action=="folder") {
        status_->clear();
        openPackageFolder();
        if (!status_->text().isEmpty()) presentWebStore(status_->text());
        return;
    }
    const auto found=std::ranges::find(catalog_.packages,key,packageKey);
    if (found==catalog_.packages.end()) return;
    if (action=="details") {
        webStore_->present({{"details",packageDetails(*found)}});
        return;
    }
    if (!project_ || (action!="import" && action!="reveal" && action!="create-novel" &&
                      action!="configure-steam" && action!="configure-achievements")) return;
    entries_->setCurrentRow(static_cast<int>(found-catalog_.packages.begin()));
    if (action=="import" && import_->isEnabled()) {
        importSelected();
        presentWebStore({},key,status_->text());
    } else if (action=="reveal" && reveal_->isEnabled()) {
        reveal_->click();
    } else if (action=="create-novel") createSelectedNovel();
    else if (action=="configure-steam") configureSelectedSteam();
    else if (action=="configure-achievements") configureSelectedAchievements();
}
#endif

}
