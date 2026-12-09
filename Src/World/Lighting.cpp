// Adapted from Locked-VN-2027 SceneLighting (Unlicense).
#include "World/Lighting.hpp"
#include "Core/FrameProfile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace cn {
namespace {

float smoothstep(float x) {
  x = std::clamp(x, 0.f, 1.f);
  return x * x * (3.f - 2.f * x);
}

float lamp_intensity(float distance, LightZones zones) {
  struct Stop { float radius, brightness, slope; };
  const std::array stops{Stop{0.f, 1.f, 0.f}, Stop{zones.nearRadius, .84f, -.11f},
                         Stop{zones.mediumRadius, .39f, -.17f}, Stop{zones.farRadius, 0.f, 0.f}};
  const auto end = std::upper_bound(stops.begin(), stops.end(), distance,
      [](float radius, const Stop& stop) { return radius < stop.radius; });
  if (end == stops.end()) return 0.f;
  const auto& from = *(end - 1);
  const auto& to = *end;
  const float width = to.radius - from.radius;
  const float t = (distance - from.radius) / width;
  // Hermite interpolation keeps both brightness and its slope continuous across zones.
  return std::lerp(from.brightness, to.brightness, smoothstep(t)) +
         width * t * (1.f - t) * ((1.f - t) * from.slope - t * to.slope);
}

float flashlight_intensity(float distance, float alignment, LightZones zones, int edgeSoftness) {
  const float glow = .23f * (1.f - smoothstep(distance / zones.glowRadius));
  const float cone = smoothstep((alignment - .84f) / .11f);
  const float start = smoothstep(distance / zones.glowRadius);
  const float fade = std::min(zones.farRadius, (zones.farRadius - 4.f) * edgeSoftness / defaultLightEdgeSoftness);
  const float end = fade > 0.f ? 1.f - smoothstep((distance - (zones.farRadius - fade)) / fade)
                               : float(distance < zones.farRadius);
  return glow + (1.f - glow) * .96f * cone * start * end;
}

SDL_Texture* create_shape(SDL_Renderer* renderer, LightShape shape, SDL_Point direction, int edgeSoftness) {
  const auto zones = player_light_zones(shape);
  const int size = zones.farRadius > 0.f ? 257 : 129;
  const float length = std::hypot(float(direction.x), float(direction.y));
  const SDL_FPoint beam = length > 0.f ? SDL_FPoint{direction.x / length, direction.y / length}
                                       : SDL_FPoint{0.f, 1.f};
  std::vector<SDL_Color> pixels(size * size);
  for (int row = 0; row < size; ++row) {
    for (int col = 0; col < size; ++col) {
      const float x = 2.f * col / (size - 1) - 1.f;
      const float y = 2.f * row / (size - 1) - 1.f;
      const float distance = std::sqrt(x*x + y*y);
      float intensity = light_edge_intensity(distance, edgeSoftness);
      if (shape == LightShape::Flashlight) {
        const float alignment = distance > 0.f ? (x * beam.x + y * beam.y) / distance : 0.f;
        intensity = flashlight_intensity(distance * zones.farRadius, alignment, zones, edgeSoftness);
      } else if (shape == LightShape::Lamp) {
        intensity = lamp_intensity(distance * zones.farRadius, zones);
      } else if (shape == LightShape::Ordinary) {
        intensity = .28f * (1.f - smoothstep(distance));
      } else if (shape == LightShape::Window) {
        const float across = x + .36f * (y + .24f);
        const float width = .45f + .23f * y;
        const float beam = 1.f - smoothstep((std::abs(across) - width) / .09f);
        const float verticalBar = smoothstep((std::abs(across) - .021f) / .043f);
        const float horizontalBar = smoothstep((std::abs(y - .13f) - .014f) / .043f);
        const float start = smoothstep((y + .35f) / .14f);
        intensity *= start * (.12f + .88f * beam * verticalBar * horizontalBar);
      }
      pixels[row * size + col] = {255, 255, 255, Uint8(std::lround(255.f * intensity))};
    }
  }
  auto* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, size, size);
  if (texture && SDL_UpdateTexture(texture, nullptr, pixels.data(), size * sizeof(SDL_Color)) &&
      SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_ADD) &&
      SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR)) return texture;
  SDL_DestroyTexture(texture);
  return nullptr;
}

