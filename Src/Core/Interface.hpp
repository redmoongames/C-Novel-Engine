#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cn {
enum class UiRole { Rpg, VisualNovel, Radio };
UiRole novelUiRole(std::string_view mode);

struct UiDocument {
    std::filesystem::path path;
    std::string source;
    UiRole role;
    int version;
    int order;
    std::string focus;
    bool modal;
};

UiDocument uiDocument(const std::filesystem::path& file,std::optional<UiRole> role={});
UiDocument uiDocument(const std::filesystem::path& file,std::string source,std::optional<UiRole> role={});
UiDocument defaultNovelView(const std::filesystem::path& path);
UiDocument textNovelView(const std::filesystem::path& file,const std::string* draft=nullptr);

std::string renderableUiMarkup(const UiDocument& document);

enum class TextAlignment { Automatic, Left, Center, Right };

struct InterfaceElement {
    std::string id, tag, text, click, hover, down, up;
    std::array<float,4> bounds;
    std::optional<std::array<std::uint8_t,4>> background;
    bool editableText;
    std::optional<std::size_t> parent;
    std::array<float,2> parentOffset{};
    std::string localizationKey;
    TextAlignment alignment=TextAlignment::Automatic;
    std::array<float,4> padding{};
};
std::vector<InterfaceElement> interfaceElements(const std::filesystem::path& file,
                                                std::optional<UiRole> expectedRole={});
std::vector<InterfaceElement> interfaceElements(std::string_view source,const std::filesystem::path& file);
void setInterfaceElement(const std::filesystem::path& file, std::size_t index, const InterfaceElement& element);

struct InterfaceButton { std::string id, text; };
std::vector<InterfaceButton> interfaceButtons(const std::filesystem::path& file);
std::string interfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event);
void setInterfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event, const std::string& action);
}
