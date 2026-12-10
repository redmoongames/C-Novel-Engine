#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn {

struct TileChunkLayer {
    std::string name;
    int size;
    bool foreground;
    std::map<std::pair<int,int>,fs::path> paths;
};

std::vector<TileChunkLayer> readTileChunkLayers(const Project& project,const Json& map);
std::vector<std::uint32_t> readTileChunk(const fs::path& path,int size);

}
