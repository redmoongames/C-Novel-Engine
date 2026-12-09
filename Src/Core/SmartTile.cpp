#include "Core/SmartTile.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace cn {
namespace {
template<class Enum,std::size_t Size>
Enum choice(const Json& value,const std::array<const char*,Size>& names) {
    const auto& text=value.get_ref<const std::string&>();
    const auto found=std::ranges::find(names,text);
    if (found==names.end()) throw std::runtime_error("Неизвестное значение Smart Tile 2D: "+text);
    return static_cast<Enum>(found-names.begin());
}
}

std::uint32_t readTileGid(const Json& value,bool allowFlags) {
    const auto maximum=allowFlags?std::numeric_limits<std::uint32_t>::max():tileGidMask;
    if (!value.is_number_integer() || value<1 || value>maximum ||
        (value.get<std::uint32_t>()&tileGidMask)==0)
        throw std::runtime_error("Недопустимый номер тайла в атласе");
    return value.get<std::uint32_t>();
}

SmartTile readSmartTile(const Json& data) {
    SmartTile result;
    result.enabled=data.value("enabled",true);
    result.group=data.value("group",std::string{});
    const auto rules=data.find("rules");
    if (rules==data.end()) return result;
    if (!rules->is_array() || rules->size()>maxSmartRules)
        throw std::runtime_error("Smart Tile 2D: недопустимый список правил");
    for (const auto& source:*rules) {
        SmartTileRule rule;
        const auto& neighbors=source.at("neighbors");
        if (!neighbors.is_array() || neighbors.size()!=rule.neighbors.size())
            throw std::runtime_error("Правилу Smart Tile 2D требуется восемь условий для соседей");
        std::ranges::transform(neighbors,rule.neighbors.begin(),[](const Json& value){
            return choice<SmartNeighbor>(value,smartNeighborNames);
        });
        rule.output=choice<SmartOutput>(source.at("output"),smartOutputNames);
        const auto& frames=source.at("frames");
        if (!frames.is_array() || frames.empty() || frames.size()>maxSmartFrames ||
            (rule.output==SmartOutput::Fixed && frames.size()!=1))
            throw std::runtime_error("Smart Tile 2D: недопустимое количество кадров");
        for (const auto& frame:frames) rule.frames.push_back(readTileGid(frame));
        if (rule.output==SmartOutput::Animation) {
            const auto speed=source.value("fps",Json(8));
            if (!speed.is_number_integer() || speed<1 || speed>maxSmartFps)
                throw std::runtime_error("Smart Tile 2D: недопустимая частота кадров");
            rule.fps=speed.get<unsigned>();
        }
        result.rules.push_back(std::move(rule));
    }
    return result;
}
}
