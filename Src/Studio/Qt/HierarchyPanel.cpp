#include "Studio/Qt/HierarchyPanel.hpp"
#include "Studio/Qt/InspectorControls.hpp"
#include "Studio/Qt/StudioComponentFiles.hpp"
#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/TreeNameEditor.hpp"
#include "Studio/HierarchyEditing.hpp"

#include <QDropEvent>
#include <QApplication>
#include <QDrag>
#include <QFileInfo>
#include <QHeaderView>

#include <QKeySequence>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QMimeData>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {

constexpr int idRole=Qt::UserRole;
constexpr int editableRole=Qt::UserRole+1;
constexpr int tileMapRole=Qt::UserRole+2;
constexpr int uiLayoutRole=Qt::UserRole+3;
constexpr int elementPathRole=Qt::UserRole+4;
constexpr int folderRole=Qt::UserRole+5;
constexpr int visibilityRole=Qt::UserRole+6;
// The name stays at logical column 0 for the tree and its inline editor.
constexpr int visibilityColumn=1;
enum class Visibility { Shown=1, Hidden, HiddenByParent };

Visibility visibility(const QModelIndex& row) {
    return Visibility(row.siblingAtColumn(visibilityColumn).data(visibilityRole).toInt());
}

class HierarchyTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(QTreeWidgetItem*,QTreeWidgetItem*,bool,bool)> moveElement;
    std::function<void(const fs::path&)> importFile;
    std::function<void(QTreeWidgetItem*,bool)> changeVisibility;
    QString scenePath;
protected:
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override {
        auto* data=QTreeWidget::mimeData(items);
        if (data && items.size()==1 && !scenePath.isEmpty()) {
            const auto* item=items.front();
            const auto id=item->data(0,idRole).toString();
            if (!id.isEmpty() && id!="scene" && !item->data(0,folderRole).toBool() &&
                !item->data(0,elementPathRole).isValid())
                setSceneObjectDrag(*data,scenePath,id);
        }
        return data;
    }

    void drawRow(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& row) const override {
        QTreeWidget::drawRow(painter,option,row);
        const auto state=visibility(row);
        if (state!=Visibility::Hidden && state!=Visibility::HiddenByParent &&
            !(state==Visibility::Shown && hovered_==row.siblingAtColumn(0))) return;
        const auto x=columnViewportPosition(visibilityColumn)+columnWidth(visibilityColumn)/2.;
        const auto y=option.rect.y()+option.rect.height()/2.;
        const bool selected=option.state.testFlag(QStyle::State_Selected);
        const auto ink=state==Visibility::HiddenByParent?palette().color(QPalette::Disabled,QPalette::Text):
            palette().color(selected?QPalette::HighlightedText:QPalette::Text);
        painter->save();
        painter->translate(x,y);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(ink,1.2,Qt::SolidLine,Qt::RoundCap));
        painter->setBrush(Qt::NoBrush);
        QPainterPath eye;
        eye.moveTo(-7,0);
        eye.quadTo(0,-8,7,0);
        eye.quadTo(0,8,-7,0);
        painter->drawPath(eye);
        painter->drawEllipse(QPointF(0,0),1.8,1.8);
        if (state!=Visibility::Shown) painter->drawLine(QPointF(-6,5.5),QPointF(6,-5.5));
        painter->restore();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        setHovered(indexAt(event->position().toPoint()).siblingAtColumn(0));
        if (sceneReference_.isValid()) {
            if ((event->position()-sceneReferenceStart_).manhattanLength()<QApplication::startDragDistance()) return;
            auto* item=itemFromIndex(sceneReference_);
            sceneReference_=QModelIndex{};
            if (item) {
                auto* drag=new QDrag(this);
                drag->setMimeData(mimeData({item}));
                drag->exec(Qt::CopyAction);
            }
            return;
        }
        if (!pressed_.isValid()) QTreeWidget::mouseMoveEvent(event);
    }

    bool viewportEvent(QEvent* event) override {
        if (event->type()==QEvent::Leave) setHovered({});
        return QTreeWidget::viewportEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        const auto index=indexAt(event->position().toPoint());
        if (event->button()==Qt::LeftButton && index.column()==visibilityColumn) {
            pressed_=index;
            event->accept();
            return;
        }
        const auto id=index.data(idRole).toString();
        if (event->button()==Qt::LeftButton && event->modifiers()==Qt::NoModifier && index.column()==0 &&
            currentIndex().siblingAtColumn(0).data(idRole).toString()=="scene" && !scenePath.isEmpty() &&
            !id.isEmpty() && id!="scene" && !index.data(folderRole).toBool() && !index.data(elementPathRole).isValid() &&
            visualRect(index).contains(event->position().toPoint())) {
            sceneReference_=index;
            sceneReferenceStart_=event->position();
            return;
        }
        QTreeWidget::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button()==Qt::LeftButton && indexAt(event->position().toPoint()).column()==visibilityColumn)
            event->accept();
        else QTreeWidget::mouseDoubleClickEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        const auto index=indexAt(event->position().toPoint());
        if (event->button()==Qt::LeftButton && sceneReference_.isValid()) {
            const auto click=index==sceneReference_;
            auto* item=itemFromIndex(sceneReference_);
            sceneReference_=QModelIndex{};
            if (click && item) setCurrentItem(item,0,QItemSelectionModel::ClearAndSelect);
            return;
        }
        if (event->button()!=Qt::LeftButton || (!pressed_.isValid() && index.column()!=visibilityColumn)) {
            QTreeWidget::mouseReleaseEvent(event);
            return;
        }
        const bool toggle=index==pressed_ && index.isValid();
        pressed_=QModelIndex{};
        event->accept();
        const auto state=visibility(index);
        if (toggle && changeVisibility && (state==Visibility::Shown || state==Visibility::Hidden)) {
            changeVisibility(itemFromIndex(index),state==Visibility::Shown);
            setHovered(indexAt(event->position().toPoint()).siblingAtColumn(0));
        }
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (importFile && !incoming(event->mimeData()).empty()) event->acceptProposedAction();
        else QTreeWidget::dragEnterEvent(event);
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        if (importFile && !incoming(event->mimeData()).empty()) event->acceptProposedAction();
        else QTreeWidget::dragMoveEvent(event);
    }
    void dropEvent(QDropEvent* event) override {
        if (const auto file=incoming(event->mimeData());importFile && !file.empty()) {
            importFile(file);
            event->acceptProposedAction();
            return;
        }
        auto* from=currentItem();
        auto* to=itemAt(event->position().toPoint());
        if (!from || !to || from==to || from->data(0,idRole).toString()=="scene" || !moveElement) { event->ignore(); return; }
        const auto where=dropIndicatorPosition();
        moveElement(from,to,where==OnItem,where==BelowItem);
        event->acceptProposedAction();
    }

