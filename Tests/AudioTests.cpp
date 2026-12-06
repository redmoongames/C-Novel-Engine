#include "Player/Audio.hpp"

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
}

int main(int argc, char** argv) {
    if (argc!=2) return 1;
    try {
        writeClip(argv[1]);
        auto once=CNovels::AudioVoice::play(argv[1]);
        auto loop=CNovels::AudioVoice::play(argv[1],true);
        require(once && loop,"Both Audio Sources must start");
        const auto deadline=SDL_GetTicks()+3000;
        while (SDL_GetTicks()<deadline && (once->playing() || loop->loops()<3)) SDL_Delay(10);
        require(!once->playing() && once->loops()==0,"One shot should finish without refilling");
        require(loop->loops()>=3,"Looping audio should refill beyond its first play");
        loop->setPaused(true);
        const auto pausedAt=loop->loops();
        SDL_Delay(200);
        require(loop->loops()==pausedAt,"Pausing an Audio Source must stop consumption of its loop");
        loop->setPaused(false);
        const auto resumeDeadline=SDL_GetTicks()+1000;
        while (SDL_GetTicks()<resumeDeadline && loop->loops()==pausedAt) SDL_Delay(10);
        require(loop->loops()>pausedAt,"Resuming an Audio Source must continue the existing stream");
        loop.reset();
        once.reset();
        SDL_Quit();
        return 0;
    } catch (const std::exception& error) {
        SDL_Quit();
        std::cerr << error.what() << '\n';
        return 1;
    }
}
