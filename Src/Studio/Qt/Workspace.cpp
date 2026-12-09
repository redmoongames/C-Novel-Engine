#include "Studio/Qt/Workspace.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRubberBand>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>

namespace cn::studio::qt {
namespace {

constexpr int modifiedIconSize=8;

const QIcon& modifiedIcon() {
    static const auto icon=[]{
        QPixmap pixels(2*modifiedIconSize,2*modifiedIconSize);
        pixels.setDevicePixelRatio(2);
        pixels.fill(Qt::transparent);
        QPainter painter(&pixels);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawEllipse(QRectF(1,1,6,6));
        painter.end();
        return QIcon(pixels);
    }();
    return icon;
}

class TabBar final : public QTabBar {
public:
    using QTabBar::QTabBar;

    std::function<void(QMenu&)> populateEmptyMenu;
    std::function<void(const std::string&,bool)> requestClose;
    std::function<void(QMenu&,const std::string&,const QPoint&)> populateTabMenu;
    std::function<void(const QPoint&)> dragPreview;
    std::function<void(const std::string&,const QPoint&)> dragFinished;
    std::function<void()> dragCancelled;

protected:
    QSize tabSizeHint(int index) const override {
        auto size=QTabBar::tabSizeHint(index);
        if (!tabIcon(index).isNull()) {
            auto bold=font();
            bold.setBold(true);
            const auto title=tabText(index);
            size.rwidth()+=QFontMetrics(bold).horizontalAdvance(title)-fontMetrics().horizontalAdvance(title);
        }
        const auto previousHeight=std::max(size.height(),fontMetrics().height()+10);
        const auto compactHeight=std::max(qRound(previousHeight/1.5),fontMetrics().height()+2);
        size.setHeight(compactHeight+2);
        return size;
    }

    void mousePressEvent(QMouseEvent* event) override {
        cancelDrag();
        const auto index=tabAt(event->position().toPoint());
        if (event->button()==Qt::LeftButton && index>=0) {
            pressed_=tabData(index).toString().toStdString();
            start_=event->globalPosition().toPoint();
            setFocus(Qt::MouseFocusReason);
        }
        QTabBar::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const auto point=event->globalPosition().toPoint();
        if (pressed_.empty() || !(event->buttons() & Qt::LeftButton)) return;
        dragging_=dragging_ || (point-start_).manhattanLength()>=QApplication::startDragDistance();
        if (dragging_) dragPreview(point);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        const bool finished=dragging_ && event->button()==Qt::LeftButton;
        const auto tab=std::exchange(pressed_,{});
        dragging_=false;
        QTabBar::mouseReleaseEvent(event);
        if (finished) dragFinished(tab,event->globalPosition().toPoint());
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key()==Qt::Key_Escape && !pressed_.empty()) {
            cancelDrag();
            event->accept();
        } else QTabBar::keyPressEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override {
        cancelDrag();
        QTabBar::focusOutEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        const auto index=event->reason()==QContextMenuEvent::Keyboard?currentIndex():tabAt(event->pos());
        auto* menu=new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        if (index<0) {
            populateEmptyMenu(*menu);
        } else {
            const auto tab=tabData(index).toString().toStdString();
            populateTabMenu(*menu,tab,event->globalPos());
            menu->addAction(tr("Закрыть вкладку"),this,[this,tab]{ requestClose(tab,false); });
            menu->addAction(tr("Закрыть все вкладки в группе"),this,[this,tab]{ requestClose(tab,true); });
        }
        menu->popup(event->globalPos());
        event->accept();
    }

private:
    void cancelDrag() {
        pressed_.clear();
        if (std::exchange(dragging_,false)) dragCancelled();
    }

    QPoint start_;
    std::string pressed_;
    bool dragging_=false;
};

class RatioSplitter final : public QSplitter {
public:
    RatioSplitter(Qt::Orientation orientation,double proportion,QWidget* parent)
        :QSplitter(orientation,parent),ratio(proportion) {}

