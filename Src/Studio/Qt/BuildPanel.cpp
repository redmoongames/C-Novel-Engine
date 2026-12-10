#include "Studio/Qt/BuildPanel.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUrl>

#include <array>

namespace cn::studio::qt {
namespace {

QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

QString nativePlatform() {
#ifdef Q_OS_MACOS
    return "macos";
#elif defined(Q_OS_WIN)
    return "windows";
#else
    return "linux";
#endif
}

bool desktop(const QString& platform) {
    return platform=="macos" || platform=="windows" || platform=="linux";
}

QString setting(const Json& values,const char* key,const QString& fallback={}) {
    const auto value=values.find(key);
    return value!=values.end() && value->is_string()?QString::fromStdString(value->get<std::string>()):fallback;
}

QJsonObject jsonFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(file.readAll()).object():QJsonObject{};
}

QString field(const QJsonObject& json,const char* key) { return json.value(QLatin1StringView(key)).toString(); }

QLabel* wrappedLabel(QWidget* parent) {
    auto* label=new QLabel(parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

} // namespace

BuildPanel::BuildPanel(fs::path resources,QWidget* parent)
    :QWidget(parent),resources_(std::move(resources)),native_(nativePlatform()),architecture_(QSysInfo::buildCpuArchitecture()) {
    setObjectName("buildPanel");
    auto* layout=new QHBoxLayout(this);
    auto* sidebar=new QVBoxLayout;
    sidebar->addWidget(new QLabel(tr("Платформы"),this));
    platforms_=new QListWidget(this);
    platforms_->setObjectName("buildPlatforms");
    platforms_->setFixedWidth(142);
    constexpr std::array<std::pair<const char*,const char*>,6> platforms{{
        {"macos","macOS"},{"windows","Windows"},{"linux","Linux"},{"android","Android"},{"ios","iOS"},{"web","Web"}
    }};
    for (const auto& [id,name]:platforms) {
        auto* item=new QListWidgetItem(QString::fromLatin1(name),platforms_);
        item->setData(Qt::UserRole,QString::fromLatin1(id));
    }
    sidebar->addWidget(platforms_,1);
    layout->addLayout(sidebar);

    details_=new QStackedWidget(this);
    auto* scroll=new QScrollArea(details_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* settings=new QWidget(scroll);
    form_=new QFormLayout(settings);
    form_->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form_->setContentsMargins(2,2,2,2);
    format_=wrappedLabel(settings);
    availability_=wrappedLabel(settings);
    form_->addRow(tr("Формат сборки"),format_);
    form_->addRow(tr("Player"),availability_);

    config_=new QComboBox(settings);
    config_->setObjectName("buildConfig");
    config_->addItems({"Release","Debug"});
    form_->addRow(tr("Конфигурация"),config_);
    version_=new QLineEdit(settings);
    version_->setObjectName("buildVersion");
    form_->addRow(tr("Версия игры"),version_);
    scene_=new QComboBox(settings);
    scene_->setObjectName("buildStartupScene");
    form_->addRow(tr("Стартовая сцена"),scene_);

    const auto folderField=[this,settings](QLineEdit*& edit,const char* name,const QString& caption) {
        auto* row=new QWidget(settings);
        auto* rowLayout=new QHBoxLayout(row);
        rowLayout->setContentsMargins(0,0,0,0);
        edit=new QLineEdit(row);
        edit->setObjectName(name);
        rowLayout->addWidget(edit,1);
        auto* browse=new QPushButton(tr("Выбрать…"),row);
        rowLayout->addWidget(browse);
        connect(browse,&QPushButton::clicked,this,[this,input=edit,caption] {
            if (!project_) return;
            const auto manifest=project_->manifest;
            const auto directory=QFileDialog::getExistingDirectory(this,caption,
                input->text().isEmpty()?pathString(project_->root()):input->text());
            if (!directory.isEmpty() && project_ && project_->manifest==manifest) {
                input->setText(directory);
                saveProfile();
                refresh();
            }
        });
        return row;
    };
    form_->addRow(tr("Папка результата"),folderField(output_,"buildOutput",tr("Выберите папку результата")));
    kitField_=folderField(kit_,"buildPlayerKit",tr("Выберите папку комплекта Player"));
    form_->addRow(tr("Комплект Player"),kitField_);
    bundleId_=new QLineEdit(settings);
    bundleId_->setObjectName("buildBundleId");
    bundleId_->setPlaceholderText(tr("Определить по имени пакета"));
    form_->addRow(tr("Bundle ID"),bundleId_);
    windowsSymbols_=new QCheckBox(tr("Включить PDB"),settings);
    windowsSymbols_->setObjectName("buildWindowsSymbols");
    windowsSymbols_->setToolTip(tr("Player должен быть собран с PDB. Для сборки из исходников выберите Debug."));
    form_->addRow(tr("Отладочные символы"),windowsSymbols_);
    linuxArchive_=new QComboBox(settings);
    linuxArchive_->setObjectName("buildLinuxArchive");
    linuxArchive_->addItem("tar.gz","gz");
    linuxArchive_->addItem("tar.xz","xz");
    form_->addRow(tr("Сжатие архива"),linuxArchive_);
    scroll->setWidget(settings);

    auto* pending=new QWidget(details_);
    auto* pendingLayout=new QVBoxLayout(pending);
    unsupported_=wrappedLabel(pending);
    pendingLayout->addWidget(unsupported_);
    pendingLayout->addStretch();
    details_->addWidget(scroll);
    details_->addWidget(pending);

    auto* main=new QVBoxLayout;
    main->addWidget(details_,1);
    progress_=new QProgressBar(this);
    progress_->setRange(0,0);
    progress_->setTextVisible(false);
    main->addWidget(progress_);
    status_=wrappedLabel(this);
    status_->setObjectName("buildStatus");
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    main->addWidget(status_);
    auto* buttons=new QHBoxLayout;
    openLog_=new QPushButton(tr("Журнал"),this);
    openOutput_=new QPushButton(tr("Папка сборки"),this);
    build_=new QPushButton(tr("Собрать"),this);
    build_->setObjectName("buildStart");
    buildAndRun_=new QPushButton(tr("Собрать и запустить"),this);
    buildAndRun_->setObjectName("buildAndRun");
    buttons->addWidget(openLog_);
    buttons->addWidget(openOutput_);
    buttons->addStretch();
    buttons->addWidget(build_);
    buttons->addWidget(buildAndRun_);
    main->addLayout(buttons);
    layout->addLayout(main,1);

    connect(platforms_,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* item) {
        if (loading_ || !item) return;
        saveProfile();
        platform_=item->data(Qt::UserRole).toString();
        setStatus({});
        loadProfile();
        saveProfile();
    });
    const auto onEdit=[this]{ if (!loading_) { saveProfile(); refresh(); } };
    for (auto* edit:{version_,output_,kit_,bundleId_}) connect(edit,&QLineEdit::editingFinished,this,onEdit);
    for (auto* combo:{config_,linuxArchive_}) connect(combo,&QComboBox::currentIndexChanged,this,onEdit);
    connect(scene_,&QComboBox::currentIndexChanged,this,[this,onEdit] {
        requestedScene_=scene_->currentData().toString();
        onEdit();
    });
    connect(windowsSymbols_,&QCheckBox::toggled,this,onEdit);
    connect(build_,&QPushButton::clicked,this,[this]{ startBuild(false); });
    connect(buildAndRun_,&QPushButton::clicked,this,[this]{ startBuild(true); });
    connect(openOutput_,&QPushButton::clicked,this,[this]{
        const auto artifact=field(result_,"artifact");
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(artifact).absolutePath()));
    });
    connect(openLog_,&QPushButton::clicked,this,[this]{
        QDesktopServices::openUrl(QUrl::fromLocalFile(pathString(project_->root()/".cnovels/build.log")));
    });

