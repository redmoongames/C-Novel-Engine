#pragma once

#include <SDL3/SDL.h>

#include <filesystem>
#include <functional>
#include <set>
#include <span>

#ifndef _WIN32
#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#endif

namespace cn { struct FrameProfile; }

namespace CNovels {

class PreviewHost {
public:
    explicit PreviewHost(std::filesystem::path session);
    ~PreviewHost();
    PreviewHost(const PreviewHost&)=delete;
    PreviewHost& operator=(const PreviewHost&)=delete;
    void draw(SDL_Renderer* renderer,Uint64 now,cn::FrameProfile* profile=nullptr);
    void flushFrames();
    void mergeFrameProfile(std::span<cn::FrameProfile> frames);
    void read(bool paused,const std::function<void(const SDL_Event&)>& dispatch);
    bool held(SDL_Scancode key) const { return keys_.contains(key); }
    void clearKeys() { keys_.clear(); }

private:
#ifndef _WIN32
    struct FramePacket {
        std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> bytes{nullptr,SDL_CloseIO};
        std::array<unsigned char,16> header{};
        const char* data=nullptr;
        std::size_t length=0,headerSize=0,offset=0;
        Uint64 profileFrame=0;
    };

    void sendFrames();
    std::optional<FramePacket> partialFrame_,latestFrame_;
    std::unordered_map<Uint64,double> writeTimes_;
    std::mutex outputMutex_;
    std::condition_variable outputReady_;
    std::thread writer_;
    bool stopping_=false,writeFailed_=false;
    int stdoutFlags_=0;
#ifdef __APPLE__
    int stdoutNoSignal_=-1;
#endif
#endif
    std::filesystem::path session_;
    std::set<SDL_Scancode> keys_;
    Uint64 nextFrame_=0;
    unsigned nextPacket_=0;
};

}
