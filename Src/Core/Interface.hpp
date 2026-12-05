#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace cn {
struct InterfaceButton { std::string id, text; };
std::vector<InterfaceButton> interfaceButtons(const std::filesystem::path& file);
std::string interfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event);
void setInterfaceAction(const std::filesystem::path& file, const std::string& id, const std::string& event, const std::string& action);
}
