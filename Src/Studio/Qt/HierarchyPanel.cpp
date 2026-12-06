#include "Studio/Qt/HierarchyPanel.hpp"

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
    :QWidget(parent),kind_(kind),search_(new QLineEdit(this)),tree_(new QTreeWidget(this)),controls_(new QHBoxLayout) {
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(2,2,2,2);
    search_->setPlaceholderText(tr("Поиск по объектам"));
    search_->setClearButtonEnabled(true);
    layout->addWidget(search_);
    layout->addLayout(controls_);
    tree_->setObjectName(kind_==HierarchyKind::RPG?"sceneHierarchy":"uiHierarchy");
    tree_->setHeaderHidden(kind_==HierarchyKind::RPG);
    if (kind_==HierarchyKind::UI) {
        tree_->setColumnCount(2);
        tree_->setHeaderLabels({tr("Интерфейс"),tr("В игре")});
        tree_->setColumnWidth(0,128);
    }
    tree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layout->addWidget(tree_);
    connect(search_,&QLineEdit::textChanged,this,[this]{ filter(); });

    connect(tree_,&QTreeWidget::itemSelectionChanged,this,[this]{
        if (document_ && onSelection) onSelection(selectedIds(false));
    });
    if (kind_==HierarchyKind::UI) {
        connect(tree_,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int column){
            if (column!=1 || !onUiEnabled || !document_) return;
            const auto id=objectId(item);
            const auto* node=findNode(document_->data.at("objects"),id);
            if (!node) return;
            const auto enabled=item->checkState(1)==Qt::Checked;
            if (node->value("enabled",true)==enabled) return;
            QTimer::singleShot(0,this,[this,document=document_,id,enabled]{
                if (document_==document && onUiEnabled) onUiEnabled(id,enabled);
            });
        });
        connect(tree_,&QTreeWidget::itemDoubleClicked,this,[this](const QTreeWidgetItem* row,int column){
            const auto layout=row->data(0,uiLayoutRole).toString().toStdString();
            if (column==0 && !layout.empty() && onOpenUi) onOpenUi(layout);
        });
    }
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_,&QTreeWidget::customContextMenuRequested,this,[this](const QPoint& point){ showMenu(point); });
    tree_->installEventFilter(this);
}

