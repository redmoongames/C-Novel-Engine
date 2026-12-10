#pragma once

#include <array>
#include <filesystem>
#include <string>

namespace cn {

class LuaVm;

struct LuaGameplayModule {
    std::array<int,14> callbacks;
    int self;
};

LuaGameplayModule loadLuaGameplayModule(LuaVm& vm,const std::filesystem::path& path,const std::string* source=nullptr);

}
