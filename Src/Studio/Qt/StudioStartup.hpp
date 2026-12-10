#pragma once

#include <QString>

#include <filesystem>
#include <memory>

class QApplication;
class QCoreApplication;
class QLockFile;
class QSettings;

namespace cn { struct Project; }

namespace cn::studio::qt {

std::filesystem::path resourceRoot();
std::filesystem::path localPackageRoot();
std::unique_ptr<QLockFile> lockProjectSave(const Project& project);
int runAssetCommand(const QCoreApplication& application);
int runStudio(QApplication& application,QSettings& settings,const QString& project,const QString& scene);

}
