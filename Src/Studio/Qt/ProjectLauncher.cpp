#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/StudioTranslator.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QDateTime>
#include <QDir>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace cn::studio::qt {
namespace {
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

constexpr int manifestRole=Qt::UserRole;
constexpr int folderRole=Qt::UserRole+1;
constexpr int editedRole=Qt::UserRole+2;

enum class Symbol { Search, NewProject, OpenProject, Folder, Book };

QPixmap glyph(Symbol symbol,const QColor& color,int size) {
    QPixmap pixmap(size*2,size*2);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(size/24.,size/24.);
    painter.setPen(QPen(color,1.7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    switch (symbol) {
    case Symbol::Search:
        painter.drawEllipse(QRectF(4,4,11,11));
        painter.drawLine(QPointF(13.5,13.5),QPointF(20,20));
        break;
    case Symbol::NewProject:
        painter.drawRoundedRect(QRectF(4,4,16,16),3,3);
        painter.drawLine(QPointF(8,12),QPointF(16,12));
        painter.drawLine(QPointF(12,8),QPointF(12,16));
        break;
    case Symbol::OpenProject:
        painter.drawPolyline(QPolygonF{{12,5},{5,5},{5,19},{19,19},{19,12}});
        painter.drawPolyline(QPolygonF{{13,5},{19,5},{19,11}});
        painter.drawLine(QPointF(19,5),QPointF(10,14));
        break;
    case Symbol::Folder:
        painter.drawPolygon(QPolygonF{{3,6},{9,6},{11,8},{21,8},{21,19},{3,19}});
        painter.drawLine(QPointF(3,11),QPointF(21,11));
        break;
    case Symbol::Book:
        painter.drawPolyline(QPolygonF{{12,6},{8,4},{3,4},{3,18},{8,18},{12,20},{16,18},{21,18},{21,4},{16,4},{12,6}});
        painter.drawLine(QPointF(12,6),QPointF(12,20));
        break;
    }
    return pixmap;
}

QPixmap launcherLogo() {
    const QPixmap source(":/studio/AppIcon.png");
    if (source.isNull()) return {};
    QPixmap result(84,84);
    result.setDevicePixelRatio(2);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath outline;
    const QRectF bounds(0,0,42,42);
    outline.addRoundedRect(bounds,8,8);
    painter.setClipPath(outline);
    painter.drawPixmap(bounds,source,QRectF(source.rect()));
    return result;
}

QString displayFolder(const QString& path) {
    const auto portable=QDir::fromNativeSeparators(path);
    const auto home=QDir::homePath()+"/";
    return portable.startsWith(home)?QStringLiteral("~/")+portable.mid(home.size()):portable;
}

QLabel* label(const QString& text,const char* name,QWidget* parent) {
    auto* result=new QLabel(text,parent);
    result->setObjectName(name);
    result->setTextFormat(Qt::PlainText);
    return result;
}

QPushButton* commandCard(const QString& title,const QString& detail,Symbol symbol,QWidget* parent,bool primary=false) {
    auto* button=new QPushButton(parent);
    button->setProperty("launcherCommand",true);
    button->setProperty("launcherPrimary",primary);
    button->setAccessibleName(title);
    button->setAccessibleDescription(detail);
    button->setCursor(Qt::PointingHandCursor);
    button->setMinimumHeight(74);
    button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);

    auto* row=new QHBoxLayout(button);
    row->setContentsMargins(14,12,14,12);
    row->setSpacing(13);
    auto* icon=label({},"launcherCommandIcon",button);
    icon->setPixmap(glyph(symbol,QColor(primary?"#D1E4FF":"#B9C9DF"),22));
    icon->setAlignment(Qt::AlignCenter);
    icon->setFixedSize(38,38);
    row->addWidget(icon,0,Qt::AlignVCenter);

    auto* captions=new QVBoxLayout;
    captions->setSpacing(3);
    auto* caption=label(title,"launcherCommandTitle",button);
    auto* description=label(detail,"launcherCommandDetail",button);
    description->setWordWrap(true);
    captions->addWidget(caption);
    captions->addWidget(description);
    row->addLayout(captions,1);
    auto* arrow=label(QStringLiteral("›"),"launcherCommandArrow",button);
    row->addWidget(arrow,0,Qt::AlignVCenter);
    for (auto* child : button->findChildren<QLabel*>())
        child->setAttribute(Qt::WA_TransparentForMouseEvents);
    return button;
}

class ProjectRows final : public QStyledItemDelegate {
public:
    explicit ProjectRows(QObject* parent):QStyledItemDelegate(parent),icon_(glyph(Symbol::Folder,QColor("#AFC3DE"),17)) {}

    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        const auto textHeight=option.fontMetrics.height();
        return {0,index.data(manifestRole).isValid()?std::max(54,2*textHeight+15):textHeight+16};
    }

    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        painter->save();
        painter->setClipRect(option.rect);
        painter->setRenderHint(QPainter::Antialiasing);
        const auto title=index.data(Qt::DisplayRole).toString();
        const auto row=option.rect.adjusted(6,2,-6,-2);
        auto font=option.font;
        font.setBold(true);
        painter->setFont(font);
        if (!index.data(manifestRole).isValid()) {
            painter->setPen(QColor("#A9A9AA"));
            painter->drawText(row.adjusted(9,0,-12,0),Qt::AlignLeft|Qt::AlignVCenter,title);
            painter->restore();
            return;
        }

        const bool selected=option.state.testFlag(QStyle::State_Selected);
        const bool hovered=option.state.testFlag(QStyle::State_MouseOver);
        if (selected || hovered) {
            painter->setPen(selected?QColor("#5576A4"):Qt::NoPen);
            painter->setBrush(QColor(selected?"#31475F":"#363738"));
            painter->drawRoundedRect(QRectF(row).adjusted(.5,.5,-.5,-.5),6,6);
        }
        painter->drawPixmap(row.left()+12,row.center().y()-8,icon_);
        auto content=row.adjusted(40,0,-12,0);
        const auto date=index.data(editedRole).toString();
        const auto dateWidth=QFontMetrics(option.font).horizontalAdvance(date);
        if (!date.isEmpty() && content.width()>300) {
            painter->setFont(option.font);
            painter->setPen(QColor(selected?"#C9D8EA":"#AAAAAC"));
            painter->drawText(content,Qt::AlignRight|Qt::AlignVCenter,date);
            content.adjust(0,0,-dateWidth-16,0);
        }
        const int lineHeight=option.fontMetrics.height();
        const int top=content.center().y()-lineHeight;
        painter->setFont(font);
        painter->setPen(QColor("#F0F0F1"));
        painter->drawText(QRect(content.left(),top,content.width(),lineHeight),Qt::AlignLeft|Qt::AlignVCenter,
                          QFontMetrics(font).elidedText(title,Qt::ElideRight,content.width()));
        painter->setFont(option.font);
        painter->setPen(QColor(selected?"#C9D8EA":"#AAAAAC"));
        const auto path=index.data(folderRole).toString();
        painter->drawText(QRect(content.left(),top+lineHeight+2,content.width(),lineHeight),Qt::AlignLeft|Qt::AlignVCenter,
                          option.fontMetrics.elidedText(path,Qt::ElideMiddle,content.width()));
        painter->restore();
    }

private:
    QPixmap icon_;
};

