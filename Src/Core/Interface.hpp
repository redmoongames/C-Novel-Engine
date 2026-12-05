#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cn {
struct InterfaceElement {
    std::string id, tag, text, click, hover, down, up;
    std::array<float,4> bounds;
    std::optional<std::array<std::uint8_t,4>> background;
    bool editableText;
};
std::vector<InterfaceElement> interfaceElements(const std::filesystem::path& file);
void setInterfaceElement(const std::filesystem::path& file, std::size_t index, const InterfaceElement& element);

struct InterfaceButton { std::string id, text; };
std::vector<InterfaceButton> interfaceButtons(const std::filesystem::path& file);
std::string interfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event);
void setInterfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event, const std::string& action);
}
