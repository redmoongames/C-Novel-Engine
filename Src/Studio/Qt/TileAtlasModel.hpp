#pragma once

#include "World/Map2D.hpp"

#include <QAbstractListModel>
#include <QPixmap>

namespace cn::studio::qt {

class TileAtlasModel final : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    void setAtlas(const TileAtlas* atlas);
    int rowCount(const QModelIndex& parent={}) const override;
    QVariant data(const QModelIndex& index,int role) const override;

private:
    std::optional<TileAtlas> atlas_;
    QPixmap image_;
};

}
