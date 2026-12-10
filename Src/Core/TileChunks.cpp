#include "Core/TileChunks.hpp"
#include "Core/SmartTile.hpp"

namespace cn {

std::vector<TileChunkLayer> readTileChunkLayers(const Project& project,const Json& map) {
    std::vector<TileChunkLayer> result;
    const auto layers=map.value("chunkLayers",Json::array());
    if (!layers.is_array() || layers.size()>16) throw std::runtime_error("Map supports up to 16 streamed tile layers");
    for (const auto& layer:layers) {
        const auto size=layer.value("chunkSize",Json(32));
        if (!size.is_number_integer() || size<16 || size>128)
            throw std::runtime_error("Tile chunk size must be an integer in [16,128]");
        TileChunkLayer entry{layer.at("name").get<std::string>(),size.get<int>(),layer.value("foreground",false),{}};
        const auto& chunks=layer.at("chunks");
        if (entry.name.empty() || entry.name=="floor" || entry.name=="walls" ||
            !chunks.is_array() || chunks.size()>65536)
            throw std::runtime_error("Streamed layer needs a name and a chunk list");
        for (const auto& chunk:chunks) {
            const auto& x=chunk.at("x");
            const auto& y=chunk.at("y");
            if (!x.is_number_integer() || !y.is_number_integer() || x<0 || y<0 || x>1023 || y>1023)
                throw std::runtime_error("Invalid tile chunk grid coordinate");
            const auto path=project.asset(chunk.at("asset").get<std::string>());
            if (!fs::is_regular_file(path) || !entry.paths.emplace(std::pair{x.get<int>(),y.get<int>()},path).second)
                throw std::runtime_error("Missing or duplicate tile chunk "+path.filename().string());
        }
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<std::uint32_t> readTileChunk(const fs::path& path,int size) {
    if (fs::file_size(path)>std::uintmax_t(size)*size*24+64)
        throw std::runtime_error("Tile chunk file exceeds its supported size");
    const auto data=readJson(path);
    if (!data.is_array() || data.size()!=std::size_t(size)*size)
        throw std::runtime_error("Tile chunk must contain chunkSize × chunkSize GIDs: "+path.filename().string());
    std::vector<std::uint32_t> tiles;
    tiles.reserve(data.size());
    for (const auto& cell:data) tiles.push_back(cell.is_number_integer() && cell==0?0:readTileGid(cell,true));
    return tiles;
}

}
