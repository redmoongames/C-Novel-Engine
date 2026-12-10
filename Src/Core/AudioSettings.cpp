#include "Core/AudioSettings.hpp"

#include <algorithm>
#include <cmath>

namespace cn {

bool isAudioAsset(const fs::path& path) {
    auto extension=path.extension().string();
    std::ranges::transform(extension,extension.begin(),[](unsigned char value) {
        return value>='A' && value<='Z'?char(value-'A'+'a'):char(value);
    });
    return extension==".wav" || extension==".ogg" || extension==".flac";
}

AudioLoop readAudioLoop(const Json& audio) {
    const auto frame=[](const Json& value) {
        if (!value.is_number_integer() || value<0) throw std::runtime_error("Audio loop points must be nonnegative PCM frame indices");
        return value.get<std::uint64_t>();
    };
    AudioLoop loop;
    if (audio.contains("loopStartFrame")) loop.startFrame=frame(audio.at("loopStartFrame"));
    if (audio.contains("loopEndFrame")) loop.endFrame=frame(audio.at("loopEndFrame"));
    if (loop.endFrame && *loop.endFrame<=loop.startFrame) throw std::runtime_error("Audio loop end must follow the start frame");
    return loop;
}

float readMusicDucking(const Json& project) {
    const auto gain=project.value("audio",Json::object()).value("musicDucking",1.f);
    if (!std::isfinite(gain) || gain<0.f || gain>1.f) throw std::runtime_error("musicDucking must be between 0 and 1");
    return gain;
}

AudioBusGains readAudioBusGains(const Json& project) {
    const auto audio = project.value("audio", Json::object());
    const auto buses = audio.value("buses", Json::object());
    if (!buses.is_object()) throw std::runtime_error("Audio buses must be an object");
    AudioBusGains gains;
    for (std::size_t index = 0; index < gains.size(); ++index) {
        const auto key = audioBusKeys[index];
        const auto value = buses.value(key, 1.0);
        if (!std::isfinite(value) || value < 0 || value > 1)
            throw std::runtime_error(std::string("Audio bus ") + key + " requires volume in [0,1]");
        gains[index] = static_cast<float>(value);
    }
    return gains;
}

SceneMusic readSceneMusic(const Json& scene) {
    const auto music = scene.value("music", Json::object());
    const auto mode = music.value("mode", std::string("continue"));
    SceneMusic result;
    if (mode == "replace") result.mode = MusicMode::Replace;
    else if (mode == "stop") result.mode = MusicMode::Stop;
    else if (mode != "continue") throw std::runtime_error("Unknown scene music mode: " + mode);
    result.asset = music.value("asset", std::string{});
    if (!result.asset.empty() && !isAudioAsset(result.asset))
        throw std::runtime_error("Scene music requires a WAV, OGG Vorbis or FLAC asset");
    result.loop=readAudioLoop(music);
    const auto fade = music.value("fadeSeconds", 1.0);
    if (!std::isfinite(fade) || fade < 0 || fade > maxMusicFadeSeconds)
        throw std::runtime_error("Scene music fade must be between 0 and 30 seconds");
    result.fadeSeconds = static_cast<float>(fade);
    return result;
}

void validateSceneMusic(const Project& project, const SceneMusic& music) {
    if (music.mode == MusicMode::Stop) return;
    if (music.mode == MusicMode::Replace && music.asset.empty()) throw std::runtime_error("Choose a track for scene music");
    if (!music.asset.empty() && !fs::is_regular_file(project.asset(music.asset)))
        throw std::runtime_error("Missing scene music asset: " + music.asset);
}

}
