#pragma once

#include "Studio/InspectorEditing.hpp"

#include <QScrollArea>
#include <QSet>

namespace cn::studio::qt {

class InspectorPanel final : public QScrollArea {
public:
    explicit InspectorPanel(QWidget* parent=nullptr);

    void setSelection(const Project* project,const Document* document, bool force=false);
    std::function<void(const std::vector<std::string>&,const InspectorEdit&)> onEdit;
    std::function<void(const std::vector<std::string>&,const std::string&,const QColor&)> onColorPreview;
    std::function<void(bool redo)> onHistory;
    std::function<void(bool canvas)> onAddSceneRoot;
    std::function<void()> onShowSceneOrigin;
    std::function<void()> onOpenMapTools;
    std::function<void()> onOpenTilePalette;
    std::function<void()> onOpenVisualMap;
    std::function<void()> onStoreComponent;
    std::function<void(const std::string&)> onCreateLua,onSavePrefab;

protected:
    bool eventFilter(QObject* watched,QEvent* event) override;

private:
    const Project* project_=nullptr;
    const Document* document_=nullptr;
    Json snapshot_;
    QSet<QString> collapsedSections_{"editor"};
    std::size_t generation_=0;
};

}
