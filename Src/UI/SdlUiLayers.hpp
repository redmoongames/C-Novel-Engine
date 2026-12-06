#pragma once

#include <RmlUi/Core/RenderInterface.h>
#include <SDL3/SDL.h>

#include <array>
#include <memory>
#include <vector>

namespace cn {

class SdlUiLayers {
public:
    explicit SdlUiLayers(SDL_Renderer* renderer);
    void begin();
    void scissor(const SDL_Rect* rectangle);
    void maskEnabled(bool enabled);
    void mask(Rml::ClipMaskOperation operation,const std::vector<SDL_Vertex>& vertices,
              const std::vector<int>& indices);
    bool canDraw() const;

    Rml::LayerHandle push();
    void pop();
    void composite(Rml::LayerHandle source,Rml::LayerHandle destination,Rml::BlendMode blend,
                   Rml::Span<const Rml::CompiledFilterHandle> filters);

private:
    using Texture=std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)>;
    using Triangle=std::array<SDL_FPoint,3>;
    struct Mask {
        Rml::ClipMaskOperation operation;
        std::vector<Triangle> triangles;
    };

    SDL_Texture* target(Rml::LayerHandle layer) const;
    bool select(Rml::LayerHandle layer);
    bool masked(float x,float y) const;

    SDL_Renderer* renderer_;
    SDL_Texture* base_=nullptr;
    Texture upload_{nullptr,SDL_DestroyTexture};
    std::vector<Texture> pool_;
    std::vector<Mask> masks_;
    SDL_Rect area_{},clip_{};
    std::size_t depth_=0;
    bool clipped_=false,maskEnabled_=false;
};

}
