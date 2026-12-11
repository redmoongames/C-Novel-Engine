#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

struct lua_State;

namespace cn {

class LuaVm {
public:
    LuaVm();
    ~LuaVm();
    LuaVm(const LuaVm&)=delete;
    LuaVm& operator=(const LuaVm&)=delete;

    lua_State* state() const { return state_; }
    void loadModule(const std::filesystem::path& path,const std::string* source);
    static int call(lua_State* state,int arguments,int results);
    static std::string error(lua_State* state);
    static int sourceLine(std::string_view message);

private:
    std::size_t memory_=0;
    lua_State* state_;
};

}
