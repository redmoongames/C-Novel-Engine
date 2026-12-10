#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn {

enum class ScreenLayerKind { Camera, Canvas };
using ScreenViewport=std::array<float,4>;
inline constexpr ScreenViewport fullScreenViewport{0.f,0.f,1.f,1.f};

struct ScreenLayer {
    ScreenLayerKind kind;
    std::string object;
    std::optional<ScreenViewport> viewport;
    std::string targetCamera;
};

struct GameScreen {
    std::vector<ScreenLayer> layers;

    const ScreenLayer* camera() const;
    const ScreenLayer* canvas(std::string_view id) const;
    bool containsCanvas(std::string_view id) const;
    bool usesViewports() const;
};

std::optional<GameScreen> readGameScreen(const Json& scene);
Json writeGameScreen(const GameScreen& screen);
void validateGameScreen(const Project& project,const Json& scene,const GameScreen& screen);
const Json* legacySceneCamera(const Json& objects,const Json* activeMap);
const Json* activeScreenCamera(const Json& objects,const Json* activeMap,std::string_view id);
GameScreen inheritedGameScreen(const Project& project,const Json& scene,const Json* activeMap);

}
