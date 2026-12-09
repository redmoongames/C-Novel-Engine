#pragma once

#include <QWidget>

#include <filesystem>
#include <functional>
#include <string>

class QLabel;
class QLineEdit;
class QPushButton;

namespace cn::studio::qt {

class ProjectCreationPage final : public QWidget {
public:
    explicit ProjectCreationPage(QWidget* parent=nullptr);
    void reset(const std::filesystem::path& directory);
    void focusName();
    void showError(const QString& message);

    std::function<void()> onBack;
    std::function<void(const std::filesystem::path&,const std::string&,const std::filesystem::path&)> onCreate;

private:
    void chooseDirectory();
    void updateDestination();
    void submit();

    QLineEdit *location_, *name_, *folder_;
    QLabel *destination_, *error_;
    QPushButton* create_;
    bool folderFollowsName_=true;
};

}
