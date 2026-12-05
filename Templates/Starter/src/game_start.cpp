#include <string>
#include <string_view>

// An action such as onclick="command game.start mansion" calls this function.
std::string GameStart(std::string_view scene) {
    return scene.empty() ? "mansion" : std::string(scene);
}
