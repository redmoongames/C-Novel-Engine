#include "Runtime/WorldEffects.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cn {
namespace {

constexpr std::size_t particleLimit=1024;
using Kind=Weather::Kind;

}

void WorldEffects::reset(std::uint32_t seed) {
    generator_.seed(seed);
    particles_.clear();
    weatherRemainder_=0.f;
}

float WorldEffects::random() {
    return std::generate_canonical<float,24>(generator_);
}

void WorldEffects::burst(SDL_FPoint origin,const ParticleBurst& definition) {
    for (int i=0;i<definition.count && particles_.size()<particleLimit;++i) {
        const auto angle=random()*2.f*std::numbers::pi_v<float>;
        const auto speed=definition.speed*(.4f+.6f*random());
        particles_.push_back({origin,{std::cos(angle)*speed,std::sin(angle)*speed},definition.gravity,
                              0.f,definition.lifetime,definition.color,Kind::Clear,definition.size});
    }
}

void WorldEffects::step(float dt,const Weather* weather,int width,int height) {
    std::erase_if(particles_,[&](const auto& particle) {
        return particle.age>=particle.lifetime ||
            (particle.kind!=Kind::Clear && (!weather || particle.kind!=weather->kind ||
             particle.point.y>height+16.f));
    });
    for (auto& particle:particles_) {
        particle.age+=dt;
        particle.velocity.y+=particle.gravity*dt;
        particle.point.x+=particle.velocity.x*dt;
        particle.point.y+=particle.velocity.y*dt;
        if (particle.kind==Kind::Clear) continue;
        if (particle.point.x<0.f) particle.point.x+=width;
        if (particle.point.x>=width) particle.point.x-=width;
    }
    if (!weather || weather->kind==Kind::Clear) return;
    weatherRemainder_+=dt*weather->rate;
    const auto count=static_cast<int>(weatherRemainder_);
    weatherRemainder_-=count;
    const bool rain=weather->kind==Kind::Rain;
    for (int i=0;i<count && particles_.size()<particleLimit;++i) {
        const auto speed=rain?280.f+random()*90.f:32.f+random()*25.f;
        particles_.push_back({{random()*width,-10.f},{weather->wind,speed},0.f,0.f,(height+28.f)/speed,
            rain?EffectColor{164,192,226,155}:EffectColor{235,241,247,215},weather->kind});
    }
}

void WorldEffects::draw(SDL_Renderer* renderer,const Weather* weather,SDL_FPoint camera,int width,int height) const {
    if (particles_.empty() && (!weather || weather->fog[3]==0)) return;
    SDL_BlendMode previous=SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(renderer,&previous);
    SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
    if (weather && weather->fog[3]) {
        const auto& ink=weather->fog;
        SDL_SetRenderDrawColor(renderer,ink[0],ink[1],ink[2],ink[3]);
        const SDL_FRect bounds{0.f,0.f,float(width),float(height)};
        SDL_RenderFillRect(renderer,&bounds);
    }
    for (const auto& particle:particles_) {
        if (particle.kind!=Kind::Clear && (!weather || particle.kind!=weather->kind)) continue;
        auto point=particle.point;
        float opacity=1.f;
        if (particle.kind==Kind::Clear) {
            point.x-=camera.x;
            point.y-=camera.y;
            opacity=std::max(0.f,1.f-particle.age/particle.lifetime);
        }
        const auto& ink=particle.color;
        SDL_SetRenderDrawColor(renderer,ink[0],ink[1],ink[2],static_cast<Uint8>(ink[3]*opacity));
        if (particle.kind==Kind::Rain)
            SDL_RenderLine(renderer,point.x,point.y,point.x-particle.velocity.x*.03f,point.y-particle.velocity.y*.03f);
        else {
            const SDL_FRect flake{point.x,point.y,particle.size,particle.size};
            SDL_RenderFillRect(renderer,&flake);
        }
    }
    SDL_SetRenderDrawBlendMode(renderer,previous);
}

}
