#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace CNovels {
using Commands = std::map<std::string,std::function<std::string(std::string_view)>>;

int Run(int argc, char** argv, Commands commands = {});
}
