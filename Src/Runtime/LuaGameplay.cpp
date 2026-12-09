#include "Runtime/LuaGameplay.hpp"
#include "Runtime/MapPropEdit.hpp"

extern "C" {
#include <lauxlib.h>
}

namespace cn {
namespace {

struct Context {
    const Json& game;
    const Json& scene;
    std::string_view event;
    float dt;
    MapPropEdit** world;
};

MapPropEdit* activeWorld(lua_State* state) {
    return *static_cast<MapPropEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
}

std::string_view stringArgument(lua_State* state,int index) {
    luaL_checktype(state,index,LUA_TSTRING);
    std::size_t length=0;
    const auto* value=lua_tolstring(state,index,&length);
    return {value,length};
}

SDL_FPoint pointArgument(lua_State* state,int index) {
    return {float(luaL_checknumber(state,index)),float(luaL_checknumber(state,index+1))};
}

int pushPosition(lua_State* state,std::optional<SDL_FPoint> position) {
    if (!position) { lua_pushnil(state); return 1; }
    lua_pushnumber(state,position->x);
    lua_pushnumber(state,position->y);
    return 2;
}

int pushEditResult(lua_State* state,const char* error) {
    if (error) {
        lua_pushnil(state);
        lua_pushstring(state,error);
        return 2;
    }
    lua_pushboolean(state,true);
    return 1;
}

void pushWorld(lua_State* state,MapPropEdit** world) {
    lua_createtable(state,0,4);
    const auto bind=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,world);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    bind("position",[](lua_State* state) {
        const auto id=stringArgument(state,1);
        const auto* world=activeWorld(state);
        return pushPosition(state,world?world->position(id):std::nullopt);
    });
    bind("player_position",[](lua_State* state) {
        const auto* world=activeWorld(state);
        return pushPosition(state,world?world->playerPosition():std::nullopt);
    });
    bind("move",[](lua_State* state) {
        const auto id=stringArgument(state,1);
        const auto point=pointArgument(state,2);
        auto* world=activeWorld(state);
        const char* error="no_map";
        try { if (world) error=world->move(id,point); }
        catch (const std::exception&) { error="edit_failed"; }
        return pushEditResult(state,error);
    });
    bind("spawn",[](lua_State* state) {
        const auto asset=stringArgument(state,1);
        const auto id=stringArgument(state,2);
        const auto point=pointArgument(state,3);
        auto* world=activeWorld(state);
        const char* error="no_map";
        try { if (world) error=world->spawn(asset,id,point); }
        catch (const std::exception&) { error="edit_failed"; }
        return pushEditResult(state,error);
    });
}

void pushVariables(lua_State* state,const Json& variables) {
    lua_createtable(state,0,static_cast<int>(variables.size()));
    for (auto item=variables.begin();item!=variables.end();++item) {
        if (item->is_boolean()) lua_pushboolean(state,item->get<bool>());
        else if (item->is_number_integer()) lua_pushinteger(state,item->get<lua_Integer>());
        else if (item->is_string()) {
            const auto& text=item->get_ref<const std::string&>();
            lua_pushlstring(state,text.data(),text.size());
        } else continue;
        lua_setfield(state,-2,item.key().c_str());
    }
}

int invoke(lua_State* state) {
    const auto& context=*static_cast<const Context*>(lua_touserdata(state,1));
    const auto callback=static_cast<LuaGameplay::Callback>(lua_tointeger(state,2));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,3));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,4));
    lua_createtable(state,0,3);
    pushVariables(state,context.game);
    lua_setfield(state,-2,"game");
    pushVariables(state,context.scene);
    lua_setfield(state,-2,"scene");
    pushWorld(state,context.world);
    lua_setfield(state,-2,"world");
    if (callback==LuaGameplay::Callback::Event)
        lua_pushlstring(state,context.event.data(),context.event.size());
    else if (callback==LuaGameplay::Callback::FixedUpdate)
        lua_pushnumber(state,context.dt);
    lua_call(state,callback==LuaGameplay::Callback::Start?2:3,1);
    return 1;
}

std::string readString(lua_State* state,int index) {
    if (lua_type(state,index)!=LUA_TSTRING) throw std::runtime_error("Expected a Lua string");
    size_t size=0;
    const auto* value=lua_tolstring(state,index,&size);
    return {value,size};
}

