#include "Studio/Qt/TileAtlasModel.hpp"

namespace cn::studio::qt {

void TileAtlasModel::setAtlas(const TileAtlas* atlas) {
    if ((!atlas && !atlas_) ||
        (atlas && atlas_ && atlas->first==atlas_->first && atlas->image==atlas_->image &&
         atlas->width==atlas_->width && atlas->height==atlas_->height && atlas->columns==atlas_->columns &&
         atlas->margin==atlas_->margin && atlas->spacing==atlas_->spacing && atlas->count==atlas_->count)) return;
    beginResetModel();
    image_={};
    atlas_.reset();
    if (atlas && atlas->columns>0 && atlas->width>0 && atlas->height>0) {
        atlas_=*atlas;
        image_.load(QString::fromStdU16String(atlas->image.u16string()));
    }
    endResetModel();
}

int TileAtlasModel::rowCount(const QModelIndex& parent) const { return atlas_ && !parent.isValid()?atlas_->count:0; }

QVariant TileAtlasModel::data(const QModelIndex& index,int role) const {
    if (!atlas_ || !index.isValid() || index.row()<0 || index.row()>=atlas_->count) return {};
    if (role==Qt::UserRole) return atlas_->first+index.row();
    if (role==Qt::ToolTipRole || role==Qt::AccessibleTextRole) return QString::number(atlas_->first+index.row());
    if (role!=Qt::DecorationRole || image_.isNull()) return {};
    const auto column=index.row()%atlas_->columns;
    const auto row=index.row()/atlas_->columns;
    const auto x=atlas_->margin+column*(atlas_->width+atlas_->spacing);
    const auto y=atlas_->margin+row*(atlas_->height+atlas_->spacing);
    return image_.copy(x,y,atlas_->width,atlas_->height).scaled(32,32,Qt::KeepAspectRatio,Qt::FastTransformation);
}

}