std::array<SDL_FPoint, 4> corners(const SDL_FRect& rect) {
  return {{{rect.x, rect.y}, {rect.x + rect.w, rect.y},
           {rect.x + rect.w, rect.y + rect.h}, {rect.x, rect.y + rect.h}}};
}

// Keep lights mounted inside a collision box on the nearest exposed side.
SDL_FPoint exposed_origin(SDL_FPoint origin, std::span<const SDL_FRect> blockers) {
  constexpr float clearance = .5f;
  for (int pass = 0; pass < 4; ++pass) {
    float nearest = std::numeric_limits<float>::infinity();
    SDL_FPoint moved = origin;
    for (const auto& bounds : blockers) {
      if (!SDL_PointInRectFloat(&origin, &bounds)) continue;
      const auto offer = [&](float distance, SDL_FPoint candidate) {
        if (distance >= nearest) return;
        nearest = distance;
        moved = candidate;
      };
      offer(origin.x - bounds.x, {bounds.x - clearance, origin.y});
      offer(bounds.x + bounds.w - origin.x, {bounds.x + bounds.w + clearance, origin.y});
      offer(origin.y - bounds.y, {origin.x, bounds.y - clearance});
      offer(bounds.y + bounds.h - origin.y, {origin.x, bounds.y + bounds.h + clearance});
    }
    if (moved.x == origin.x && moved.y == origin.y) break;
    origin = moved;
  }
  return origin;
}

bool clip_ray(float origin, float direction, float lo, float hi, float& enter, float& exit) {
  if (std::abs(direction) < .000001f) return origin >= lo && origin <= hi;
  const float a = (lo - origin) / direction;
  const float b = (hi - origin) / direction;
  enter = std::max(enter, std::min(a, b));
  exit = std::min(exit, std::max(a, b));
  return enter <= exit;
}

float visible_distance(const SDL_FRect& bounds, SDL_FPoint origin, SDL_FPoint direction,
                       std::span<const SDL_FRect> blockers) {
  float enter = 0.f, exit = std::numeric_limits<float>::infinity();
  clip_ray(origin.x, direction.x, bounds.x, bounds.x + bounds.w, enter, exit);
  clip_ray(origin.y, direction.y, bounds.y, bounds.y + bounds.h, enter, exit);
  for (const auto& box : blockers) {
    float hit = 0.f, far = exit;
    if (clip_ray(origin.x, direction.x, box.x, box.x + box.w, hit, far) &&
        clip_ray(origin.y, direction.y, box.y, box.y + box.h, hit, far))
      exit = hit;
  }
  return exit;
}

}  // namespace

float light_edge_intensity(float distance, int softness) {
  if (distance >= 1.f) return 0.f;
  const float fade = std::clamp(softness, 0, 100) / 100.f;
  return fade > 0.f ? 1.f - smoothstep((distance - (1.f - fade)) / fade) : 1.f;
}

void SceneLighting::clear(int padding) {
  padding_ = padding;
  lights_.clear();
  occluders_.clear();
  wallReceivers_.clear();
}

void SceneLighting::add_occluder(SDL_FRect bounds) {
  bounds.x += padding_;
  bounds.y += padding_;
  if (bounds.w > 0.f && bounds.h > 0.f) occluders_.push_back(bounds);
}

void SceneLighting::add_wall_receiver(WallLightReceiver receiver) {
  wallReceivers_.push_back(receiver);
}

