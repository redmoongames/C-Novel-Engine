#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/StudioTheme.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPluginLoader>
#include <QSettings>
#include <SDL3/SDL.h>

#include <cstdio>
#include <exception>
#include <string_view>

#ifdef Q_OS_MACOS
namespace {
int checkPlatformPlugin(int& argc,char** argv) {
    QCoreApplication application(argc,argv);
    const QDir bin(application.applicationDirPath());
    const QString relative=QStringLiteral("platforms/libqcocoa.dylib");
    const auto expected=QFileInfo(bin.filePath(QStringLiteral("../PlugIns/")+relative)).canonicalFilePath();
    for (const auto& directory:application.libraryPaths()) {
        const auto candidate=QFileInfo(QDir(directory).filePath(relative)).canonicalFilePath();
        if (candidate.isEmpty() || candidate!=expected) continue;
        QPluginLoader plugin(candidate);
        if (plugin.load()) return 0;
        std::fprintf(stderr,"C-Novel-Studio: %s\n",qPrintable(plugin.errorString()));
        return 1;
    }
    std::fprintf(stderr,"C-Novel-Studio: the packaged Cocoa plugin is outside Qt's plugin paths\n");
    return 1;
}
}
#endif

int main(int argc, char** argv) {
    if (argc>1 && std::string_view(argv[1])=="--asset-store") {
        QCoreApplication application(argc,argv);
        return cn::studio::qt::runAssetCommand(application);
    }
#ifdef Q_OS_MACOS
    if (argc==2 && std::string_view(argv[1])=="--check-platform-plugin") return checkPlatformPlugin(argc,argv);
#endif
    QApplication application(argc,argv);
    cn::studio::qt::applyStudioTheme(application);
    application.setOrganizationName("C-Novel-Studio");
    application.setApplicationName("C-Novel-Studio");
    application.setApplicationDisplayName("C-Novel Studio");
    application.setApplicationVersion(CNE_STUDIO_VERSION);
    QSettings settings;
    if (!settings.value("renamedStudioSettings",false).toBool()) {
        const QSettings previous(application.organizationName(),"C-Novel-Studio-Qt");
        for (const auto& key : previous.allKeys())
            if (!settings.contains(key)) settings.setValue(key,previous.value(key));
        settings.setValue("renamedStudioSettings",true);
    }
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"project","Open a C-Novel-Studio project.","path"});
    parser.addOption({"scene","Open a scene from the project.","id"});
    parser.process(application);
    if (!SDL_Init(0)) {
        std::fprintf(stderr,"C-Novel-Studio: %s\n",SDL_GetError());
        return 1;
    }

    int result=1;
    try {
        const auto project=parser.isSet("project")?parser.value("project"):QString{};
        result=cn::studio::qt::runStudio(application,settings,project,parser.value("scene"));
    } catch (const std::exception& error) {
        if (parser.isSet("project")) std::fprintf(stderr,"C-Novel-Studio: %s\n",error.what());
        else QMessageBox::critical(nullptr,QObject::tr("C-Novel-Studio"),cn::studio::qt::studioDiagnostic(error.what()));
    }
    SDL_Quit();
    return result;
}
