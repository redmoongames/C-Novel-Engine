#pragma once

#include "Core/Project.hpp"

#include <QWidget>

#include <map>

class QHBoxLayout;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace cn::studio::qt {

enum class HierarchyKind { RPG, UI };
enum class HierarchyCommand { Copy, Paste, Duplicate, Delete };

class HierarchyPanel final : public QWidget {
public:
    HierarchyPanel(HierarchyKind kind,QWidget* parent=nullptr);

    void setDocument(const Document* document,const QString& sceneName);
    void setSelection(const std::vector<std::string>& ids,bool reveal=false);
    QPushButton* addButton(const QString& label);
    void focusSearch();

    std::function<void(const std::vector<std::string>&)> onSelection;
    std::function<void(HierarchyCommand,const std::vector<std::string>&,const std::string&)> onCommand;
    std::function<bool()> canPaste;
    std::function<void(const std::string&,bool)> onUiEnabled;
    std::function<void(const std::string&)> onOpenUi;

protected:
    bool eventFilter(QObject* watched,QEvent* event) override;

private:
    void appendObjects(QTreeWidgetItem* parent,const Json& nodes);
    void filter();
    std::vector<std::string> selectedIds(bool editableOnly) const;
    void showMenu(const QPoint& point);
    void runShortcut(HierarchyCommand command);

    HierarchyKind kind_;
    const Document* document_=nullptr;
    QLineEdit* search_;
    QTreeWidget* tree_;
    QHBoxLayout* controls_;
    std::map<std::string,QTreeWidgetItem*,std::less<>> items_;
};

}
