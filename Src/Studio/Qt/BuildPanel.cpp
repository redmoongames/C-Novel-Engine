#include "Studio/Qt/BuildPanel.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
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

#include <algorithm>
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

QString pythonExecutable() {
#ifdef Q_OS_WIN
    const auto python=QStandardPaths::findExecutable("python");
    return python.isEmpty()?QStandardPaths::findExecutable("py"):python;
#else
    return QStandardPaths::findExecutable("python3");
#endif
}

} // namespace

BuildPanel::BuildPanel(fs::path resources,QWidget* parent)
    :QWidget(parent),resources_(std::move(resources)),native_(nativePlatform()),architecture_(QSysInfo::buildCpuArchitecture()) {
    setObjectName("buildPanel");
    auto* layout=new QHBoxLayout(this);
    auto* sidebar=new QVBoxLayout;
    sidebar->addWidget(new QLabel(tr("Профиль сборки"),this));
    namedProfile_=new QComboBox(this);
    namedProfile_->setObjectName("namedBuildProfile");
    sidebar->addWidget(namedProfile_);
    manageProfiles_=new QPushButton(tr("Управление профилями"),this);
    manageProfiles_->setObjectName("manageBuildProfiles");
    auto* profileMenu=new QMenu(manageProfiles_);
    const auto profileAction=[&](const QString& name,const QString& command) {
        profileMenu->addAction(name,this,[this,command]{ editNamedProfile(command); });
    };
    profileAction(tr("Создать…"),"create");
    profileAction(tr("Копировать…"),"copy");
    profileAction(tr("Переименовать…"),"rename");
    profileAction(tr("Редактировать настройки…"),"update");
    profileAction(tr("Удалить…"),"delete");
    profileAction(tr("Обновить список"),"reload");
    connect(profileMenu,&QMenu::aboutToShow,this,[this,profileMenu] {
        const auto actions=profileMenu->actions();
        const auto id=namedProfile_->currentData().toString();
        const bool selected=!id.isEmpty() && std::ranges::any_of(namedProfiles_,[&](const Json& p){return setting(p,"id")==id;});
        actions.front()->setEnabled(desktop(platform_));
        for (int i=1;i<=4;++i) actions[i]->setEnabled(selected);
    });
    manageProfiles_->setMenu(profileMenu);
    sidebar->addWidget(manageProfiles_);
    sidebar->addWidget(new QLabel(tr("Платформы"),this));
    platforms_=new QListWidget(this);
    platforms_->setObjectName("buildPlatforms");
    int platformWidth=142;
    constexpr std::array<std::pair<const char*,const char*>,6> platforms{{
        {"macos","macOS"},{"windows","Windows"},{"linux","Linux"},{"android","Android"},{"ios","iOS"},{"web","Web"}
    }};
    for (const auto& [id,name]:platforms) {
        const auto platform=QString::fromLatin1(id);
        const auto label=QString::fromLatin1(name);
        const bool available=desktop(platform);
        const auto title=available?label:tr("%1 (недоступно)").arg(label);
        auto* item=new QListWidgetItem(title,platforms_);
        item->setData(Qt::UserRole,platform);
        if (!available) item->setToolTip(tr("Для этой платформы пока нет экспортёра C-Novel."));
        platformWidth=std::max(platformWidth,platforms_->fontMetrics().horizontalAdvance(title)+24);
    }
    platforms_->setFixedWidth(platformWidth);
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
        if (!namedProfile_->currentData().toString().isEmpty()) {
            const QSignalBlocker block(namedProfile_);
            namedProfile_->setCurrentIndex(0);
        }
        platform_=item->data(Qt::UserRole).toString();
        setStatus({});
        loadProfile();
        saveProfile();
    });
    connect(namedProfile_,&QComboBox::currentIndexChanged,this,[this] {
        if (loading_ || !project_) return;
        const auto id=namedProfile_->currentData().toString();
        for (const auto& profile:namedProfiles_) {
            if (setting(profile,"id")!=id) continue;
            const auto target=setting(profile,"platform");
            for (int i=0;i<platforms_->count();++i) if (platforms_->item(i)->data(Qt::UserRole).toString()==target) {
                const QSignalBlocker block(platforms_);
                platform_=target;
                platforms_->setCurrentRow(i);
                break;
            }
            break;
        }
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
    namedProfiles_=Json::array();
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
    loadNamedProfiles();
    platform_=setting(profiles_,"selected",native_);
    for (const auto& profile:namedProfiles_)
        if (setting(profile,"id")==namedProfile_->currentData().toString()) platform_=setting(profile,"platform",platform_);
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

void BuildPanel::loadNamedProfiles() {
    const QSignalBlocker block(namedProfile_);
    namedProfile_->clear();
    namedProfiles_=Json::array();
    namedProfile_->addItem(tr("Без профиля"),QString{});
    if (!project_) return;
    const auto path=project_->root()/"build-profiles.json";
    try {
        if (fs::exists(path)) {
            const auto document=readJson(path);
            if (!document.is_object() || document.value("schema",0)!=1 || !document.contains("profiles") || !document.at("profiles").is_array())
                throw std::runtime_error("Invalid build-profiles.json");
            namedProfiles_=document.at("profiles");
            for (const auto& profile:namedProfiles_)
                if (profile.is_object() && !setting(profile,"id").isEmpty() && !setting(profile,"name").isEmpty())
                    namedProfile_->addItem(setting(profile,"name"),setting(profile,"id"));
        }
    } catch (const std::exception& error) {
        setStatus(QString::fromUtf8(error.what()));
    }
    const auto active=setting(profiles_,"activeProfile");
        if (!active.isEmpty()) {
            auto index=namedProfile_->findData(active);
            if (index<0) {
                namedProfile_->addItem(tr("Профиль отсутствует (%1)").arg(active),active);
                index=namedProfile_->count()-1;
            }
            namedProfile_->setCurrentIndex(index);
        }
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
    const auto active=namedProfile_->currentData().toString();
    if (!active.isEmpty()) for (const auto& named:namedProfiles_) {
        if (setting(named,"id")!=active) continue;
        config_->setCurrentIndex(setting(named,"config","Release")=="Debug"?1:0);
        version_->setText(setting(named,"version",setting(project_->data,"version","0.1.0")));
        bundleId_->setText(setting(named,"bundleId"));
        requestedScene_=setting(named,"startupScene");
        windowsSymbols_->setChecked(named.contains("windowsSymbols") && named.at("windowsSymbols")==true);
        linuxArchive_->setCurrentIndex(setting(named,"linuxArchive","gz")=="xz"?1:0);
        break;
    }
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
    const auto active=namedProfile_->currentData().toString();
    if (active.isEmpty()) updated.erase("activeProfile");
    else updated["activeProfile"]=active.toStdString();
    if (desktop(platform_)) {
        auto& platforms=updated["platforms"];
        if (!platforms.is_object()) platforms=Json::object();
        auto& profile=platforms[platform_.toStdString()];
        if (!profile.is_object()) profile=Json::object();
        profile["output"]=output_->text().trimmed().toStdString();
        if (platform_!="macos") profile["playerKit"]=kit_->text().trimmed().toStdString();
        if (namedProfile_->currentData().toString().isEmpty()) {
            profile["config"]=platform_!="macos" && !kit_->text().trimmed().isEmpty()?"Release":config_->currentText().toStdString();
            profile["version"]=version_->text().trimmed().toStdString();
            profile["startupScene"]=scene_->currentData().toString().toStdString();
            if (platform_=="macos") profile["bundleId"]=bundleId_->text().trimmed().toStdString();
            if (platform_=="windows") profile["windowsSymbols"]=windowsSymbols_->isChecked();
            if (platform_=="linux") profile["linuxArchive"]=linuxArchive_->currentData().toString().toStdString();
        }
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
    const bool named=!namedProfile_->currentData().toString().isEmpty();
    config_->setEnabled(!hasKit && !named);
    version_->setEnabled(!named);
    scene_->setEnabled(!named);
    bundleId_->setEnabled(!named);
    windowsSymbols_->setEnabled(!named);
    linuxArchive_->setEnabled(!named);
    if (hasKit && !named && config_->currentIndex()!=0) {
        const QSignalBlocker block(config_);
        config_->setCurrentIndex(0);
    }
    platforms_->setEnabled(!building_);
    namedProfile_->setEnabled(!building_);
    manageProfiles_->setEnabled(!building_);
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

Json BuildPanel::runProfileCommand(const QStringList& arguments) {
    const auto manifest=project_->manifest;
    const auto bundled=resources_/"Tools/cnovels";
    const auto tool=QFileInfo(pathString(bundled)).isFile()?pathString(bundled):sourceTool();
    if (tool.isEmpty() || !project_ || project_->manifest!=manifest)
        throw std::runtime_error("Cannot find Tools/cnovels to manage build profiles");
    const auto python=pythonExecutable();
    if (python.isEmpty()) throw std::runtime_error("Python is required to manage build profiles");
    QProcess resolver;
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert("PYTHONUTF8","1");
    resolver.setProcessEnvironment(environment);
    resolver.start(python,QStringList{tool,"profiles",pathString(manifest)}+arguments);
    if (!resolver.waitForStarted(5000) || !resolver.waitForFinished(5000))
        throw std::runtime_error("Build profile command did not finish");
    const auto output=resolver.readAllStandardOutput();
    const auto result=QJsonDocument::fromJson(output).object();
    if (resolver.exitStatus()!=QProcess::NormalExit || resolver.exitCode()!=0 || !result.value("ok").toBool()) {
        const auto error=field(result,"error");
        throw std::runtime_error((error.isEmpty()?QString::fromUtf8(resolver.readAllStandardError()):error).toStdString());
    }
    return Json::parse(output.constData(),output.constData()+output.size());
}

void BuildPanel::editNamedProfile(const QString& action) {
    if (!project_ || building_) return;
    try {
        if (action=="reload") {
            setProject(project_);
            return;
        }
        bool accepted=false;
        QStringList arguments{action};
        const auto id=namedProfile_->currentData().toString();
        if (action!="create") arguments << id;
        if (action=="delete") {
            if (QMessageBox::question(this,tr("Удалить профиль"),tr("Удалить профиль «%1»?").arg(namedProfile_->currentText()))
                !=QMessageBox::Yes) return;
            if (namedProfile_->currentIndex()!=0) namedProfile_->setCurrentIndex(0);
        } else if (action=="update") {
            auto profile=*std::ranges::find_if(namedProfiles_,[&](const Json& p){return setting(p,"id")==id;});
            profile.erase("id");
            const auto draft=QInputDialog::getMultiLineText(this,tr("Настройки профиля"),
                tr("Настройки в JSON. Чтобы сбросить поле, укажите null."),QString::fromStdString(profile.dump(2)),&accepted);
            if (!accepted) return;
            arguments << "--json" << draft;
        } else {
            const auto name=QInputDialog::getText(this,tr("Профиль сборки"),tr("Имя"),QLineEdit::Normal,
                                                 action=="rename"?namedProfile_->currentText():QString{},&accepted).trimmed();
            if (!accepted || name.isEmpty()) return;
            arguments << "--name" << name;
            if (action=="create") arguments << "--platform" << platform_;
        }
        const auto result=runProfileCommand(arguments);
        setProject(project_);
        if (action=="create" || action=="copy") namedProfile_->setCurrentIndex(namedProfile_->findData(setting(result.at("profile"),"id")));
    } catch (const std::exception& error) {
        setStatus(QString::fromUtf8(error.what()));
    }
}

void BuildPanel::applyPlayProfile(const Project& snapshot) {
    if (!project_) return;
    const auto path=project_->root()/".cnovels/build-profiles.json";
    if (!fs::is_regular_file(path)) return;
    const auto id=setting(readJson(path),"activeProfile");
    if (!id.isEmpty()) runProfileCommand({"apply-play",id,"--snapshot",pathString(snapshot.manifest)});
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
    const auto named=namedProfile_->currentData().toString();
    const auto selected=std::ranges::find_if(namedProfiles_,[&](const Json& p){return setting(p,"id")==named;});
    const auto& local=profiles_.value("platforms",Json::object());
    const auto sdk=setting(local.value(platform_.toStdString(),Json::object()),"steamSdk");
    const bool nativeSteam=selected!=namedProfiles_.end() && selected->contains("steam") && !sdk.isEmpty();
    const auto tool=managed && !nativeSteam && config_->currentText()=="Release" && QFileInfo(pathString(bundled)).isFile()
        ?pathString(bundled):sourceTool();
    if (tool.isEmpty() || !project_ || project_->manifest!=manifest || platform_!=target) return;
    const auto python=pythonExecutable();
    if (python.isEmpty()) {
        setStatus(tr("Установите Python 3 и добавьте его в PATH."));
        return;
    }
    if (!saveProfile()) return;
    if (onPrepare && !onPrepare()) {
        setStatus(tr("Не удалось сохранить проект перед сборкой. См. консоль."));
        return;
    }

    QStringList args{tool,"build",pathString(project_->manifest)};
    if (!named.isEmpty()) args << "--profile" << named;
    else args << "--platform" << platform_ << "--config" << config_->currentText() << "--version" << version;
    const auto optional=[&args](const QString& name,const QString& value) {
        if (!value.isEmpty()) args << name << value;
    };
    if (named.isEmpty()) optional("--output",output_->text().trimmed());
    if (named.isEmpty() && managed) optional("--startup-scene",scene_->currentData().toString());
    if (named.isEmpty() && platform_=="macos") optional("--bundle-id",bundleId_->text().trimmed());
    else if (named.isEmpty() && managed) optional("--player-kit",kit);
    if (named.isEmpty() && platform_=="windows" && windowsSymbols_->isChecked()) args << "--windows-symbols";
    if (named.isEmpty() && platform_=="linux") args << "--linux-archive" << linuxArchive_->currentData().toString();

    previousBuildId_=field(jsonFile(pathString(project_->root()/".cnovels/build.json")),"id");
    progressRecorded_=false;
    building_=true;
    runAfter_=runAfter;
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
