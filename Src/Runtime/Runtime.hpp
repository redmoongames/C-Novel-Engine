#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace cn { class ResponsiveUi; }

namespace CNovels {
using Commands = std::map<std::string,std::function<std::string(std::string_view)>>;

using UiSetup = std::function<void(std::string_view scene,cn::ResponsiveUi& ui)>;

int Run(int argc,char** argv,Commands commands = {},UiSetup setupUi = {});
}