QString editedDate(const ProjectSummary& project) {
    if (!project.edited) return {};
    // File clocks use different epochs across standard libraries.
    const auto fileNow=fs::file_time_type::clock::now();
    const auto time=std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now()+(*project.edited-fileNow));
    const auto date=QDateTime::fromMSecsSinceEpoch(time.time_since_epoch().count()).date();
    const auto today=QDate::currentDate();
    if (date==today) return QObject::tr("Сегодня");
    if (date==today.addDays(-1)) return QObject::tr("Вчера");
    return QLocale().toString(date,QLocale::ShortFormat);
}

}

ProjectLauncher::ProjectLauncher(QWidget* parent,bool firstLaunch):QWidget(parent) {
    setObjectName("projectLauncher");
    setStyleSheet(QStringLiteral(R"QSS(
        QScrollArea#launcherScroll { border: none; }
        QWidget#projectLauncher, QWidget#launcherPage { background: #282828; }
        QLabel#launcherTitle { color: #F1F1F1; font-weight: 700; font-size: 30px; }
        QLabel#launcherVersion { color: #ADADAE; }
        QFrame#launcherRule { background: #444444; }
        QLabel#launcherSection { color: #EFEFEF; font-size: 17px; font-weight: 650; }
        QLineEdit#projectSearch {
            background: #222222; color: #F1F1F1; border: 1px solid #494949;
            border-radius: 6px; min-height: 28px; padding: 3px 8px;
            selection-background-color: #3E5F96;
        }
        QLineEdit#projectSearch:focus { border-color: #7898C3; }
        QStackedWidget#launcherListPanel { background: #2C2C2C; border-radius: 7px; }
        QTreeWidget#projectList { background: #2C2C2C; border: 1px solid #474747; border-radius: 7px; outline: 0; }
        QTreeWidget#projectList:focus { border-color: #7494BF; }
        QWidget#launcherEmpty { background: #2C2C2C; border: 1px solid #474747; border-radius: 7px; }
        QLabel#launcherEmptyTitle { color: #EEEEEE; font-weight: 650; }
        QLabel#launcherEmptyDetail, QLabel#launcherCommandDetail { color: #B5B5B8; }
        QPushButton#openSelectedProject {
            background: #3A3A3A; color: #F0F0F0; border: 1px solid #545454;
            border-radius: 6px; padding: 7px 12px;
        }
        QPushButton#openSelectedProject:hover { background: #464646; }
        QPushButton#openSelectedProject:focus { border-color: #7898C3; }
        QPushButton#openSelectedProject:disabled { background: #303030; color: #878789; border-color: #444444; }
        QPushButton[launcherCommand="true"] { background: #333333; border: 1px solid #4B4B4B; border-radius: 7px; }
        QPushButton[launcherCommand="true"]:hover { background: #3C3C3C; border-color: #626262; }
        QPushButton[launcherCommand="true"]:pressed { background: #2E2E2E; }
        QPushButton[launcherPrimary="true"] { background: #303B4C; border-color: #547398; }
        QPushButton[launcherPrimary="true"]:hover { background: #354A66; border-color: #6D90BE; }
        QPushButton[launcherPrimary="true"]:pressed { background: #2A374A; }
        QPushButton[launcherCommand="true"]:focus { border-color: #87A9D7; }
        QLabel#launcherCommandIcon { background: #25282D; border-radius: 6px; }
        QLabel#launcherCommandTitle { color: #F1F1F2; font-weight: 650; }
        QLabel#launcherCommandArrow { color: #B0B4BA; font-size: 19px; }
        QFrame#launcherWelcome { background: #2D3036; border: 1px solid #494E58; border-radius: 12px; }
        QLabel#launcherWelcomeTitle { color: #F3F4F7; font-weight: 700; font-size: 28px; }
        QLabel#launcherWelcomeDetail { color: #C4C9D1; font-size: 15px; }
        QLabel#launcherLanguageLabel { color: #EFF0F3; font-weight: 650; font-size: 14px; }
        QPushButton[launcherLanguage="true"] {
            background: #353940; color: #F3F4F7; border: 1px solid #555B66; border-radius: 7px;
            padding: 10px 14px; text-align: left; font-size: 14px;
        }
        QPushButton[launcherLanguage="true"]:hover { background: #3D424D; }
        QPushButton[launcherLanguage="true"]:checked { background: #31455E; border-color: #80A5D7; }
        QPushButton[launcherLanguage="true"]:focus { border-color: #C0D8FA; }
        QPushButton#launcherContinue {
            background: #42638D; color: #FFFFFF; border: 1px solid #6F91BE; border-radius: 7px;
            padding: 9px 20px; font-weight: 650;
        }
        QPushButton#launcherContinue:hover { background: #4C719F; }
        QPushButton#launcherContinue:focus { border-color: #C0D8FA; }
        QScrollBar:vertical { width: 10px; background: #282828; margin: 0; }
        QScrollBar::handle:vertical { background: #575757; min-height: 24px; border-radius: 4px; }
        QScrollBar::handle:vertical:hover { background: #777777; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
    )QSS"));

    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(0,0,0,0);
    auto* scroll=new QScrollArea(this);
    scroll->setObjectName("launcherScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);
    auto* page=new QWidget;
    page->setObjectName("launcherPage");
    scroll->setWidget(page);
    auto* centered=new QHBoxLayout(page);
    centered->setContentsMargins(28,38,28,30);
    auto* content=new QWidget(page);
    content->setMaximumWidth(1050);
    centered->addStretch(1);
    centered->addWidget(content,100,Qt::AlignTop);
    centered->addStretch(1);
    auto* layout=new QVBoxLayout(content);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(19);

    auto* masthead=new QHBoxLayout;
    masthead->setSpacing(13);
    auto* logo=label({},"launcherLogo",content);
    logo->setFixedSize(42,42);
    logo->setPixmap(launcherLogo());
    masthead->addWidget(logo);
    masthead->addWidget(label(tr("C-Novel-Studio"),"launcherTitle",content));
    masthead->addStretch();
    const auto version=QApplication::applicationVersion();
    auto* versionLabel=label(version.isEmpty()?QString{}:tr("Версия %1").arg(version),"launcherVersion",content);
    masthead->addWidget(versionLabel);
    layout->addLayout(masthead);
    auto* rule=new QFrame(content);
    rule->setObjectName("launcherRule");
    rule->setFixedHeight(1);
    layout->addWidget(rule);

    if (firstLaunch) {
        addWelcome(layout,content,versionLabel);
        return;
    }

    columns_=new QBoxLayout(QBoxLayout::LeftToRight);
    columns_->setSpacing(24);
    layout->addLayout(columns_);
    auto* library=new QWidget(content);
    auto* commands=new QWidget(content);
    columns_->addWidget(library,3);
    columns_->addWidget(commands,2);

    auto* list=new QVBoxLayout(library);
    list->setContentsMargins(0,0,0,0);
    list->setSpacing(10);
    list->addWidget(label(tr("Проекты"),"launcherSection",library));

    search_=new QLineEdit(library);
    search_->setObjectName("projectSearch");
    search_->setAccessibleName(tr("Поиск проектов"));
    search_->setPlaceholderText(tr("Поиск по названию или папке"));
    search_->setClearButtonEnabled(true);
    search_->addAction(QIcon(glyph(Symbol::Search,QColor("#A9AAAD"),16)),QLineEdit::LeadingPosition);
    list->addWidget(search_);

    projectPanel_=new QStackedWidget(library);
    projectPanel_->setObjectName("launcherListPanel");
    projectPanel_->setMinimumHeight(225);
    list->addWidget(projectPanel_,1);

    projects_=new QTreeWidget(projectPanel_);
    projects_->setObjectName("projectList");
    projects_->setAccessibleName(tr("Проекты"));
    projects_->setHeaderHidden(true);
    projects_->header()->setSectionResizeMode(QHeaderView::Stretch);
    projects_->setRootIsDecorated(false);
    projects_->setIndentation(0);
    projects_->setItemsExpandable(false);
    projects_->setMouseTracking(true);
    projects_->setUniformRowHeights(false);
    projects_->setItemDelegate(new ProjectRows(projects_));
    projects_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    projectPanel_->addWidget(projects_);

    auto* empty=new QFrame(projectPanel_);
    empty->setObjectName("launcherEmpty");
    auto* emptyLayout=new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(16,16,16,16);
    emptyLayout->setSpacing(6);
    emptyLayout->addStretch();
    emptyTitle_=label(tr("Поиск проектов…"),"launcherEmptyTitle",empty);
    emptyDetail_=label({},"launcherEmptyDetail",empty);
    for (auto* message : {emptyTitle_,emptyDetail_}) {
        message->setAlignment(Qt::AlignCenter);
        message->setWordWrap(true);
        emptyLayout->addWidget(message);
    }
    emptyLayout->addStretch();
    projectPanel_->addWidget(empty);
    projectPanel_->setCurrentWidget(empty);

    open_=new QPushButton(tr("Открыть выбранный"),library);
    open_->setObjectName("openSelectedProject");
    open_->setEnabled(false);
    list->addWidget(open_,0,Qt::AlignLeft);

    auto* actions=new QVBoxLayout(commands);
    actions->setContentsMargins(0,0,0,0);
    actions->setSpacing(10);
    actions->addWidget(label(tr("Начать работу"),"launcherSection",commands));
    auto* create=commandCard(tr("Создать проект"),tr("Начать игру с шаблона Studio"),Symbol::NewProject,commands,true);
    auto* browse=commandCard(tr("Открыть проект"),tr("Выбрать файл проекта .cnproj"),Symbol::OpenProject,commands);
    auto* reveal=commandCard(tr("Папка проектов"),tr("Показать локальные проекты в файловом менеджере"),Symbol::Folder,commands);
    create->setObjectName("launcherCreateProject");
    browse->setObjectName("launcherBrowseProject");
    reveal->setObjectName("launcherRevealProjects");
    actions->addWidget(create);
    actions->addWidget(browse);
    actions->addWidget(reveal);
    actions->addSpacing(8);
    actions->addWidget(label(tr("Учебные проекты"),"launcherSection",commands));
    auto* visualNovel=commandCard(QStringLiteral("Visual Novel Test"),tr("Короткая визуальная новелла с выбором"),Symbol::Book,commands);
    visualNovel->setObjectName("launcherVisualNovelTutorial");
    actions->addWidget(visualNovel);
    actions->addStretch();

    const auto openSelection=[this]{
        const auto path=selection();
        if (!path.empty() && onOpen) onOpen(path);
    };
    connect(open_,&QPushButton::clicked,this,openSelection);
    connect(projects_,&QTreeWidget::itemActivated,this,[openSelection]{ openSelection(); });
    connect(projects_,&QTreeWidget::currentItemChanged,this,[this]{ open_->setEnabled(!selection().empty()); });
    connect(search_,&QLineEdit::textChanged,this,[this]{ populate(selection()); });
    connect(search_,&QLineEdit::returnPressed,this,openSelection);
    connect(create,&QPushButton::clicked,this,[this]{ if (onCreate) onCreate(); });
    connect(browse,&QPushButton::clicked,this,[this]{ if (onBrowse) onBrowse(); });
    connect(reveal,&QPushButton::clicked,this,[this]{ if (onRevealDirectory) onRevealDirectory(); });
    connect(visualNovel,&QPushButton::clicked,this,[this]{ if (onOpenVisualNovelTutorial) onOpenVisualNovelTutorial(); });

    setTabOrder(search_,projects_);
    setTabOrder(projects_,open_);
    setTabOrder(open_,create);
    setTabOrder(create,browse);
    setTabOrder(browse,reveal);
    setTabOrder(reveal,visualNovel);
    setFocusProxy(search_);
}

void ProjectLauncher::addWelcome(QVBoxLayout* layout,QWidget* content,QLabel* version) {
    auto* card=new QFrame(content);
    card->setObjectName("launcherWelcome");
    card->setMaximumWidth(640);
    card->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    layout->addSpacing(26);
    auto* row=new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(card,8);
    row->addStretch(1);
    layout->addLayout(row);

    auto* body=new QVBoxLayout(card);
    body->setContentsMargins(34,30,34,32);
    body->setSpacing(10);
    auto* heading=label({},"launcherWelcomeTitle",card);
    auto* detail=label({},"launcherWelcomeDetail",card);
    auto* caption=label({},"launcherLanguageLabel",card);
    heading->setWordWrap(true);
    detail->setWordWrap(true);
    body->addWidget(heading);
    body->addWidget(detail);
    body->addSpacing(15);
    body->addWidget(caption);

    auto* choices=new QGridLayout;
    choices->setSpacing(10);
    choices->setColumnStretch(0,1);
    choices->setColumnStretch(1,1);
    body->addLayout(choices);
    auto* group=new QButtonGroup(card);
    QPushButton* first=nullptr;
    QPushButton* last=nullptr;
    int index=0;
    for (const auto& language : studioLanguages) {
        const auto code=QString::fromLatin1(language.code);
        const QIcon flag(QString(":/studio/Flags/%1.png").arg(language.flag));
        auto* option=new QPushButton(flag,QString::fromUtf8(language.name),card);
        option->setObjectName("launcherLanguage_"+code);
        option->setProperty("launcherLanguage",true);
        option->setCheckable(true);
        option->setCursor(Qt::PointingHandCursor);
        option->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        option->setIconSize(QSize(32,24));
        group->addButton(option,index);
        choices->addWidget(option,index/2,index%2);
        if (last) setTabOrder(last,option);
        else first=option;
        last=option;
        ++index;
    }
    first->setChecked(true);

    auto* next=new QPushButton(card);
    next->setObjectName("launcherContinue");
    next->setCursor(Qt::PointingHandCursor);
    body->addSpacing(12);
    body->addWidget(next,0,Qt::AlignRight);

    const auto retranslate=[this,heading,detail,caption,next,version] {
        heading->setText(tr("Добро пожаловать в C-Novel-Studio!"));
        detail->setText(tr("Спасибо, что скачали движок."));
        caption->setText(tr("Выберите язык интерфейса"));
        next->setText(tr("Продолжить"));
        const auto number=QApplication::applicationVersion();
        if (!number.isEmpty()) version->setText(tr("Версия %1").arg(number));
    };
    retranslate();
    connect(group,&QButtonGroup::idToggled,this,[this,retranslate](int selected,bool checked){
        if (!checked) return;
        if (onLanguageSelected) onLanguageSelected(studioLanguages[selected].code);
        retranslate();
    });
    connect(next,&QPushButton::clicked,this,[this,next]{
        if (!onFirstLaunchFinished) return;
        next->setEnabled(false);
        onFirstLaunchFinished();
    });
    setTabOrder(last,next);
    setFocusProxy(first);
    first->setFocus();
}

void ProjectLauncher::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (columns_) columns_->setDirection(width()<770?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
}

fs::path ProjectLauncher::selection() const {
    const auto* row=projects_->currentItem();
    return row?fs::path(row->data(0,manifestRole).toString().toStdU16String()):fs::path{};
}

void ProjectLauncher::focusSearch() {
    search_->setFocus();
    search_->selectAll();
}

void ProjectLauncher::setCatalog(ProjectCatalog catalog) {
    const auto selected=selection();
    catalog_=std::move(catalog);
    catalogReady_=true;
    populate(selected);
}

void ProjectLauncher::populate(const fs::path& selected) {
    projects_->clear();
    const auto query=search_->text().trimmed();
    QTreeWidgetItem *first=nullptr,*chosen=nullptr;
    const auto add=[&](const QString& name,const std::vector<ProjectSummary>& entries) {
        QTreeWidgetItem* section=nullptr;
        for (const auto& entry : entries) {
            const auto title=QString::fromStdString(entry.name);
            const auto path=pathString(entry.manifest.parent_path());
            const auto folder=displayFolder(path);
            if (!title.contains(query,Qt::CaseInsensitive) && !path.contains(query,Qt::CaseInsensitive) &&
                !folder.contains(query,Qt::CaseInsensitive)) continue;
            if (!section) {
                section=new QTreeWidgetItem(projects_,{name});
                section->setFlags(Qt::ItemIsEnabled);
            }
            auto* row=new QTreeWidgetItem(section,{title});
            row->setData(0,manifestRole,pathString(entry.manifest));
            row->setData(0,folderRole,folder);
            row->setData(0,editedRole,editedDate(entry));
            row->setToolTip(0,path);
            if (!first) first=row;
            if (entry.manifest==selected) chosen=row;
        }
        if (section) section->setExpanded(true);
    };
    add(tr("Недавние проекты"),catalog_.recent);
    add(tr("В папке проектов"),catalog_.local);
    projects_->setCurrentItem(chosen?chosen:first);
    open_->setEnabled(first!=nullptr);
    projectPanel_->setCurrentIndex(first?0:1);
    if (!first) {
        emptyTitle_->setText(!catalogReady_?tr("Поиск проектов…"):
                             query.isEmpty()?tr("Пока нет проектов"):tr("Ничего не найдено"));
        emptyDetail_->setText(!catalogReady_?QString{}:query.isEmpty()?tr("Создайте новый проект или откройте существующий."):
                                                                   tr("Уточните название или путь к проекту."));
    }
}

}
