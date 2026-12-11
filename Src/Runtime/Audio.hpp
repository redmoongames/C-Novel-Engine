#pragma once

#include "Core/AudioSettings.hpp"

#include <SDL3/SDL_audio.h>
#include <atomic>
#include <deque>
#include <filesystem>
#include <memory>
#include <thread>

struct MIX_Mixer;
struct MIX_Track;

namespace CNovels {

struct AudioClip;

class AudioVoice {
public:
    ~AudioVoice();
    bool playing() const;
    unsigned loops() const { return loops_.load(std::memory_order_relaxed); }
    void setGain(float gain);
    void setPitch(float ratio);
    void setPaused(bool paused);

private:
    friend class AudioMixer;
    static void SDLCALL refill(void* userdata, SDL_AudioStream* stream, int additional, int total);

    std::shared_ptr<const AudioClip> loopClip_;
    int loopOffset_=0,loopBytes_=0;
    std::atomic<unsigned> loops_{0};
    // SDL stops the callback before releasing the stream. Keep the samples alive until then.
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream_{nullptr, SDL_DestroyAudioStream};
    MIX_Track* track_ = nullptr;
    float gain_ = 1.f;
    std::atomic<bool> stopDecoder_{false};
    std::thread decoder_;
};

class AudioMixer {
public:
    AudioMixer() = default;
    ~AudioMixer();
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    std::unique_ptr<AudioVoice> play(const std::filesystem::path& path,bool loop=false,float gain=1.f,bool paused=false,
                                     const cn::AudioLoop& points={});
    std::unique_ptr<AudioVoice> playMusic(const std::filesystem::path& path,float gain,bool paused,const cn::AudioLoop& points={});

private:
    struct CachedClip {
        std::filesystem::path path;
        std::filesystem::file_time_type modified;
        std::shared_ptr<const AudioClip> clip;
    };
    std::shared_ptr<const AudioClip> loadClip(const std::filesystem::path& path);
    bool ready();
    bool startTrack(AudioVoice& voice, bool paused, SDL_PropertiesID options = 0);
    bool attachStream(AudioVoice& voice,const SDL_AudioSpec& format);
    std::unique_ptr<AudioVoice> streamMusic(const std::filesystem::path& path,float gain,bool paused,const cn::AudioLoop& points);

    std::deque<CachedClip> clips_;
    MIX_Mixer* mixer_ = nullptr;
    bool initialized_ = false;
};

}