private:
    void setHovered(const QModelIndex& row) {
        if (hovered_==row) return;
        hovered_=row;
        viewport()->update();
    }

    static fs::path incoming(const QMimeData* mime) {
        const auto files=mime->urls();
        if (files.size()!=1 || !files.front().isLocalFile()) return {};
        const fs::path file(files.front().toLocalFile().toStdU16String());
        return isSceneComponentFile(file)?file:fs::path{};
    }
    QPersistentModelIndex hovered_,pressed_,sceneReference_;
    QPointF sceneReferenceStart_;
};
constexpr int rpg=1,ui=2;

QString string(const std::string& value) { return QString::fromStdString(value); }

std::string objectId(const QTreeWidgetItem* item) {
    return item?item->data(0,idRole).toString().toStdString():"scene";
}

int objectScope(const Json& node) {
    const auto type=sceneObjectType(node);
    if (type=="Group") return 0;
    return type=="Interface" || type=="VisualNovel"?ui:rpg;
}

int subtreeScope(const Json& node) {
    auto scope=objectScope(node);
    if (node.contains("children"))
        for (const auto& child : node.at("children")) scope|=subtreeScope(child);
    return scope?scope:rpg;
}

}

HierarchyPanel::HierarchyPanel(HierarchyKind kind,QWidget* parent)
    :QWidget(parent),kind_(kind),search_(new QLineEdit(this)),tree_(new HierarchyTree(this)),toolbar_(new QHBoxLayout) {
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(2,2,2,2);
    search_->setObjectName("hierarchySearch");
    search_->setPlaceholderText(tr("Поиск по объектам"));
    search_->setClearButtonEnabled(true);
    toolbar_->setSpacing(4);
    toolbar_->addWidget(search_,1);
    layout->addLayout(toolbar_);
    tree_->setObjectName(kind_==HierarchyKind::RPG?"sceneHierarchy":"uiHierarchy");
    tree_->setHeaderHidden(true);
    {
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({tr("Объект"),tr("Видимость в редакторе")});
        tree_->header()->moveSection(visibilityColumn,0);
        tree_->header()->setSectionResizeMode(0,QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(visibilityColumn,QHeaderView::Fixed);
        tree_->setColumnWidth(visibilityColumn,23);
        tree_->header()->setStretchLastSection(false);
        tree_->setTreePosition(0);
        tree_->setMouseTracking(true);
        tree_->viewport()->setMouseTracking(true);
        tree_->setDragDropMode(QAbstractItemView::DragDrop);
        static_cast<HierarchyTree*>(tree_)->changeVisibility=[this](QTreeWidgetItem* item,bool hidden){
            if (onVisibilityChanged) onVisibilityChanged(objectId(item),hidden);
        };
        static_cast<HierarchyTree*>(tree_)->importFile=[this](const fs::path& file){ if (onImportFile) onImportFile(file); };
        static_cast<HierarchyTree*>(tree_)->moveElement=[this](QTreeWidgetItem* from,QTreeWidgetItem* to,bool inside,bool after){
            if (from->data(0,elementPathRole).isValid()) {
                const auto id=canvasId(from);
                if (id.empty() || id!=canvasId(to)) return;
                canvases_.at(id)->moveElement(from->data(0,elementPathRole).toString(),
                                              to->data(0,elementPathRole).toString(),inside,after);
            } else if (onMove && !to->data(0,elementPathRole).isValid()) {
                auto selected=selectedIds(false);
                if (selected.empty() || from->data(0,folderRole).toBool()) selected={objectId(from)};
                onMove(selected,objectId(to),inside?HierarchyDrop::Inside:after?HierarchyDrop::After:HierarchyDrop::Before);
            }
        };
    }
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layout->addWidget(tree_);
    connect(search_,&QLineEdit::textChanged,this,[this]{ filter(); });

    connect(tree_,&QTreeWidget::itemSelectionChanged,this,[this]{
        if (!document_) return;
        if (const auto [id,path]=selectedElement(); !id.empty()) {
            if (onElementSelected) onElementSelected(id,path);
        } else if (onSelection) onSelection(selectedIds(false));
    });
    nameEditor_=new TreeNameEditor(tree_,[this](const QModelIndex& index,const QString& name){
        if (!document_) return;
        auto* row=tree_->itemFromIndex(index);
        const auto path=index.data(elementPathRole);
        if (path.isValid()) {
            const auto editor=canvases_.find(canvasId(row));
            if (editor!=canvases_.end())
                QTimer::singleShot(0,editor->second,[editor=editor->second,path=path.toString(),name]{
                    editor->renameElement(path,name);
                });
        } else {
            const auto id=objectId(row);
            QTimer::singleShot(0,this,[this,document=document_,id,name]{
                if (document_==document && onRename) onRename(id,name);
            });
        }
    });
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_,&QTreeWidget::customContextMenuRequested,this,[this](const QPoint& point){ showMenu(point); });
    tree_->installEventFilter(this);
}

