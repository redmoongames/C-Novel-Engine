#pragma once

#include "Studio/HierarchyEditing.hpp"

#include <QWidget>

#include <map>

class QHBoxLayout;
class QLineEdit;
class QMenu;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace cn::studio::qt {

class TreeNameEditor;

enum class HierarchyKind { RPG, UI };
enum class HierarchyCommand { Copy, Paste, Duplicate, Delete, CreateFolder, Group, Ungroup, SaveMapAs };

class UiEditor;

class HierarchyPanel final : public QWidget {
public:
    HierarchyPanel(HierarchyKind kind,QWidget* parent=nullptr);

    using Canvases=std::map<std::string,UiEditor*,std::less<>>;
    void setDocument(const Document* document,const QString& sceneName,Canvases canvases={});
    void refreshCanvas(const std::string& id);
    bool selectElement(const std::string& canvas,const QString& path);
    std::pair<std::string,QString> selectedElement() const;
    void setSelection(const std::vector<std::string>& ids,bool reveal=false);
    QPushButton* addButton(const QString& label);
    void focusObjects();
    void focusSearch();
    using FileWarnings=std::map<std::string,std::vector<std::string>,std::less<>>;
    void setFileWarnings(FileWarnings warnings);

    std::function<void(const std::vector<std::string>&)> onSelection;
    std::function<void(const std::string&,const QString&)> onElementSelected;
    std::function<void(QMenu&,const std::string&,const QString&)> onAddMenu;
    std::function<void(HierarchyCommand,const std::vector<std::string>&,const std::string&)> onCommand;
    std::function<bool()> canPaste;
    std::function<void(const std::vector<std::string>&,const std::string&,HierarchyDrop)> onMove;
    std::function<void(const std::string&,const QString&)> onRename;
    std::function<void(const std::string&,bool)> onVisibilityChanged;
    std::function<void(const std::string&)> onOpenUi;
    std::function<void(const fs::path&)> onImportFile;

protected:
    bool eventFilter(QObject* watched,QEvent* event) override;

private:
    void appendFolders();
    void showFileWarnings();
    void appendObjects(QTreeWidgetItem* parent,const Json& nodes,bool parentHidden);
    void setVisibility(QTreeWidgetItem& item,bool hidden,bool parentHidden);
    void filter();
    std::vector<std::string> selectedIds(bool editableOnly) const;
    void showMenu(const QPoint& point);
    std::string canvasId(const QTreeWidgetItem* item) const;
    void runShortcut(HierarchyCommand command);

    HierarchyKind kind_;
    const Document* document_=nullptr;
    QLineEdit* search_;
    QTreeWidget* tree_;
    TreeNameEditor* nameEditor_=nullptr;
    QHBoxLayout* toolbar_;
    std::map<std::string,QTreeWidgetItem*,std::less<>> items_;
    Canvases canvases_;
    FileWarnings fileWarnings_;
};

}
