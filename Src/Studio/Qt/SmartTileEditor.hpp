#pragma once

#include "World/Map2D.hpp"

class QWidget;

namespace cn::studio::qt {

std::optional<std::uint32_t> pickAtlasTile(QWidget* parent,const std::vector<TileAtlas>& atlases,std::uint32_t current);
std::optional<Json> editSmartTile(QWidget* parent,const std::vector<TileAtlas>& atlases,
                                 std::uint32_t base,Json component);

}
