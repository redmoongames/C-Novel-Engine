#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

enum class AudioBus { Master, Music, Voice, Sfx, Ui };
inline constexpr std::array audioBusKeys{"master", "music", "voice", "sfx", "ui"};
using AudioBusGains = std::array<float, audioBusKeys.size()>;

enum class MusicMode { Continue, Replace, Stop };
inline constexpr double maxMusicFadeSeconds = 30;

struct AudioLoop {
    std::uint64_t startFrame=0;
    std::optional<std::uint64_t> endFrame;
    bool operator==(const AudioLoop&) const=default;
};

struct SceneMusic {
    MusicMode mode = MusicMode::Continue;
    std::string asset;
    float fadeSeconds = 1.f;
    AudioLoop loop;
};

bool isAudioAsset(const fs::path& path);
AudioLoop readAudioLoop(const Json& audio);
float readMusicDucking(const Json& project);
AudioBusGains readAudioBusGains(const Json& project);
SceneMusic readSceneMusic(const Json& scene);
void validateSceneMusic(const Project& project, const SceneMusic& music);

}