    double ratio;

protected:
    void resizeEvent(QResizeEvent* event) override {
        QSplitter::resizeEvent(event);
        const auto length=orientation()==Qt::Horizontal?width():height();
        const auto available=std::max(0,length-handleWidth());
        const auto first=qRound(available*ratio);
        setSizes({first,available-first});
    }
};

class TabGroup final : public QWidget {
public:
    TabGroup(int id, Workspace* workspace):QWidget(workspace),bar(new TabBar(this)),
        pages(new QStackedWidget(this)),indicator_(new QRubberBand(QRubberBand::Rectangle,this)) {
        setObjectName("workspaceGroup");
        setProperty("groupId",id);
        bar->setObjectName("workspaceTabs");
        bar->setDocumentMode(true);
        bar->setExpanding(false);
        bar->setElideMode(Qt::ElideRight);
        bar->setTabsClosable(true);
        bar->setIconSize(QSize(modifiedIconSize,modifiedIconSize));
        auto* box=new QVBoxLayout(this);
        box->setContentsMargins(0,0,0,0);
        box->setSpacing(0);
        box->addWidget(bar);
        box->addWidget(pages,1);
        indicator_->setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    struct Target {
        DropZone zone;
        QRect highlight;
        std::size_t index=0;
    };

    TabBar* bar;
    QStackedWidget* pages;

    void showTarget(const Target& target) {
        indicator_->setGeometry(target.highlight);
        indicator_->show();
        indicator_->raise();
    }
    void endTarget() { indicator_->hide(); }

    Target dropTarget(QPoint position) const {
        if (position.y()<bar->height() && bar->count()>0) {
            const auto barX=bar->mapFrom(this,position).x();
            for (int i=0;i<bar->count();++i) {
                const auto tab=bar->tabRect(i);
                if (tab.isValid() && barX<tab.center().x())
                    return {DropZone::Tabs,QRect(bar->x()+tab.left(),0,4,bar->height()),static_cast<std::size_t>(i)};
            }
            const auto last=bar->tabRect(bar->count()-1);
            return {DropZone::Tabs,QRect(bar->x()+last.right()-2,0,4,bar->height()),static_cast<std::size_t>(bar->count())};
        }
        const auto area=pages->geometry();
        if (bar->count()==0) return {DropZone::Center,rect().adjusted(3,3,-3,-3)};
        const auto x=double(position.x()-area.left())/std::max(1,area.width());
        const auto y=double(position.y()-area.top())/std::max(1,area.height());
        auto marked=area;
        if (y<.22 && y<std::min(x,1.-x)) {
            marked.setHeight(area.height()/2);
            return {DropZone::Top,marked};
        }
        if (y>.78 && 1.-y<std::min(x,1.-x)) {
            marked.setTop(area.center().y());
            return {DropZone::Bottom,marked};
        }
        if (x<.22) {
            marked.setWidth(area.width()/2);
            return {DropZone::Left,marked};
        }
        if (x>.78) {
            marked.setLeft(area.center().x());
            return {DropZone::Right,marked};
        }
        return {DropZone::Center,area.adjusted(area.width()/5,area.height()/5,-area.width()/5,-area.height()/5)};
    }

private:
    QRubberBand* indicator_;
};

class FloatingWorkspaceWindow final : public QWidget {
public:
    explicit FloatingWorkspaceWindow(QWidget* owner):QWidget(owner,Qt::Window) {
        setObjectName("workspaceFloatingWindow");
    }

