#pragma once

#include "Core/Project.hpp"

namespace cn {

inline constexpr int sceneSchemaVersion=2;

enum class SceneObjectKind { SceneObject, WorldObject, CanvasObject, Map2D };

SceneObjectKind sceneObjectKind(const Json& object,bool worldContext=false);
std::string_view sceneObjectKindName(SceneObjectKind kind);
bool componentSupportsObject(std::string_view component,SceneObjectKind kind);
void decodeSceneAsset(Json& scene);
Json encodeSceneAsset(Json scene);
Json upgradeSceneAsset(Json scene);

}
