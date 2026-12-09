#include "Studio/Qt/AssetTree.hpp"

#include <QDrag>
#include <QDragEnterEvent>
#include <QFileSystemModel>
#include <QMimeData>
#include <QPainter>
#include <QUrl>

#include <algorithm>

namespace cn::studio::qt {

AssetTree::AssetTree(QWidget* parent):QTreeView(parent) {
    setDragDropMode(QAbstractItemView::DragDrop);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
}

AssetTree::Paths AssetTree::selectedPaths() const {
    const auto* files=static_cast<QFileSystemModel*>(model());
    Paths result;
    for (const auto& index : selectionModel()->selectedRows(0))
        result.emplace_back(files->filePath(index).toStdU16String());
    return result;
}

void AssetTree::startDrag(Qt::DropActions) {
    const auto rows=selectionModel()->selectedRows(0);
    if (rows.empty()) return;
    QDrag drag(this);
    drag.setMimeData(model()->mimeData(rows));
    drag.exec(Qt::CopyAction|Qt::MoveAction,Qt::CopyAction);
}

QModelIndex AssetTree::dropDirectory(const QPoint& point) const {
    const auto index=indexAt(point);
    if (!index.isValid()) return rootIndex();
    const auto* files=static_cast<QFileSystemModel*>(model());
    return files->isDir(index)?index:index.parent();
}

bool AssetTree::acceptDrop(QDropEvent* event) const {
    const auto urls=event->mimeData()->urls();
    if (!onDrop || !rootIndex().isValid() || urls.empty() ||
        !std::ranges::all_of(urls,[](const auto& url){ return url.isLocalFile(); })) return false;
    const auto action=event->source()==this && event->possibleActions().testFlag(Qt::MoveAction)?
        Qt::MoveAction:Qt::CopyAction;
    if (!event->possibleActions().testFlag(action)) return false;
    event->setDropAction(action);
    event->accept();
    return true;
}

void AssetTree::dragEnterEvent(QDragEnterEvent* event) { acceptDrop(event); }

void AssetTree::dragMoveEvent(QDragMoveEvent* event) {
    if (!acceptDrop(event)) return;
    dropTarget_=dropDirectory(event->position().toPoint());
    viewport()->update();
}

void AssetTree::dragLeaveEvent(QDragLeaveEvent* event) {
    dropTarget_=QModelIndex{};
    viewport()->update();
    event->accept();
}

void AssetTree::dropEvent(QDropEvent* event) {
    dropTarget_=QModelIndex{};
    viewport()->update();
    if (!acceptDrop(event)) return;
    const auto* files=static_cast<QFileSystemModel*>(model());
    const auto destination=files->filePath(dropDirectory(event->position().toPoint()));
    Paths paths;
    for (const auto& url : event->mimeData()->urls())
        paths.emplace_back(url.toLocalFile().toStdU16String());
    onDrop(std::move(paths),std::filesystem::path(destination.toStdU16String()));
}

void AssetTree::paintEvent(QPaintEvent* event) {
    QTreeView::paintEvent(event);
    if (!dropTarget_.isValid()) return;
    QPainter painter(viewport());
    painter.setPen(palette().color(QPalette::Highlight));
    auto rectangle=dropTarget_==rootIndex()?viewport()->rect():visualRect(dropTarget_);
    rectangle.setRight(viewport()->rect().right());
    painter.drawRect(rectangle.adjusted(0,0,-1,-1));
}

} // namespace cn::studio::qt
