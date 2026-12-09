#include "Runtime/Audio.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#ifdef CNE_SDL_MIXER_PROTOTYPE
#include <SDL3/SDL_iostream.h>
#include <SDL3_mixer/SDL_mixer.h>
#endif
#include <algorithm>
#include <limits>

namespace CNovels {

struct AudioClip {
    SDL_AudioSpec format;
    std::unique_ptr<Uint8, decltype(&SDL_free)> samples;
    int size;
};

AudioMixer::~AudioMixer() {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (mixer_) MIX_DestroyMixer(mixer_);
    if (initialized_) MIX_Quit();
#endif
}

AudioVoice::~AudioVoice() {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (track_) MIX_DestroyTrack(track_);
#endif
}

std::shared_ptr<const AudioClip> AudioMixer::loadClip(const std::filesystem::path& path) {
    constexpr int maxCachedClipBytes = 256 * 1024;
    constexpr std::size_t maxCachedClips = 64;
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(path, error);
    const auto cached = std::ranges::find(clips_, path, &CachedClip::path);
    if (cached != clips_.end()) {
        if (!error && cached->modified == modified) return cached->clip;
        clips_.erase(cached);
    }

    SDL_AudioSpec format;
    Uint8* buffer = nullptr;
    Uint32 size = 0;
    if (!SDL_LoadWAV(path.string().c_str(), &format, &buffer, &size)) return {};
    std::unique_ptr<Uint8, decltype(&SDL_free)> samples(buffer, SDL_free);
    if (!size || size > std::numeric_limits<int>::max()) {
        SDL_SetError("Invalid WAV sample data size");
        return {};
    }
    auto clip = std::make_shared<const AudioClip>(AudioClip{format, std::move(samples), static_cast<int>(size)});
    if (!error && clip->size <= maxCachedClipBytes) {
        if (clips_.size() == maxCachedClips) clips_.pop_front();
        clips_.push_back({path, modified, clip});
    }
    return clip;
}

bool AudioMixer::ready() {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (!initialized_) {
        if (!MIX_Init()) return false;
        initialized_ = true;
    }
    if (!mixer_) mixer_ = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    return mixer_ != nullptr;
#else
    return SDL_WasInit(SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO);
#endif
}

bool AudioMixer::startTrack(AudioVoice& voice, bool paused, SDL_PropertiesID options) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    // Keep an initially paused track out of the mix between start and pause.
    MIX_LockMixer(mixer_);
    const bool started = MIX_PlayTrack(voice.track_, options) && (!paused || MIX_PauseTrack(voice.track_));
    MIX_UnlockMixer(mixer_);
    return started;
#else
    return paused || SDL_ResumeAudioStreamDevice(voice.stream_.get());
#endif
}

std::unique_ptr<AudioVoice> AudioMixer::play(const std::filesystem::path& path, bool loop, float gain, bool paused) {
    if (!ready()) return {};
    auto clip = loadClip(path);
    if (!clip) return {};
    auto voice = std::make_unique<AudioVoice>();
#ifdef CNE_SDL_MIXER_PROTOTYPE
    auto* stream = SDL_CreateAudioStream(&clip->format, &clip->format);
    if (!stream) return {};
    voice->stream_.reset(stream);
    voice->track_ = MIX_CreateTrack(mixer_);
    if (!voice->track_ || !MIX_SetTrackAudioStream(voice->track_, stream)) return {};
#else
    auto* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &clip->format, nullptr, nullptr);
    if (!stream) return {};
    voice->stream_.reset(stream);
#endif
    voice->setGain(gain);
    if (!SDL_PutAudioStreamData(stream, clip->samples.get(), clip->size)) return {};
    if (loop) {
        voice->loopClip_ = std::move(clip);
        if (!SDL_SetAudioStreamGetCallback(stream, AudioVoice::refill, voice.get())) return {};
    } else if (!SDL_FlushAudioStream(stream)) return {};
    if (!startTrack(*voice, paused)) return {};
    return voice;
}

std::unique_ptr<AudioVoice> AudioMixer::playMusic(const std::filesystem::path& path, float gain, bool paused) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (!ready()) return {};
    auto voice = std::make_unique<AudioVoice>();
    voice->track_ = MIX_CreateTrack(mixer_);
    if (!voice->track_) return {};
    auto* file = SDL_IOFromFile(path.string().c_str(), "rb");
    if (!file || !MIX_SetTrackIOStream(voice->track_, file, true)) return {};
    voice->setGain(gain);

    const auto options = SDL_CreateProperties();
    if (!options) return {};
    const bool started = SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, -1) &&
                         startTrack(*voice, paused, options);
    SDL_DestroyProperties(options);
    if (!started) return {};
    return voice;
#else
    return play(path, true, gain, paused);
#endif
}

bool AudioVoice::playing() const {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    return MIX_TrackPlaying(track_) || MIX_TrackPaused(track_);
#else
    return SDL_GetAudioStreamQueued(stream_.get()) > 0 || SDL_GetAudioStreamAvailable(stream_.get()) > 0;
#endif
}

void AudioVoice::setPaused(bool paused) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (paused) MIX_PauseTrack(track_);
    else MIX_ResumeTrack(track_);
#else
    if (paused) SDL_PauseAudioStreamDevice(stream_.get());
    else SDL_ResumeAudioStreamDevice(stream_.get());
#endif
}

void AudioVoice::setGain(float gain) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (gain != gain_ && MIX_SetTrackGain(track_, gain)) gain_ = gain;
#else
    if (gain != gain_ && SDL_SetAudioStreamGain(stream_.get(), gain)) gain_ = gain;
#endif
}

void SDLCALL AudioVoice::refill(void* userdata, SDL_AudioStream* stream, int additional, int) {
    auto& voice = *static_cast<AudioVoice*>(userdata);
    const auto& clip = *voice.loopClip_;
    while (additional > 0 && SDL_PutAudioStreamData(stream, clip.samples.get(), clip.size)) {
        additional -= clip.size;
        voice.loops_.fetch_add(1, std::memory_order_relaxed);
    }
}

}