bool HierarchyPanel::eventFilter(QObject* watched,QEvent* event) {
    if (watched==tree_ && event->type()==QEvent::KeyPress) {
        const auto* key=static_cast<QKeyEvent*>(event);
        if (key->key()==Qt::Key_Delete || key->key()==Qt::Key_Backspace) {
            if (const auto [id,path]=selectedElement(); !id.empty()) {
                auto* editor=canvases_.at(id);
                editor->selectElement(path);
                editor->removeElement();
            } else if (tree_->currentItem() && tree_->currentItem()->data(0,folderRole).toBool()) {
                if (onCommand) onCommand(HierarchyCommand::Ungroup,{},objectId(tree_->currentItem()));
            } else runShortcut(HierarchyCommand::Delete);
        }
        else if (key->matches(QKeySequence::Copy)) runShortcut(HierarchyCommand::Copy);
        else if (key->matches(QKeySequence::Paste)) runShortcut(HierarchyCommand::Paste);
        else if (key->key()==Qt::Key_D && key->modifiers()==Qt::ControlModifier)
            runShortcut(HierarchyCommand::Duplicate);
        else return QWidget::eventFilter(watched,event);
        return true;
    }
    return QWidget::eventFilter(watched,event);
}

QPushButton* HierarchyPanel::addButton(const QString& label) {
    auto* button=new QPushButton(label,this);
    button->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    toolbar_->addWidget(button);
    return button;
}

