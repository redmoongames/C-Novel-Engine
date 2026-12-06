#include "AI/LuaBehavior.hpp"

#include "Core/Project.hpp"

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include <array>
#include <cstdlib>

namespace cn {
namespace {

constexpr size_t memoryLimit=1024*1024;
constexpr int instructionLimit=20000;

void* allocate(void* context,void* pointer,size_t oldSize,size_t size) {
    auto& used=*static_cast<size_t*>(context);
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
    luaL_error(state,"behavior exceeded its instruction budget");
}

int call(lua_State* state,int arguments,int results) {
    lua_sethook(state,limit,LUA_MASKCOUNT,instructionLimit);
    const auto status=lua_pcall(state,arguments,results,0);
    lua_sethook(state,nullptr,0,0);
    return status;
}

std::string errorMessage(lua_State* state) {
    const auto* message=lua_tostring(state,-1);
    return message?message:"behavior failed";
}

void number(lua_State* state,const char* key,float value) {
    lua_pushnumber(state,value);
    lua_setfield(state,-2,key);
}
void flag(lua_State* state,const char* key,bool value) {
    lua_pushboolean(state,value);
    lua_setfield(state,-2,key);
}

int update(lua_State* state) {
    const auto* context=static_cast<const BehaviorContext*>(lua_touserdata(state,1));
    const auto dt=lua_tonumber(state,2);
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,3));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,4));
    lua_createtable(state,0,10);
    number(state,"distance",context->distance);
    number(state,"distance_from_home",context->distanceFromHome);
    number(state,"attack_range",context->attackRange);
    number(state,"sight_range",context->sightRange);
    number(state,"leash_range",context->leashRange);
    number(state,"health",float(context->health));
    flag(state,"sees_player",context->seesPlayer);
    flag(state,"attack_ready",context->attackReady);
    flag(state,"alerted",context->alerted);
    number(state,"retreat_range",context->retreatRange);
    lua_pushnumber(state,dt);
    lua_call(state,3,1);
    return 1;
}

int notify(lua_State* state) {
    const auto& event=*static_cast<const BehaviorEventData*>(lua_touserdata(state,1));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,2));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,3));
    lua_createtable(state,0,5);
    lua_pushliteral(state,"player");
    lua_setfield(state,-2,"source");
    number(state,"x",event.x);
    number(state,"y",event.y);
    lua_pushinteger(state,event.health);
    lua_setfield(state,-2,"health");
    lua_pushinteger(state,event.damage);
    lua_setfield(state,-2,"damage");
    lua_call(state,2,0);
    return 0;
}

constexpr std::array eventNames{"on_player_detected","on_damage","on_death"};

constexpr std::array intents{
    std::pair{"wait",BehaviorIntent::Wait},std::pair{"approach",BehaviorIntent::Approach},
    std::pair{"retreat",BehaviorIntent::Retreat},std::pair{"return_home",BehaviorIntent::ReturnHome},
    std::pair{"attack",BehaviorIntent::Attack},std::pair{"patrol",BehaviorIntent::Patrol}
};

}

struct LuaBehavior::State {
    size_t memory=0;
    lua_State* lua=lua_newstate(allocate,&memory);
    int data=LUA_NOREF, tick=LUA_NOREF, start=LUA_NOREF;
    std::array<int,eventNames.size()> events{};
    ~State() { if (lua) lua_close(lua); }
};

std::string_view behaviorEventName(BehaviorEvent event) {
    return eventNames.at(static_cast<size_t>(event));
}

LuaBehavior::LuaBehavior(const fs::path& path,const std::string* overrideSource):vm_(std::make_unique<State>()) {
    auto* state=vm_->lua;
    if (!state) throw std::runtime_error("Could not initialize Lua");
    luaL_requiref(state,LUA_MATHLIBNAME,luaopen_math,1);
    for (const auto* key : {"random","randomseed"}) {
        lua_pushnil(state);
        lua_setfield(state,-2,key);
    }
    lua_pop(state,1);
    const auto bytes=overrideSource?*overrideSource:readText(path);
    const auto filename="@"+path.filename().string();
    if (luaL_loadbufferx(state,bytes.data(),bytes.size(),filename.c_str(),"t")!=LUA_OK ||
        call(state,0,1)!=LUA_OK) throw std::runtime_error(errorMessage(state));
    if (!lua_istable(state,-1)) throw std::runtime_error("A behavior must return a table");
    lua_getfield(state,-1,"fixed_update");
    if (!lua_isfunction(state,-1)) throw std::runtime_error("A behavior needs fixed_update(self, context, dt)");
    vm_->tick=luaL_ref(state,LUA_REGISTRYINDEX);
    lua_newtable(state);
    vm_->data=luaL_ref(state,LUA_REGISTRYINDEX);
    const auto optionalCallback=[&](const char* name) {
        lua_getfield(state,-1,name);
        if (lua_isnil(state,-1)) {
            lua_pop(state,1);
            return LUA_NOREF;
        }
        if (!lua_isfunction(state,-1)) throw std::runtime_error(std::string(name)+" must be a function");
        return luaL_ref(state,LUA_REGISTRYINDEX);
    };
    vm_->start=optionalCallback("on_start");
    for (size_t i=0;i<eventNames.size();++i) vm_->events[i]=optionalCallback(eventNames[i]);
    lua_settop(state,0);
}

LuaBehavior::~LuaBehavior()=default;

bool LuaBehavior::start() {
    if (!error_.empty()) return false;
    if (vm_->start==LUA_NOREF) return true;
    auto* state=vm_->lua;
    lua_rawgeti(state,LUA_REGISTRYINDEX,vm_->start);
    luaL_unref(state,LUA_REGISTRYINDEX,vm_->start);
    vm_->start=LUA_NOREF;
    lua_rawgeti(state,LUA_REGISTRYINDEX,vm_->data);
    if (call(state,1,0)==LUA_OK) return true;
    error_=errorMessage(state);
    lua_settop(state,0);
    return false;
}

bool LuaBehavior::notify(BehaviorEvent event,const BehaviorEventData& data) {
    const auto callback=vm_->events.at(static_cast<size_t>(event));
    if (callback==LUA_NOREF || !start()) return false;
    auto* state=vm_->lua;
    lua_pushcfunction(state,cn::notify);
    lua_pushlightuserdata(state,const_cast<BehaviorEventData*>(&data));
    lua_pushinteger(state,callback);
    lua_pushinteger(state,vm_->data);
    if (call(state,3,0)==LUA_OK) return true;
    error_=errorMessage(state);
    lua_settop(state,0);
    return false;
}

BehaviorIntent LuaBehavior::update(float dt,const BehaviorContext& context) {
    if (!start()) return BehaviorIntent::Wait;
    auto* state=vm_->lua;
    lua_pushcfunction(state,cn::update);
    lua_pushlightuserdata(state,const_cast<BehaviorContext*>(&context));
    lua_pushnumber(state,dt);
    lua_pushinteger(state,vm_->tick);
    lua_pushinteger(state,vm_->data);
    if (call(state,4,1)!=LUA_OK) error_=errorMessage(state);
    else if (lua_type(state,-1)==LUA_TSTRING) {
        const std::string_view intent=lua_tostring(state,-1);
        for (const auto& [name,value] : intents) {
            if (intent!=name) continue;
            lua_pop(state,1);
            return value;
        }
        error_="Unknown behavior intent: "+std::string(intent);
    } else error_="fixed_update must return an intent";
    lua_settop(state,0);
    return BehaviorIntent::Wait;
}

}