void SceneLighting::add_light(SceneLight light) {
  light.center.x += padding_;
  light.center.y += padding_;
  light.shadowOrigin.x += padding_;
  light.shadowOrigin.y += padding_;
  if (light.floorEdge) *light.floorEdge += padding_;
  if (light.radius.x > 0.f && light.radius.y > 0.f && light.color.a > 0.f) lights_.push_back(light);
}

bool SceneLighting::ensure_target(SDL_Renderer* renderer, Texture& texture, int width, int height) {
  if (texture && texture->w == width && texture->h == height) return true;
  Texture target(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height));
  if (!target || !SDL_SetTextureScaleMode(target.get(), SDL_SCALEMODE_NEAREST)) return false;
  texture = std::move(target);
  return true;
}

bool SceneLighting::apply(SDL_Renderer* renderer, int width, int height, SDL_Color ambient, FrameProfile* profile) {
  ProfileTimer drawTimer(profile?&profile->lightDrawMs:nullptr);
  if (profile) {
    profile->lights+=lights_.size();
    profile->occluders+=occluders_.size();
  }
  const bool projectWalls = !wallReceivers_.empty();
  float floorExtent = float(height);
  for (const auto& receiver : wallReceivers_) {
    if (receiver.roomSide == WallSide::South)
      floorExtent = std::max(floorExtent, receiver.floorSample.y + receiver.floorSample.h);
  }
  // Keep the foot of a visible wall in the light map during camera pans.
  constexpr int paddingStep = 64, maxExtraPadding = 512;
  const float extra = std::clamp(floorExtent - height - padding_, 0.f, float(maxExtraPadding));
  const int fullWidth = width + 2 * padding_;
  const int fullHeight = height + 2 * padding_ + paddingStep * int(std::ceil(extra / paddingStep));
  if (!ensure_target(renderer, lightMap_, fullWidth, fullHeight)) return false;
  if (projectWalls && !ensure_target(renderer, wallMap_, width, height)) return false;
  auto* scene = SDL_GetRenderTarget(renderer);
  if (!SDL_SetRenderTarget(renderer, lightMap_.get())) return false;
  if (projectWalls) SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  else SDL_SetRenderDrawColor(renderer, ambient.r, ambient.g, ambient.b, 255);
  bool ok = SDL_RenderClear(renderer);
  const SDL_FRect viewport{0.f, 0.f, float(fullWidth), float(fullHeight)};
  for (const auto& light : lights_) {
    if (!ok) break;
    ok = draw_light(renderer, light, viewport);
  }
  drawTimer.stop();
  ProfileTimer compositeTimer(profile?&profile->lightCompositeMs:nullptr);
  const SDL_FRect view{float(padding_), float(padding_), float(width), float(height)};
  SDL_Texture* composite = lightMap_.get();
  const SDL_FRect* crop = &view;
  if (ok && projectWalls) {
    ok = SDL_SetRenderTarget(renderer, wallMap_.get()) &&
         SDL_SetRenderDrawColor(renderer, ambient.r, ambient.g, ambient.b, 255) &&
         SDL_RenderClear(renderer) && draw_wall_receivers(renderer, view);
    composite = wallMap_.get();
    crop = nullptr;
  }
  if (!SDL_SetRenderTarget(renderer, scene)) return false;
  return ok && SDL_SetTextureBlendMode(composite, SDL_BLENDMODE_MOD) &&
      SDL_RenderTexture(renderer, composite, crop, nullptr);
}

