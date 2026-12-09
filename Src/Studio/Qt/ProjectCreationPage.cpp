#include "Studio/Qt/ProjectCreationPage.hpp"
#include "Core/Project.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString pathString(const fs::path& path) { return QDir::toNativeSeparators(QString::fromStdU16String(path.u16string())); }
bool occupied(const QString& path) {
    const QFileInfo target(path);
    return target.exists() || target.isSymLink();
}

QString projectName(const QString& input) {
    constexpr QStringView russian[]={
        u"a",u"b",u"v",u"g",u"d",u"e",u"zh",u"z",u"i",u"y",u"k",u"l",u"m",u"n",u"o",u"p",
        u"r",u"s",u"t",u"u",u"f",u"kh",u"ts",u"ch",u"sh",u"shch",u"",u"y",u"",u"e",u"yu",u"ya"
    };
    const auto name=input.normalized(QString::NormalizationForm_C).trimmed();
    QString result;
    bool separator=false;
    for (const auto letter:name) {
        if (letter.isSpace()) {
            separator=true;
            continue;
        }
        const auto lower=letter.toLower().unicode();
        const bool cyrillic=lower==u'ё'||(lower>=u'а'&&lower<=u'я');
        const auto latin=lower==u'ё'?QStringView(u"yo"):cyrillic?russian[lower-u'а']:QStringView{};
        if (cyrillic && latin.isEmpty()) continue;
        if (separator && !result.isEmpty()) result+=u'-';
        separator=false;
        if (!cyrillic) result+=letter;
        else if (letter.isUpper()) {
            result+=latin.front().toUpper();
            result+=latin.sliced(1);
        } else result+=latin;
    }
    return result;
}
}

