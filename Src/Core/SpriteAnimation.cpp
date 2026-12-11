#include "Core/SpriteAnimation.hpp"
#include "Core/GameClock.hpp"

#include <cmath>
#include <stdexcept>

namespace cn {
namespace {

template<std::size_t N>
std::array<float,N> numbers(const Json& value) {
    if (!value.is_array() || value.size()!=N) throw std::runtime_error("Invalid animation layer vector size");
    std::array<float,N> result{};
    for (std::size_t i=0;i<N;++i) {
        if (!value.at(i).is_number()) throw std::runtime_error("Animation layer coordinates must be numbers");
        result[i]=value.at(i).get<float>();
        if (!std::isfinite(result[i]) || std::abs(result[i])>65536.f)
            throw std::runtime_error("Animation layer coordinate is outside the supported range");
    }
    return result;
}

}

SpriteAnimation readSpriteAnimation(const Project& project,const Json& node) {
    const auto type=sceneObjectType(node);
    if (type!="Player" && (type!="Object" || node.contains("health") || node.contains("spawner") ||
        node.contains("tile") || node.contains("tileLayer")))
        throw std::runtime_error("Animation needs a Player or a regular Object");
    const auto& data=node.at("animation");
    SpriteAnimation animation{data.value("initial",std::string{}),{}};
    const auto& clips=data.at("clips");
    if (!clips.is_object() || clips.empty() || clips.size()>64)
        throw std::runtime_error("Animation needs 1 to 64 named clips");
    for (const auto& [id,clip]:clips.items()) {
        const auto& frames=clip.at("frames");
        if (id.empty() || !frames.is_array() || frames.empty() || frames.size()>256)
            throw std::runtime_error("Animation clip needs a name and 1 to 256 frames");
        SpriteAnimationClip output{clip.value("loop",false),{}};
        for (const auto& frame:frames) {
            const auto duration=frame.value("seconds",.1);
            if (!(duration>=1./simulationTicksPerSecond && duration<=60.))
                throw std::runtime_error("Animation frame seconds must be between one tick and 60");
            SpriteAnimationFrame parsed{static_cast<unsigned>(std::lround(duration*simulationTicksPerSecond)),{},
                                       frame.value("event",std::string{}),frame.value("payload",Json(nullptr)),
                                       frame.value("immediate",false)};
            const auto& layers=frame.at("layers");
            if (!layers.is_array() || layers.size()>16)
                throw std::runtime_error("Animation frame supports up to 16 layers");
            for (const auto& layer:layers) {
                SpriteFrameLayer sprite;
                sprite.asset=project.asset(layer.at("asset").get<std::string>());
                if (!fs::is_regular_file(sprite.asset)) throw std::runtime_error("Animation layer image is missing");
                sprite.size=numbers<2>(layer.at("size"));
                sprite.offset=numbers<2>(layer.value("offset",Json::array({-sprite.size[0]/2.f,-sprite.size[1]})));
                if (sprite.size[0]<=0.f || sprite.size[1]<=0.f) throw std::runtime_error("Animation layer needs positive size");
                if (const auto source=layer.find("source");source!=layer.end()) {
                    sprite.source=numbers<4>(*source);
                    if ((*sprite.source)[0]<0 || (*sprite.source)[1]<0 || (*sprite.source)[2]<=0 || (*sprite.source)[3]<=0)
                        throw std::runtime_error("Invalid animation atlas source rectangle");
                }
                parsed.layers.push_back(std::move(sprite));
            }
            output.frames.push_back(std::move(parsed));
        }
        animation.clips.emplace(id,std::move(output));
    }
    if (!animation.initial.empty() && !animation.clips.contains(animation.initial))
        throw std::runtime_error("Unknown initial animation clip "+animation.initial);
    return animation;
}

}
