#include "Studio/Qt/ProjectCreationPage.hpp"
#include "Core/Project.hpp"

#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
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
        QWidget#projectCreationPage, QWidget#projectCreationBackground, QScrollArea { background: #1D1E20; }
        QFrame#projectCreationForm { background: #242629; border: 1px solid #3C3F44; border-radius: 8px; }
        QLabel#projectCreationTitle { color: #F1F2F3; font-size: 27px; font-weight: 700; }
        QLabel[projectHeading="true"] { color: #EAEBED; font-size: 16px; font-weight: 650; }
        QLabel[projectHint="true"] { color: #B5B8BE; }
        QLabel#projectCreationError { color: #FFAAAA; }
        QFrame#projectCreationRule { background: #45484D; }
        QLineEdit { background: #1D1E20; border: 1px solid #45484D; border-radius: 5px; padding: 7px 9px; }
        QLineEdit:focus { border-color: #8CBDF3; }
        QPushButton[templateCard="true"] {
            background: #26282B; text-align: left; border: 1px solid #42454A; border-radius: 7px;
        }
        QPushButton[templateCard="true"]:hover { background: #303236; border-color: #657587; }
        QPushButton[templateCard="true"]:checked { background: #293A4C; border-color: #6A9BCC; }
        QPushButton[templateCard="true"]:focus { border-color: #AFD6FF; }
        QLabel[templateBand="true"] { background: #343945; color: #E2E9F5; border-radius: 5px; font-size: 23px; }
        QLabel#templateVisualNovel { background: #473846; color: #F2CCDF; }
        QLabel#templateTopDownRpg { background: #354940; color: #C6E3C9; }
        QLabel#templateBattle { background: #33464B; color: #B9DCDD; }
        QLabel#templateBarricades { background: #484137; color: #EBD5AD; }
    )QSS"));

    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(0,0,0,0);
    auto* scroll=new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(scroll);
    auto* background=new QWidget(scroll);
    background->setObjectName("projectCreationBackground");
    scroll->setWidget(background);
    auto* page=new QVBoxLayout(background);
    page->setContentsMargins(24,22,24,24);
    page->setSpacing(18);
    auto* header=new QHBoxLayout;
    auto* back=new QPushButton(QStringLiteral("‹"),background);
    back->setObjectName("backFromProjectCreation");
    back->setAccessibleName(tr("Назад"));
    back->setToolTip(tr("Назад"));
    header->addWidget(back);
    title_=new QLabel(tr("Новый проект"),background);
    title_->setObjectName("projectCreationTitle");
    title_->setWordWrap(true);
    header->addWidget(title_,1);
    page->addLayout(header);

    columns_=new QBoxLayout(QBoxLayout::LeftToRight);
    columns_->setSpacing(18);
    page->addLayout(columns_);
    auto* templates=templates_=new QWidget(background);
    auto* templateLayout=new QVBoxLayout(templates);
    templateLayout->setContentsMargins(0,0,0,0);
    templateLayout->setSpacing(10);
    auto* prompt=new QLabel(tr("Шаблоны"),templates);
    prompt->setProperty("projectHeading",true);
    templateLayout->addWidget(prompt);
    auto* choices=new QGridLayout;
    choices->setSpacing(9);
    choices->setColumnStretch(0,1);
    choices->setColumnStretch(1,1);
    templateLayout->addLayout(choices);
    templateLayout->addStretch();
    auto* group=new QButtonGroup(this);
    const char* illustrations[]={"▦","▤","⊞","◇","▧"};
    const char* objectNames[]={"templateStarter","templateVisualNovel","templateTopDownRpg","templateBattle","templateBarricades"};
    static_assert(std::size(illustrations)==projectTemplates.size() && std::size(objectNames)==projectTemplates.size());
    for (std::size_t index=0;index<projectTemplates.size();++index) {
        const auto& info=projectTemplates[index];
        auto* option=new QPushButton(templates);
        option->setObjectName(QStringLiteral("projectTemplate")+QString::fromLatin1(info.resource));
        option->setProperty("templateCard",true);
        option->setAccessibleName(info.displayTitle());
        option->setAccessibleDescription(info.displayDescription());
        option->setCheckable(true);
        option->setCursor(Qt::PointingHandCursor);
        option->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
        auto* tile=new QVBoxLayout(option);
        tile->setContentsMargins(8,8,8,10);
        tile->setSpacing(7);
        auto* art=new QLabel(QString::fromUtf8(illustrations[index]),option);
        art->setObjectName(objectNames[index]);
        art->setProperty("templateBand",true);
        art->setAlignment(Qt::AlignCenter);
        art->setMinimumHeight(44);
        tile->addWidget(art);
        auto* caption=new QLabel(info.displayTitle(),option);
        caption->setWordWrap(true);
        tile->addWidget(caption);
        tile->addStretch();
        for (auto* child : {art,caption}) child->setAttribute(Qt::WA_TransparentForMouseEvents);
        choices->addWidget(option,static_cast<int>(index/2),static_cast<int>(index%2));
        group->addButton(option,static_cast<int>(index));
        if (info.id==ProjectTemplate::Starter) starter_=option;
    }
    connect(group,&QButtonGroup::idClicked,this,[this](int id){ selectTemplate(static_cast<ProjectTemplate>(id)); });
    columns_->addWidget(templates,3);

    auto* card=new QFrame(background);
    card->setObjectName("projectCreationForm");
    columns_->addWidget(card,2);
    auto* form=new QVBoxLayout(card);
    form->setContentsMargins(16,14,16,16);
    form->setSpacing(12);
    templateTitle_=new QLabel(card);
    templateTitle_->setProperty("projectHeading",true);
    templateTitle_->setWordWrap(true);
    form->addWidget(templateTitle_);
    templateDescription_=new QLabel(card);
    templateDescription_->setProperty("projectHint",true);
    templateDescription_->setWordWrap(true);
    form->addWidget(templateDescription_);
    auto* rule=new QFrame(card);
    rule->setObjectName("projectCreationRule");
    rule->setFixedHeight(1);
    form->addWidget(rule);
    const auto field=[card,form](const QString& label,const char* id) {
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
        form->addLayout(group);
        return std::pair{edit,row};
    };
    name_=field(tr("Название проекта"),"newProjectName").first;
    nameHint_=new QLabel(tr("Отображается в Studio. Русские буквы заменяются латиницей, пробелы — дефисами."),card);
    nameHint_->setProperty("projectHint",true);
    nameHint_->setWordWrap(true);
    form->addWidget(nameHint_);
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

    create_=new QPushButton(tr("Создать проект"),card);
    create_->setObjectName("submitProjectCreation");
    create_->setProperty("launcherPrimary",true);
    form->addWidget(create_);
    columns_->setAlignment(card,Qt::AlignTop);
    page->addStretch();
    selectTemplate(ProjectTemplate::Starter);
    starter_->setChecked(true);

    connect(name_,&QLineEdit::textChanged,this,[this]{
        if (folderFollowsName_) folder_->setText(projectName(name_->text()));
        updateDestination();
    });
    connect(name_,&QLineEdit::editingFinished,this,[this]{
        if (tutorialCopy_) return;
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

void ProjectCreationPage::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    columns_->setDirection(event->size().width()<650?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
}

void ProjectCreationPage::selectTemplate(ProjectTemplate selected) {
    selected_=selected;
    const auto& info=projectTemplate(selected);
    templateTitle_->setText(info.displayTitle());
    templateDescription_->setText(info.displayDescription());
    updateDestination();
}

void ProjectCreationPage::reset(const fs::path& directory,ProjectTemplate source) {
    tutorialCopy_=source!=ProjectTemplate::Starter;
    title_->setText(tutorialCopy_?tr("Создать копию учебного проекта"):tr("Новый проект"));
    create_->setText(tutorialCopy_?tr("Создать копию"):tr("Создать проект"));
    templates_->setVisible(!tutorialCopy_);
    nameHint_->setVisible(!tutorialCopy_);
    starter_->setChecked(true);
    selectTemplate(source);
    const auto location=pathString(directory);
    const auto base=tutorialCopy_?QString::fromUtf8(projectTemplate(source).tutorialName):projectName(tr("Новый проект"));
    auto title=base;
    for (int suffix=2; occupied(QDir(location).filePath(projectName(title))); ++suffix)
        title=tutorialCopy_?QStringLiteral("%1 %2").arg(base).arg(suffix):QStringLiteral("%1-%2").arg(base).arg(suffix);
    folderFollowsName_=true;
    location_->setText(location);
    name_->setText(title);
    folder_->setText(projectName(title));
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
    location_->setToolTip(location);
    QString error;
    if ((tutorialCopy_?name_->text().trimmed():projectName(name_->text())).isEmpty()) error=tr("Введите название проекта.");
    else if (!Project::validFolderName(fs::path(folder.toStdU16String()))) error=tr("Введите имя папки без разделителей пути.");
    else if (location.isEmpty()) error=tr("Выберите папку сохранения.");
    else if (occupied(path)) error=tr("В этой папке уже есть файл или папка с таким именем.");
    destination_->setVisible(!location.isEmpty() && !folder.isEmpty());
    destination_->setText(QDir::toNativeSeparators(QDir(path).filePath("project.cnproj")));
    showError(error);
    create_->setEnabled(error.isEmpty());
}

void ProjectCreationPage::submit() {
    const auto normalized=tutorialCopy_?name_->text().trimmed():projectName(name_->text());
    if (name_->text()!=normalized) name_->setText(normalized);
    updateDestination();
    if (create_->isEnabled() && onCreate)
        onCreate(fs::path(location_->text().toStdU16String()),normalized.toStdString(),
                 fs::path(folder_->text().trimmed().toStdU16String()),selected_);
}

}
