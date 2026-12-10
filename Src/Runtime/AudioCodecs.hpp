#pragma once

#include <SDL3/SDL_audio.h>

#include <cstdint>
#include <filesystem>
#include <memory>

namespace CNovels {

class CompressedAudio {
public:
    virtual ~CompressedAudio()=default;
    virtual int read(Sint16* destination,int frames)=0;
    virtual bool seek(std::uint64_t frame)=0;
    const SDL_AudioSpec& format() const { return format_; }
    std::uint64_t length() const { return length_; }
    static std::unique_ptr<CompressedAudio> open(const std::filesystem::path& path);

protected:
    SDL_AudioSpec format_{};
    std::uint64_t length_=0;
};

}
