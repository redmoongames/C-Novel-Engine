#pragma once

#include "Core/Project.hpp"

#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <QWidget>

#include <functional>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;

namespace cn::studio::qt {

class BuildPanel final : public QWidget {
public:
    BuildPanel(fs::path resources,QWidget* parent=nullptr);

    void setProject(const Project* project);
    void refreshScenes();
    void applyPlayProfile(const Project& snapshot);
    bool busy() const { return building_; }

    std::function<bool()> onPrepare;
    std::function<void(const QString&)> onMessage;

private:
    void loadProfile();
    void loadNamedProfiles();
    void editNamedProfile(const QString& action);
    Json runProfileCommand(const QStringList& arguments);
    bool saveProfile();
    void refresh();
    void startBuild(bool runAfter);
    void updateProgress();
    void finishBuild(int exitCode,QProcess::ExitStatus exit);
    void launchResult();
    void setStatus(const QString& message);
    QString sourceTool();

    fs::path resources_;
    const Project* project_=nullptr;
    Json profiles_=Json::object();
    Json namedProfiles_=Json::array();
    QString platform_;
    QString native_;
    QString architecture_;
    QProcess process_;
    QTimer progressTimer_;
    QJsonObject result_;
    QString previousBuildId_;
    QString requestedScene_;
    bool loading_=false;
    bool building_=false;
    bool runAfter_=false;
    bool progressRecorded_=false;

    QListWidget* platforms_;
    QStackedWidget* details_;
    QFormLayout* form_;
    QLabel* format_;
    QLabel* availability_;
    QLabel* unsupported_;
    QLabel* status_;
    QComboBox* config_;
    QComboBox* namedProfile_;
    QPushButton* manageProfiles_;
    QComboBox* scene_;
    QComboBox* linuxArchive_;
    QLineEdit* version_;
    QLineEdit* output_;
    QLineEdit* bundleId_;
    QLineEdit* kit_;
    QWidget* kitField_;
    QCheckBox* windowsSymbols_;
    QProgressBar* progress_;
    QPushButton* build_;
    QPushButton* buildAndRun_;
    QPushButton* openOutput_;
    QPushButton* openLog_;
};

}
