#include "Studio/Qt/HierarchyPanel.hpp"
#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/TreeNameEditor.hpp"
#include "Studio/HierarchyEditing.hpp"

#include <QComboBox>
#include <QDropEvent>
#include <QFileInfo>
#include <QHeaderView>

#include <QKeySequence>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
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

class HierarchyTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(QTreeWidgetItem*,QTreeWidgetItem*,bool,bool)> moveElement;
protected:
    void dropEvent(QDropEvent* event) override {
        auto* from=currentItem();
        auto* to=itemAt(event->position().toPoint());
        if (!from || !to || from==to || !moveElement) { event->ignore(); return; }
        const auto where=dropIndicatorPosition();
        moveElement(from,to,where==OnItem,where==BelowItem);
        event->acceptProposedAction();
    }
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
    :QWidget(parent),kind_(kind),search_(new QLineEdit(this)),tree_(new HierarchyTree(this)),controls_(new QHBoxLayout) {
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(2,2,2,2);
    search_->setPlaceholderText(tr("Поиск по объектам"));
    search_->setClearButtonEnabled(true);
    layout->addWidget(search_);
    layout->addLayout(controls_);
    tree_->setObjectName(kind_==HierarchyKind::RPG?"sceneHierarchy":"uiHierarchy");
    tree_->setHeaderHidden(false);
    if (kind_==HierarchyKind::RPG) {
        auto* scope=new QComboBox(this);
        scope->setObjectName("hierarchyScope");
        scope->addItem(tr("Все объекты"),3);
        scope->addItem(tr("Карты"),1);
        scope->addItem(tr("Canvas и сценарии"),2);
        layout->insertWidget(1,scope);
        connect(scope,&QComboBox::currentIndexChanged,this,[this,scope](int index){
            scope_=scope->itemData(index).toInt();
            setDocument(document_,document_?string(document_->data.value("name",std::string{})):QString{},canvases_);
        });
    }
    {
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({tr("Объект"),tr("В игре")});
        tree_->header()->setSectionResizeMode(0,QHeaderView::Stretch);
        tree_->header()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
        tree_->header()->setStretchLastSection(false);
        tree_->setDragDropMode(QAbstractItemView::InternalMove);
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
    {
        connect(tree_,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int column){
            if (column!=1 || !document_) return;
            const auto path=item->data(0,elementPathRole);
            if (path.isValid()) {
                const auto id=canvasId(item);
                if (!id.empty()) canvases_.at(id)->setElementEnabled(path.toString(),item->checkState(1)==Qt::Checked);
                return;
            }
            if (!onUiEnabled) return;
            const auto id=objectId(item);
            const auto* node=findNode(document_->data.at("objects"),id);
            if (!node) return;
            const auto enabled=item->checkState(1)==Qt::Checked;
            if (node->value("enabled",true)==enabled) return;
            QTimer::singleShot(0,this,[this,document=document_,id,enabled]{
                if (document_==document && onUiEnabled) onUiEnabled(id,enabled);
            });
        });
    }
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
    button->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    button->setMinimumWidth(56);
    controls_->addWidget(button);
    return button;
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
    canvases_=std::move(canvases);
    items_.clear();
    tree_->clear();
    if (!document_) return;
    auto* root=tree_->invisibleRootItem();
    if (kind_==HierarchyKind::RPG || canvases_.empty()) {
        root=new QTreeWidgetItem(tree_,{sceneName});
        root->setData(0,idRole,QStringLiteral("scene"));
        items_.emplace("scene",root);
    }
    appendObjects(root,document_->data.at("objects"));
    if (kind_==HierarchyKind::RPG && (scope_ & rpg)) appendFolders();
    tree_->expandToDepth(2);
    for (const auto& id : collapsed)
        if (const auto item=items_.find(id);item!=items_.end()) item->second->setExpanded(false);
    filter();
    if (selected.first!=document_->selected || !selectElement(selected.first,selected.second))
        setSelection(document_->selection());
}

