#include "AI/LuaGameplayModule.hpp"
#include "AI/LuaVm.hpp"

#include <algorithm>
#include <stdexcept>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

namespace cn {
namespace {

constexpr std::array callbackNames{"on_start","on_event","fixed_update","on_interact","on_enter_trigger","on_save","on_load",
                                   "on_item_added","on_item_removed","on_inventory_full","on_day_changed","on_phase_changed",
                                   "on_quest_stage_changed","on_quest_completed","on_input"};

void openLibraries(lua_State* state) {
    luaL_requiref(state,LUA_GNAME,luaopen_base,1);
    for (const auto* key : {"dofile","loadfile","load","collectgarbage","getmetatable","setmetatable",
                            "pcall","xpcall","print","warn"}) {
        lua_pushnil(state);
        lua_setfield(state,-2,key);
    }
    lua_pop(state,1);
    luaL_requiref(state,LUA_TABLIBNAME,luaopen_table,1);
    lua_pop(state,1);
    luaL_requiref(state,LUA_STRLIBNAME,luaopen_string,1);
    lua_pushnil(state);
    lua_setfield(state,-2,"dump");
    lua_pop(state,1);
    luaL_requiref(state,LUA_MATHLIBNAME,luaopen_math,1);
    lua_pushnil(state);
    lua_setfield(state,-2,"random");
    lua_pushnil(state);
    lua_setfield(state,-2,"randomseed");
    lua_pop(state,1);
}

}

LuaGameplayModule loadLuaGameplayModule(LuaVm& vm,const std::filesystem::path& path,const std::string* source) {
    auto* state=vm.state();
    openLibraries(state);
    vm.loadModule(path,source);
    if (!lua_istable(state,1)) throw std::runtime_error("A gameplay script must return a table");
    LuaGameplayModule module;
    lua_pushcfunction(state,[](lua_State* state) {
        auto& module=*static_cast<LuaGameplayModule*>(lua_touserdata(state,2));
        lua_newtable(state);
        module.self=luaL_ref(state,LUA_REGISTRYINDEX);
        for (size_t i=0;i<callbackNames.size();++i) {
            lua_pushstring(state,callbackNames[i]);
            lua_rawget(state,1);
            if (!lua_isnil(state,-1) && !lua_isfunction(state,-1))
                return luaL_error(state,"%s must be a function",callbackNames[i]);
            module.callbacks[i]=luaL_ref(state,LUA_REGISTRYINDEX);
        }
        return 0;
    });
    lua_insert(state,1);
    lua_pushlightuserdata(state,&module);
    if (LuaVm::call(state,2,0)!=LUA_OK) throw std::runtime_error(LuaVm::error(state));
    if (std::ranges::all_of(module.callbacks,[](int ref){ return ref==LUA_REFNIL; }))
        throw std::runtime_error("A gameplay script needs at least one callback");
    return module;
}

}
