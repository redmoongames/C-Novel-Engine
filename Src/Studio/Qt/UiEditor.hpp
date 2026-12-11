#pragma once

#include "UI/ResponsiveUi.hpp"

#include <QColor>
#include <QDomDocument>
#include <QMap>
#include <QPoint>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QGraphicsPixmapItem;
class QGraphicsRectItem;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QPlainTextEdit;
class QMenu;
class QTreeWidgetItem;
class QStackedWidget;
class QTreeWidget;

namespace cn::studio::qt {

class TreeNameEditor;

class UiEditor final : public QWidget {
public:
    UiEditor(const std::filesystem::path& file,const Project& project,const std::filesystem::path& font,
             QPlainTextEdit* source,QWidget* parent=nullptr,bool docked=false);
    void refresh();
    void setScenePreview(QSize resolution,std::function<void(SDL_Renderer*,QSize)> background,Json variables,
                         std::optional<UiState> novel={});
    void setNovelPreview(std::optional<UiState> novel);
    void setOwnerGizmo(std::string_view icon);
    void attachInspector(QStackedWidget& inspector);
    void showInspector(QStackedWidget& inspector);
    void appendCanvasElements(QTreeWidgetItem& root,int pathRole) const;
    void populateAddMenu(QMenu& menu,const std::function<void()>& selectParent={});
    void populateElementMenu(QMenu& menu);
    void selectElement(const QString& path);
    void renameElement(const QString& path,const QString& name);
    void removeElement();
    void moveElement(const QString& from,const QString& to,bool inside,bool after);
    std::function<void(const QString&)> canvasSelection, hierarchyChanged;

    std::function<UiSources()> sourceOverrides;
    std::function<void(const std::filesystem::path&)> openStyle;
    std::function<void(const fs::path&,const std::string&,const std::string&)> editStyle;

private:
    struct Preview;
    void reload();
    bool syncDocument();
    void render(QStringList* diagnostics=nullptr);
    void paintPreview(Preview& preview,bool replace,QStringList* diagnostics=nullptr);
    void drawLegacy(Preview& preview);
    void selectPath(const QString& path);
    void previewInput(const SDL_Event& event,QPointF position,SDL_Keymod modifiers);
    void canvasSettings();
    void reviewCanvasSizes();
    void showSelection();
    void saveCanvasSettings() const;
    void selectProjectFont(const QString& elementPath);
    void showError(const QString& message);
    void rebuildTree();
    void appendElement(QTreeWidgetItem& parent,const QDomElement& element,int pathRole) const;
    void inspect();
    void setElementEnabled(const QString& path,bool active);
    void inspectComponents(const QDomElement& element);
    void editNineSlice(const QString& path,const QDomElement& element);
    void editSharedStyle(const QString& name,const UiProperty& property);
    QFormLayout* componentForm(const QString& name,const QString& id,std::function<void()> remove={});
    void editComponent(const QString& path,const std::function<void(QDomElement&)>& edit);
    void inspectFlex(const QDomElement& element);
    QString flexDirection(const QDomElement& element) const;
    QString effectiveStyle(const QDomElement& element,const char* key) const;
    void setFlexComponent(const QString& path,bool enabled);
    void commit();
    void addElement(const QString& kind);
    QDomElement selected() const;
    void openStyleSheet(const QString& location);
    void chooseUiLink(const QString& type,const QString& elementPath={});

    std::filesystem::path path_,root_,font_;
    Json gameVariables_,sceneVariables_=Json::object(),translations_;
    ItemCatalog inventoryCatalog_;
    std::optional<Json> previewRpgVariables_;
    std::optional<UiState> novelPreview_;
    std::string language_, projectName_;
    QPlainTextEdit* source_;
    QDomDocument markup_;
    QString documentSource_,selection_,editState_{"normal"};
    QMap<QString,bool> previewVisibility_;
    QSize customSize_{960,540};
    QColor background_{40,39,44};
    QString backgroundImage_;
    float customDensity_=1.f;
    std::unique_ptr<Preview> preview_;
    QTimer update_,animation_;
    QPointer<QWidget> inspectorPanel_;
    QTreeWidget* tree_;
    TreeNameEditor* nameEditor_=nullptr;
    QFormLayout* fields_;
    QGraphicsScene* scene_;
    QGraphicsView* view_;
    QComboBox* size_;
    QComboBox* state_;
    QCheckBox* interactive_;
    QGraphicsPixmapItem* pixmap_=nullptr;
    QGraphicsRectItem* outline_=nullptr;
    QLabel* status_;
    bool valid_=false, legacy_=false;
    QSize sceneResolution_;
    std::function<void(SDL_Renderer*,QSize)> sceneBackground_;

public:
    ~UiEditor() override;
};

}