void HierarchyPanel::focusObjects() {
    tree_->setFocus(Qt::OtherFocusReason);
}

void HierarchyPanel::focusSearch() {
    search_->setFocus();
    search_->selectAll();
}

void HierarchyPanel::setDocument(const Document* document,const QString& sceneName,Canvases canvases) {
    const QSignalBlocker blocker(tree_);
    const bool preserve=document && document==document_;
    const auto selected=preserve?selectedElement():std::pair<std::string,QString>{};
    std::set<std::string> collapsed;
    if (preserve) for (const auto& [id,item] : items_)
        if (item->childCount() && !item->isExpanded()) collapsed.insert(id);
    document_=document;
    static_cast<HierarchyTree*>(tree_)->scenePath=document?
        QString::fromStdU16String(document->path.u16string()):QString{};
    canvases_=std::move(canvases);
    items_.clear();
    tree_->clear();
    if (!document_) return;
    auto* root=tree_->invisibleRootItem();
    const bool sceneHidden=document_->editorHidden.contains("scene");
    if (kind_==HierarchyKind::RPG || canvases_.empty()) {
        root=new QTreeWidgetItem(tree_,{sceneName});
        root->setData(0,idRole,QStringLiteral("scene"));
        setVisibility(*root,sceneHidden,false);
        items_.emplace("scene",root);
    }
    appendObjects(root,document_->data.at("objects"),sceneHidden);
    if (kind_==HierarchyKind::RPG) appendFolders();
    tree_->expandToDepth(2);
    for (const auto& id : collapsed)
        if (const auto item=items_.find(id);item!=items_.end()) item->second->setExpanded(false);
    filter();
    if (selected.first!=document_->selected || !selectElement(selected.first,selected.second))
        setSelection(document_->selection());
    showFileWarnings();
}

void HierarchyPanel::setFileWarnings(FileWarnings warnings) {
    fileWarnings_=std::move(warnings);
}

void HierarchyPanel::showFileWarnings() {
    for (const auto& [id,paths]:fileWarnings_) if (const auto row=items_.find(id);row!=items_.end()) {
        QStringList missing;
        for (const auto& path:paths) missing.push_back(string(path));
        row->second->setIcon(0,style()->standardIcon(QStyle::SP_MessageBoxWarning));
        row->second->setToolTip(0,tr("Не найдены файлы\n%1").arg(missing.join(u'\n')));
    }
}

void HierarchyPanel::setVisibility(QTreeWidgetItem& item,bool hidden,bool parentHidden) {
    const auto state=parentHidden?Visibility::HiddenByParent:hidden?Visibility::Hidden:Visibility::Shown;
    item.setData(visibilityColumn,visibilityRole,int(state));
    item.setToolTip(visibilityColumn,parentHidden?tr("Скрыт родительским объектом"):
        hidden?tr("Показать в редакторе"):tr("Скрыть в редакторе"));
    if (hidden || parentHidden) item.setForeground(0,tree_->palette().brush(QPalette::Disabled,QPalette::Text));
}

