#include "Player/Audio.hpp"

#include <SDL3/SDL_init.h>
#include <limits>

namespace CNovels {

std::unique_ptr<AudioVoice> AudioVoice::play(const std::filesystem::path& path, bool loop, float gain) {
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return {};
    SDL_AudioSpec format;
    Uint8* buffer = nullptr;
    Uint32 size = 0;
    if (!SDL_LoadWAV(path.string().c_str(), &format, &buffer, &size)) return {};

    auto voice = std::make_unique<AudioVoice>();
    voice->samples_.reset(buffer);
    if (!size || size > std::numeric_limits<int>::max()) return {};
    voice->size_ = static_cast<int>(size);
    auto* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr);
    if (!stream) return {};
    voice->stream_.reset(stream);
    voice->setGain(gain);
    if (!SDL_PutAudioStreamData(stream, voice->samples_.get(), voice->size_)) return {};
    if (loop) {
        if (!SDL_SetAudioStreamGetCallback(stream, refill, voice.get())) return {};
    } else {
        if (!SDL_FlushAudioStream(stream)) return {};
        voice->samples_.reset();
    }
    if (!SDL_ResumeAudioStreamDevice(stream)) return {};
    return voice;
}

bool AudioVoice::playing() const {
    return SDL_GetAudioStreamQueued(stream_.get()) > 0 || SDL_GetAudioStreamAvailable(stream_.get()) > 0;
}

void AudioVoice::setPaused(bool paused) {
    if (paused) SDL_PauseAudioStreamDevice(stream_.get());
    else SDL_ResumeAudioStreamDevice(stream_.get());
}

void AudioVoice::setGain(float gain) {
    if (gain != gain_ && SDL_SetAudioStreamGain(stream_.get(), gain)) gain_ = gain;
}

void SDLCALL AudioVoice::refill(void* userdata, SDL_AudioStream* stream, int additional, int) {
    auto& voice = *static_cast<AudioVoice*>(userdata);
    while (additional > 0 && SDL_PutAudioStreamData(stream, voice.samples_.get(), voice.size_)) {
        additional -= voice.size_;
        voice.loops_.fetch_add(1, std::memory_order_relaxed);
    }
}

}