bool SceneLighting::draw_wall_receivers(SDL_Renderer* renderer, const SDL_FRect& view) {
  // Project only direct light from the room side, with the floor's shadows already applied.
  if (!SDL_SetTextureBlendMode(lightMap_.get(), SDL_BLENDMODE_ADD) ||
      !SDL_RenderTexture(renderer, lightMap_.get(), &view, nullptr)) return false;
  vertices_.clear();
  indices_.clear();
  const float width = float(lightMap_->w), height = float(lightMap_->h);
  for (const auto& receiver : wallReceivers_) {
    const auto positions = corners(receiver.surface);
    const auto sample = corners(receiver.floorSample);
    const bool near[]{
        receiver.roomSide == WallSide::North || receiver.roomSide == WallSide::West,
        receiver.roomSide == WallSide::North || receiver.roomSide == WallSide::East,
        receiver.roomSide == WallSide::South || receiver.roomSide == WallSide::East,
        receiver.roomSide == WallSide::South || receiver.roomSide == WallSide::West};
    // Sample pixel centers when stretching a one-pixel strip across a wall face.
    const bool horizontal = receiver.roomSide == WallSide::North || receiver.roomSide == WallSide::South;
    const float stripX = receiver.floorSample.x + receiver.floorSample.w / 2.f + view.x;
    const float stripY = receiver.floorSample.y + receiver.floorSample.h / 2.f + view.y;
    if (horizontal ? stripY < 0.f || stripY >= height : stripX < 0.f || stripX >= width) continue;
    const int first = int(vertices_.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
      const float sx = horizontal ? sample[i].x + view.x : stripX;
      const float sy = horizontal ? stripY : sample[i].y + view.y;
      vertices_.push_back({positions[i], {1.f, 1.f, 1.f, near[i] ? receiver.nearEdge : receiver.farEdge},
          {std::clamp(sx / width, 0.f, 1.f), std::clamp(sy / height, 0.f, 1.f)}});
    }
    for (int i : {0, 1, 2, 0, 2, 3}) indices_.push_back(first + i);
  }
  return vertices_.empty() || SDL_RenderGeometry(renderer, lightMap_.get(), vertices_.data(), int(vertices_.size()),
                                                 indices_.data(), int(indices_.size()));
}

bool SceneLighting::draw_light(SDL_Renderer* renderer, const SceneLight& light, const SDL_FRect& viewport) {
  const SDL_FRect shapeBounds{light.center.x - light.radius.x, light.center.y - light.radius.y,
                              2.f * light.radius.x, 2.f * light.radius.y};
  auto bounds = shapeBounds;
  if (light.floorEdge && *light.floorEdge > bounds.y) {
    bounds.h -= *light.floorEdge - bounds.y;
    bounds.y = *light.floorEdge;
  }
  if (!SDL_HasRectIntersectionFloat(&bounds, &viewport)) return true;
  nearby_.clear();
  for (const auto& blocker : occluders_) {
    if (light.castsShadows && SDL_HasRectIntersectionFloat(&bounds, &blocker)) nearby_.push_back(blocker);
  }
  const SDL_Point direction{std::clamp(light.direction.x, -1, 1), std::clamp(light.direction.y, -1, 1)};
  const int edge = std::clamp(light.edgeSoftness, 0, 100);
  auto* texture = &shapes_[static_cast<std::size_t>(light.shape)];
  if (light.shape == LightShape::Flashlight) {
    const int heading = (direction.y + 1) * 3 + direction.x + 1;
    if (edge == defaultLightEdgeSoftness) {
      texture = &flashlightDirections_[heading];
    } else {
      auto entry = std::find_if(spotFalloffs_.begin(), spotFalloffs_.end(), [&](const auto& candidate) {
        return candidate.direction == heading && candidate.edge == edge;
      });
      if (entry == spotFalloffs_.end()) {
        entry = std::min_element(spotFalloffs_.begin(), spotFalloffs_.end(),
            [](const auto& a, const auto& b) { return a.used < b.used; });
        entry->texture.reset();
        entry->direction = heading;
        entry->edge = edge;
      }
      entry->used = ++spotTextureFrame_;
      texture = &entry->texture;
    }
  } else if (edge != defaultLightEdgeSoftness && (light.shape == LightShape::Radial || light.shape == LightShape::Window)) {
    texture = &customEdges_[light.shape == LightShape::Window][edge];
  }
  if (!*texture) texture->reset(create_shape(renderer, light.shape, direction, edge));
  auto* shape = texture->get();
  if (!shape) return false;
  if (nearby_.empty() || light.softness <= 0.f)
    return draw_sample(renderer, shape, shapeBounds, bounds, light.shadowOrigin, light.color, nearby_);

  // Sample an area emitter while keeping its falloff centered on the light.
  constexpr SDL_FPoint taps[]{{0.f, 0.f}, {-.866f, -.5f}, {.866f, -.5f}, {0.f, 1.f}};
  constexpr float weights[]{.4f, .2f, .2f, .2f};
  for (std::size_t i = 0; i < std::size(taps); ++i) {
    SDL_FPoint origin{light.shadowOrigin.x + taps[i].x * light.softness,
                     light.shadowOrigin.y + taps[i].y * light.softness};
    if (light.floorEdge) origin.y = std::max(origin.y, light.shadowOrigin.y);
    const SDL_FColor color{light.color.r, light.color.g, light.color.b, light.color.a * weights[i]};
    if (!draw_sample(renderer, shape, shapeBounds, bounds, origin, color, nearby_)) return false;
  }
  return true;
}

