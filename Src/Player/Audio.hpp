#pragma once

#include <SDL3/SDL_audio.h>
#include <atomic>
#include <filesystem>
#include <memory>

namespace CNovels {

class AudioVoice {
public:
    static std::unique_ptr<AudioVoice> play(const std::filesystem::path& path, bool loop = false, float gain = 1.f);
    bool playing() const;
    unsigned loops() const { return loops_.load(std::memory_order_relaxed); }
    void setGain(float gain);
    void setPaused(bool paused);

private:
    static void SDLCALL refill(void* userdata, SDL_AudioStream* stream, int additional, int total);

    std::unique_ptr<Uint8, decltype(&SDL_free)> samples_{nullptr, SDL_free};
    int size_ = 0;
    std::atomic<unsigned> loops_{0};
    // SDL stops the callback before releasing the stream. Keep the samples alive until then.
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream_{nullptr, SDL_DestroyAudioStream};
    float gain_ = 1.f;
};

}
