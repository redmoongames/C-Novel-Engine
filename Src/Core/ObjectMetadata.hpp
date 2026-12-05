#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

using LayerMask = std::uint32_t;
inline constexpr LayerMask allLayers = ~LayerMask{0};
inline constexpr int firstUserLayer = 8;
inline constexpr int layerCount = 32;

struct ObjectMetadata {
    std::vector<std::string> tags;
    std::array<std::string, layerCount> layers;
};

ObjectMetadata objectMetadata(const Json& manifest);
std::string objectTag(const Json& object);
int objectLayer(const Json& object);
LayerMask layerBit(int layer);
LayerMask readLayerMask(const Json& node, const char* key);
std::vector<const Json*> findObjectsWithTag(const Json& nodes, std::string_view tag);

}
