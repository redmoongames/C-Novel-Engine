#include "Core/AudioSettings.hpp"

#include <cmath>

namespace cn {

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
    if (!result.asset.empty()) {
        const auto extension = fs::path(result.asset).extension();
        if (extension != ".wav" && extension != ".WAV") throw std::runtime_error("Scene music requires a WAV asset");
    }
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