    progressTimer_.setInterval(300);
    connect(&progressTimer_,&QTimer::timeout,this,[this]{ updateProgress(); });
    connect(&process_,&QProcess::finished,this,[this](int code,QProcess::ExitStatus exit){ finishBuild(code,exit); });
    connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
        if (error==QProcess::FailedToStart) finishBuild(-1,QProcess::CrashExit);
    });
    setProject(nullptr);
}

void BuildPanel::setProject(const Project* project) {
    project_=project;
    profiles_=Json::object();
    result_={};
    setStatus({});
    if (project_) {
        const auto path=project_->root()/".cnovels/build-profiles.json";
        try {
            if (fs::exists(path)) profiles_=readJson(path);
            if (!profiles_.is_object()) profiles_=Json::object();
        } catch (const std::exception& error) {
            setStatus(QString::fromUtf8(error.what()));
        }
        const auto state=jsonFile(pathString(project_->root()/".cnovels/build.json"));
        if (field(state,"phase")=="complete") result_=state;
    }
    platform_=setting(profiles_,"selected",native_);
    loading_=true;
    int row=0;
    for (;row<platforms_->count();++row)
        if (platforms_->item(row)->data(Qt::UserRole).toString()==platform_) break;
    if (row==platforms_->count()) {
        platform_=native_;
        row=native_=="macos"?0:native_=="windows"?1:2;
    }
    platforms_->setCurrentRow(row);
    loadProfile();
    setEnabled(project_!=nullptr);
}