void HierarchyPanel::appendObjects(QTreeWidgetItem* parent,const Json& nodes) {
    const int view=kind_==HierarchyKind::RPG?scope_:ui;
    for (const auto& node : nodes) {
        const auto id=node.at("id").get<std::string>();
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
                items_.emplace(id,item);
                branch=item;
            }
            if (node.contains("children")) appendObjects(branch,node.at("children"));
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
            if ((view & ui) && own==ui) {
                branch->setFlags(branch->flags() | Qt::ItemIsUserCheckable);
                branch->setCheckState(1,node.value("enabled",true)?Qt::Checked:Qt::Unchecked);
                const auto type=sceneObjectType(node);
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
            if (!owner || owner->at("type")!="Map2D" || own==ui)
                branch->setFlags(branch->flags() & ~Qt::ItemIsDragEnabled);
            items_.emplace(id,branch);
            if (document_->editorHidden.contains(id))
                branch->setForeground(0,tree_->palette().brush(QPalette::Disabled,QPalette::Text));
            if ((scope & view)!=scope) branch->setToolTip(0,tr("Эта ветка включает объекты обеих иерархий"));
            else if (document_->editorLocked.contains(id)) branch->setToolTip(0,tr("Заблокирован в редакторе"));
        }
        if (node.contains("children")) appendObjects(branch,node.at("children"));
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

UiEditor* HierarchyPanel::selectedCanvas() const {
    const auto found=canvases_.find(canvasId(tree_->currentItem()));
    return found==canvases_.end()?nullptr:found->second;
}

QString HierarchyPanel::currentElementPath() const {
    const auto* item=tree_->currentItem();
    return item?item->data(0,elementPathRole).toString():QString{};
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
    if (item && item->data(0,elementPathRole).isValid()) {
        const auto id=canvasId(item);
        if (id.empty()) return;
        tree_->setCurrentItem(item);
        auto* editor=canvases_.at(id);
        editor->selectElement(item->data(0,elementPathRole).toString());
        auto* menu=new QMenu(tree_);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        nameEditor_->addAction(*menu,item);
        editor->populateElementMenu(*menu);
        menu->popup(tree_->viewport()->mapToGlobal(point));
        return;
    }
    const auto target=objectId(item);
    auto ids=selectedIds(true);
    if (!item || !item->isSelected())
        ids=item && item->data(0,editableRole).toBool()?std::vector<std::string>{target}:std::vector<std::string>{};

    auto* menu=new QMenu(tree_);
    menu->setObjectName("hierarchyObjectMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    nameEditor_->addAction(*menu,item);
    if (const auto canvas=canvases_.find(target);item && canvas!=canvases_.end()) {
        tree_->setCurrentItem(item);
        canvas->second->selectElement({});
        auto* elements=menu->addMenu(tr("Добавить элемент"));
        canvas->second->populateAddMenu(*elements);
        menu->addSeparator();
    }
    if (item && item->data(0,folderRole).toBool()) {
        menu->addAction(tr("Создать папку"),this,[this,target]{ onCommand(HierarchyCommand::CreateFolder,{},target); });
        menu->addAction(tr("Разгруппировать"),this,[this,target]{ onCommand(HierarchyCommand::Ungroup,{},target); });
        menu->popup(tree_->viewport()->mapToGlobal(point));
        return;
    }
    if (item && kind_==HierarchyKind::RPG) {
        const auto* owner=sceneOwner(document_->data.at("objects"),target);
        if (owner && owner->at("type")=="Map2D") {
            menu->addAction(tr("Создать папку"),this,[this,target]{ onCommand(HierarchyCommand::CreateFolder,{},target); });
            if (!ids.empty() && target!=owner->at("id")) {
                const auto map=owner->at("id").get<std::string>();
                menu->addAction(tr("Сгруппировать в папку"),this,[this,ids,map]{ onCommand(HierarchyCommand::Group,ids,map); });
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
    add(tr("Дублировать"),"duplicateSceneObjects",HierarchyCommand::Duplicate,!ids.empty());
    menu->addSeparator();
    add(tr("Удалить"),"deleteSceneObjects",HierarchyCommand::Delete,!ids.empty());
    menu->popup(tree_->viewport()->mapToGlobal(point));
}

}
