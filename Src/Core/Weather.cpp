#include "Core/Weather.hpp"

#include <charconv>
#include <stdexcept>

namespace cn {

EffectColor readEffectColor(const Json& value) {
    const auto& text=value.get_ref<const std::string&>();
    if ((text.size()!=7 && text.size()!=9) || text.front()!='#')
        throw std::runtime_error("Effect color must be #RRGGBB or #RRGGBBAA");
    EffectColor result{0,0,0,255};
    for (std::size_t channel=0;channel<(text.size()-1)/2;++channel) {
        unsigned value=0;
        const auto* start=text.data()+1+2*channel;
        const auto parsed=std::from_chars(start,start+2,value,16);
        if (parsed.ec!=std::errc{} || parsed.ptr!=start+2)
            throw std::runtime_error("Invalid effect color");
        result[channel]=static_cast<std::uint8_t>(value);
    }
    return result;
}

Weather readWeather(const Json& scene) {
    const auto data=scene.value("weather",Json::object());
    const auto kind=data.value("kind",std::string{"clear"});
    using Kind=Weather::Kind;
    Weather weather{Kind::Clear,data.value("rate",100.f),data.value("wind",0.f),
                    readEffectColor(data.value("fog",Json("#00000000"))),
                    data.value("phases",std::vector<std::string>{})};
    if (kind=="rain") weather.kind=Kind::Rain;
    else if (kind=="snow") weather.kind=Kind::Snow;
    else if (kind!="clear") throw std::runtime_error("Weather kind must be clear, rain or snow");
    if (!(weather.rate>=0.f && weather.rate<=300.f && weather.wind>=-400.f && weather.wind<=400.f))
        throw std::runtime_error("Weather rate or wind is outside the supported range");
    return weather;
}

ParticleBurst readParticleBurst(const Json& action) {
    const auto count=action.value("count",Json(12));
    if (!count.is_number_integer() || count<1 || count>128)
        throw std::runtime_error("Particle count must be between 1 and 128");
    ParticleBurst burst{count.get<int>(),action.value("lifetime",.6f),action.value("speed",42.f),
                        action.value("gravity",60.f),readEffectColor(action.value("color",Json("#FFE5B3"))),
                        action.value("size",2.f)};
    if (!(burst.lifetime>=.05f && burst.lifetime<=5.f && burst.speed>=0.f && burst.speed<=500.f &&
          burst.gravity>=-1000.f && burst.gravity<=1000.f && burst.size>0.f && burst.size<=128.f))
        throw std::runtime_error("Invalid particle lifetime, speed, gravity or size");
    return burst;
}

}