void BuildPanel::loadProfile() {
    loading_=true;
    Json profile=Json::object();
    const auto platforms=profiles_.find("platforms");
    if (platforms!=profiles_.end() && platforms->is_object()) {
        const auto saved=platforms->find(platform_.toStdString());
        if (saved!=platforms->end() && saved->is_object()) profile=*saved;
    }
    config_->setCurrentIndex(setting(profile,"config")=="Debug"?1:0);
    version_->setText(setting(profile,"version",project_?setting(project_->data,"version","0.1.0"):QString{}));
    output_->setText(setting(profile,"output"));
    if (project_) output_->setPlaceholderText(pathString(project_->root()/"Output/Dist"/platform_.toStdString()));
    bundleId_->setText(setting(profile,"bundleId"));
    kit_->setText(setting(profile,"playerKit"));
    windowsSymbols_->setChecked(profile.contains("windowsSymbols") && profile.at("windowsSymbols")==true);
    linuxArchive_->setCurrentIndex(setting(profile,"linuxArchive")=="xz"?1:0);
    requestedScene_=setting(profile,"startupScene");
    refreshScenes();
    loading_=false;
    refresh();
}

void BuildPanel::refreshScenes() {
    const QSignalBlocker block(scene_);
    scene_->clear();
    if (project_) {
        scene_->addItem(tr("Из проекта (%1)").arg(QString::fromStdString(project_->startupScene())),QString{});
        for (const auto& [id,_] : project_->data.at("scenes").items())
            scene_->addItem(QString::fromStdString(id),QString::fromStdString(id));
        if (!requestedScene_.isEmpty() && scene_->findData(requestedScene_)<0)
            scene_->addItem(tr("Сцена отсутствует (%1)").arg(requestedScene_),requestedScene_);
        scene_->setCurrentIndex(qMax(0,scene_->findData(requestedScene_)));
    }
}

bool BuildPanel::saveProfile() {
    if (!project_ || loading_ || platform_.isEmpty()) return true;
    const auto path=project_->root()/".cnovels/build-profiles.json";
    auto updated=profiles_;
    updated["selected"]=platform_.toStdString();
    if (desktop(platform_)) {
        auto& platforms=updated["platforms"];
        if (!platforms.is_object()) platforms=Json::object();
        auto& profile=platforms[platform_.toStdString()];
        if (!profile.is_object()) profile=Json::object();
        profile["config"]=platform_!="macos" && !kit_->text().trimmed().isEmpty()?"Release":config_->currentText().toStdString();
        profile["version"]=version_->text().trimmed().toStdString();
        profile["startupScene"]=scene_->currentData().toString().toStdString();
        profile["output"]=output_->text().trimmed().toStdString();
        if (platform_=="macos") profile["bundleId"]=bundleId_->text().trimmed().toStdString();
        else profile["playerKit"]=kit_->text().trimmed().toStdString();
        if (platform_=="windows") profile["windowsSymbols"]=windowsSymbols_->isChecked();
        if (platform_=="linux") profile["linuxArchive"]=linuxArchive_->currentData().toString().toStdString();
    }
    if (updated==profiles_) return true;
    try {
        writeJson(path,updated);
        profiles_=std::move(updated);
        return true;
    } catch (const std::exception& error) {
        setStatus(QString::fromUtf8(error.what()));
        return false;
    }
}

