#include "Runtime/AudioCodecs.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>

#include <algorithm>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#include "Audio/stb_vorbis.c"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "Audio/dr_flac.h"

namespace CNovels {
namespace {

using AudioBytes=std::vector<unsigned char>;

class Vorbis final : public CompressedAudio {
public:
    explicit Vorbis(AudioBytes bytes):bytes_(std::move(bytes)),
        decoder_(stb_vorbis_open_memory(bytes_.data(),static_cast<int>(bytes_.size()),nullptr,nullptr),stb_vorbis_close) {
        if (!decoder_) return;
        const auto info=stb_vorbis_get_info(decoder_.get());
        const auto frames=stb_vorbis_stream_length_in_samples64(decoder_.get());
        format_={SDL_AUDIO_S16,info.channels,static_cast<int>(info.sample_rate)};
        if (frames>0) length_=static_cast<std::uint64_t>(frames);
    }

    int read(Sint16* destination,int frames) override {
        return stb_vorbis_get_samples_short_interleaved(decoder_.get(),format_.channels,destination,frames*format_.channels);
    }

    bool seek(std::uint64_t frame) override {
        return stb_vorbis_seek64(decoder_.get(),static_cast<stb_vorbis_int64>(frame))!=0;
    }

private:
    AudioBytes bytes_;
    std::unique_ptr<stb_vorbis,decltype(&stb_vorbis_close)> decoder_;
};

class Flac final : public CompressedAudio {
public:
    explicit Flac(AudioBytes bytes):bytes_(std::move(bytes)),
        decoder_(drflac_open_memory(bytes_.data(),bytes_.size(),nullptr),drflac_close) {
        if (!decoder_) return;
        format_={SDL_AUDIO_S16,decoder_->channels,static_cast<int>(decoder_->sampleRate)};
        length_=decoder_->totalPCMFrameCount;
    }

    int read(Sint16* destination,int frames) override {
        return static_cast<int>(drflac_read_pcm_frames_s16(decoder_.get(),frames,destination));
    }

    bool seek(std::uint64_t frame) override {
        return drflac_seek_to_pcm_frame(decoder_.get(),frame)!=0;
    }

private:
    AudioBytes bytes_;
    std::unique_ptr<drflac,decltype(&drflac_close)> decoder_;
};

}

std::unique_ptr<CompressedAudio> CompressedAudio::open(const std::filesystem::path& path) {
    constexpr Sint64 maximumBytes=128*1024*1024;
    const auto name=path.u8string();
    const std::string utf8(name.begin(),name.end());
    const std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> file(SDL_IOFromFile(utf8.c_str(),"rb"),SDL_CloseIO);
    if (!file) return {};
    const auto size=SDL_GetIOSize(file.get());
    if (size<=0 || size>maximumBytes) {
        SDL_SetError("Compressed audio must have a known size no greater than 128 MiB");
        return {};
    }
    AudioBytes bytes(static_cast<std::size_t>(size));
    if (SDL_ReadIO(file.get(),bytes.data(),bytes.size())!=bytes.size()) {
        SDL_SetError("Could not read the compressed audio file");
        return {};
    }
    std::unique_ptr<CompressedAudio> decoder;
    if (bytes.size()>=4 && SDL_memcmp(bytes.data(),"OggS",4)==0) decoder=std::make_unique<Vorbis>(std::move(bytes));
    else decoder=std::make_unique<Flac>(std::move(bytes));
    if (!decoder->length() || decoder->format().channels<1 || decoder->format().channels>8 ||
        decoder->format().freq<1 || decoder->format().freq>384000) {
        SDL_SetError("Invalid or unsupported OGG Vorbis or FLAC stream");
        return {};
    }
    return decoder;
}

}
