#pragma once

#include <SDL3/SDL.h>

#include <filesystem>
#include <functional>
#include <set>

namespace CNovels {

class PreviewHost {
public:
    explicit PreviewHost(std::filesystem::path session);
    void draw(SDL_Renderer* renderer,Uint64 now);
    void read(bool paused,const std::function<void(const SDL_Event&)>& dispatch);
    bool held(SDL_Scancode key) const { return keys_.contains(key); }
    void clearKeys() { keys_.clear(); }

private:
    std::filesystem::path session_;
    std::set<SDL_Scancode> keys_;
    Uint64 nextFrame_=0;
    unsigned nextPacket_=0;
};

}