    std::function<void()> geometryChanged;
    std::function<void()> requestClose;

protected:
    void moveEvent(QMoveEvent* event) override { QWidget::moveEvent(event); if (geometryChanged) geometryChanged(); }
    void resizeEvent(QResizeEvent* event) override { QWidget::resizeEvent(event); if (geometryChanged) geometryChanged(); }
    void closeEvent(QCloseEvent* event) override { event->ignore(); if (requestClose) requestClose(); }
};

QRect onScreen(QRect bounds,QScreen* screen=nullptr) {
    if (!screen) screen=QGuiApplication::screenAt(bounds.topLeft());
    if (!screen) screen=QGuiApplication::primaryScreen();
    if (!screen) return bounds;
    const auto area=screen->availableGeometry();
    bounds.setSize(bounds.size().expandedTo(QSize(360,250)).boundedTo(area.size()));
    bounds.moveLeft(std::clamp(bounds.left(),area.left(),area.right()-bounds.width()+1));
    bounds.moveTop(std::clamp(bounds.top(),area.top(),area.bottom()-bounds.height()+1));
    return bounds;
}

QRect windowRect(const std::array<int,4>& bounds) {
    return {bounds[0],bounds[1],bounds[2],bounds[3]};
}

TabGroup* groupAt(QWidget* surface,const QPoint& global) {
    if (!surface) return nullptr;
    auto* widget=surface->childAt(surface->mapFromGlobal(global));
    for (auto* at=widget?widget:surface;at;at=at->parentWidget()) {
        if (at->objectName()=="workspaceGroup") return static_cast<TabGroup*>(at);
        if (at==surface) break;
    }
    return nullptr;
}

}

Workspace::Workspace(QWidget* parent):QWidget(parent),container_(new QVBoxLayout(this)) {
    setObjectName("studioWorkspace");
    container_->setContentsMargins(0,0,0,0);
    connect(qApp,&QApplication::focusChanged,this,[this](QWidget*,QWidget* focus){
        if (rebuilding_ || !focus || !onActivate) return;
        if (std::ranges::none_of(floating_,[&](const auto& entry){ return entry.second.window==focus->window(); })) return;
        if (const auto id=focusedTab();!id.empty()) onActivate(id);
    });
}

Workspace::~Workspace() {
    QObject::disconnect(qApp,nullptr,this,nullptr);
    for (const auto& [id,view]:floating_) {
        auto* frame=static_cast<FloatingWorkspaceWindow*>(view.window);
        frame->geometryChanged={};
        frame->requestClose={};
    }
}

std::string Workspace::focusedTab() const {
    const auto* focus=QApplication::focusWidget();
    if (focus)
        for (const auto& [id,tab] : tabs_)
            if (tab.content==focus || tab.content->isAncestorOf(focus)) return id;
    for (auto* parent=focus;parent && parent!=this;parent=parent->parentWidget())
        if (const auto* bar=qobject_cast<const QTabBar*>(parent);bar && bar->objectName()=="workspaceTabs")
            return bar->tabData(bar->currentIndex()).toString().toStdString();
    for (const auto& [id,view]:floating_) if (view.window==QApplication::activeWindow()) {
        const auto* pane=&layout_.floating.at(id).root;
        while (!pane->children.empty()) pane=&pane->children.front();
        return pane->selected;
    }
    return {};
}

void Workspace::setWindowActions(QList<QAction*> actions) {
    windowActions_=std::move(actions);
}

void Workspace::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    for (const auto& [id,view]:floating_) view.window->show();
}

void Workspace::hideEvent(QHideEvent* event) {
    for (const auto& [id,view]:floating_) view.window->hide();
    QWidget::hideEvent(event);
}

void Workspace::registerTab(std::string id, QString title, QWidget* content, TabType type) {
    content->setParent(this);
    content->hide();
    tabs_.emplace(std::move(id),Tab{std::move(title),content,type});
}

void Workspace::populatePanelMenu(QMenu& menu, std::function<void(const std::string&)> openPanel) {
    std::vector<std::pair<QString,std::string>> panels;
    for (const auto& [id,tab] : tabs_)
        if (tab.type==TabType::Panel) panels.emplace_back(tab.title,id);
    std::ranges::sort(panels,[](const auto& left,const auto& right){
        return QString::localeAwareCompare(left.first,right.first)<0;
    });
    for (const auto& [title,id] : panels) {
        auto* action=menu.addAction(title,this,[openPanel,id]{ openPanel(id); });
        action->setData(QString::fromStdString(id));
    }
}

bool Workspace::isPanel(std::string_view id) const {
    const auto tab=tabs_.find(id);
    return tab!=tabs_.end() && tab->second.type==TabType::Panel;
}

void Workspace::forgetTab(const std::string& id) {
    const auto tab=tabs_.find(id);
    if (tab==tabs_.end()) return;
    tab->second.content->hide();
    tab->second.content->deleteLater();
    tabs_.erase(tab);
}

void Workspace::setTitle(const std::string& id,const QString& title,bool modified) {
    const auto tab=tabs_.find(id);
    if (tab==tabs_.end() || (tab->second.title==title && tab->second.modified==modified)) return;
    tab->second.title=title;
    tab->second.modified=modified;
    const auto windowId=layout_.windowWith(layout_.groupWith(id));
    const auto* surface=windowId?floating_.at(windowId).body:body_;
    if (!surface) return;
    for (auto* bar : surface->findChildren<QTabBar*>("workspaceTabs"))
        for (int index=0;index<bar->count();++index)
            if (bar->tabData(index).toString().toStdString()==id) {
                if (bar->tabText(index)!=title) bar->setTabText(index,title);
                if (bar->tabIcon(index).isNull()==modified)
                    bar->setTabIcon(index,modified?modifiedIcon():QIcon{});
            }
    if (windowId) updateWindowTitle(windowId);
}

void Workspace::restore(WorkspaceLayout layout) {
    layout_=std::move(layout);
    rebuild();
    if (onChange) onChange();
}

void Workspace::open(const std::string& id, int group) {
    if (!tabs_.contains(id)) return;
    if (layout_.groupWith(id)) { activate(id); return; }
    layout_.open(id,group);
    rebuild();
    activate(id);
    if (onChange) onChange();
}

void Workspace::activate(const std::string& id) {
    const auto group=layout_.groupWith(id);
    if (!body_ || !group) return;
    const auto detached=layout_.windowWith(group);
    auto* surface=detached?floating_.at(detached).body:body_;
    for (auto* bar : surface->findChildren<QTabBar*>("workspaceTabs"))
        for (int index=0;index<bar->count();++index)
            if (bar->tabData(index).toString().toStdString()==id) {
                if (bar->currentIndex()==index) {
                    if (onActivate) onActivate(id);
                } else bar->setCurrentIndex(index);
                if (detached && isVisible()) {
                    if (const auto view=floating_.find(detached);view!=floating_.end()) {
                        view->second.window->raise();
                        view->second.window->activateWindow();
                    }
                }
                return;
            }
}

void Workspace::move(const std::string& id, int target, DropZone zone, std::size_t index) {
    if (!layout_.groupWith(id) || !layout_.group(target)) return;
    layout_.move(id,target,zone,index);
    rebuild();
    activate(id);
    if (onChange) onChange();
}

void Workspace::close(const std::vector<std::string>& ids) {
    layout_.close(ids);
    rebuild();
    if (onChange) onChange();
}

void Workspace::dock(const std::string& id) {
    const auto target=layout_.editorGroup();
    move(id,target,DropZone::Tabs,layout_.group(target)->tabs.size());
}

void Workspace::detach(const std::string& id,const QPoint& global) {
    const auto group=layout_.groupWith(id);
    if (!group || !tabs_.contains(id)) return;
    const auto windowId=layout_.windowWith(group);
    auto size=tabs_.at(id).content->size().expandedTo(QSize(500,360)).boundedTo(QSize(1080,700));
    if (windowId) size=floating_.at(windowId).window->size();
    const auto bounds=onScreen(QRect(global-QPoint(35,12),size),QGuiApplication::screenAt(global));
    const auto detached=layout_.detach(id,{bounds.x(),bounds.y(),bounds.width(),bounds.height()});
    if (!detached) return;
    rebuild();
    activate(id);
    if (onChange) onChange();
}

QWidget* Workspace::build(WorkspacePane& pane) {
    if (!pane.children.empty()) {
        auto* splitter=new RatioSplitter(pane.sideBySide?Qt::Horizontal:Qt::Vertical,pane.ratio,this);
        splitter->setChildrenCollapsible(false);
        splitter->setOpaqueResize(false);
        for (auto& child : pane.children) splitter->addWidget(build(child));
        connect(splitter,&QSplitter::splitterMoved,this,[this,splitter,&pane]{
            const auto sizes=splitter->sizes();
            if (sizes[0]+sizes[1]<=0) return;
            splitter->ratio=pane.ratio=double(sizes[0])/double(sizes[0]+sizes[1]);
            if (onChange) onChange();
        });
        return splitter;
    }

    auto* group=new TabGroup(pane.group,this);
    for (const auto& id : pane.tabs) {
        const auto record=tabs_.find(id);
        if (record==tabs_.end()) continue;
        const auto& tab=record->second;
        const auto index=group->bar->addTab(tab.modified?modifiedIcon():QIcon{},tab.title);
        group->bar->setTabData(index,QString::fromStdString(id));
        group->pages->addWidget(record->second.content);
        if (id==pane.selected) {
            group->bar->setCurrentIndex(index);
            group->pages->setCurrentIndex(index);
        }
    }
    connect(group->bar,&QTabBar::currentChanged,this,[this,group](int current){
        if (current<0) return;
        const auto id=group->bar->tabData(current).toString().toStdString();
        group->pages->setCurrentIndex(current);
        layout_.activate(id);
        if (const auto window=layout_.windowWith(group->property("groupId").toInt())) updateWindowTitle(window);
        if (onActivate) onActivate(id);
        if (onChange) onChange();
    });
    connect(group->bar,&QTabBar::tabBarClicked,this,[this,group](int index){
        if (index>=0 && index==group->bar->currentIndex() && onActivate)
            onActivate(group->bar->tabData(index).toString().toStdString());
    });
    connect(group->bar,&QTabBar::tabCloseRequested,this,[this,group](int index){
        if (onClose) onClose({group->bar->tabData(index).toString().toStdString()});
    });
    group->bar->dragPreview=[this](const QPoint& global){ previewDrop(global); };
    group->bar->dragFinished=[this](const std::string& id,const QPoint& global){ dropTab(id,global); };
    group->bar->dragCancelled=[this]{ clearDropPreview(); };
    group->bar->populateTabMenu=[this](QMenu& menu,const std::string& tab,const QPoint& global){
        if (layout_.windowWith(layout_.groupWith(tab)))
            menu.addAction(tr("Вернуть в редактор"),this,[this,tab]{ dock(tab); });
        else menu.addAction(tr("Вынести в отдельное окно"),this,[this,tab,global]{ detach(tab,global); });
        menu.addSeparator();
    };
    group->bar->populateEmptyMenu=[this,id=pane.group](QMenu& menu){
        auto* panels=menu.addMenu(tr("Открыть окно"));
        populatePanelMenu(*panels,[this,id](const std::string& tab){
            const auto* target=layout_.group(id);
            if (!target) return;
            const auto source=layout_.groupWith(tab);
            if (source && source!=id) move(tab,id,DropZone::Tabs,target->tabs.size());
            else open(tab,id);
        });
    };
    group->bar->requestClose=[this,id=pane.group](const std::string& tab,bool all){
        if (onClose) {
            if (const auto* pane=layout_.group(id))
                onClose(all?pane->tabs:std::vector<std::string>{tab});
        }
    };
    return group;
}

void Workspace::clearDropPreview() {
    const auto clear=[](QWidget* body){
        if (!body) return;
        for (auto* candidate : body->findChildren<QWidget*>("workspaceGroup"))
            static_cast<TabGroup*>(candidate)->endTarget();
        if (body->objectName()=="workspaceGroup") static_cast<TabGroup*>(body)->endTarget();
    };
    clear(body_);
    for (const auto& [id,view]:floating_) clear(view.body);
}

QWidget* Workspace::dropSurface(const QPoint& global) const {
    const auto* top=QApplication::topLevelAt(global);
    const auto contains=[&](QWidget* pane){
        return pane && pane->isVisible() && pane->rect().contains(pane->mapFromGlobal(global));
    };
    for (const auto& [id,view]:floating_)
        if (view.window==top && contains(view.body)) return view.body;
    if ((!top || top==window()) && contains(body_)) return body_;
    return nullptr;
}

void Workspace::previewDrop(const QPoint& global) {
    clearDropPreview();
    if (auto* group=groupAt(dropSurface(global),global))
        group->showTarget(group->dropTarget(group->mapFromGlobal(global)));
}

void Workspace::dropTab(const std::string& id,const QPoint& global) {
    clearDropPreview();
    auto* surface=dropSurface(global);
    if (auto* group=groupAt(surface,global)) {
        const auto groupId=group->property("groupId").toInt();
        const auto drop=group->dropTarget(group->mapFromGlobal(global));
        QMetaObject::invokeMethod(this,[this,id,groupId,drop]{ move(id,groupId,drop.zone,drop.index); },Qt::QueuedConnection);
    } else if (!surface) {
        QMetaObject::invokeMethod(this,[this,id,global]{ detach(id,global); },Qt::QueuedConnection);
    }
}

void Workspace::updateWindowTitle(int id) {
    const auto& pane=layout_.floating.at(id).root;
    const auto tab=tabs_.find(pane.selected);
    floating_.at(id).window->setWindowTitle(tab==tabs_.end()?tr("C-Novel Studio"):tab->second.title);
}

void Workspace::rebuild() {
    const QScopedValueRollback rebuilding(rebuilding_,true);
    const QPointer<QWidget> focus=QApplication::focusWidget();
    const auto* focusWindow=focus?focus->window():nullptr;
    const auto block=[](QWidget* widget){
        if (!widget) return;
        widget->blockSignals(true);
        for (auto* splitter:widget->findChildren<QSplitter*>()) splitter->blockSignals(true);
        for (auto* bar:widget->findChildren<QTabBar*>("workspaceTabs")) bar->blockSignals(true);
    };
    block(body_);
    for (const auto& [id,view]:floating_) block(view.body);
    for (const auto& [id,tab]:tabs_) {
        if (tab.content->parentWidget()!=this) tab.content->setParent(this);
        tab.content->hide();
    }
    const auto discard=[](QWidget* widget,QVBoxLayout* layout){
        if (!widget) return;
        layout->removeWidget(widget);
        widget->hide();
        widget->setParent(nullptr);
        widget->deleteLater();
    };
    discard(body_,container_);
    body_=build(layout_.root);
    container_->addWidget(body_);
    body_->show();
    for (auto it=floating_.begin();it!=floating_.end();) {
        if (!layout_.floating.contains(it->first)) {
            it->second.window->hide();
            it->second.window->deleteLater();
            it=floating_.erase(it);
        } else ++it;
    }
    for (auto& [id,window]:layout_.floating) {
        if (!floating_.contains(id)) {
            auto* frame=new FloatingWorkspaceWindow(this);
            frame->addActions(windowActions_);
            auto* box=new QVBoxLayout(frame);
            box->setContentsMargins(0,0,0,0);
            floating_.emplace(id,FloatingView{frame,box});
            frame->geometryChanged=[this,id,frame]{
                const auto entry=layout_.floating.find(id);
                if (rebuilding_ || entry==layout_.floating.end() || floating_.at(id).window!=frame ||
                    !frame->isVisible() || frame->isMaximized()) return;
                const auto bounds=frame->geometry();
                entry->second.bounds={bounds.x(),bounds.y(),bounds.width(),bounds.height()};
                if (onChange) onChange();
            };
            frame->requestClose=[this,id,frame]{
                QMetaObject::invokeMethod(this,[this,id,frame]{
                    const auto entry=layout_.floating.find(id);
                    if (entry==layout_.floating.end() || floating_.at(id).window!=frame || !onClose) return;
                    std::vector<std::string> tabs;
                    const auto collect=[&](auto& self,const WorkspacePane& pane)->void {
                        tabs.insert(tabs.end(),pane.tabs.begin(),pane.tabs.end());
                        for (const auto& child:pane.children) self(self,child);
                    };
                    collect(collect,entry->second.root);
                    onClose(tabs);
                },Qt::QueuedConnection);
            };
        }
        auto& view=floating_.at(id);
        discard(view.body,view.layout);
        view.body=build(window.root);
        view.layout->addWidget(view.body);
        view.body->show();
        const auto bounds=onScreen(windowRect(window.bounds));
        if (!view.window->isMaximized() && view.window->geometry()!=bounds) view.window->setGeometry(bounds);
        updateWindowTitle(id);
        if (isVisible()) view.window->show();
    }
    // Reparenting tabs can clear focus even when their content stays visible.
    if (focus && focusWindow==QApplication::activeWindow() && focus->window()==focusWindow &&
        focus->isVisible() && focus->isEnabled())
        focus->setFocus(Qt::OtherFocusReason);
}

}
