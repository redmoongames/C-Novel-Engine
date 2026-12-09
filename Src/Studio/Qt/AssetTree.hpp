#pragma once

#include <QPersistentModelIndex>
#include <QTreeView>

#include <filesystem>
#include <functional>
#include <vector>

namespace cn::studio::qt {

class AssetTree : public QTreeView {
public:
    using Paths=std::vector<std::filesystem::path>;

    explicit AssetTree(QWidget* parent);
    Paths selectedPaths() const;
    std::function<void(Paths,const std::filesystem::path&)> onDrop;

protected:
    void startDrag(Qt::DropActions actions) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QModelIndex dropDirectory(const QPoint& point) const;
    bool acceptDrop(QDropEvent* event) const;
    QPersistentModelIndex dropTarget_;
};

} // namespace cn::studio::qt