bool SceneLighting::draw_sample(SDL_Renderer* renderer, SDL_Texture* shape, const SDL_FRect& shapeBounds,
                                const SDL_FRect& bounds, SDL_FPoint origin, SDL_FColor color,
                                std::span<const SDL_FRect> blockers) {
  const auto vertex = [&](SDL_FPoint position) {
    return SDL_Vertex{position, color, {std::clamp((position.x - shapeBounds.x) / shapeBounds.w, 0.f, 1.f),
                                        std::clamp((position.y - shapeBounds.y) / shapeBounds.h, 0.f, 1.f)}};
  };
  if (blockers.empty()) {
    const auto points = corners(bounds);
    const SDL_Vertex quad[]{vertex(points[0]), vertex(points[1]), vertex(points[2]), vertex(points[3])};
    constexpr int indices[]{0, 1, 2, 0, 2, 3};
    return SDL_RenderGeometry(renderer, shape, quad, 4, indices, 6);
  }
  origin = exposed_origin(origin, blockers);
  if (!SDL_PointInRectFloat(&origin, &bounds) ||
      std::any_of(blockers.begin(), blockers.end(), [&](const auto& blocker) {
        return SDL_PointInRectFloat(&origin, &blocker);
      })) return true;

  angles_.clear();
  // Sample both sides of each corner far enough apart to survive pixel rounding.
  constexpr float cornerMargin = .003f;
  constexpr float turn = 2.f * std::numbers::pi_v<float>;
  const auto angle_at = [&](SDL_FPoint point) { return std::atan2(point.y - origin.y, point.x - origin.x); };
  for (const auto& point : corners(bounds)) angles_.push_back(angle_at(point));
  for (const auto& blocker : blockers) {
    SDL_FRect clipped;
    if (!SDL_GetRectIntersectionFloat(&bounds, &blocker, &clipped)) continue;
    for (const auto& point : corners(clipped)) {
      const float angle = angle_at(point);
      angles_.push_back(std::remainder(angle - cornerMargin, turn));
      angles_.push_back(std::remainder(angle + cornerMargin, turn));
    }
  }
  std::sort(angles_.begin(), angles_.end());
  vertices_.clear();
  indices_.clear();
  vertices_.push_back(vertex(origin));
  for (const float angle : angles_) {
    const SDL_FPoint direction{std::cos(angle), std::sin(angle)};
    const float distance = visible_distance(bounds, origin, direction, blockers);
    vertices_.push_back(vertex({origin.x + direction.x * distance, origin.y + direction.y * distance}));
  }
  for (int i = 1, count = int(vertices_.size()); i < count; ++i) {
    indices_.push_back(0);
    indices_.push_back(i);
    indices_.push_back(i + 1 == count ? 1 : i + 1);
  }
  return SDL_RenderGeometry(renderer, shape, vertices_.data(), int(vertices_.size()),
                            indices_.data(), int(indices_.size()));
}

}  // namespace cn