void BuildPanel::refresh() {
    const bool supported=desktop(platform_);
    details_->setCurrentIndex(supported?0:1);
    if (!supported) unsupported_->setText(tr("Для этой платформы пока нет экспортёра C-Novel."));
    const bool hasKit=platform_!="macos" && !kit_->text().trimmed().isEmpty();
    const auto kitInfo=hasKit?jsonFile(kit_->text().trimmed()+"/kit.json"):QJsonObject{};
    const auto kitArch=field(kitInfo,"architecture");
    const bool matchesKit=field(kitInfo,"platform")==platform_ && !kitArch.isEmpty();
    const bool native=platform_==native_;
    const bool local=native && (!hasKit || kitArch==architecture_);
    const bool managed=project_ && !project_->data.at("startup").contains("source");
    if (platform_=="macos") format_->setText(tr("Приложение .app и ZIP"));
    if (platform_=="windows") format_->setText(tr("Файл .exe, DLL и ZIP"));
    if (platform_=="linux") format_->setText(tr("Исполняемый файл и архив %1").arg(linuxArchive_->currentText()));
    if (hasKit) availability_->setText(matchesKit?tr("Комплект · %1").arg(kitArch):tr("Укажите комплект Player для выбранной платформы."));
    else if (native) availability_->setText(tr("Локальная сборка · %1").arg(architecture_));
    else if (platform_=="macos") availability_->setText(tr("Сборка macOS выполняется на Mac."));
    else availability_->setText(tr("Выберите комплект Player или откройте проект на целевой платформе."));

    form_->setRowVisible(bundleId_,platform_=="macos");
    form_->setRowVisible(kitField_,platform_!="macos" && managed);
    form_->setRowVisible(windowsSymbols_,platform_=="windows");
    form_->setRowVisible(linuxArchive_,platform_=="linux");
    form_->setRowVisible(scene_,managed);
    config_->setEnabled(!hasKit);
    if (hasKit && config_->currentIndex()!=0) {
        const QSignalBlocker block(config_);
        config_->setCurrentIndex(0);
    }
    platforms_->setEnabled(!building_);
    details_->setEnabled(!building_);
    progress_->setVisible(building_);
    build_->setVisible(supported);
    buildAndRun_->setVisible(supported);
    const bool available=project_ && supported && !building_ && (hasKit?managed && matchesKit:native);
    build_->setEnabled(available);
    buildAndRun_->setEnabled(available && local);
    const bool matchingResult=field(result_,"platform")==platform_;
    openOutput_->setEnabled(!building_ && matchingResult && QFileInfo::exists(field(result_,"artifact")));
    openLog_->setEnabled(project_ && QFileInfo::exists(pathString(project_->root()/".cnovels/build.log")));
}

QString BuildPanel::sourceTool() {
    QSettings settings;
    auto tool=settings.value("buildTool").toString();
    const auto checkoutTool=[](const QString& path) {
        const QFileInfo file(path);
        const fs::path script(file.absoluteFilePath().toStdU16String());
        return file.isFile() && script.filename()=="cnovels" &&
            QFileInfo(pathString(script.parent_path().parent_path()/"CMakeLists.txt")).isFile();
    };
    if (checkoutTool(tool)) return tool;
    for (auto directory=resources_;!directory.empty() && directory.has_relative_path();directory=directory.parent_path()) {
        if (QFileInfo(pathString(directory/"CMakeLists.txt")).isFile() &&
            QFileInfo(pathString(directory/"Tools/cnovels")).isFile()) return pathString(directory/"Tools/cnovels");
    }
    tool=QFileDialog::getOpenFileName(this,tr("Укажите Tools/cnovels из папки движка"));
    if (tool.isEmpty()) return {};
    if (!checkoutTool(tool)) {
        setStatus(tr("Выберите Tools/cnovels из исходников движка."));
        return {};
    }
    settings.setValue("buildTool",tool);
    return tool;
}

