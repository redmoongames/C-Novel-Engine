#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace cn {

struct FrameProfile;

enum class LightShape { Radial, Window, Ordinary, Lamp, Flashlight, Count };
enum class WallSide { North, South, West, East };

inline constexpr int defaultLightEdgeSoftness = 86;
float light_edge_intensity(float distance, int softness);

struct LightZones {
  float nearRadius;
  float mediumRadius;
  float farRadius;
  float glowRadius = 0.f;
};

constexpr LightZones player_light_zones(LightShape shape) {
  switch (shape) {
    case LightShape::Ordinary: return {0.f, 0.f, 8.f};
    case LightShape::Lamp: return {3.f, 6.f, 9.f};
    case LightShape::Flashlight: return {0.f, 0.f, 11.f, 3.f};
    default: return {};
  }
}

struct SceneLight {
  SDL_FPoint center;
  SDL_FPoint shadowOrigin;
  SDL_FPoint radius;
  SDL_FColor color;
  float softness;
  LightShape shape = LightShape::Radial;
  SDL_Point direction{0, 1};
  int edgeSoftness = defaultLightEdgeSoftness;
  bool castsShadows = true;
  std::optional<float> floorEdge;  // A wall-mounted light only emits below this edge.
};

struct WallLightReceiver {
  SDL_FRect surface;
  SDL_FRect floorSample;
  WallSide roomSide;
  float nearEdge;
  float farEdge;
};

class SceneLighting {
 public:
  void clear(int padding = 0);
  void add_occluder(SDL_FRect bounds);
  void add_wall_receiver(WallLightReceiver receiver);
  void add_light(SceneLight light);
  bool apply(SDL_Renderer* renderer, int width, int height, SDL_Color ambient, FrameProfile* profile=nullptr);

 private:
  struct DestroyTexture {
    void operator()(SDL_Texture* texture) const { SDL_DestroyTexture(texture); }
  };
  using Texture = std::unique_ptr<SDL_Texture, DestroyTexture>;
  int padding_ = 0;
  Texture lightMap_, wallMap_;
  std::array<Texture, static_cast<std::size_t>(LightShape::Count)> shapes_;
  std::array<std::array<Texture, 101>, 2> customEdges_;  // Radial and window falloff by percentage.
  struct SpotTexture {
    int direction = -1;
    int edge = -1;
    std::uint64_t used = 0;
    Texture texture;
  };
  std::array<SpotTexture, 16> spotFalloffs_;
  std::uint64_t spotTextureFrame_ = 0;
  std::array<Texture, 9> flashlightDirections_;  // One slot per combination of x and y in [-1, 1].
  std::vector<SceneLight> lights_;
  std::vector<SDL_FRect> occluders_;
  std::vector<SDL_FRect> nearby_;
  std::vector<WallLightReceiver> wallReceivers_;
  std::vector<float> angles_;
  std::vector<SDL_Vertex> vertices_;
  std::vector<int> indices_;

  bool draw_light(SDL_Renderer* renderer, const SceneLight& light, const SDL_FRect& viewport);
  bool draw_sample(SDL_Renderer* renderer, SDL_Texture* shape, const SDL_FRect& shapeBounds,
                   const SDL_FRect& bounds, SDL_FPoint origin, SDL_FColor color,
                   std::span<const SDL_FRect> blockers);
  bool draw_wall_receivers(SDL_Renderer* renderer, const SDL_FRect& view);
  bool ensure_target(SDL_Renderer* renderer, Texture& texture, int width, int height);
};

}  // namespace cn
