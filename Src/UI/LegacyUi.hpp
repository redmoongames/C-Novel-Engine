#pragma once

#include "Core/Interface.hpp"

#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace cn {

inline void drawUiRect(SDL_Renderer* renderer, SDL_FRect bounds, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer,color.r,color.g,color.b,color.a);
    SDL_RenderFillRect(renderer,&bounds);
}

inline void drawUiText(SDL_Renderer* renderer, TTF_Font* font, const std::string& content,
                       float x, float y, float width, TextAlignment alignment) {
    if (content.empty()) return;
    const auto previous=TTF_GetFontWrapAlignment(font);
    const auto wrap=alignment==TextAlignment::Right?TTF_HORIZONTAL_ALIGN_RIGHT:
        alignment==TextAlignment::Center?TTF_HORIZONTAL_ALIGN_CENTER:TTF_HORIZONTAL_ALIGN_LEFT;
    TTF_SetFontWrapAlignment(font,wrap);
    std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
        TTF_RenderText_Blended_Wrapped(font,content.c_str(),content.size(),{244,231,211,255},
                                       static_cast<int>(std::max(1.f,width))),SDL_DestroySurface);
    TTF_SetFontWrapAlignment(font,previous);
    if (!surface) return;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture(
        SDL_CreateTextureFromSurface(renderer,surface.get()),SDL_DestroyTexture);
    if (!texture) return;
    const auto margin=width-float(surface->w);
    const auto shift=alignment==TextAlignment::Center?margin/2:alignment==TextAlignment::Right?margin:0.f;
    const SDL_FRect target{x+shift,y,float(surface->w),float(surface->h)};
    SDL_RenderTexture(renderer,texture.get(),nullptr,&target);
}

inline void drawLegacyUiElement(SDL_Renderer* renderer, std::string_view tag, SDL_FRect bounds,
                                std::optional<SDL_Color> background, const std::string& label,
                                TTF_Font* font, TTF_Font* heading, TextAlignment alignment=TextAlignment::Automatic,
                                bool highlighted=false, bool pressed=false) {
    if (background) drawUiRect(renderer,bounds,*background);
    const bool button=tag=="button";
    if (button) {
        const auto color=pressed?SDL_Color{157,103,64,255}:
            (highlighted?SDL_Color{106,75,58,255}:SDL_Color{62,47,49,255});
        drawUiRect(renderer,bounds,color);
    }
    const bool title=tag=="h1";
    if (alignment==TextAlignment::Automatic) alignment=(button || title)?TextAlignment::Center:TextAlignment::Left;
    drawUiText(renderer,title?heading:font,label,bounds.x+(button?2:0),bounds.y+(button?5:0),
               bounds.w-(button?4:0),alignment);
}

}