void HierarchyPanel::appendObjects(QTreeWidgetItem* parent,const Json& nodes,bool parentHidden) {
    const int view=kind_==HierarchyKind::RPG?rpg|ui:ui;
    for (const auto& node : nodes) {
        const auto id=node.at("id").get<std::string>();
        const bool hidden=document_->editorHidden.contains(id);
        if (sceneObjectType(node)=="Map2D") {
            auto* branch=parent;
            if (view & rpg) {
                const auto nickname=node.value("editorName",std::string{});
                auto* item=new QTreeWidgetItem(parent,{nickname.empty()?tr("Map 2D"):tr("Map 2D · %1").arg(string(nickname))});
                setTreeEditName(*item,string(objectEditorName(node)));
                item->setData(0,idRole,string(id));
                item->setData(0,tileMapRole,true);
                item->setToolTip(0,tr("Выберите, чтобы редактировать тайлы"));
                item->setData(0,editableRole,true);
                item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
                setVisibility(*item,hidden,parentHidden);
                items_.emplace(id,item);
                branch=item;
            }
            if (node.contains("children")) appendObjects(branch,node.at("children"),parentHidden || hidden);
            continue;
        }
        const int own=objectScope(node);
        const int scope=subtreeScope(node);
        if (!(scope & view)) continue;
        auto* branch=parent;
        if (!own || (own & view)) {
            const auto name=string(objectEditorName(node));
            branch=new QTreeWidgetItem(parent,{name});
            setTreeEditName(*branch,name);
            branch->setData(0,idRole,string(id));
            branch->setData(0,editableRole,(scope & view)==scope);
            const auto type=sceneObjectType(node);
            if ((type=="TileMap2D" && !isTileLayerObject(node)) || isTileObject(node))
                branch->setFlags(branch->flags() & ~Qt::ItemIsDragEnabled);
            if ((view & ui) && own==ui) {
                const auto asset=node.value(type=="Interface"?"asset":"layout",std::string{});
                branch->setData(0,uiLayoutRole,string(asset));
                if (const auto editor=canvases_.find(id);editor!=canvases_.end()) {
                    const auto nickname=node.value("editorName",std::string{});
                    branch->setText(0,tr("Canvas · %1").arg(nickname.empty()?QFileInfo(string(asset)).fileName():string(nickname)));
                    branch->setToolTip(0,name+"\n"+string(asset));
                    editor->second->appendCanvasElements(*branch,elementPathRole);
                }
            }
            const auto* owner=sceneOwner(document_->data.at("objects"),id);
            if (!owner || owner->at("type")!="Map2D" || own==ui || type=="TopDownMechanic" ||
                isMechanicMap(document_->data.at("objects"),id))
                branch->setFlags(branch->flags() & ~Qt::ItemIsDragEnabled);
            items_.emplace(id,branch);
            setVisibility(*branch,hidden,parentHidden);
            if ((scope & view)!=scope) branch->setToolTip(0,tr("Эта ветка включает объекты обеих иерархий"));
            else if (document_->editorLocked.contains(id)) branch->setToolTip(0,tr("Заблокирован в редакторе"));
        }
        if (node.contains("children")) appendObjects(branch,node.at("children"),parentHidden || hidden);
    }
}

void HierarchyPanel::appendFolders() {
    if (!document_->data.contains("editorFolders")) return;
    const auto& folders=document_->data.at("editorFolders");
    std::set<std::string,std::less<>> visiting;
    const auto insert=[&](auto& self,const std::string& id)->QTreeWidgetItem* {
        if (const auto found=items_.find(id);found!=items_.end()) return found->second;
        if (!folders.contains(id) || !visiting.insert(id).second) return nullptr;
        const auto& folder=folders.at(id);
        auto* parent=self(self,folder.at("parent").get<std::string>());
        visiting.erase(id);
        if (!parent) return nullptr;
        auto* row=new QTreeWidgetItem(parent,{string(folder.at("name").get<std::string>())});
        row->setData(0,idRole,string(id));
        row->setData(0,folderRole,true);
        row->setData(0,editableRole,true);
        row->setToolTip(0,tr("Папка редактора"));
        setTreeEditName(*row,row->text(0));
        items_.emplace(id,row);
        return row;
    };
    for (const auto& [id,folder] : folders.items()) insert(insert,id);
    for (const auto& [id,folder] : folders.items()) {
        const auto root=items_.find(id);
        if (root==items_.end()) continue;
        for (const auto& member : folder.at("members")) {
            const auto found=items_.find(member.get<std::string>());
            if (found==items_.end() || found->second->data(0,folderRole).toBool()) continue;
            auto* row=found->second;
            auto* parent=row->parent();
            if (!parent) continue;
            bool cycle=false;
            for (auto* at=root->second;at;at=at->parent()) if (at==row) { cycle=true; break; }
            if (!cycle) root->second->addChild(parent->takeChild(parent->indexOfChild(row)));
        }
    }
}

void HierarchyPanel::setSelection(const std::vector<std::string>& ids,bool reveal) {
    const QSignalBlocker blocker(tree_);
    tree_->clearSelection();
    tree_->setCurrentItem(nullptr);
    for (const auto& id : ids) {
        const auto found=items_.find(id);
        if (found==items_.end()) continue;
        auto* item=found->second;
        item->setSelected(true);
        if (!tree_->currentItem()) {
            tree_->setCurrentItem(item,0,QItemSelectionModel::NoUpdate);
            if (reveal && !item->isHidden()) tree_->scrollToItem(item);
        }
    }
}

