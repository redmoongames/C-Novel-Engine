#pragma once

#include <QString>

class QApplication;
class QSettings;

namespace cn::studio::qt {

int runStudio(QApplication& application,QSettings& settings,const QString& project,const QString& scene);

}
