#pragma once

#include "Core/Project.hpp"

#include <array>
#include <map>

namespace cn {

struct SpriteFrameLayer {
    fs::path asset;
    std::array<float,2> offset{},size{};
    std::optional<std::array<float,4>> source;
};

struct SpriteAnimationFrame {
    unsigned ticks;
    std::vector<SpriteFrameLayer> layers;
    std::string event;
    Json payload;
    bool immediate=false;
};

struct SpriteAnimationClip {
    bool loop;
    std::vector<SpriteAnimationFrame> frames;
};

struct SpriteAnimation {
    std::string initial;
    std::map<std::string,SpriteAnimationClip,std::less<>> clips;
};

SpriteAnimation readSpriteAnimation(const Project& project,const Json& node);

}