std::string HierarchyPanel::canvasId(const QTreeWidgetItem* item) const {
    for (;item;item=item->parent()) {
        const auto id=objectId(item);
        if (canvases_.contains(id)) return id;
    }
    return {};
}

std::pair<std::string,QString> HierarchyPanel::selectedElement() const {
    const auto* item=tree_->currentItem();
    if (!item || !item->isSelected() || !item->data(0,elementPathRole).isValid()) return {};
    return {canvasId(item),item->data(0,elementPathRole).toString()};
}

bool HierarchyPanel::selectElement(const std::string& canvas,const QString& path) {
    const auto root=items_.find(canvas);
    if (root==items_.end()) return false;
    for (QTreeWidgetItemIterator it(root->second);*it;++it) {
        auto* row=*it;
        if (canvasId(row)!=canvas) break;
        if (!path.isEmpty() && row->data(0,elementPathRole).toString()!=path) continue;
        const QSignalBlocker blocker(tree_);
        tree_->setCurrentItem(row);
        if (!row->isHidden()) tree_->scrollToItem(row);
        return true;
    }
    return false;
}

void HierarchyPanel::refreshCanvas(const std::string& id) {
    if (!canvases_.contains(id) || !items_.contains(id)) return;
    const auto [selected,path]=selectedElement();
    const QSignalBlocker blocker(tree_);
    auto* root=items_.at(id);
    std::set<QString> collapsed;
    for (QTreeWidgetItemIterator it(root);*it && canvasId(*it)==id;++it) {
        const auto* row=*it;
        const auto path=row->data(0,elementPathRole);
        if (path.isValid() && row->childCount() && !row->isExpanded()) collapsed.insert(path.toString());
    }
    for (int i=root->childCount()-1;i>=0;--i)
        if (root->child(i)->data(0,elementPathRole).isValid()) delete root->takeChild(i);
    canvases_.at(id)->appendCanvasElements(*root,elementPathRole);
    for (QTreeWidgetItemIterator it(root);*it && canvasId(*it)==id;++it)
        if (collapsed.contains((*it)->data(0,elementPathRole).toString())) (*it)->setExpanded(false);
    filter();
    if (selected==id && !selectElement(id,path)) selectElement(id,{});
}

void HierarchyPanel::filter() {
    const QSignalBlocker blocker(tree_);
    const auto query=search_->text();
    const auto visit=[&](auto& self,QTreeWidgetItem* item,bool parentMatches)->bool {
        const bool matches=parentMatches || item->text(0).contains(query,Qt::CaseInsensitive);
        bool hasVisibleChildren=false;
        for (int i=0;i<item->childCount();++i)
            if (self(self,item->child(i),matches)) hasVisibleChildren=true;
        const bool visible=matches || hasVisibleChildren;
        item->setHidden(!visible);
        if (hasVisibleChildren && !query.isEmpty()) item->setExpanded(true);
        return visible;
    };
    for (int root=0;root<tree_->topLevelItemCount();++root) {
        auto* item=tree_->topLevelItem(root);
        if (kind_!=HierarchyKind::RPG && !canvases_.empty()) visit(visit,item,false);
        else {
            for (int i=0;i<item->childCount();++i) visit(visit,item->child(i),false);
            if (!query.isEmpty()) item->setExpanded(true);
        }
    }
}

std::vector<std::string> HierarchyPanel::selectedIds(bool editableOnly) const {
    std::vector<std::string> ids;
    const auto selected=tree_->selectedItems();
    auto* current=tree_->currentItem();
    if (current && selected.contains(current) &&
        !current->data(0,elementPathRole).isValid() && (!editableOnly || current->data(0,editableRole).toBool())) ids.push_back(objectId(current));
    for (const auto* item : selected)
        if (item!=current && !item->data(0,elementPathRole).isValid() && (!editableOnly || item->data(0,editableRole).toBool()))
            ids.push_back(objectId(item));
    return ids;
}

