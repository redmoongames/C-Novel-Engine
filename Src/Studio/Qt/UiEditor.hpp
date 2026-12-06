#pragma once

#include "UI/ResponsiveUi.hpp"

#include <QColor>
#include <QDomDocument>
#include <QMap>
#include <QPoint>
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
class QTreeWidget;

namespace cn::studio::qt {

class UiEditor final : public QWidget {
public:
    UiEditor(const std::filesystem::path& file,const Project& project,const std::filesystem::path& font,
             QPlainTextEdit* source,QWidget* parent=nullptr);
    void refresh();
    std::function<UiSources()> sourceOverrides;
    std::function<void(const std::filesystem::path&)> openStyle;

private:
    struct Preview;
    void reload();
    void render();
    void paintPreview(Preview& preview,bool replace);
    void previewInput(const SDL_Event& event,QPointF position,SDL_Keymod modifiers);
    void canvasSettings();
    void showSelection();
    void saveCanvasSettings() const;
    void selectProjectFont(const QString& elementPath);
    void showError(const QString& message);
    void rebuildTree();
    void inspect();
    void commit();
    void addElement(const QString& kind);
    void moveElement(const QString& from,const QString& to,bool inside,bool after);
    QDomElement selected() const;
    void openStyleSheet(const QString& location);

    std::filesystem::path path_,root_,font_;
    Json gameVariables_,translations_;
    ItemCatalog inventoryCatalog_;
    std::optional<Json> previewRpgVariables_;
    std::string language_;
    QPlainTextEdit* source_;
    QDomDocument markup_;
    QString selection_;
    QMap<QString,bool> previewVisibility_;
    QSize customSize_{960,540};
    QColor background_{40,39,44};
    QString backgroundImage_;
    float customDensity_=1.f;
    std::unique_ptr<Preview> preview_;
    QTimer update_;
    QTreeWidget* tree_;
    QFormLayout* fields_;
    QGraphicsScene* scene_;
    QGraphicsView* view_;
    QComboBox* size_;
    QComboBox* state_;
    QCheckBox* interactive_;
    QGraphicsPixmapItem* pixmap_=nullptr;
    QGraphicsRectItem* outline_=nullptr;
    QLabel* status_;
    bool valid_=false;

public:
    ~UiEditor() override;
};

}
