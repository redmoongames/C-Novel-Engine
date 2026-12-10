#include "Studio/Qt/ProjectLauncher.hpp"
#include "Studio/Qt/ProjectCreationPage.hpp"
#include "Studio/Qt/StudioTranslator.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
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
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace cn::studio::qt {
namespace {
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

constexpr int manifestRole=Qt::UserRole;
constexpr int folderRole=Qt::UserRole+1;

enum class Symbol { Search, NewProject, OpenProject, Folder, Book, Spark, Settings, Battle, Boxes };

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
    case Symbol::Spark:
        painter.drawPolygon(QPolygonF{{13,3},{5,13},{11,13},{10,21},{19,10},{13,10}});
        break;
    case Symbol::Settings:
        painter.drawEllipse(QRectF(6,6,12,12));
        painter.drawEllipse(QRectF(10,10,4,4));
        for (int angle=0;angle<360;angle+=45) {
            painter.save();
            painter.translate(12,12);
            painter.rotate(angle);
            painter.drawLine(QPointF(0,-6),QPointF(0,-9));
            painter.restore();
        }
        break;
    case Symbol::Battle:
        painter.drawPolyline(QPolygonF{{5,4},{9,5},{19,15},{16,18},{6,8},{5,4}});
        painter.drawLine(QPointF(13,17),QPointF(18,12));
        painter.drawLine(QPointF(17.5,16.5),QPointF(21,20));
        break;
    case Symbol::Boxes:
        painter.drawRect(QRectF(8,3,8,7));
        painter.drawRect(QRectF(3,13,8,7));
        painter.drawRect(QRectF(13,13,8,7));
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

QPushButton* actionButton(const QString& text,Symbol symbol,const char* name,QWidget* parent,bool primary=false) {
    auto* button=new QPushButton(QIcon(glyph(symbol,QColor(primary?"#FFFFFF":"#C5C9CB"),17)),text,parent);
    button->setObjectName(name);
    button->setAccessibleName(text);
    button->setProperty("launcherPrimary",primary);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QVBoxLayout* pageBody(QScrollArea* scroll) {
    auto* content=new QWidget;
    content->setObjectName("launcherPage");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    auto* body=new QVBoxLayout(content);
    body->setContentsMargins(26,22,26,22);
    body->setSpacing(14);
    return body;
}

QPushButton* tutorialCard(const ProjectTemplateInfo& tutorial,Symbol symbol,const QColor& color,QWidget* parent) {
    auto* button=new QPushButton(parent);
    button->setProperty("launcherCard",true);
    button->setAccessibleName(QString::fromLatin1(tutorial.tutorialName));
    button->setAccessibleDescription(tutorial.displayDescription());
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    auto* body=new QVBoxLayout(button);
    body->setContentsMargins(14,13,14,14);
    body->setSpacing(6);
    auto* icon=label({},"launcherCardIcon",button);
    icon->setPixmap(glyph(symbol,color,23));
    icon->setAlignment(Qt::AlignCenter);
    icon->setFixedSize(38,36);
    body->addWidget(icon);
    auto* title=label(button->accessibleName(),"launcherCardTitle",button);
    auto* description=label(button->accessibleDescription(),"launcherDetail",button);
    for (auto* text : {title,description}) {
        text->setWordWrap(true);
        body->addWidget(text);
    }
    body->addStretch();
    for (auto* child : button->findChildren<QLabel*>())
        child->setAttribute(Qt::WA_TransparentForMouseEvents);
    return button;
}

class RedmoonBanner final : public QWidget {
public:
    explicit RedmoonBanner(QWidget* parent,bool languagePicker=false):QWidget(parent),languagePicker_(languagePicker) {
        setObjectName("launcherRedmoonIllustration");
        setAccessibleName(languagePicker_?tr("Рэдмун-тян"):tr("Рэдмун-тян машет рукой"));
        setMinimumSize(languagePicker_?QSize(256,264):QSize(125,170));
        setMaximumWidth(260);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        if (languagePicker_) setLanguageSkin(QString::fromLatin1(studioLanguages.front().code));
        else sprite_.load(":/studio/launcher/thigh-up-a01-wave.png");
    }

    void setLanguageSkin(const QString& language) {
        const auto defaultLanguage=QString::fromLatin1(studioLanguages.front().code);
        auto code=language;
        const auto load=[](const QString& id){
            return QPixmap(QStringLiteral(":/studio/Onboarding/Redmoon/%1.png").arg(id));
        };
        auto skin=load(code);
        if (skin.isNull() && code!=defaultLanguage) {
            code=defaultLanguage;
            skin=load(code);
        }
        if (skin.isNull()) return;
        sprite_=std::move(skin);
        setProperty("skinLanguage",code);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const auto center=QPointF(width()*.53,height()*.60);
        QRadialGradient glow(center,width()*.54);
        glow.setColorAt(0,QColor("#603243"));
        glow.setColorAt(1,QColor(71,38,53,0));
        painter.fillRect(rect(),glow);

        const QPoint stars[]={QPoint(width()/6,height()/4),QPoint(width()*5/6,height()/3),
                              QPoint(width()*3/4,height()*3/4),QPoint(width()/5,height()*2/3)};
        for (const auto& star : stars) {
            painter.fillRect(QRect(star-QPoint(1,4),QSize(3,9)),QColor("#B27D8E"));
            painter.fillRect(QRect(star-QPoint(4,1),QSize(9,3)),QColor("#B27D8E"));
        }
        if (sprite_.isNull()) return;
        if (languagePicker_) {
            painter.drawPixmap((width()-sprite_.width())/2,height()-sprite_.height()-8,sprite_);
            return;
        }
        const auto size=sprite_.size().scaled(width()-20,height()+11,Qt::KeepAspectRatio);
        const auto top=height()-size.height()+19;
        painter.drawPixmap(QRect(QPoint((width()-size.width())/2,top),size),sprite_);
    }

private:
    bool languagePicker_;
    QPixmap sprite_;
};

class ProjectRows final : public QStyledItemDelegate {
public:
    explicit ProjectRows(QObject* parent):QStyledItemDelegate(parent),icon_(glyph(Symbol::Folder,QColor("#B1B6BE"),17)) {}

    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        const auto textHeight=option.fontMetrics.height();
        return {0,index.parent().isValid()?std::max(49,2*textHeight+12):textHeight+16};
    }

    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        painter->save();
        painter->setClipRect(option.rect);
        const bool selected=option.state.testFlag(QStyle::State_Selected);
        const bool hovered=option.state.testFlag(QStyle::State_MouseOver);
        if (!index.parent().isValid()) painter->fillRect(option.rect,QColor("#222427"));
        else if (selected) painter->fillRect(option.rect,QColor("#293B4E"));
        else if (hovered) painter->fillRect(option.rect,QColor("#25282C"));
        painter->setPen(QColor("#303236"));
        painter->drawLine(option.rect.bottomLeft(),option.rect.bottomRight());

        const auto text=index.data(Qt::DisplayRole).toString();
        if (index.column()!=0 || !index.parent().isValid()) {
            auto content=option.rect.adjusted(index.column()==0?16:12,0,-12,0);
            painter->setPen(QColor("#B6B9BE"));
            painter->drawText(content,Qt::AlignLeft|Qt::AlignVCenter,
                              option.fontMetrics.elidedText(text,Qt::ElideRight,content.width()));
        } else {
            painter->drawPixmap(option.rect.left()+16,option.rect.center().y()-8,icon_);
            const auto content=option.rect.adjusted(43,0,-12,0);
            const int height=option.fontMetrics.height();
            const int top=content.center().y()-height;
            auto font=option.font;
            font.setBold(true);
            painter->setFont(font);
            painter->setPen(QColor("#F0F0F1"));
            painter->drawText(QRect(content.left(),top,content.width(),height),Qt::AlignLeft|Qt::AlignVCenter,
                              QFontMetrics(font).elidedText(text,Qt::ElideRight,content.width()));
            painter->setFont(option.font);
            painter->setPen(QColor("#AEB2B7"));
            painter->drawText(QRect(content.left(),top+height+2,content.width(),height),Qt::AlignLeft|Qt::AlignVCenter,
                              option.fontMetrics.elidedText(index.data(folderRole).toString(),Qt::ElideMiddle,content.width()));
        }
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
        QWidget#projectLauncher, QWidget#launcherPage, QWidget#launcherProjects,
        QScrollArea, QStackedWidget#launcherPages, QFrame#launcherEmpty { background: #1D1E20; }
        QScrollArea { border: none; }
        QFrame#launcherSidebar { background: #232426; border-right: 1px solid #343539; }
        QFrame#launcherProjectHeader { background: #1A1B1D; border-bottom: 1px solid #343539; }
        QFrame#launcherProjectFooter { background: #202123; border-top: 1px solid #343539; }
        QLabel#launcherBrand { color: #F0F1F2; font-weight: 700; font-size: 15px; }
        QLabel#launcherTitle { color: #F1F2F3; font-weight: 700; font-size: 27px; }
        QLabel#launcherVersion { color: #A7AAAE; padding: 8px 8px 0; }
        QLabel#launcherSection { color: #EAEBED; font-size: 16px; font-weight: 650; }
        QLabel#launcherEmptyTitle { color: #EAEBED; font-size: 17px; font-weight: 650; }
        QLabel#launcherDetail { color: #AFB2B7; }
        QPushButton {
            background: #282A2D; color: #EAEBEE; border: 1px solid #43464B;
            border-radius: 6px; padding: 6px 10px; min-height: 20px;
        }
        QPushButton:hover { background: #32353A; border-color: #5D6168; }
        QPushButton:focus { border-color: #8CBDF3; }
        QPushButton:disabled { background: #262729; border-color: #36383B; color: #8D9198; }
        QPushButton[launcherNav="true"] { text-align: left; background: transparent; border-color: transparent; padding-left: 9px; }
        QPushButton[launcherNav="true"]:hover { background: #2A2C30; }
        QPushButton[launcherNav="true"]:checked { background: #34373D; border-left: 2px solid #7AAEE5; padding-left: 8px; }
        QPushButton[launcherNav="true"]:focus { border-color: #8CBDF3; }
        QPushButton[launcherPrimary="true"] { background: #245F9A; border-color: #4F88BD; color: white; font-weight: 650; }
        QPushButton[launcherPrimary="true"]:hover { background: #2A70B2; }
        QPushButton[launcherPrimary="true"]:focus { border-color: #BEDDFF; }
        QPushButton[launcherQuiet="true"] { background: transparent; border-color: transparent; color: #ABCBEF; }
        QPushButton[launcherQuiet="true"]:hover { background: #292D32; }
        QPushButton[launcherQuiet="true"]:focus { border-color: #8CBDF3; }
        QPushButton[launcherCard="true"] {
            background: #242629; border-color: #3D4045; min-height: 113px; max-height: 113px;
        }
        QPushButton[launcherCard="true"]:hover { background: #2B2E32; border-color: #657587; }
        QPushButton[launcherCard="true"]:focus { border-color: #8CBDF3; }
        QLabel#launcherCardIcon { background: #303238; border-radius: 6px; }
        QLabel#launcherCardTitle { color: #F0F1F2; font-weight: 650; }
        QFrame#launcherRedmoonBanner { background: #2D232C; border: 1px solid #4E3A48; border-radius: 9px; }
        QLabel#launcherIntroTitle { color: #FFF2F7; font-weight: 700; font-size: 25px; }
        QLabel#launcherIntroDetail { color: #E1CDD5; font-size: 14px; }
        QLineEdit#projectSearch {
            background: #252628; color: #F1F1F1; border: 1px solid #404247;
            border-radius: 6px; min-height: 26px; padding: 3px 8px; selection-background-color: #3E5F96;
        }
        QLineEdit#projectSearch:focus { border-color: #8CBDF3; }
        QTreeWidget#projectList { background: #1D1E20; border: 1px solid transparent; outline: 0; }
        QTreeWidget#projectList:focus { border-color: #6583A3; }
        QHeaderView::section {
            background: #282A2D; color: #D7D9DC; padding: 8px 12px;
            border: none; border-bottom: 1px solid #37393D; font-weight: 650;
        }
        QFrame#launcherWelcome { background: #28252C; border: 1px solid #49404B; border-radius: 12px; }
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

    if (!firstLaunch) {
        buildNavigation();
        return;
    }

    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(0,0,0,0);
    auto* scroll=new QScrollArea(this);
    outer->addWidget(scroll);
    auto* layout=pageBody(scroll);
    auto* content=scroll->widget();
    auto* masthead=new QHBoxLayout;
    masthead->setSpacing(13);
    auto* logo=label({},"launcherLogo",content);
    logo->setPixmap(launcherLogo());
    masthead->addWidget(logo);
    masthead->addWidget(label(tr("C-Novel-Studio"),"launcherTitle",content));
    masthead->addStretch();
    const auto version=QApplication::applicationVersion();
    auto* versionLabel=label(version.isEmpty()?QString{}:tr("Версия %1").arg(version),"launcherVersion",content);
    masthead->addWidget(versionLabel);
    layout->addLayout(masthead);
    addWelcome(layout,content,versionLabel);
    layout->addStretch();
}

void ProjectLauncher::buildNavigation() {
    auto* shell=new QHBoxLayout(this);
    shell->setContentsMargins(0,0,0,0);
    shell->setSpacing(0);
    auto* rail=new QFrame(this);
    rail->setObjectName("launcherSidebar");
    rail->setFixedWidth(190);
    auto* nav=new QVBoxLayout(rail);
    nav->setContentsMargins(12,18,12,13);
    nav->setSpacing(5);

    auto* brand=new QHBoxLayout;
    brand->setSpacing(8);
    auto* logo=label({},"launcherLogo",rail);
    logo->setFixedSize(30,30);
    logo->setPixmap(launcherLogo().scaled(60,60,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    brand->addWidget(logo);
    brand->addWidget(label(tr("C-Novel Studio"),"launcherBrand",rail));
    brand->addStretch();
    nav->addLayout(brand);
    nav->addSpacing(20);

    pages_=new QStackedWidget(this);
    pages_->setObjectName("launcherPages");
    library_=buildProjects();
    quickStart_=buildLearning(true);
    learning_=buildLearning(false);
    settings_=buildSettings();
    creation_=new ProjectCreationPage(pages_);
    for (auto* page : {library_,quickStart_,learning_,settings_,static_cast<QWidget*>(creation_)})
        pages_->addWidget(page);

    const auto navButton=[this,nav,rail](const QString& name,Symbol symbol,const char* id,QWidget* page) {
        auto* button=actionButton(name,symbol,id,rail);
        button->setCheckable(true);
        button->setProperty("launcherNav",true);
        nav->addWidget(button);
        connect(button,&QPushButton::clicked,this,[this,page]{ selectPage(page); });
        return button;
    };
    quickNav_=navButton(tr("Quick Start"),Symbol::Spark,"launcherQuickStartNav",quickStart_);
    projectsNav_=navButton(tr("Проекты"),Symbol::Folder,"launcherProjectsNav",library_);
    learningNav_=navButton(tr("Обучение"),Symbol::Book,"launcherLearningNav",learning_);
    nav->addStretch();
    settingsNav_=navButton(tr("Настройки"),Symbol::Settings,"launcherSettingsNav",settings_);
    const auto version=QApplication::applicationVersion();
    if (!version.isEmpty()) nav->addWidget(label(tr("Версия %1").arg(version),"launcherVersion",rail));

    shell->addWidget(rail);
    shell->addWidget(pages_,1);
    showProjects();
    populate();
}

QWidget* ProjectLauncher::buildProjects() {
    auto* page=new QWidget(pages_);
    page->setObjectName("launcherProjects");
    auto* content=new QVBoxLayout(page);
    content->setContentsMargins(0,0,0,0);
    content->setSpacing(0);

    auto* header=new QFrame(page);
    header->setObjectName("launcherProjectHeader");
    auto* masthead=new QHBoxLayout(header);
    masthead->setContentsMargins(24,22,24,20);
    masthead->setSpacing(10);
    masthead->addWidget(label(tr("Проекты"),"launcherTitle",header));
    masthead->addStretch();

    search_=new QLineEdit(header);
    search_->setObjectName("projectSearch");
    search_->setAccessibleName(tr("Поиск проектов"));
    search_->setPlaceholderText(tr("Поиск по названию или папке"));
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(250);
    search_->addAction(QIcon(glyph(Symbol::Search,QColor("#A9AAAD"),16)),QLineEdit::LeadingPosition);
    masthead->addWidget(search_,1);

    projectActions_=new QWidget(header);
    auto* toolbar=new QHBoxLayout(projectActions_);
    toolbar->setContentsMargins(0,0,0,0);
    toolbar->setSpacing(8);
    auto* browse=actionButton(tr("Открыть проект"),Symbol::OpenProject,"launcherBrowseProject",projectActions_);
    auto* create=actionButton(tr("Создать проект"),Symbol::NewProject,"launcherCreateProject",projectActions_,true);
    toolbar->addWidget(browse);
    toolbar->addWidget(create);
    masthead->addWidget(projectActions_);
    content->addWidget(header);

    projectPanel_=new QStackedWidget(page);
    projectPanel_->setObjectName("launcherListPanel");
    content->addWidget(projectPanel_,1);
    projects_=new QTreeWidget(projectPanel_);
    projects_->setObjectName("projectList");
    projects_->setAccessibleName(tr("Проекты"));
    projects_->setColumnCount(2);
    projects_->setHeaderLabels({tr("Проект"),tr("Изменён")});
    auto* columns=projects_->header();
    columns->setStretchLastSection(false);
    columns->setSectionResizeMode(0,QHeaderView::Stretch);
    columns->setSectionResizeMode(1,QHeaderView::Fixed);
    columns->resizeSection(1,136);
    projects_->setRootIsDecorated(false);
    projects_->setIndentation(0);
    projects_->setItemsExpandable(false);
    projects_->setMouseTracking(true);
    projects_->setItemDelegate(new ProjectRows(projects_));
    projects_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    projectPanel_->addWidget(projects_);

    auto* empty=new QFrame(projectPanel_);
    empty->setObjectName("launcherEmpty");
    auto* emptyLayout=new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(18,18,18,18);
    emptyLayout->setSpacing(9);
    emptyLayout->addStretch(2);
    emptyIcon_=label({},"launcherEmptyIcon",empty);
    emptyIcon_->setPixmap(glyph(Symbol::Folder,QColor("#A9B2BE"),38));
    emptyLayout->addWidget(emptyIcon_,0,Qt::AlignHCenter);
    emptyTitle_=label(tr("Поиск проектов…"),"launcherEmptyTitle",empty);
    emptyDetail_=label({},"launcherDetail",empty);
    for (auto* message : {emptyTitle_,emptyDetail_}) {
        message->setAlignment(Qt::AlignCenter);
        message->setWordWrap(true);
        emptyLayout->addWidget(message);
    }
    emptyActions_=new QWidget(empty);
    auto* emptyRow=new QHBoxLayout(emptyActions_);
    emptyRow->setContentsMargins(0,6,0,0);
    auto* emptyCreate=actionButton(tr("Создать проект"),Symbol::NewProject,"launcherEmptyCreateProject",emptyActions_,true);
    auto* emptyBrowse=actionButton(tr("Открыть проект"),Symbol::OpenProject,"launcherEmptyBrowseProject",emptyActions_);
    emptyRow->addWidget(emptyCreate);
    emptyRow->addWidget(emptyBrowse);
    emptyLayout->addWidget(emptyActions_,0,Qt::AlignHCenter);
    emptyLayout->addStretch(3);
    projectPanel_->addWidget(empty);

    auto* footer=new QFrame(page);
    footer->setObjectName("launcherProjectFooter");
    auto* footerLayout=new QHBoxLayout(footer);
    footerLayout->setContentsMargins(15,9,15,9);
    auto* reveal=actionButton(tr("Папка проектов"),Symbol::Folder,"launcherRevealProjects",footer);
    footerLayout->addWidget(reveal);
    footerLayout->addStretch();
    open_=actionButton(tr("Открыть выбранный"),Symbol::OpenProject,"openSelectedProject",footer);
    footerLayout->addWidget(open_);
    content->addWidget(footer);

    const auto openSelection=[this]{
        const auto path=selection();
        if (!path.empty() && onOpen) onOpen(path);
    };
    connect(open_,&QPushButton::clicked,this,openSelection);
    connect(projects_,&QTreeWidget::itemActivated,this,[openSelection]{ openSelection(); });
    connect(projects_,&QTreeWidget::currentItemChanged,this,[this]{ open_->setEnabled(!selection().empty()); });
    connect(search_,&QLineEdit::textChanged,this,[this]{ populate(selection()); });
    connect(search_,&QLineEdit::returnPressed,this,openSelection);
    for (auto* button : {create,emptyCreate})
        connect(button,&QPushButton::clicked,this,[this]{ if (onCreate) onCreate(); });
    for (auto* button : {browse,emptyBrowse})
        connect(button,&QPushButton::clicked,this,[this]{ if (onBrowse) onBrowse(); });
    connect(reveal,&QPushButton::clicked,this,[this]{ if (onRevealDirectory) onRevealDirectory(); });

    setTabOrder(search_,browse);
    setTabOrder(browse,create);
    setTabOrder(create,projects_);
    setTabOrder(projects_,open_);
    return page;
}

QWidget* ProjectLauncher::buildLearning(bool quickStart) {
    auto* scroll=new QScrollArea(pages_);
    scroll->setObjectName(quickStart?"launcherQuickStart":"launcherLearning");
    auto* body=pageBody(scroll);
    auto* page=scroll->widget();
    body->addWidget(label(quickStart?tr("Quick Start"):tr("Обучение"),"launcherTitle",page));
    if (quickStart) {
        auto* banner=new QFrame(page);
        banner->setObjectName("launcherRedmoonBanner");
        auto* welcome=new QHBoxLayout(banner);
        welcome->setContentsMargins(23,0,4,0);
        auto* greeting=new QVBoxLayout;
        greeting->setSpacing(8);
        greeting->addStretch();
        auto* title=label(tr("Привет! Я Рэдмун-тян"),"launcherIntroTitle",banner);
        title->setWordWrap(true);
        greeting->addWidget(title);
        auto* text=label(tr("Добро пожаловать в C-Novel Studio! Выбери учебный проект и посмотри, как устроены диалоги, бои и интерактивные объекты."),
                         "launcherIntroDetail",banner);
        text->setWordWrap(true);
        greeting->addWidget(text);
        greeting->addStretch();
        welcome->addLayout(greeting,3);
        welcome->addWidget(new RedmoonBanner(banner),2);
        body->addWidget(banner);
    }

    body->addWidget(label(tr("Учебные проекты"),"launcherSection",page));
    auto* cards=new QHBoxLayout;
    cards->setSpacing(10);
    const Symbol illustrations[]={Symbol::Book,Symbol::Folder,Symbol::Battle,Symbol::Boxes};
    const QColor colors[]={QColor("#CFB3CA"),QColor("#AFCDAE"),QColor("#A9CDD1"),QColor("#D1BE9D")};
    static_assert(std::size(illustrations)+1==projectTemplates.size() && std::size(colors)+1==projectTemplates.size());
    for (std::size_t i=1;i<projectTemplates.size();++i) {
        const auto& tutorial=projectTemplates[i];
        auto* card=tutorialCard(tutorial,illustrations[i-1],colors[i-1],page);
        card->setObjectName(quickStart?tutorial.tutorialButton:QString(tutorial.tutorialButton)+"Learn");
        cards->addWidget(card,1);
        connect(card,&QPushButton::clicked,this,[this,id=tutorial.id]{ if (onOpenTutorial) onOpenTutorial(id); });
    }
    body->addLayout(cards);
    auto* links=new QHBoxLayout;
    auto* documentation=actionButton(tr("Документация Studio"),Symbol::Book,"launcherDocumentation",page);
    documentation->setProperty("launcherQuiet",true);
    links->addWidget(documentation);
    connect(documentation,&QPushButton::clicked,this,[]{
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/redmoongames/C-Novel-Engine/blob/main/Documentation/Studio-Guide.md")));
    });
    links->addStretch();
    if (quickStart) {
        auto* dismiss=new QPushButton(tr("Не показывать больше"),page);
        dismiss->setObjectName("launcherDismissQuickStart");
        dismiss->setProperty("launcherQuiet",true);
        dismiss->setCursor(Qt::PointingHandCursor);
        links->addWidget(dismiss);
        connect(dismiss,&QPushButton::clicked,this,[this]{
            if (onDismissQuickStart) onDismissQuickStart();
            setQuickStart(false,true);
            projectsNav_->setFocus();
        });
    } else {
        auto* start=actionButton(tr("Quick Start"),Symbol::Spark,"launcherLearningQuickStart",page);
        links->addWidget(start);
        connect(start,&QPushButton::clicked,this,[this]{ selectPage(quickStart_); });
    }
    body->addLayout(links);
    body->addStretch();
    return scroll;
}

QWidget* ProjectLauncher::buildSettings() {
    auto* scroll=new QScrollArea(pages_);
    auto* body=pageBody(scroll);
    auto* page=scroll->widget();
    body->addWidget(label(tr("Настройки"),"launcherTitle",page));
    auto* languageTitle=label(tr("Язык интерфейса"),"launcherSection",page);
    language_=new QComboBox(page);
    language_->setObjectName("launcherInterfaceLanguage");
    language_->setAccessibleName(languageTitle->text());
    for (const auto& language : studioLanguages)
        language_->addItem(QString::fromUtf8(language.name),QString::fromLatin1(language.code));
    languageTitle->setBuddy(language_);
    body->addWidget(languageTitle);
    body->addWidget(language_,0,Qt::AlignLeft);
    connect(language_,&QComboBox::activated,this,[this](int index){
        if (onLanguageSelected) onLanguageSelected(language_->itemData(index).toString());
    });
    body->addWidget(label(tr("Папка проектов"),"launcherSection",page));
    projectsDirectory_=label({},"launcherDetail",page);
    projectsDirectory_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    projectsDirectory_->setWordWrap(true);
    body->addWidget(projectsDirectory_);
    auto* folder=actionButton(tr("Папка проектов"),Symbol::Folder,"launcherSettingsFolder",page);
    body->addWidget(folder,0,Qt::AlignLeft);
    connect(folder,&QPushButton::clicked,this,[this]{ if (onRevealDirectory) onRevealDirectory(); });
    auto* settings=actionButton(tr("Настройки редактора"),Symbol::Settings,"launcherEditSettings",page);
    body->addWidget(settings,0,Qt::AlignLeft);
    connect(settings,&QPushButton::clicked,this,[this]{ if (onSettings) onSettings(); });
    body->addStretch();
    return scroll;
}

void ProjectLauncher::selectPage(QWidget* page) {
    pages_->setCurrentWidget(page);
    quickNav_->setChecked(page==quickStart_ && !quickNav_->isHidden());
    projectsNav_->setChecked(page==library_ || page==creation_);
    learningNav_->setChecked(page==learning_ || (page==quickStart_ && quickNav_->isHidden()));
    settingsNav_->setChecked(page==settings_);
}

void ProjectLauncher::setQuickStart(bool show,bool dismissed) {
    quickNav_->setHidden(dismissed);
    selectPage(show && !dismissed?quickStart_:library_);
}

void ProjectLauncher::setProjectsDirectory(const fs::path& directory) {
    projectsDirectory_->setText(displayFolder(pathString(directory)));
}

void ProjectLauncher::setLanguage(const QString& language) {
    language_->setCurrentIndex(language_->findData(language));
}

void ProjectLauncher::showProjects() {
    selectPage(library_);
}

void ProjectLauncher::showCreation() {
    if (!isCreating()) returnPage_=pages_->currentWidget();
    selectPage(creation_);
}

void ProjectLauncher::leaveCreation() {
    selectPage(returnPage_?returnPage_:library_);
}

bool ProjectLauncher::isCreating() const {
    return pages_->currentWidget()==creation_;
}

void ProjectLauncher::addWelcome(QVBoxLayout* layout,QWidget* content,QLabel* version) {
    auto* card=new QFrame(content);
    card->setObjectName("launcherWelcome");
    card->setMaximumWidth(810);
    card->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
    layout->addSpacing(26);
    auto* row=new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(card,8);
    row->addStretch(1);
    layout->addLayout(row);

    auto* welcome=new QHBoxLayout(card);
    welcome->setContentsMargins(26,22,18,22);
    welcome->setSpacing(12);
    auto* body=new QVBoxLayout;
    body->setSpacing(10);
    welcome->addLayout(body,5);
    auto* illustration=new RedmoonBanner(card,true);
    welcome->addWidget(illustration,2);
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

    const auto retranslate=[this,heading,detail,caption,next,version,illustration] {
        heading->setText(tr("Добро пожаловать в C-Novel-Studio!"));
        detail->setText(tr("Спасибо, что скачали движок."));
        caption->setText(tr("Выберите язык интерфейса"));
        next->setText(tr("Продолжить"));
        illustration->setAccessibleName(tr("Рэдмун-тян"));
        const auto number=QApplication::applicationVersion();
        if (!number.isEmpty()) version->setText(tr("Версия %1").arg(number));
    };
    retranslate();
    connect(group,&QButtonGroup::idToggled,this,[this,retranslate,illustration](int selected,bool checked){
        if (!checked) return;
        const auto code=QString::fromLatin1(studioLanguages[selected].code);
        if (onLanguageSelected) onLanguageSelected(code);
        illustration->setLanguageSkin(code);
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

fs::path ProjectLauncher::selection() const {
    const auto* row=projects_->currentItem();
    return row?fs::path(row->data(0,manifestRole).toString().toStdU16String()):fs::path{};
}

void ProjectLauncher::focusSearch() {
    if (pages_->currentWidget()!=library_) return;
    if (search_->isVisible()) {
        search_->setFocus();
        search_->selectAll();
    } else projectsNav_->setFocus();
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
                section->setFirstColumnSpanned(true);
            }
            auto* row=new QTreeWidgetItem(section,{title,editedDate(entry)});
            row->setData(0,manifestRole,pathString(entry.manifest));
            row->setData(0,folderRole,folder);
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
    const bool hasProjects=!catalog_.recent.empty() || !catalog_.local.empty();
    const bool empty=catalogReady_ && !hasProjects;
    search_->setVisible(hasProjects);
    projectActions_->setVisible(!empty);
    emptyActions_->setVisible(empty);
    emptyIcon_->setVisible(catalogReady_);
    open_->setVisible(hasProjects);
    if (!first) {
        emptyTitle_->setText(!catalogReady_?tr("Поиск проектов…"):
                             empty?tr("Пока нет проектов"):tr("Ничего не найдено"));
        emptyDetail_->setText(!catalogReady_?QString{}:
                             empty?tr("Создайте первый проект или выберите существующий файл .cnproj."):
                                   tr("Уточните название или путь к проекту."));
    }
}

}
