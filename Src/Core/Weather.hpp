#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

using EffectColor=std::array<std::uint8_t,4>;
EffectColor readEffectColor(const Json& value);

struct Weather {
    enum class Kind { Clear, Rain, Snow };
    Kind kind;
    float rate,wind;
    EffectColor fog;
    std::vector<std::string> phases;
};

struct ParticleBurst {
    int count;
    float lifetime,speed,gravity;
    EffectColor color;
    float size=2.f;
};

Weather readWeather(const Json& scene);
ParticleBurst readParticleBurst(const Json& action);

}