void BuildPanel::startBuild(bool runAfter) {
    if (!project_ || building_) return;
    const auto manifest=project_->manifest;
    const auto target=platform_;
    const auto version=version_->text().trimmed();
    if (!QRegularExpression("^[0-9]+\\.[0-9]+\\.[0-9]+$").match(version).hasMatch()) {
        setStatus(tr("Введите версию в формате MAJOR.MINOR.PATCH."));
        version_->setFocus();
        return;
    }
    const auto kit=kit_->text().trimmed();
    const auto bundled=resources_/"Tools/cnovels";
    const bool managed=!project_->data.at("startup").contains("source");
    const auto tool=managed && config_->currentText()=="Release" && QFileInfo(pathString(bundled)).isFile()
        ?pathString(bundled):sourceTool();
    if (tool.isEmpty() || !project_ || project_->manifest!=manifest || platform_!=target) return;
    QString python=QStandardPaths::findExecutable("python3");
#ifdef Q_OS_WIN
    python=QStandardPaths::findExecutable("python");
    if (python.isEmpty()) python=QStandardPaths::findExecutable("py");
#endif
    if (python.isEmpty()) {
        setStatus(tr("Установите Python 3 и добавьте его в PATH."));
        return;
    }
    if (!saveProfile()) return;
    if (onPrepare && !onPrepare()) {
        setStatus(tr("Не удалось сохранить проект перед сборкой. См. консоль."));
        return;
    }

    QStringList args{tool,"build",pathString(project_->manifest),"--platform",platform_,"--config",config_->currentText(),
                     "--version",version};
    const auto optional=[&args](const QString& name,const QString& value) {
        if (!value.isEmpty()) args << name << value;
    };
    optional("--output",output_->text().trimmed());
    if (managed) optional("--startup-scene",scene_->currentData().toString());
    if (platform_=="macos") optional("--bundle-id",bundleId_->text().trimmed());
    else if (managed) optional("--player-kit",kit);
    if (platform_=="windows" && windowsSymbols_->isChecked()) args << "--windows-symbols";
    if (platform_=="linux") args << "--linux-archive" << linuxArchive_->currentData().toString();

    previousBuildId_=field(jsonFile(pathString(project_->root()/".cnovels/build.json")),"id");
    progressRecorded_=false;
    building_=true;
    runAfter_=runAfter;
    result_={};
    setStatus(tr("Запуск сборки…"));
    refresh();
    progressTimer_.start();
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert("PYTHONUTF8","1");
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(pathString(project_->root()));
    process_.start(python,args);
}

void BuildPanel::updateProgress() {
    const auto state=jsonFile(pathString(project_->root()/".cnovels/build.json"));
    const auto id=field(state,"id");
    if (id.isEmpty() || id==previousBuildId_ || field(state,"platform")!=platform_) return;
    progressRecorded_=true;
    if (!openLog_->isEnabled()) openLog_->setEnabled(true);
    const auto phase=field(state,"phase");
    if (phase=="configure") setStatus(tr("Настройка компилятора…"));
    else if (phase=="prepare") setStatus(tr("Проверка сцен и ресурсов…"));
    else if (phase=="compile") setStatus(tr("Компиляция Player…"));
    else if (phase=="package") setStatus(tr("Упаковка игры…"));
    else if (phase=="smoke") setStatus(tr("Проверка запуска…"));
}

void BuildPanel::finishBuild(int code,QProcess::ExitStatus exit) {
    updateProgress();
    progressTimer_.stop();
    building_=false;
    const auto output=process_.readAllStandardOutput();
    const auto errors=process_.readAllStandardError();
    const auto response=QJsonDocument::fromJson(output).object();
    if (code==0 && exit==QProcess::NormalExit && response.value("ok").toBool()) {
        result_=response;
        result_["platform"]=platform_;
        auto message=tr("Сборка завершена. %1").arg(QFileInfo(field(result_,"archive")).fileName());
        if (!result_.value("canRun").toBool()) message+=QStringLiteral(" ")+tr("Проверьте запуск на целевой платформе.");
        setStatus(message);
        if (runAfter_) launchResult();
    } else {
        auto message=field(response,"error");
        if (message.isEmpty()) {
            const auto issues=response.value("issues").toArray();
            if (!issues.isEmpty()) {
                const auto issue=issues.first().toObject();
                message=field(issue,"path")+QStringLiteral(" — ")+field(issue,"message");
            } else message=errors.isEmpty()?process_.errorString():QString::fromUtf8(errors).trimmed();
        }
        setStatus(tr("Ошибка сборки. %1").arg(message));
    }
    refresh();
    openLog_->setEnabled(progressRecorded_);
    if (onMessage) {
        onMessage(status_->text());
        if (code!=0 && !output.isEmpty()) onMessage(QString::fromUtf8(output).trimmed());
    }
}

void BuildPanel::launchResult() {
    const auto path=field(result_,"launcher");
    if (path.isEmpty() || !result_.value("canRun").toBool()) return;
    const bool launched=native_=="macos"?QDesktopServices::openUrl(QUrl::fromLocalFile(path)):
        QProcess::startDetached(path,{},QFileInfo(path).absolutePath());
    if (!launched) setStatus(tr("Сборка завершена. Не удалось запустить игру."));
}

void BuildPanel::setStatus(const QString& message) {
    status_->setText(message);
    status_->setVisible(!message.isEmpty());
}

}
