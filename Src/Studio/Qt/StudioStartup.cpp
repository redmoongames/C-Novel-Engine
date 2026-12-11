#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/AssetStore.hpp"
#include "Studio/ProjectSaveJournal.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/StudioWindow.hpp"

#include <QApplication>
#include <QLockFile>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <iostream>

namespace cn::studio::qt {

fs::path resourceRoot() {
    const auto bin=fs::path(QCoreApplication::applicationDirPath().toStdU16String());
#ifdef Q_OS_MACOS
    const auto bundled=bin.parent_path()/"Resources";
    if (fs::is_directory(bundled)) return bundled;
#endif
    return bin/"Resources";
}

fs::path localPackageRoot() {
    const auto catalog=qEnvironmentVariable("CNOVELS_ASSET_CATALOG");
    if (!catalog.isEmpty()) return fs::path(catalog.toStdU16String());
    const auto data=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (data.isEmpty()) return {};
    return fs::path(data.toStdU16String())/"C-Novel-Studio"/"Asset-Store"/"Packages";
}

std::unique_ptr<QLockFile> lockProjectSave(const Project& project) {
    auto path=projectSaveJournalPath(project);
    path.replace_extension(".lock");
    fs::create_directories(path.parent_path());
    auto lock=std::make_unique<QLockFile>(QString::fromStdU16String(path.u16string()));
    lock->setStaleLockTime(0);
    if (!lock->tryLock()) throw std::runtime_error("Доступ к сохранению сцен занят: "+path.string());
    return lock;
}

namespace {

std::string assetPathString(const fs::path& path) {
    return QString::fromStdU16String(path.generic_u16string()).toStdString();
}

Json packageSummary(const Project& project,const AssetPackage& package) {
    const auto state=packageState(project,package);
    return {{"id",package.publisher+"/"+package.id},{"version",package.version},
            {"title",package.title},{"description",package.description},{"license",package.license},
            {"itemCount",package.itemCount},{"bundled",package.bundled},{"preview",assetPathString(package.preview)},
            {"folder",package.projectFolder()},{"state",state==PackageState::Imported?"imported":
                state==PackageState::UpdateAvailable?"update_available":state==PackageState::Conflict?"conflict":"available"}};
}

Json assetCommand(const QStringList& arguments) {
    if (arguments.size()!=7) throw std::runtime_error("Invalid Asset Store command");
    auto project=Project::open(fs::path(arguments[2].toStdU16String()));
    const auto action=arguments[3];
    const auto id=arguments[4].toStdString();
    const auto version=arguments[5].toStdString();
    const auto query=arguments[6];
    const auto catalog=assetCatalog({},localPackageRoot(),version);
    if (action=="list") {
        auto packages=Json::array();
        for (const auto& package:catalog.packages) {
            const auto haystack=QString::fromStdString(package.publisher+"/"+package.id+" "+package.title+" "+package.description);
            if (haystack.contains(query,Qt::CaseInsensitive)) packages.push_back(packageSummary(project,package));
        }
        return {{"ok",true},{"packages",std::move(packages)},{"catalogErrors",catalog.errors}};
    }

    const auto found=std::ranges::find_if(catalog.packages,[&](const auto& package) {
        return package.publisher+"/"+package.id==id;
    });
    if (found==catalog.packages.end())
        return {{"ok",false},{"code","package.not_found"},{"error","Asset package not found"},
                {"id",id},{"version",version},{"catalogErrors",catalog.errors}};
    if (action=="install") {
        const auto lock=lockProjectSave(project);
        replayProjectSaveJournal(project);
        const auto changed=importAssetPackage(project,*found);
        return {{"ok",true},{"changed",changed},{"package",packageSummary(project,*found)}};
    }
    if (action!="show") throw std::runtime_error("Unknown Asset Store command");
    const auto content=found->directory/"Content";
    std::vector<std::string> files;
    for (const auto& entry:fs::recursive_directory_iterator(content)) {
        if (fs::is_regular_file(entry.symlink_status()))
            files.push_back(found->projectFolder()+"/"+assetPathString(entry.path().lexically_relative(content)));
    }
    std::ranges::sort(files);
    auto package=packageSummary(project,*found);
    package["files"]=std::move(files);
    return {{"ok",true},{"package",std::move(package)}};
}

}

int runAssetCommand(const QCoreApplication& application) {
    Json result;
    try { result=assetCommand(application.arguments()); }
    catch (const std::exception& error) {
        result={{"ok",false},{"code","package.failed"},{"error",error.what()}};
    }
    std::cout << result.dump(2,' ',false,Json::error_handler_t::replace) << '\n';
    return result.at("ok").get<bool>()?0:1;
}

int runStudio(QApplication& application,QSettings& settings,const QString& project,const QString& scene) {
    StudioTranslator translator;
    const bool firstLaunch=!settings.contains("studioLanguage");
    QString language=studioLanguage(settings.value("studioLanguage").toString()).code;
    translator.setLanguage(language);

    std::unique_ptr<StudioWindow> studio;
    std::unique_ptr<QMainWindow> welcome;
    const auto openStudio=[&] {
        auto window=std::make_unique<StudioWindow>();
        window->configureQuickStart(firstLaunch && project.isNull(),settings);
        if (!project.isNull())
            window->openProject(std::filesystem::path(project.toStdU16String()),scene.toStdString());
        if (welcome) window->setGeometry(welcome->geometry());
        window->show();
        studio=std::move(window);
    };

    if (!firstLaunch || !project.isNull()) {
        openStudio();
        return application.exec();
    }

    welcome=std::make_unique<QMainWindow>();
    welcome->setWindowTitle(application.applicationDisplayName());
    welcome->resize(1180,720);
    auto* launcher=new ProjectLauncher(welcome.get(),true);
    welcome->setCentralWidget(launcher);
    launcher->onLanguageSelected=[&](const QString& selection) {
        language=selection;
        translator.setLanguage(language);
    };
    launcher->onFirstLaunchFinished=[&] {
        QTimer::singleShot(0,welcome.get(),[&] {
            try {
                openStudio();
                settings.setValue("studioLanguage",language);
                settings.sync();
                welcome.reset();
            } catch (const std::exception& error) {
                QMessageBox::critical(welcome.get(),application.applicationDisplayName(),studioDiagnostic(error.what()));
                application.exit(1);
            }
        });
    };
    welcome->show();
    return application.exec();
}

}
