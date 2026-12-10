#pragma once

#include "Studio/Qt/ProjectTemplates.hpp"

#include <QWidget>

#include <filesystem>
#include <functional>
#include <string>

class QLabel;
class QLineEdit;
class QPushButton;
class QBoxLayout;

namespace cn::studio::qt {

class ProjectCreationPage final : public QWidget {
public:
    explicit ProjectCreationPage(QWidget* parent=nullptr);
    void reset(const std::filesystem::path& directory,ProjectTemplate source);
    void focusName();
    void showError(const QString& message);

    std::function<void()> onBack;
    std::function<void(const std::filesystem::path&,const std::string&,const std::filesystem::path&,ProjectTemplate)> onCreate;

protected:
    void resizeEvent(QResizeEvent*) override;

private:
    void selectTemplate(ProjectTemplate selected);
    void chooseDirectory();
    void updateDestination();
    void submit();

    QLineEdit *location_, *name_, *folder_;
    QLabel *title_, *nameHint_, *destination_, *error_, *templateTitle_, *templateDescription_;
    QPushButton *create_, *starter_;
    QWidget* templates_;
    QBoxLayout* columns_;
    ProjectTemplate selected_=ProjectTemplate::Starter;
    bool tutorialCopy_=false;
    bool folderFollowsName_=true;
};

}