Json readVariables(lua_State* state,int index) {
    if (!lua_istable(state,index)) throw std::runtime_error("Variable changes must be a table");
    auto values=Json::object();
    lua_pushnil(state);
    while (lua_next(state,index)) {
        if (values.size()>=64) throw std::runtime_error("A Lua callback may change up to 64 variables per scope");
        const auto key=readString(state,-2);
        if (lua_isboolean(state,-1)) values[key]=bool(lua_toboolean(state,-1));
        else if (lua_isinteger(state,-1)) values[key]=lua_tointeger(state,-1);
        else if (lua_type(state,-1)==LUA_TSTRING) values[key]=readString(state,-1);
        else throw std::runtime_error("Lua variable "+key+" must be a boolean, integer or string");
        lua_pop(state,1);
    }
    return values;
}

std::vector<std::pair<std::string,std::string>> readModuleActions(lua_State* state,int index) {
    if (!lua_istable(state,index)) throw std::runtime_error("Lua actions must be a list");
    const auto length=lua_rawlen(state,index);
    if (length>64) throw std::runtime_error("A Lua callback may emit up to 64 actions");
    lua_pushnil(state);
    while (lua_next(state,index)) {
        const auto key=lua_tointeger(state,-2);
        if (!lua_isinteger(state,-2) || key<1 || static_cast<std::size_t>(key)>length)
            throw std::runtime_error("Lua actions must be an indexed list");
        lua_pop(state,1);
    }

    std::vector<std::pair<std::string,std::string>> actions;
    actions.reserve(length);
    for (std::size_t action=1;action<=length;++action) {
        lua_rawgeti(state,index,static_cast<lua_Integer>(action));
        if (!lua_istable(state,-1)) throw std::runtime_error("Each Lua action must be a table");
        lua_pushliteral(state,"type");
        lua_rawget(state,-2);
        auto type=readString(state,-1);
        lua_pop(state,1);
        lua_pushliteral(state,"target");
        lua_rawget(state,-2);
        auto target=readString(state,-1);
        lua_pop(state,2);
        actions.emplace_back(std::move(type),std::move(target));
    }
    return actions;
}

ScriptChanges readChanges(lua_State* state) {
    ScriptChanges changes;
    if (lua_isnil(state,1)) return changes;
    if (!lua_istable(state,1)) throw std::runtime_error("A Lua callback must return a table or nil");
    lua_pushnil(state);
    while (lua_next(state,1)) {
        const auto key=readString(state,-2);
        if (key=="game") changes.game=readVariables(state,lua_gettop(state));
        else if (key=="scene") changes.scene=readVariables(state,lua_gettop(state));
        else if (key=="actions") changes.actions=readModuleActions(state,lua_gettop(state));
        else if (key=="load_scene") {
            changes.loadScene=readString(state,-1);
            if (changes.loadScene.empty()) throw std::runtime_error("load_scene requires a scene ID");
        } else throw std::runtime_error("Unknown Lua callback result: "+key);
        lua_pop(state,1);
    }
    return changes;
}

}

LuaGameplay::LuaGameplay(const fs::path& path,const std::string* source)
    :module_(loadLuaGameplayModule(vm_,path,source)) {}

bool LuaGameplay::has(Callback callback) const {
    return module_.callbacks.at(static_cast<size_t>(callback))!=LUA_REFNIL;
}

ScriptChanges LuaGameplay::run(Callback callback,const Json& game,const Json& scene,
                               std::string_view event,float dt,MapPropEdit* world) {
    if (!has(callback)) return {};
    world_=world;
    const Context context{game,scene,event,dt,&world_};
    auto* state=vm_.state();
    struct ResetContext {
        lua_State* state;
        MapPropEdit*& world;
        ~ResetContext() { lua_settop(state,0); world=nullptr; }
    };
    const ResetContext reset{state,world_};
    lua_pushcfunction(state,invoke);
    lua_pushlightuserdata(state,const_cast<Context*>(&context));
    lua_pushinteger(state,static_cast<lua_Integer>(callback));
    lua_pushinteger(state,module_.callbacks.at(static_cast<size_t>(callback)));
    lua_pushinteger(state,module_.self);
    if (LuaVm::call(state,4,1)!=LUA_OK) throw std::runtime_error(LuaVm::error(state));
    return readChanges(state);
}

}
