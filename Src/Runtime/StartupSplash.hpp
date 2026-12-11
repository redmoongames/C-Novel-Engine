#pragma once

struct SDL_Renderer;
struct TTF_Font;

namespace cn {

// Returns false if the player closed the window during startup.
bool playStartupSplash(SDL_Renderer* renderer,TTF_Font* font);

}
