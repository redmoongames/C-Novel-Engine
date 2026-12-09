#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/Qt/StudioTheme.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QSettings>
#include <SDL3/SDL.h>

#include <cstdio>
#include <exception>

int main(int argc, char** argv) {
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
        QMessageBox::critical(nullptr,QObject::tr("C-Novel-Studio"),QString::fromUtf8(error.what()));
    }
    SDL_Quit();
    return result;
}
