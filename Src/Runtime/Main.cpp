#include "Runtime/Runtime.hpp"

#ifdef _WIN32
#include <SDL3/SDL_main.h>
#endif

int main(int argc, char** argv) {
    return CNovels::Run(argc, argv);
}
