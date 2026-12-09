#pragma once

#include "Runtime/Audio.hpp"
#include "Core/AudioSettings.hpp"

#include <map>
#include <string>
#include <string_view>

namespace CNovels {

class AudioSystem {
public:
    enum class State { Idle, Playing, Finished, Stopped, SceneUnloaded, Failed };
    enum class PauseReason { Studio, GameMenu };

    struct SourceStatus {
        State state = State::Idle;
        unsigned loops = 0;
    };

    void playSource(const std::string& id, const std::filesystem::path& path, bool loop, float gain,
                    cn::AudioBus bus = cn::AudioBus::Sfx);
    void stopSource(std::string_view id);
    void setSourceGain(std::string_view id, float gain);
    SourceStatus sourceStatus(std::string_view id) const;

    void playSceneSound(const std::filesystem::path& path);
    void playDialogue(const std::filesystem::path& path);
    void stopDialogue();
    State dialogueState() const;

    void transitionMusic(const std::filesystem::path& path, float fadeSeconds);
    void setBusGains(const cn::AudioBusGains& gains);
    void setPaused(PauseReason reason, bool paused);
    void setMasterGain(float gain);
    void unloadScene();
    void update(float elapsed = 0.f);

private:
    struct Playback {
        std::unique_ptr<AudioVoice> voice;
        State state = State::Idle;
        float gain = 1.f;
        cn::AudioBus bus = cn::AudioBus::Sfx;

        State currentState() const;
        void stop(State reason);
        void collectFinished();
    };

    struct MusicTrack {
        Playback playback;
        float from = 0.f, to = 0.f;
    };

    void play(Playback& playback, const std::filesystem::path& path, cn::AudioBus bus,
              bool loop = false, float gain = 1.f);
    float outputGain(cn::AudioBus bus, float gain) const;
    void refreshGains();
    void advanceMusic(float elapsed);

    AudioMixer mixer_;
    std::map<std::string, Playback, std::less<>> sources_;
    Playback sceneSound_, dialogue_;
    std::map<std::filesystem::path, MusicTrack> music_;
    std::filesystem::path musicTarget_;
    float fadeDuration_ = 0.f, fadeElapsed_ = 0.f;
    cn::AudioBusGains busGains_{1.f, 1.f, 1.f, 1.f, 1.f};
    float masterGain_ = 1.f;
    bool studioPaused_ = false, menuPaused_ = false;
};

}
