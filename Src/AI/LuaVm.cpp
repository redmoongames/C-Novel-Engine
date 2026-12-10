#include "AI/LuaVm.hpp"

#include "Core/Project.hpp"

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include <charconv>
#include <cstdlib>

namespace cn {

int LuaVm::sourceLine(std::string_view message) {
    const auto delimiter=message.find(": ");
    if (delimiter==message.npos || delimiter==0) return 0;
    const auto prefix=message.substr(0,delimiter);
    const auto colon=prefix.rfind(':');
    if (colon==prefix.npos) return 0;
    const auto end=prefix.data()+prefix.size();
    int line=0;
    const auto number=std::from_chars(prefix.data()+colon+1,end,line);
    return number.ptr==end && number.ec==std::errc{}?line:0;
}

namespace {

constexpr std::size_t memoryLimit=1024*1024;
constexpr int instructionLimit=20000;

void* allocate(void* context,void* pointer,std::size_t oldSize,std::size_t size) {
    auto& used=*static_cast<std::size_t*>(context);
    if (!pointer) oldSize=0;
    if (size==0) {
        std::free(pointer);
        used-=oldSize;
        return nullptr;
    }
    if (size>memoryLimit || used-oldSize>memoryLimit-size) return nullptr;
    auto* result=std::realloc(pointer,size);
    if (result) used=used-oldSize+size;
    return result;
}

void limit(lua_State* state,lua_Debug*) {
    luaL_error(state,"Lua script exceeded its instruction budget");
}

}

LuaVm::LuaVm():state_(lua_newstate(allocate,&memory_)) {
    if (!state_) throw std::runtime_error("Could not initialize Lua");
    luaL_requiref(state_,LUA_MATHLIBNAME,luaopen_math,1);
    for (const auto* key : {"random","randomseed"}) {
        lua_pushnil(state_);
        lua_setfield(state_,-2,key);
    }
    lua_pop(state_,1);
}

LuaVm::~LuaVm() { lua_close(state_); }

void LuaVm::loadModule(const fs::path& path,const std::string* source) {
    const auto bytes=source?*source:readText(path);
    const auto filename="@"+path.filename().string();
    if (luaL_loadbufferx(state_,bytes.data(),bytes.size(),filename.c_str(),"t")!=LUA_OK ||
        call(state_,0,1)!=LUA_OK) throw std::runtime_error(error(state_));
}

int LuaVm::call(lua_State* state,int arguments,int results) {
    lua_sethook(state,limit,LUA_MASKCOUNT,instructionLimit);
    const auto status=lua_pcall(state,arguments,results,0);
    lua_sethook(state,nullptr,0,0);
    return status;
}

std::string LuaVm::error(lua_State* state) {
    const auto* message=lua_type(state,-1)==LUA_TSTRING?lua_tostring(state,-1):nullptr;
    return message?message:"Lua callback failed";
}

}
