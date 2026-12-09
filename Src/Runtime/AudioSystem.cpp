#include "Runtime/AudioSystem.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_log.h>
#include <algorithm>
#include <cmath>

namespace CNovels {

AudioSystem::State AudioSystem::Playback::currentState() const {
    return voice && !voice->playing() ? State::Finished : state;
}

void AudioSystem::Playback::stop(State reason) {
    if (!voice && state != State::Finished) return;
    voice.reset();
    state = reason;
}

void AudioSystem::Playback::collectFinished() {
    if (voice && !voice->playing()) stop(State::Finished);
}

float AudioSystem::outputGain(cn::AudioBus bus, float gain) const {
    return gain * masterGain_ * busGains_[static_cast<std::size_t>(cn::AudioBus::Master)] *
           busGains_[static_cast<std::size_t>(bus)];
}

void AudioSystem::play(Playback& playback, const std::filesystem::path& path, cn::AudioBus bus, bool loop, float gain) {
    const auto effectiveGain = outputGain(bus, gain);
    const bool paused = studioPaused_ || (menuPaused_ && bus != cn::AudioBus::Ui);
    auto voice = bus == cn::AudioBus::Music ? mixer_.playMusic(path, effectiveGain, paused) :
                                             mixer_.play(path, loop, effectiveGain, paused);
    if (!voice) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not play audio %s: %s", path.string().c_str(), SDL_GetError());
        if (playback.currentState() != State::Playing) {
            playback.voice.reset();
            playback.state = State::Failed;
        }
        return;
    }
    playback.voice = std::move(voice);
    playback.state = State::Playing;
    playback.gain = gain;
    playback.bus = bus;
}

void AudioSystem::playSource(const std::string& id, const std::filesystem::path& path, bool loop, float gain, cn::AudioBus bus) {
    play(sources_[id], path, bus, loop, gain);
}

void AudioSystem::stopSource(std::string_view id) {
    if (const auto found = sources_.find(id); found != sources_.end()) found->second.stop(State::Stopped);
}

void AudioSystem::setSourceGain(std::string_view id, float gain) {
    if (const auto found = sources_.find(id); found != sources_.end() && found->second.voice) {
        found->second.gain = gain;
        found->second.voice->setGain(outputGain(found->second.bus, gain));
    }
}

AudioSystem::SourceStatus AudioSystem::sourceStatus(std::string_view id) const {
    const auto found = sources_.find(id);
    if (found == sources_.end()) return {};
    const auto& playback = found->second;
    return {playback.currentState(), playback.voice ? playback.voice->loops() : 0u};
}

void AudioSystem::playSceneSound(const std::filesystem::path& path) {
    play(sceneSound_, path, cn::AudioBus::Sfx);
}

void AudioSystem::playDialogue(const std::filesystem::path& path) {
    stopDialogue();
    play(dialogue_, path, cn::AudioBus::Voice);
}

void AudioSystem::stopDialogue() {
    dialogue_.stop(State::Stopped);
}

AudioSystem::State AudioSystem::dialogueState() const {
    return dialogue_.currentState();
}

void AudioSystem::transitionMusic(const std::filesystem::path& path, float fadeSeconds) {
    const auto target = path.lexically_normal();
    if (target == musicTarget_) return;
    if (!target.empty() && !music_.contains(target)) {
        MusicTrack track;
        play(track.playback, target, cn::AudioBus::Music, true, fadeSeconds > 0.f ? 0.f : 1.f);
        if (!track.playback.voice) return;
        music_.emplace(target, std::move(track));
    }
    musicTarget_ = target;
    for (auto& [asset, track] : music_) {
        track.from = track.playback.gain;
        track.to = asset == target ? 1.f : 0.f;
    }
    fadeDuration_ = fadeSeconds;
    fadeElapsed_ = 0.f;
    if (fadeDuration_ == 0.f) advanceMusic(0.f);
}

void AudioSystem::advanceMusic(float elapsed) {
    const float progress = fadeDuration_ > 0.f ? std::min((fadeElapsed_ += elapsed) / fadeDuration_, 1.f) : 1.f;
    for (auto& [path, track] : music_) {
        auto& playback = track.playback;
        playback.gain = std::lerp(track.from, track.to, progress);
        playback.voice->setGain(outputGain(playback.bus, playback.gain));
    }
    if (progress >= 1.f) {
        std::erase_if(music_, [](const auto& entry) { return entry.second.to == 0.f; });
        fadeDuration_ = 0.f;
    }
}

void AudioSystem::setPaused(PauseReason reason, bool paused) {
    auto& flag = reason == PauseReason::Studio ? studioPaused_ : menuPaused_;
    if (flag == paused) return;
    flag = paused;
    const bool nowPaused = studioPaused_ || menuPaused_;

    for (auto& [id, playback] : sources_)
        if (playback.voice) playback.voice->setPaused(playback.bus == cn::AudioBus::Ui ? studioPaused_ : nowPaused);
    if (sceneSound_.voice) sceneSound_.voice->setPaused(nowPaused);
    if (dialogue_.voice) dialogue_.voice->setPaused(nowPaused);
    for (auto& [path, track] : music_) track.playback.voice->setPaused(nowPaused);
}

void AudioSystem::setMasterGain(float gain) {
    masterGain_ = gain;
    refreshGains();
}

void AudioSystem::setBusGains(const cn::AudioBusGains& gains) {
    busGains_ = gains;
    refreshGains();
}

void AudioSystem::refreshGains() {
    const auto apply = [this](const Playback& playback) {
        if (playback.voice) playback.voice->setGain(outputGain(playback.bus, playback.gain));
    };
    for (const auto& [id, playback] : sources_) apply(playback);
    apply(sceneSound_);
    apply(dialogue_);
    for (const auto& [path, track] : music_) apply(track.playback);
}

void AudioSystem::unloadScene() {
    sources_.clear();
    sceneSound_.stop(State::SceneUnloaded);
    dialogue_.stop(State::SceneUnloaded);
}

void AudioSystem::update(float elapsed) {
    for (auto& [id, playback] : sources_) playback.collectFinished();
    sceneSound_.collectFinished();
    dialogue_.collectFinished();
    if (fadeDuration_ > 0.f && !studioPaused_ && !menuPaused_) advanceMusic(elapsed);
}

}
