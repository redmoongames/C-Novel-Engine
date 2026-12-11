#include "Runtime/Audio.hpp"
#include "Runtime/AudioCodecs.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#ifdef CNE_SDL_MIXER_PROTOTYPE
#include <SDL3/SDL_iostream.h>
#include <SDL3_mixer/SDL_mixer.h>
#endif
#include <algorithm>
#include <limits>
#include <vector>

namespace CNovels {

struct AudioClip {
    SDL_AudioSpec format;
    std::unique_ptr<Uint8, decltype(&SDL_free)> samples;
    int size;
};

namespace {

bool wavFile(const std::filesystem::path& path) {
    auto extension=path.extension().string();
    std::ranges::transform(extension,extension.begin(),[](unsigned char value) {
        return value>='A' && value<='Z'?char(value-'A'+'a'):char(value);
    });
    return extension==".wav";
}

bool validLoop(const cn::AudioLoop& loop,std::uint64_t total) {
    const auto end=loop.endFrame.value_or(total);
    return (loop.startFrame<end && end<=total) || SDL_SetError("Loop points are outside the decoded audio");
}

}

AudioMixer::~AudioMixer() {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (mixer_) MIX_DestroyMixer(mixer_);
    if (initialized_) MIX_Quit();
#endif
}

AudioVoice::~AudioVoice() {
    stopDecoder_.store(true,std::memory_order_relaxed);
    if (decoder_.joinable()) decoder_.join();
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
    std::unique_ptr<Uint8, decltype(&SDL_free)> samples(nullptr,SDL_free);
    if (wavFile(path)) {
        const auto name=path.u8string();
        const std::string utf8(name.begin(),name.end());
        if (!SDL_LoadWAV(utf8.c_str(),&format,&buffer,&size)) return {};
        samples.reset(buffer);
    } else {
        auto decoder=CompressedAudio::open(path);
        if (!decoder) return {};
        format=decoder->format();
        const auto frameSize=SDL_AUDIO_FRAMESIZE(format);
        constexpr unsigned maximumDecoded=128*1024*1024;
        if (decoder->length()>maximumDecoded/frameSize) {
            SDL_SetError("A decoded audio clip cannot exceed 128 MiB");
            return {};
        }
        size=static_cast<Uint32>(decoder->length()*frameSize);
        samples.reset(static_cast<Uint8*>(SDL_malloc(size)));
        if (!samples) return {};
        auto* pcm=reinterpret_cast<Sint16*>(samples.get());
        auto remaining=static_cast<int>(decoder->length());
        while (remaining>0) {
            const auto decoded=decoder->read(pcm,std::min(remaining,4096));
            if (decoded<=0) break;
            pcm+=decoded*format.channels;
            remaining-=decoded;
        }
        size-=static_cast<Uint32>(remaining)*frameSize;
    }
    if (!size || size > std::numeric_limits<int>::max()) {
        SDL_SetError("Invalid audio sample data size");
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

bool AudioMixer::attachStream(AudioVoice& voice,const SDL_AudioSpec& format) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    voice.stream_.reset(SDL_CreateAudioStream(&format,&format));
    if (!voice.stream_) return false;
    voice.track_=MIX_CreateTrack(mixer_);
    return voice.track_ && MIX_SetTrackAudioStream(voice.track_,voice.stream_.get());
#else
    voice.stream_.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&format,nullptr,nullptr));
    return bool(voice.stream_);
#endif
}