bool HierarchyPanel::eventFilter(QObject* watched,QEvent* event) {
    if (watched==tree_ && event->type()==QEvent::KeyPress) {
        const auto* key=static_cast<QKeyEvent*>(event);
        if (key->key()==Qt::Key_Delete || key->key()==Qt::Key_Backspace) runShortcut(HierarchyCommand::Delete);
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
    controls_->addWidget(button);
    return button;
}

void HierarchyPanel::focusSearch() {
    search_->setFocus();
    search_->selectAll();
}

void HierarchyPanel::setDocument(const Document* document,const QString& sceneName) {
    const QSignalBlocker blocker(tree_);
    const bool preserve=document && document==document_;
    std::set<std::string> collapsed;
    if (preserve) for (const auto& [id,item] : items_)
        if (item->childCount() && !item->isExpanded()) collapsed.insert(id);
    document_=document;
    items_.clear();
    tree_->clear();
    if (!document_) return;
    auto* root=new QTreeWidgetItem(tree_,{sceneName});
    root->setData(0,idRole,QStringLiteral("scene"));
    items_.emplace("scene",root);
    appendObjects(root,document_->data.at("objects"));
    tree_->expandToDepth(2);
    for (const auto& id : collapsed)
        if (const auto item=items_.find(id);item!=items_.end()) item->second->setExpanded(false);
    filter();
    setSelection(document_->selection());
}

void HierarchyPanel::appendObjects(QTreeWidgetItem* parent,const Json& nodes) {
    const int view=kind_==HierarchyKind::RPG?rpg:ui;
    for (const auto& node : nodes) {
        const auto id=node.at("id").get<std::string>();
        if (sceneObjectType(node)=="Map2D") {
            if (view==rpg) {
                auto* item=new QTreeWidgetItem(parent,{tr("Tile Map")});
                item->setData(0,idRole,string(id));
                item->setData(0,tileMapRole,true);
                item->setToolTip(0,tr("Выберите, чтобы редактировать тайлы"));
                items_.emplace(id,item);
            }
            // Legacy maps also own their placed objects. Show these next to the tile grid.
            if (node.contains("children")) appendObjects(parent,node.at("children"));
            continue;
        }
        const int own=objectScope(node);
        const int scope=subtreeScope(node);
        if (!(scope & view)) continue;
        auto* branch=parent;
        if (!own || (own & view)) {
            branch=new QTreeWidgetItem(parent,{string(node.value("name",id))});
            branch->setData(0,idRole,string(id));
            branch->setData(0,editableRole,scope==view);
            if (view==ui && own==ui) {
                branch->setFlags(branch->flags() | Qt::ItemIsUserCheckable);
                branch->setCheckState(1,node.value("enabled",true)?Qt::Checked:Qt::Unchecked);
                const auto type=sceneObjectType(node);
                branch->setData(0,uiLayoutRole,string(node.value(type=="Interface"?"asset":"layout",std::string{})));
            }
            items_.emplace(id,branch);
            if (document_->editorHidden.contains(id))
                branch->setForeground(0,tree_->palette().brush(QPalette::Disabled,QPalette::Text));
            if (scope!=view) branch->setToolTip(0,tr("Эта ветка включает объекты обеих иерархий"));
            else if (document_->editorLocked.contains(id)) branch->setToolTip(0,tr("Заблокирован в редакторе"));
        }
        if (node.contains("children")) appendObjects(branch,node.at("children"));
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
        for (int i=0;i<item->childCount();++i) visit(visit,item->child(i),false);
        if (!query.isEmpty()) item->setExpanded(true);
    }
}

std::vector<std::string> HierarchyPanel::selectedIds(bool editableOnly) const {
    std::vector<std::string> ids;
    const auto selected=tree_->selectedItems();
    auto* current=tree_->currentItem();
    if (current && selected.contains(current) &&
        (!editableOnly || current->data(0,editableRole).toBool())) ids.push_back(objectId(current));
    for (const auto* item : selected)
        if (item!=current && (!editableOnly || item->data(0,editableRole).toBool())) ids.push_back(objectId(item));
    return ids;
}

void HierarchyPanel::runShortcut(HierarchyCommand command) {
    if (!document_ || !onCommand) return;
    const auto ids=selectedIds(true);
    const auto* target=tree_->currentItem();
    const bool pasteTarget=!target || !target->data(0,tileMapRole).toBool();
    if (command==HierarchyCommand::Paste ? pasteTarget && canPaste && canPaste() : !ids.empty())
        onCommand(command,ids,objectId(target));
}

void HierarchyPanel::showMenu(const QPoint& point) {
    if (!document_ || !onCommand) return;
    const auto* item=tree_->itemAt(point);
    const auto target=objectId(item);
    auto ids=selectedIds(true);
    if (!item || !item->isSelected())
        ids=item && item->data(0,editableRole).toBool()?std::vector<std::string>{target}:std::vector<std::string>{};

    auto* menu=new QMenu(tree_);
    menu->setObjectName("hierarchyObjectMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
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
    const bool pasteTarget=!item || !item->data(0,tileMapRole).toBool();
    add(tr("Вставить внутрь"),"pasteSceneObjects",HierarchyCommand::Paste,pasteTarget && canPaste && canPaste());
    add(tr("Дублировать"),"duplicateSceneObjects",HierarchyCommand::Duplicate,!ids.empty());
    menu->addSeparator();
    add(tr("Удалить"),"deleteSceneObjects",HierarchyCommand::Delete,!ids.empty());
    menu->popup(tree_->viewport()->mapToGlobal(point));
}

}
