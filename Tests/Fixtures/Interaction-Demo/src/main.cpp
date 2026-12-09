#include "Runtime/Runtime.hpp"

std::string GameStart(std::string_view scene);

int main(int argc, char** argv) {
    return CNovels::Run(argc, argv, {{"game.start", GameStart}});
}
