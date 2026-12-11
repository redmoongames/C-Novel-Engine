#include "Runtime/StartupSplash.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stb_image.h>

#include <algorithm>
#include <memory>
#include <string_view>

namespace cn {
namespace {

constexpr unsigned char logoPng[]={
#include "EngineLogo.inc"
};

using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
using Texture=std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)>;

Texture logoTexture(SDL_Renderer* renderer) {
    int width=0,height=0,channels=0;
    const std::unique_ptr<unsigned char,decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(logoPng,sizeof logoPng,&width,&height,&channels,STBI_rgb_alpha),stbi_image_free);
    if (!pixels) return Texture(nullptr,SDL_DestroyTexture);
    const Surface surface(SDL_CreateSurfaceFrom(width,height,SDL_PIXELFORMAT_RGBA32,pixels.get(),width*4),SDL_DestroySurface);
    return Texture(surface?SDL_CreateTextureFromSurface(renderer,surface.get()):nullptr,SDL_DestroyTexture);
}

void drawSplash(SDL_Renderer* renderer,SDL_Texture* logo,SDL_Texture* title) {
    int width=0,height=0;
    if (!SDL_GetRenderOutputSize(renderer,&width,&height) || width<1 || height<1) return;
    const float scale=std::min({width/600.f,height/360.f,2.4f});
    const SDL_FRect card{(width-272*scale)/2,(height-174*scale)/2,272*scale,174*scale};
    SDL_SetRenderDrawColor(renderer,12,15,22,255);
    SDL_RenderClear(renderer);
    SDL_SetRenderDrawColor(renderer,25,32,44,255);
    SDL_RenderFillRect(renderer,&card);
    SDL_SetRenderDrawColor(renderer,57,70,89,255);
    SDL_RenderRect(renderer,&card);
    const SDL_FRect mark{card.x+(card.w-144*scale)/2,card.y-3*scale,144*scale,144*scale};
    SDL_RenderTexture(renderer,logo,nullptr,&mark);
    if (title) {
        float textWidth=0,textHeight=0;
        SDL_GetTextureSize(title,&textWidth,&textHeight);
        const SDL_FRect label{card.x+(card.w-textWidth*scale)/2,card.y+118*scale,textWidth*scale,textHeight*scale};
        SDL_RenderTexture(renderer,title,nullptr,&label);
    }
    SDL_RenderPresent(renderer);
}

}

bool playStartupSplash(SDL_Renderer* renderer,TTF_Font* font) {
    const auto logo=logoTexture(renderer);
    if (!logo) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Cannot show the engine logo: %s",SDL_GetError());
        return true;
    }
    SDL_SetTextureBlendMode(logo.get(),SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(logo.get(),SDL_SCALEMODE_NEAREST);
    constexpr std::string_view name="C-Novel";
    const Surface text(TTF_RenderText_Blended(font,name.data(),name.size(),{241,245,251,255}),SDL_DestroySurface);
    const Texture title(text?SDL_CreateTextureFromSurface(renderer,text.get()):nullptr,SDL_DestroyTexture);
    drawSplash(renderer,logo.get(),title.get());
    constexpr Uint64 durationMs=1100;
    const auto started=SDL_GetTicks();
    for (auto elapsed=SDL_GetTicks()-started;elapsed<durationMs;elapsed=SDL_GetTicks()-started) {
        SDL_Event event{};
        if (!SDL_WaitEventTimeout(&event,static_cast<int>(durationMs-elapsed))) break;
        switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            return false;
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            drawSplash(renderer,logo.get(),title.get());
            break;
        default:
            break;
        }
    }
    return true;
}

}