void HierarchyPanel::runShortcut(HierarchyCommand command) {
    if (!document_ || !onCommand) return;
    const auto ids=selectedIds(true);
    const auto* target=tree_->currentItem();
    if (target && target->data(0,elementPathRole).isValid()) return;
    const bool pasteTarget=!target || !target->data(0,folderRole).toBool();
    if (command==HierarchyCommand::Paste ? pasteTarget && canPaste && canPaste() : !ids.empty())
        onCommand(command,ids,objectId(target));
}

void HierarchyPanel::showMenu(const QPoint& point) {
    if (!document_ || !onCommand) return;
    auto* item=tree_->itemAt(point);
    const auto element=item?item->data(0,elementPathRole):QVariant{};
    const auto target=element.isValid()?canvasId(item):objectId(item);
    if (target.empty()) return;

    auto* menu=new QMenu(tree_);
    menu->setObjectName("hierarchyObjectMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    nameEditor_->addAction(*menu,item);
    if (onAddMenu) {
        auto* add=menu->addMenu(tr("Добавить"));
        add->setObjectName("hierarchyContextAdd");
        onAddMenu(*add,target,element.toString());
    }
    if (element.isValid()) {
        auto* editor=canvases_.at(target);
        tree_->setCurrentItem(item);
        editor->selectElement(element.toString());
        editor->populateElementMenu(*menu);
        menu->popup(tree_->viewport()->mapToGlobal(point));
        return;
    }
    auto ids=selectedIds(true);
    if (!item || !item->isSelected())
        ids=item && item->data(0,editableRole).toBool()?std::vector<std::string>{target}:std::vector<std::string>{};

    if (item && item->data(0,folderRole).toBool()) {
        menu->addAction(tr("Создать папку"),this,[this,target]{ onCommand(HierarchyCommand::CreateFolder,{},target); });
        menu->addAction(tr("Разгруппировать"),this,[this,target]{ onCommand(HierarchyCommand::Ungroup,{},target); });
        menu->popup(tree_->viewport()->mapToGlobal(point));
        return;
    }
    const auto& nodes=document_->data.at("objects");
    if (item && kind_==HierarchyKind::RPG) {
        const auto* owner=sceneOwner(nodes,target);
        if (owner && owner->at("type")=="Map2D") {
            if (target==owner->at("id")) {
                auto* save=menu->addAction(tr("Сохранить Map 2D как…"),this,[this,target]{
                    onCommand(HierarchyCommand::SaveMapAs,{},target);
                });
                save->setObjectName("saveMapAs");
            }
            const auto& items=mapItemRoot(nodes,*owner);
            const auto itemsId=items.at("id").get<std::string>();
            if (&items==owner || itemsId==target || (items.contains("children") && findNode(items.at("children"),target))) {
                menu->addAction(tr("Создать папку"),this,[this,target]{ onCommand(HierarchyCommand::CreateFolder,{},target); });
                if (!ids.empty() && target!=itemsId)
                    menu->addAction(tr("Сгруппировать в папку"),this,[this,ids,itemsId]{ onCommand(HierarchyCommand::Group,ids,itemsId); });
            }
        }
    }
    if (item && onOpenUi) {
        const auto file=item->data(0,uiLayoutRole).toString().toStdString();
        if (!file.empty()) {
            menu->addAction(tr("Открыть вёрстку"),this,[this,file]{ onOpenUi(file); })->setObjectName("openUiLayout");
            menu->addSeparator();
        }
    }
    const auto add=[&](const QString& name,const char* id,HierarchyCommand command,bool enabled){
        auto* action=menu->addAction(name,this,[this,command,ids,target]{ onCommand(command,ids,target); });
        action->setObjectName(id);
        action->setEnabled(enabled);
    };
    add(tr("Копировать"),"copySceneObjects",HierarchyCommand::Copy,!ids.empty());
    const bool pasteTarget=!item || !item->data(0,folderRole).toBool();
    add(tr("Вставить внутрь"),"pasteSceneObjects",HierarchyCommand::Paste,pasteTarget && canPaste && canPaste());
    const bool structural=std::ranges::any_of(ids,[&](const auto& id){ return isMechanicMap(nodes,id); });
    add(tr("Дублировать"),"duplicateSceneObjects",HierarchyCommand::Duplicate,!ids.empty() && !structural);
    menu->addSeparator();
    add(tr("Удалить"),"deleteSceneObjects",HierarchyCommand::Delete,!ids.empty());
    menu->popup(tree_->viewport()->mapToGlobal(point));
}

}
