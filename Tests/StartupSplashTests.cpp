#include "Core/Project.hpp"
#include "Runtime/StartupSplash.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void verify(const char* fontPath) {
    cn::Project project;
    project.data={{"startup",{{"scene","startup"}}}};
    require(project.showEngineLogo(),"Projects without an explicit setting must show the engine logo");
    project.data["startup"]["showEngineLogo"]=false;
    require(!project.showEngineLogo(),"An explicit false must disable the engine logo");
    project.data["startup"]["showEngineLogo"]=true;
    require(project.showEngineLogo(),"An explicit true must re-enable the engine logo");

    const std::unique_ptr<TTF_Font,decltype(&TTF_CloseFont)> font(TTF_OpenFont(fontPath,28),TTF_CloseFont);
    require(font!=nullptr,SDL_GetError());
    const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> frame(
        SDL_CreateSurface(600,360,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
    require(frame!=nullptr,SDL_GetError());
    const std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateSoftwareRenderer(frame.get()),SDL_DestroyRenderer);
    require(renderer!=nullptr,SDL_GetError());

    SDL_Event close{};
    close.type=SDL_EVENT_QUIT;
    require(SDL_PushEvent(&close),SDL_GetError());
    require(!cn::playStartupSplash(renderer.get(),font.get()),"Closing the splash must stop startup");

    auto hasWhitePixels=[&](int left,int top,int width,int height) {
        for (int y=top;y<top+height;++y) for (int x=left;x<left+width;++x) {
            Uint8 r=0,g=0,b=0,a=0;
            require(SDL_ReadSurfacePixel(frame.get(),x,y,&r,&g,&b,&a),SDL_GetError());
            if (r>230 && g>230 && b>230 && a==255) return true;
        }
        return false;
    };
    require(hasWhitePixels(260,125,80,74),"The embedded C-Novel mark must be visible");
    require(hasWhitePixels(230,211,140,30),"The C-Novel title must be visible");
}

}

int main(int argc,char** argv) {
    if (argc!=2 || !SDL_Init(SDL_INIT_EVENTS)) return 1;
    if (!TTF_Init()) {
        SDL_Quit();
        return 1;
    }
    int result=0;
    try {
        verify(argv[1]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result=1;
    }
    TTF_Quit();
    SDL_Quit();
    return result;
}
