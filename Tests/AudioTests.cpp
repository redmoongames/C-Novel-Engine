#include "Runtime/AudioSystem.hpp"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void writeClip(const std::filesystem::path& path) {
    // PCM, mono, 8-bit, 8 kHz, 800 samples (100 ms).
    constexpr unsigned char header[]{
        'R','I','F','F',68,3,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,64,31,0,0,64,31,0,0,1,0,8,0,'d','a','t','a',32,3,0,0
    };
    std::array<char,800> samples{};
    samples.fill(static_cast<char>(128));
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(header),sizeof(header));
    out.write(samples.data(),samples.size());
    require(bool(out),"Could not write Audio Source fixture");
}

void checkAudioSystem(const std::filesystem::path& path) {
    using CNovels::AudioSystem;
    using State = AudioSystem::State;
    using Reason = AudioSystem::PauseReason;
    AudioSystem audio;

    audio.playDialogue(path);
    audio.setPaused(Reason::Studio, true);
    audio.setPaused(Reason::GameMenu, true);
    audio.playDialogue(path);
    audio.playSource("radio", path, true, .5f);
    audio.playSource("menu", path, true, .5f, cn::AudioBus::Ui);
    const auto pausedAt = audio.sourceStatus("radio").loops;
    audio.setPaused(Reason::Studio, false);
    SDL_Delay(200);
    audio.update();
    require(audio.dialogueState() == State::Playing,"A replaced line must survive its predecessor's playback time");
    require(audio.sourceStatus("radio").loops == pausedAt,"Game pause must keep new sources paused after Studio resumes");
    require(audio.sourceStatus("menu").loops>0,"The UI bus must play while only the game menu is paused");

    audio.setPaused(Reason::GameMenu, false);
    const auto deadline = SDL_GetTicks()+2000;
    while (SDL_GetTicks()<deadline && (audio.dialogueState()!=State::Finished || audio.sourceStatus("radio").loops<=pausedAt))
        SDL_Delay(10);
    audio.update();
    require(audio.dialogueState() == State::Finished,"A resumed dialogue must complete naturally");
    require(audio.sourceStatus("radio").loops > pausedAt,"A resumed source must continue looping");
    audio.stopDialogue();
    require(audio.dialogueState() == State::Stopped,"The next unvoiced line must not inherit the previous line's finish");

    auto missing = path;
    missing += ".missing";
    audio.playSource("radio", missing, true, .5f);
    require(audio.sourceStatus("radio").state == State::Playing,"Failed replacement must leave its source playing");
    audio.stopSource("radio");
    require(audio.sourceStatus("radio").state == State::Stopped,"Explicit source stop must be observable");
    audio.playDialogue(missing);
    require(audio.dialogueState() == State::Failed,"A dialogue that could not start must report failure");

    audio.setPaused(Reason::Studio, true);
    audio.playSource("radio", path, true, .5f);
    audio.playDialogue(path);
    audio.unloadScene();
    require(audio.sourceStatus("radio").state == State::Idle,"Scene unload must discard its source IDs");
    require(audio.dialogueState() == State::SceneUnloaded,"Scene unload must end the current dialogue");
    audio.playSource("radio", path, true, .5f);
    SDL_Delay(150);
    require(audio.sourceStatus("radio").loops == 0,"A new scene reusing an ID must respect the current pause state");
}
}

int main(int argc, char** argv) {
    if (argc!=3) return 1;
    try {
        writeClip(argv[1]);
        checkAudioSystem(argv[1]);
        CNovels::AudioMixer mixer;
        auto once=mixer.play(argv[1]);
        auto loop=mixer.play(argv[1],true);
        require(once && loop,"Both Audio Sources must start");
        const auto deadline=SDL_GetTicks()+3000;
        while (SDL_GetTicks()<deadline && (once->playing() || loop->loops()<3)) SDL_Delay(10);
        require(!once->playing() && once->loops()==0,"One shot should finish without refilling");
        require(loop->loops()>=3,"Looping audio should refill beyond its first play");
        auto otherLoop=mixer.play(argv[1],true,.5f);
        require(otherLoop && otherLoop->playing(),"A second looping source must start on the same mixer");
        loop->setPaused(true);
        const auto pausedAt=loop->loops();
        const auto otherAt=otherLoop->loops();
        const auto otherDeadline=SDL_GetTicks()+1000;
        while (SDL_GetTicks()<otherDeadline && otherLoop->loops()==otherAt) SDL_Delay(10);
        require(otherLoop->loops()>otherAt,"Pausing one Audio Source must leave the other playing");
        require(loop->loops()==pausedAt,"Pausing an Audio Source must stop consumption of its loop");
        loop->setPaused(false);
        const auto resumeDeadline=SDL_GetTicks()+1000;
        while (SDL_GetTicks()<resumeDeadline && loop->loops()==pausedAt) SDL_Delay(10);
        require(loop->loops()>pausedAt,"Resuming an Audio Source must continue the existing stream");
        auto music=mixer.playMusic(argv[1],.5f,false);
        require(music && music->playing(),"A music track must start");
        SDL_Delay(300);
        require(music->playing(),"Music must loop past the WAV duration");
        for (const auto* name:{"tone.ogg","tone.flac"}) {
            const auto compressed=std::filesystem::path(argv[2])/name;
            auto effect=mixer.play(compressed);
            require(effect && effect->playing(),"A compressed effect must start");
            auto track=mixer.playMusic(compressed,.4f,false,{100,1000});
            require(track && track->playing(),"A compressed track with loop points must start");
            const auto loopDeadline=SDL_GetTicks()+1200;
            while (SDL_GetTicks()<loopDeadline && (effect->playing() || track->loops()<3)) SDL_Delay(10);
            require(!effect->playing(),"A compressed effect must finish");
            require(track->playing() && track->loops()>=3,"Compressed music must decode across loop points");
            require(!mixer.playMusic(compressed,.4f,false,{100,10000000}),"Loop end must be inside the audio");
        }
    } catch (const std::exception& error) {
        SDL_Quit();
        std::cerr << error.what() << '\n';
        return 1;
    }
    SDL_Quit();
    return 0;
}
