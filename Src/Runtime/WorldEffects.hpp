#pragma once

#include "Core/Weather.hpp"

#include <SDL3/SDL_render.h>
#include <random>

namespace cn {

class WorldEffects {
public:
    void reset(std::uint32_t seed);
    void burst(SDL_FPoint origin,const ParticleBurst& definition);
    void step(float dt,const Weather* weather,int width,int height);
    void draw(SDL_Renderer* renderer,const Weather* weather,SDL_FPoint camera,int width,int height) const;
    std::size_t count() const { return particles_.size(); }

private:
    struct Particle {
        SDL_FPoint point,velocity;
        float gravity,age,lifetime;
        EffectColor color;
        Weather::Kind kind;
        float size=2.f;
    };
    float random();
    std::mt19937 generator_;
    std::vector<Particle> particles_;
    float weatherRemainder_=0.f;
};

}
