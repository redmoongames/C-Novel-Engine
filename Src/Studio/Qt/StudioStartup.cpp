#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/StudioWindow.hpp"

#include <QApplication>
#include <QMessageBox>
#include <QSettings>
#include <QTimer>

#include <memory>

namespace cn::studio::qt {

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
