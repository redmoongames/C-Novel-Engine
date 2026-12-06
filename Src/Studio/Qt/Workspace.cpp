#include "Studio/Qt/Workspace.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRubberBand>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>

namespace cn::studio::qt {
namespace {

class TabBar final : public QTabBar {
public:
    using QTabBar::QTabBar;

    std::function<void(QMenu&)> populateEmptyMenu;
    std::function<void(const std::string&,bool)> requestClose;
    std::function<void(const QPoint&)> dragPreview;
    std::function<void(const std::string&,const QPoint&)> dragFinished;
    std::function<void()> dragCancelled;

protected:
    QSize tabSizeHint(int index) const override {
        auto size=QTabBar::tabSizeHint(index);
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

}

Workspace::Workspace(QWidget* parent):QWidget(parent),container_(new QVBoxLayout(this)) {
    setObjectName("studioWorkspace");
    container_->setContentsMargins(0,0,0,0);
}

std::string Workspace::focusedTab() const {
    const auto* focus=QApplication::focusWidget();
    if (!focus || !isAncestorOf(focus)) return {};
    for (const auto& [id,tab] : tabs_)
        if (tab.content==focus || tab.content->isAncestorOf(focus)) return id;
    for (auto* parent=focus;parent && parent!=this;parent=parent->parentWidget())
        if (const auto* bar=qobject_cast<const QTabBar*>(parent))
            return bar->tabData(bar->currentIndex()).toString().toStdString();
    return {};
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

void Workspace::setTitle(const std::string& id, const QString& title) {
    if (auto tab=tabs_.find(id);tab!=tabs_.end()) tab->second.title=title;
    if (!body_) return;
    for (auto* bar : body_->findChildren<QTabBar*>())
        for (int index=0;index<bar->count();++index)
            if (bar->tabData(index).toString().toStdString()==id && bar->tabText(index)!=title)
                bar->setTabText(index,title);
}

void Workspace::restore(WorkspaceLayout layout) {
    layout_=std::move(layout);
    rebuild();
}

void Workspace::open(const std::string& id, int group) {
    if (!tabs_.contains(id)) return;
    if (layout_.groupWith(id)) { activate(id); return; }
    layout_.open(id,group);
    rebuild();
    if (onActivate) onActivate(id);
    if (onChange) onChange();
}

void Workspace::activate(const std::string& id) {
    if (!body_ || !layout_.groupWith(id)) return;
    for (auto* bar : body_->findChildren<QTabBar*>())
        for (int index=0;index<bar->count();++index)
            if (bar->tabData(index).toString().toStdString()==id) {
                if (bar->currentIndex()==index) {
                    if (onActivate) onActivate(id);
                } else bar->setCurrentIndex(index);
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
        const auto index=group->bar->addTab(record->second.title);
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
    if (!body_) return;
    for (auto* candidate : body_->findChildren<QWidget*>("workspaceGroup"))
        static_cast<TabGroup*>(candidate)->endTarget();
    if (body_->objectName()=="workspaceGroup") static_cast<TabGroup*>(body_)->endTarget();
}

void Workspace::previewDrop(const QPoint& global) {
    clearDropPreview();
    if (!rect().contains(mapFromGlobal(global))) return;
    auto* widget=childAt(mapFromGlobal(global));
    while (widget && widget!=this) {
        if (widget->objectName()=="workspaceGroup") {
            auto* group=static_cast<TabGroup*>(widget);
            group->showTarget(group->dropTarget(group->mapFromGlobal(global)));
            return;
        }
        widget=widget->parentWidget();
    }
}

void Workspace::dropTab(const std::string& id,const QPoint& global) {
    clearDropPreview();
    if (!rect().contains(mapFromGlobal(global))) return;
    auto* widget=childAt(mapFromGlobal(global));
    while (widget && widget!=this) {
        if (widget->objectName()=="workspaceGroup") {
            auto* group=static_cast<TabGroup*>(widget);
            const auto groupId=group->property("groupId").toInt();
            const auto drop=group->dropTarget(group->mapFromGlobal(global));
            QMetaObject::invokeMethod(this,[this,id,groupId,drop]{ move(id,groupId,drop.zone,drop.index); },Qt::QueuedConnection);
            return;
        }
        widget=widget->parentWidget();
    }
}

void Workspace::rebuild() {
    if (body_) {
        for (auto* splitter : body_->findChildren<QSplitter*>()) splitter->blockSignals(true);
        body_->blockSignals(true);
        for (auto* bar : body_->findChildren<QTabBar*>()) bar->blockSignals(true);
        for (const auto& [id,tab] : tabs_) {
            tab.content->setParent(this);
            tab.content->hide();
        }
        container_->removeWidget(body_);
        body_->hide();
        body_->setParent(nullptr);
        body_->deleteLater();
    }
    body_=build(layout_.root);
    container_->addWidget(body_);
    body_->show();
}

}