ProjectCreationPage::ProjectCreationPage(QWidget* parent):QWidget(parent) {
    setObjectName("projectCreationPage");
    setStyleSheet(QStringLiteral(R"QSS(
        QWidget#projectCreationPage, QWidget#projectCreationBackground { background: #282828; }
        QFrame#projectCreationForm { background: #303030; border: 1px solid #494949; border-radius: 8px; }
        QLabel#projectCreationTitle { color: #F1F1F1; font-size: 30px; font-weight: 700; }
        QLabel[projectHint="true"] { color: #B5B5B8; }
        QLabel#projectCreationError { color: #FFAAAA; }
        QLineEdit { background: #222222; border: 1px solid #505050; border-radius: 5px; padding: 7px 9px; }
        QLineEdit:focus { border-color: #87A9D7; }
        QPushButton { border: 1px solid #565656; border-radius: 5px; background: #393939; padding: 7px 12px; }
        QPushButton:hover { background: #474747; }
        QPushButton:focus { border-color: #87A9D7; }
        QPushButton#submitProjectCreation { background: #354A66; border-color: #6D90BE; color: #F0F5FF; }
        QPushButton#submitProjectCreation:hover { background: #3E5575; }
        QPushButton#submitProjectCreation:disabled { background: #343434; border-color: #474747; color: #909090; }
    )QSS"));

    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(0,0,0,0);
    auto* scroll=new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    layout->addWidget(scroll);
    auto* background=new QWidget(scroll);
    background->setObjectName("projectCreationBackground");
    scroll->setWidget(background);
    auto* center=new QHBoxLayout(background);
    center->setContentsMargins(24,42,24,24);
    auto* content=new QWidget(background);
    content->setMaximumWidth(640);
    center->addStretch(1);
    center->addWidget(content,20,Qt::AlignTop);
    center->addStretch(1);
    auto* page=new QVBoxLayout(content);
    page->setContentsMargins(0,0,0,0);
    page->setSpacing(18);
    auto* title=new QLabel(tr("Новый проект"),content);
    title->setObjectName("projectCreationTitle");
    page->addWidget(title);

    auto* card=new QFrame(content);
    card->setObjectName("projectCreationForm");
    page->addWidget(card);
    auto* form=new QVBoxLayout(card);
    form->setContentsMargins(20,18,20,18);
    form->setSpacing(15);
    const auto field=[card,form](const QString& label,const char* id,const QString& hint=QString{}) {
        auto* group=new QVBoxLayout;
        group->setSpacing(5);
        auto* caption=new QLabel(label,card);
        auto* edit=new QLineEdit(card);
        edit->setObjectName(id);
        caption->setBuddy(edit);
        group->addWidget(caption);
        auto* row=new QHBoxLayout;
        row->addWidget(edit,1);
        group->addLayout(row);
        if (!hint.isEmpty()) {
            auto* help=new QLabel(hint,card);
            help->setProperty("projectHint",true);
            help->setWordWrap(true);
            group->addWidget(help);
        }
        form->addLayout(group);
        return std::pair{edit,row};
    };
    name_=field(tr("Название проекта"),"newProjectName",tr("Отображается в Studio. Русские буквы заменяются латиницей, пробелы — дефисами.")).first;
    auto [location,row]=field(tr("Папка сохранения"),"newProjectLocation");
    location_=location;
    location_->setReadOnly(true);
    auto* browse=new QPushButton(QStringLiteral("…"),card);
    browse->setObjectName("browseProjectLocation");
    browse->setAccessibleName(tr("Выбрать папку сохранения"));
    browse->setToolTip(browse->accessibleName());
    row->addWidget(browse);
    folder_=field(tr("Название папки проекта"),"newProjectFolder").first;

    destination_=new QLabel(card);
    destination_->setObjectName("newProjectDestination");
    destination_->setProperty("projectHint",true);
    destination_->setTextFormat(Qt::PlainText);
    destination_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    destination_->setWordWrap(true);
    form->addWidget(destination_);
    error_=new QLabel(card);
    error_->setObjectName("projectCreationError");
    error_->setTextFormat(Qt::PlainText);
    error_->setWordWrap(true);
    form->addWidget(error_);
    error_->hide();

    auto* buttons=new QHBoxLayout;
    auto* back=new QPushButton(tr("Назад"),content);
    back->setObjectName("backFromProjectCreation");
    create_=new QPushButton(tr("Создать проект"),content);
    create_->setObjectName("submitProjectCreation");
    buttons->addWidget(back);
    buttons->addStretch();
    buttons->addWidget(create_);
    page->addLayout(buttons);

    connect(name_,&QLineEdit::textChanged,this,[this]{
        if (folderFollowsName_) folder_->setText(projectName(name_->text()));
        updateDestination();
    });
    connect(name_,&QLineEdit::editingFinished,this,[this]{
        const auto normalized=projectName(name_->text());
        if (name_->text()!=normalized) name_->setText(normalized);
    });
    connect(folder_,&QLineEdit::textEdited,this,[this]{ folderFollowsName_=folder_->text().trimmed()==projectName(name_->text()); });
    connect(folder_,&QLineEdit::textChanged,this,&ProjectCreationPage::updateDestination);
    connect(location_,&QLineEdit::textChanged,this,&ProjectCreationPage::updateDestination);
    connect(browse,&QPushButton::clicked,this,&ProjectCreationPage::chooseDirectory);
    connect(create_,&QPushButton::clicked,this,&ProjectCreationPage::submit);
    connect(name_,&QLineEdit::returnPressed,this,&ProjectCreationPage::submit);
    connect(folder_,&QLineEdit::returnPressed,this,&ProjectCreationPage::submit);
    const auto goBack=[this]{ if (onBack) onBack(); };
    connect(back,&QPushButton::clicked,this,goBack);
    auto* escape=new QShortcut(QKeySequence(Qt::Key_Escape),this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape,&QShortcut::activated,this,goBack);
}

void ProjectCreationPage::reset(const fs::path& directory) {
    const auto location=pathString(directory);
    const auto base=projectName(tr("Новый проект"));
    auto title=base;
    for (int suffix=2; occupied(QDir(location).filePath(title)); ++suffix) title=QStringLiteral("%1-%2").arg(base).arg(suffix);
    folderFollowsName_=true;
    location_->setText(location);
    name_->setText(title);
    folder_->setText(title);
    updateDestination();
}

void ProjectCreationPage::focusName() {
    name_->setFocus();
    name_->selectAll();
}

void ProjectCreationPage::showError(const QString& message) {
    error_->setText(message);
    error_->setVisible(!message.isEmpty());
}

void ProjectCreationPage::chooseDirectory() {
    const auto location=location_->text();
    QFileDialog picker(this,tr("Выбрать папку сохранения"),
                       QDir(location).exists()?location:QFileInfo(location).absolutePath());
    picker.setObjectName("projectLocationDialog");
    picker.setFileMode(QFileDialog::Directory);
    picker.setOption(QFileDialog::ShowDirsOnly);
    if (picker.exec()==QDialog::Accepted && !picker.selectedFiles().isEmpty())
        location_->setText(QDir::toNativeSeparators(picker.selectedFiles().front()));
}

void ProjectCreationPage::updateDestination() {
    const auto folder=folder_->text().trimmed();
    const auto location=location_->text();
    const auto path=QDir(location).filePath(folder);
    QString error;
    if (projectName(name_->text()).isEmpty()) error=tr("Введите название проекта.");
    else if (!Project::validFolderName(fs::path(folder.toStdU16String()))) error=tr("Введите имя папки без разделителей пути.");
    else if (location.isEmpty()) error=tr("Выберите папку сохранения.");
    else if (occupied(path)) error=tr("В этой папке уже есть файл или папка с таким именем.");
    destination_->setVisible(!location.isEmpty() && !folder.isEmpty());
    destination_->setText(QDir::toNativeSeparators(path));
    showError(error);
    create_->setEnabled(error.isEmpty());
}

void ProjectCreationPage::submit() {
    const auto normalized=projectName(name_->text());
    if (name_->text()!=normalized) name_->setText(normalized);
    updateDestination();
    if (create_->isEnabled() && onCreate)
        onCreate(fs::path(location_->text().toStdU16String()),normalized.toStdString(),
                 fs::path(folder_->text().trimmed().toStdU16String()));
}

}
