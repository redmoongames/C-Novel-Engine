#pragma once

#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QShortcut>
#include <QTimer>
#include <QTreeWidget>

#include <functional>
#include <utility>

namespace cn::studio::qt {

inline constexpr int treeNameRole=Qt::UserRole+7;

inline void setTreeEditName(QTreeWidgetItem& item,const QString& name) {
    item.setData(0,treeNameRole,name);
}

class TreeNameEditor final : public QObject {
public:
    using Rename=std::function<void(const QModelIndex&,const QString&)>;
    TreeNameEditor(QTreeWidget* tree,Rename rename):QObject(tree),tree_(tree),rename_(std::move(rename)) {
        tree->setExpandsOnDoubleClick(false);
        connect(tree,&QTreeWidget::itemDoubleClicked,this,[this](QTreeWidgetItem* item,int column){
            if (column==0) begin(tree_->indexFromItem(item,0));
        });
        connect(tree,&QTreeWidget::itemPressed,this,[this](QTreeWidgetItem* item,int){
            if (index_.isValid() && tree_->itemFromIndex(index_)!=item) cancel();
        });
        for (const auto key : {Qt::Key_F2,Qt::Key_Return,Qt::Key_Enter}) {
            auto* shortcut=new QShortcut(QKeySequence(key),tree);
            shortcut->setContext(Qt::WidgetShortcut);
            connect(shortcut,&QShortcut::activated,this,[this]{ begin(tree_->currentIndex().siblingAtColumn(0)); });
        }
    }

    void addAction(QMenu& menu,QTreeWidgetItem* item) {
        if (!item || !item->data(0,treeNameRole).isValid()) return;
        const QPersistentModelIndex index(tree_->indexFromItem(item,0));
        auto* action=menu.addAction(tr("Переименовать"),this,[this,index]{
            QTimer::singleShot(0,this,[this,index]{ begin(index); });
        });
        action->setObjectName("renameHierarchyItem");
    }

protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        if (watched==field_ && event->type()==QEvent::KeyPress) {
            const auto key=static_cast<QKeyEvent*>(event)->key();
            if (key==Qt::Key_Escape || key==Qt::Key_Return || key==Qt::Key_Enter) {
                const auto index=index_;
                const auto text=field_->text().trimmed();
                cancel();
                tree_->setFocus();
                if (key!=Qt::Key_Escape && index.isValid() && !text.isEmpty() && text!=index.data(treeNameRole).toString())
                    rename_(index,text);
                return true;
            }
        }
        return QObject::eventFilter(watched,event);
    }

private:
    void begin(const QModelIndex& index) {
        if (!index.isValid() || !index.data(treeNameRole).isValid()) return;
        cancel();
        index_=QPersistentModelIndex(index);
        auto* item=tree_->itemFromIndex(index);
        auto* editor=new QLineEdit(index.data(treeNameRole).toString());
        editor->setObjectName("hierarchyNameEditor");
        editor->setAccessibleName(tr("Название в иерархии"));
        editor->installEventFilter(this);
        field_=editor;
        tree_->scrollToItem(item);
        tree_->setItemWidget(item,0,editor);
        editor->setFocus();
        editor->selectAll();
        // Keep the row editor open while a context menu restores focus to the tree.
        QTimer::singleShot(0,editor,[editor]{ editor->setFocus(); editor->selectAll(); });
    }

    void cancel() {
        if (field_) {
            field_->removeEventFilter(this);
            field_->hide();
            if (index_.isValid()) tree_->removeItemWidget(tree_->itemFromIndex(index_),0);
        }
        field_.clear();
        index_=QPersistentModelIndex{};
    }

    QTreeWidget* tree_;
    Rename rename_;
    QPointer<QLineEdit> field_;
    QPersistentModelIndex index_;
};

}
