#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

enum class AudioBus { Master, Music, Voice, Sfx, Ui };
inline constexpr std::array audioBusKeys{"master", "music", "voice", "sfx", "ui"};
using AudioBusGains = std::array<float, audioBusKeys.size()>;

enum class MusicMode { Continue, Replace, Stop };
inline constexpr double maxMusicFadeSeconds = 30;

struct SceneMusic {
    MusicMode mode = MusicMode::Continue;
    std::string asset;
    float fadeSeconds = 1.f;
};

AudioBusGains readAudioBusGains(const Json& project);
SceneMusic readSceneMusic(const Json& scene);
void validateSceneMusic(const Project& project, const SceneMusic& music);

}