std::unique_ptr<AudioVoice> AudioMixer::play(const std::filesystem::path& path,bool loop,float gain,bool paused,
                                            const cn::AudioLoop& points) {
    if (!ready()) return {};
    auto clip=loadClip(path);
    if (!clip) return {};
    int introBytes=clip->size;
    const auto frameSize=SDL_AUDIO_FRAMESIZE(clip->format);
    const auto total=std::uint64_t(clip->size)/frameSize;
    if (loop) {
        if (!validLoop(points,total)) return {};
        introBytes=static_cast<int>(points.endFrame.value_or(total)*frameSize);
    }
    auto voice=std::make_unique<AudioVoice>();
    if (!attachStream(*voice,clip->format)) return {};
    auto* stream=voice->stream_.get();
    voice->setGain(gain);
    if (!SDL_PutAudioStreamData(stream,clip->samples.get(),introBytes)) return {};
    if (loop) {
        voice->loopOffset_=static_cast<int>(points.startFrame*frameSize);
        voice->loopBytes_=introBytes-voice->loopOffset_;
        voice->loopClip_ = std::move(clip);
        if (!SDL_SetAudioStreamGetCallback(stream, AudioVoice::refill, voice.get())) return {};
    } else if (!SDL_FlushAudioStream(stream)) return {};
    if (!startTrack(*voice, paused)) return {};
    return voice;
}

std::unique_ptr<AudioVoice> AudioMixer::streamMusic(const std::filesystem::path& path,float gain,bool paused,
                                                  const cn::AudioLoop& points) {
    if (!ready()) return {};
    auto reader=CompressedAudio::open(path);
    if (!reader || !validLoop(points,reader->length())) return {};
    const auto end=points.endFrame.value_or(reader->length());
    const auto start=points.startFrame;
    const auto spec=reader->format();
    constexpr int blockFrames=4096;
    const auto queueLimit=4*blockFrames*int(SDL_AUDIO_FRAMESIZE(spec));
    auto voice=std::make_unique<AudioVoice>();
    if (!attachStream(*voice,spec)) return {};
    voice->setGain(gain);
    auto refill=[reader=std::move(reader),samples=std::vector<Sint16>(blockFrames*spec.channels),position=std::uint64_t{0},
                 start,end,spec](AudioVoice& voice) mutable {
        if (position==end) {
            if (!reader->seek(start)) return false;
            position=start;
            voice.loops_.fetch_add(1,std::memory_order_relaxed);
        }
        const auto frames=reader->read(samples.data(),static_cast<int>(std::min<std::uint64_t>(blockFrames,end-position)));
        if (frames<=0) return false;
        position+=frames;
        return SDL_PutAudioStreamData(voice.stream_.get(),samples.data(),frames*int(SDL_AUDIO_FRAMESIZE(spec)));
    };
    for (int batch=0;batch<32 && SDL_GetAudioStreamQueued(voice->stream_.get())<queueLimit;++batch)
        if (!refill(*voice)) return {};
    if (!startTrack(*voice,paused)) return {};
    voice->decoder_=std::thread([target=voice.get(),pump=std::move(refill),queueLimit]() mutable {
        while (!target->stopDecoder_.load(std::memory_order_relaxed)) {
            const auto queued=SDL_GetAudioStreamQueued(target->stream_.get());
            if (queued<0) break;
            if (queued<queueLimit) {
                if (!pump(*target)) break;
            } else SDL_Delay(5);
        }
        SDL_FlushAudioStream(target->stream_.get());
    });
    return voice;
}

std::unique_ptr<AudioVoice> AudioMixer::playMusic(const std::filesystem::path& path,float gain,bool paused,
                                                const cn::AudioLoop& points) {
    if (!wavFile(path)) return streamMusic(path,gain,paused,points);
#ifdef CNE_SDL_MIXER_PROTOTYPE
    if (points!=cn::AudioLoop{}) return play(path,true,gain,paused,points);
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
    return play(path,true,gain,paused,points);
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

void AudioVoice::setPitch(float ratio) {
#ifdef CNE_SDL_MIXER_PROTOTYPE
    MIX_SetTrackFrequencyRatio(track_,ratio);
#else
    SDL_SetAudioStreamFrequencyRatio(stream_.get(),ratio);
#endif
}

void SDLCALL AudioVoice::refill(void* userdata, SDL_AudioStream* stream, int additional, int) {
    auto& voice = *static_cast<AudioVoice*>(userdata);
    const auto& clip = *voice.loopClip_;
    while (additional > 0 && SDL_PutAudioStreamData(stream,clip.samples.get()+voice.loopOffset_,voice.loopBytes_)) {
        additional -= voice.loopBytes_;
        voice.loops_.fetch_add(1, std::memory_order_relaxed);
    }
}

}
