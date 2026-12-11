#include "Runtime/LuaGameplay.hpp"
#include "Runtime/MapPropEdit.hpp"

#include <cmath>
#include <limits>

extern "C" {
#include <lauxlib.h>
}

namespace cn {

ScriptTimers::Id ScriptTimers::schedule(double seconds,bool repeating,Event event) {
    if (!std::isfinite(seconds) || seconds<0. || seconds>86400. || (repeating && seconds==0.) ||
        event.name.empty() || event.name.size()>128 || pending_.size()>=64) return 0;
    const auto period=std::max<Id>(1,static_cast<Id>(std::ceil(seconds*simulationTicksPerSecond)));
    const auto id=next_++;
    pending_.emplace(id,Timer{tick_+period,repeating?period:0,std::move(event)});
    return id;
}

std::vector<ScriptTimers::Id> ScriptTimers::step() {
    ++tick_;
    std::vector<Id> due;
    for (const auto& [id,timer]:pending_)
        if (timer.due<=tick_) due.push_back(id);
    return due;
}

std::optional<ScriptTimers::Event> ScriptTimers::take(Id id) {
    const auto it=pending_.find(id);
    if (it==pending_.end() || it->second.due>tick_) return std::nullopt;
    auto event=it->second.event;
    if (it->second.period) it->second.due=tick_+it->second.period;
    else pending_.erase(it);
    return event;
}

struct LuaCanvasEdit {
    const LuaGameplayOptions::CanvasLookup& lookup;
    std::vector<std::pair<InteractionAction::Kind,std::string>> changes;

    template<InteractionAction::Kind operation>
    static int invoke(lua_State* state);
    static int isOpen(lua_State* state);
    static void push(lua_State* state,LuaCanvasEdit** canvas);

    std::optional<bool> open(std::string_view id) const {
        using Kind=InteractionAction::Kind;
        auto value=lookup?lookup(id):std::nullopt;
        if (value) for (const auto& [operation,target]:changes)
            if (target==id) *value=operation==Kind::ToggleUi?!*value:operation==Kind::OpenUi;
        return value;
    }
};

struct LuaSaveEdit {
    const Json* original;
    bool slotsAvailable;
    std::optional<Json> changed;
    std::optional<SaveSlotRequest> request;
    static void push(lua_State* state,LuaSaveEdit** save);
    template<SaveSlotRequest::Kind kind>
    static int slot(lua_State* state);
};

struct LuaEntityEdit {
    const LuaGameplayOptions::StateLookup& lookup;
    const std::function<Json(std::string_view,bool)>& query;
    std::optional<std::pair<std::string,std::string>> state;
    static void push(lua_State* state,LuaEntityEdit** entities);
};

struct LuaInventoryEdit {
    const ItemContainers* original;
    std::optional<ItemContainers> changed;
    std::vector<std::pair<std::string,Json>> events;
    static void push(lua_State* state,LuaInventoryEdit** inventory);

    const ItemContainers& view() const { return changed?*changed:*original; }
    ItemContainers& edit() {
        if (!changed) changed=*original;
        return *changed;
    }
};

struct LuaTimeEdit {
    const GameClock* original;
    bool writable;
    std::optional<GameClock> changed;
    static void push(lua_State* state,LuaTimeEdit** clock);
};

struct LuaTimerEdit {
    const ScriptTimers* original;
    std::optional<ScriptTimers> changed;
    static void push(lua_State* state,LuaTimerEdit** timers);
};

struct LuaCraftEdit {
    const Crafting* original;
    LuaInventoryEdit& inventory;
    const Json& game;
    std::optional<Crafting> changed;
    std::optional<Json> variables;
    static void push(lua_State*,LuaCraftEdit**);
};

struct LuaQuestEdit {
    const QuestBook* original;
    LuaCraftEdit& craft;
    std::optional<QuestBook> changed;
    QuestBook::Events events;
    static void push(lua_State*,LuaQuestEdit**);
};

struct LuaEventEdit {
    bool available;
    ScriptSubscriptions subscriptions;
    std::vector<ScriptEvent> emitted;
    static void push(lua_State*,LuaEventEdit**);
};

struct LuaAudioEdit {
    const std::function<bool(std::string_view)>& source;
    std::vector<AudioEdit> changes;
    static void push(lua_State*,LuaAudioEdit**);
};

struct LuaAnimationEdit {
    const std::function<bool(std::string_view,std::string_view)>& available;
    std::vector<std::pair<std::string,std::string>> changes;
    static void push(lua_State*,LuaAnimationEdit**);
};

namespace {

struct Context {
    const Json& game;
    const Json& scene;
    const LuaGameplayOptions& options;
    MapPropEdit** world;
    LuaCanvasEdit** canvas;
    LuaSaveEdit** save;
    LuaEntityEdit** entities;
    LuaInventoryEdit** inventory;
    LuaTimeEdit** clock;
    LuaTimerEdit** timers;
    LuaCraftEdit** crafting;
    LuaQuestEdit** quests;
    LuaEventEdit** events;
    LuaAudioEdit** audio;
    LuaAnimationEdit** animation;
    const LuaGameplayOptions** activeOptions;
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

void pushJson(lua_State* state,const Json& value,int depth=0) {
    if (depth>16 || !lua_checkstack(state,4)) luaL_error(state,"Lua data is nested too deeply");
    if (value.is_array()) {
        lua_createtable(state,static_cast<int>(value.size()),0);
        lua_Integer index=1;
        for (const auto& entry:value) {
            pushJson(state,entry,depth+1);
            lua_rawseti(state,-2,index++);
        }
    } else if (value.is_object()) {
        lua_createtable(state,0,static_cast<int>(value.size()));
        for (auto entry=value.begin();entry!=value.end();++entry) {
            lua_pushlstring(state,entry.key().data(),entry.key().size());
            pushJson(state,*entry,depth+1);
            lua_rawset(state,-3);
        }
    } else if (value.is_boolean()) lua_pushboolean(state,value.get<bool>());
    else if (value.is_number_unsigned()) {
        const auto number=value.get<std::uint64_t>();
        if (number<=static_cast<std::uint64_t>(LUA_MAXINTEGER)) lua_pushinteger(state,static_cast<lua_Integer>(number));
        else lua_pushnumber(state,static_cast<lua_Number>(number));
    } else if (value.is_number_integer()) lua_pushinteger(state,value.get<lua_Integer>());
    else if (value.is_number()) lua_pushnumber(state,value.get<lua_Number>());
    else if (value.is_string()) {
        const auto& text=value.get_ref<const std::string&>();
        lua_pushlstring(state,text.data(),text.size());
    } else lua_pushnil(state);
}

int invoke(lua_State* state) {
    const auto& context=*static_cast<const Context*>(lua_touserdata(state,1));
    const auto callback=static_cast<LuaGameplay::Callback>(lua_tointeger(state,2));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,3));
    lua_rawgeti(state,LUA_REGISTRYINDEX,lua_tointeger(state,4));
    lua_createtable(state,0,4);
    pushVariables(state,context.game);
    lua_setfield(state,-2,"game");
    pushVariables(state,context.scene);
    lua_setfield(state,-2,"scene");
    if (context.options.buildFlags && context.options.buildFlags->is_object())
        pushVariables(state,*context.options.buildFlags);
    else lua_newtable(state);
    lua_setfield(state,-2,"buildFlags");
    pushWorld(state,context.world);
    lua_setfield(state,-2,"world");
    LuaCanvasEdit::push(state,context.canvas);
    lua_setfield(state,-2,"ui");
    LuaSaveEdit::push(state,context.save);
    lua_setfield(state,-2,"save");
    LuaEntityEdit::push(state,context.entities);
    lua_setfield(state,-2,"entities");
    LuaInventoryEdit::push(state,context.inventory);
    lua_setfield(state,-2,"inventory");
    LuaTimeEdit::push(state,context.clock);
    lua_setfield(state,-2,"time");
    LuaTimerEdit::push(state,context.timers);
    lua_setfield(state,-2,"timers");
    LuaCraftEdit::push(state,context.crafting);
    lua_setfield(state,-2,"craft");
    LuaQuestEdit::push(state,context.quests);
    lua_setfield(state,-2,"quests");
    LuaEventEdit::push(state,context.events);
    lua_setfield(state,-2,"events");
    LuaAudioEdit::push(state,context.audio);
    lua_setfield(state,-2,"audio");
    LuaAnimationEdit::push(state,context.animation);
    lua_setfield(state,-2,"animation");
    lua_createtable(state,0,1);
    lua_pushlightuserdata(state,context.activeOptions);
    lua_pushcclosure(state,[](lua_State* state) {
        const auto* options=*static_cast<const LuaGameplayOptions**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto name=stringArgument(state,1);
        const auto input=options && options->input?options->input(name):std::nullopt;
        if (!input) { lua_pushnil(state); return 1; }
        lua_createtable(state,0,4);
        lua_pushboolean(state,input->pressed); lua_setfield(state,-2,"pressed");
        lua_pushboolean(state,input->held); lua_setfield(state,-2,"held");
        lua_pushboolean(state,input->released); lua_setfield(state,-2,"released");
        lua_pushboolean(state,input->cancelled); lua_setfield(state,-2,"cancelled");
        return 1;
    },1);
    lua_setfield(state,-2,"action");
    lua_setfield(state,-2,"input");
    lua_createtable(state,0,5);
    const auto playerMethod=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,context.activeOptions);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    playerMethod("route",[](lua_State* state) {
        const auto* options=*static_cast<const LuaGameplayOptions**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto point=pointArgument(state,1);
        const auto distance=options && options->route?options->route(point):std::nullopt;
        if (distance) lua_pushnumber(state,*distance);
        else lua_pushnil(state);
        return 1;
    });
    playerMethod("movement",[](lua_State* state) {
        const auto* options=*static_cast<const LuaGameplayOptions**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto status=options && options->movement?options->movement():std::string_view("idle");
        lua_pushlstring(state,status.data(),status.size());
        return 1;
    });
    const std::pair<const char*,PlayerCommand::Kind> commands[]={{"move_to",PlayerCommand::Kind::Move},
        {"cancel",PlayerCommand::Kind::Cancel},{"face",PlayerCommand::Kind::Face}};
    for (const auto& [name,kind]:commands) {
        lua_pushlightuserdata(state,context.activeOptions);
        lua_pushinteger(state,static_cast<int>(kind));
        lua_pushcclosure(state,[](lua_State* state) {
            const auto* options=*static_cast<const LuaGameplayOptions**>(lua_touserdata(state,lua_upvalueindex(1)));
            const auto kind=static_cast<PlayerCommand::Kind>(lua_tointeger(state,lua_upvalueindex(2)));
            const auto point=kind==PlayerCommand::Kind::Cancel?SDL_FPoint{}:pointArgument(state,1);
            const bool valid=std::isfinite(point.x) && std::isfinite(point.y) &&
                (kind!=PlayerCommand::Kind::Face || point.x!=0.f || point.y!=0.f);
            lua_pushboolean(state,valid && options && options->playerCommand && options->playerCommand({kind,point}));
            return 1;
        },2);
        lua_setfield(state,-2,name);
    }
    lua_setfield(state,-2,"player");
    const auto& options=context.options;
    if (options.settings) {
        pushJson(state,*options.settings);
        lua_setfield(state,-2,"settings");
    }
    if (!options.source.empty()) {
        lua_pushlstring(state,options.source.data(),options.source.size());
        lua_setfield(state,-2,"event_source");
    }
    int arguments=2;
    if (callback==LuaGameplay::Callback::FixedUpdate) {
        lua_pushnumber(state,options.dt);
        ++arguments;
    } else if (callback!=LuaGameplay::Callback::Start && callback!=LuaGameplay::Callback::Save &&
               callback!=LuaGameplay::Callback::Load) {
        lua_pushlstring(state,options.event.data(),options.event.size());
        if (!options.payload || options.payload->is_null()) ++arguments;
        else {
            pushJson(state,*options.payload);
            arguments+=2;
        }
    }
    lua_call(state,arguments,1);
    return 1;
}

std::string readString(lua_State* state,int index) {
    if (lua_type(state,index)!=LUA_TSTRING) throw std::runtime_error("Expected a Lua string");
    size_t size=0;
    const auto* value=lua_tolstring(state,index,&size);
    return {value,size};
}

Json readSerializable(lua_State* state,int index,int depth,std::size_t& budget) {
    if (depth>16 || budget==0 || !lua_checkstack(state,4)) throw std::runtime_error("Lua save data is too large");
    --budget;
    switch (lua_type(state,index)) {
    case LUA_TNIL: return nullptr;
    case LUA_TBOOLEAN: return bool(lua_toboolean(state,index));
    case LUA_TSTRING: return readString(state,index);
    case LUA_TNUMBER:
        if (lua_isinteger(state,index)) return lua_tointeger(state,index);
        if (const auto value=lua_tonumber(state,index);std::isfinite(value)) return value;
        throw std::runtime_error("Lua save numbers must be finite");
    case LUA_TTABLE: {
        index=lua_absindex(state,index);
        const auto arraySize=lua_rawlen(state,index);
        auto value=arraySize?Json::array():Json::object();
        if (arraySize>budget) throw std::runtime_error("Lua save array is too large");
        if (arraySize) value.get_ref<Json::array_t&>().resize(arraySize);
        std::size_t entries=0;
        lua_pushnil(state);
        while (lua_next(state,index)) {
            if (arraySize) {
                const auto key=lua_tointeger(state,-2);
                if (!lua_isinteger(state,-2) || key<1 || static_cast<std::size_t>(key)>arraySize)
                    throw std::runtime_error("Lua save arrays must have consecutive integer keys");
                value.at(static_cast<std::size_t>(key)-1)=readSerializable(state,-1,depth+1,budget);
            } else {
                auto key=readString(state,-2);
                value[std::move(key)]=readSerializable(state,-1,depth+1,budget);
            }
            ++entries;
            lua_pop(state,1);
        }
        if (arraySize && entries!=arraySize) throw std::runtime_error("Lua save arrays cannot have holes");
        return value;
    }
    default: throw std::runtime_error("Lua saves support booleans, numbers, strings and tables");
    }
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

ScriptChanges readChanges(lua_State* state,LuaGameplay::Callback callback) {
    ScriptChanges changes;
    if (lua_isnil(state,1)) return changes;
    if (!lua_istable(state,1)) throw std::runtime_error("A Lua callback must return a table or nil");
    lua_pushnil(state);
    while (lua_next(state,1)) {
        const auto key=readString(state,-2);
        if (key=="game") changes.game=readVariables(state,lua_gettop(state));
        else if (key=="scene") changes.scene=readVariables(state,lua_gettop(state));
        else if (key=="actions") changes.actions=readModuleActions(state,lua_gettop(state));
        else if (key=="handled" && callback==LuaGameplay::Callback::Input && lua_isboolean(state,-1))
            changes.handled=lua_toboolean(state,-1);
        else if (key=="load_scene") {
            changes.loadScene=readString(state,-1);
            if (changes.loadScene.empty()) throw std::runtime_error("load_scene requires a scene ID");
        } else throw std::runtime_error("Unknown Lua callback result: "+key);
        lua_pop(state,1);
    }
    return changes;
}

}

template<InteractionAction::Kind operation>
int LuaCanvasEdit::invoke(lua_State* state) {
    const auto id=stringArgument(state,1);
    auto* canvas=*static_cast<LuaCanvasEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
    if (!canvas) return pushEditResult(state,"no_scene");
    try {
        if (!canvas->open(id)) return pushEditResult(state,"unknown_canvas");
        if (canvas->changes.size()>=64) return pushEditResult(state,"too_many_canvas_actions");
        canvas->changes.emplace_back(operation,id);
    } catch (const std::exception&) { return pushEditResult(state,"edit_failed"); }
    return pushEditResult(state,nullptr);
}

int LuaCanvasEdit::isOpen(lua_State* state) {
    const auto id=stringArgument(state,1);
    const auto* canvas=*static_cast<LuaCanvasEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
    try {
        if (canvas) if (const auto open=canvas->open(id)) {
            lua_pushboolean(state,*open);
            return 1;
        }
    } catch (const std::exception&) {}
    lua_pushnil(state);
    return 1;
}

void LuaCanvasEdit::push(lua_State* state,LuaCanvasEdit** canvas) {
    using Kind=InteractionAction::Kind;
    lua_createtable(state,0,4);
    const auto bind=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,canvas);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    bind("open",invoke<Kind::OpenUi>);
    bind("close",invoke<Kind::CloseUi>);
    bind("toggle",invoke<Kind::ToggleUi>);
    bind("is_open",isOpen);
}

template<SaveSlotRequest::Kind kind>
int LuaSaveEdit::slot(lua_State* state) {
    const auto number=luaL_checkinteger(state,1);
    auto* edit=*static_cast<LuaSaveEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
    if (!edit || !edit->slotsAvailable) return pushEditResult(state,"no_save_profile");
    if (number<1 || number>manualSaveSlotCount) return pushEditResult(state,"invalid_save_slot");
    if (edit->request) return pushEditResult(state,"save_request_already_queued");
    edit->request=SaveSlotRequest{kind,static_cast<int>(number)};
    return pushEditResult(state,nullptr);
}

void LuaSaveEdit::push(lua_State* state,LuaSaveEdit** save) {
    lua_createtable(state,0,5);
    const auto bind=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,save);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    bind("get",[](lua_State* state) {
        const auto key=stringArgument(state,1);
        const auto* edit=*static_cast<LuaSaveEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto* initial=edit?(edit->changed?&*edit->changed:edit->original):nullptr;
        if (initial) if (const auto found=initial->find(key);found!=initial->end()) {
            pushJson(state,*found);
            return 1;
        }
        lua_pushnil(state);
        return 1;
    });
    bind("set",[](lua_State* state) {
        const auto key=stringArgument(state,1);
        auto* edit=*static_cast<LuaSaveEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->original) return pushEditResult(state,"no_save_context");
        if (key.empty() || key.size()>128) return pushEditResult(state,"invalid_save_key");
        const auto top=lua_gettop(state);
        try {
            auto next=edit->changed?*edit->changed:*edit->original;
            if (lua_isnoneornil(state,2)) next.erase(std::string(key));
            else {
                std::size_t budget=4096;
                next[std::string(key)]=readSerializable(state,2,0,budget);
            }
            if (next.dump().size()>65536) return pushEditResult(state,"save_data_too_large");
            edit->changed=std::move(next);
        } catch (const std::exception&) {
            lua_settop(state,top);
            return pushEditResult(state,"invalid_save_value");
        }
        return pushEditResult(state,nullptr);
    });
    bind("save",slot<SaveSlotRequest::Kind::Save>);
    bind("load",slot<SaveSlotRequest::Kind::Load>);
    bind("delete",slot<SaveSlotRequest::Kind::Delete>);
}

void LuaEntityEdit::push(lua_State* state,LuaEntityEdit** entities) {
    lua_createtable(state,0,6);
    const auto bind=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,entities);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    bind("state",[](lua_State* state) {
        const auto id=stringArgument(state,1);
        const auto* edit=*static_cast<LuaEntityEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        try {
            if (edit && edit->lookup) {
                const auto value=edit->state && edit->state->first==id?
                    std::optional{edit->state->second}:edit->lookup(id,{});
                if (value) {
                    lua_pushlstring(state,value->data(),value->size());
                    return 1;
                }
            }
        } catch (const std::exception&) {}
        lua_pushnil(state);
        return 1;
    });
    bind("set_state",[](lua_State* state) {
        const auto id=stringArgument(state,1), value=stringArgument(state,2);
        auto* edit=*static_cast<LuaEntityEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->lookup || value.empty()) return pushEditResult(state,"unknown_state");
        if (edit->state) return pushEditResult(state,"state_edit_pending");
        try {
            if (!edit->lookup(id,value)) return pushEditResult(state,"unknown_state");
            edit->state.emplace(id,value);
        } catch (const std::exception&) { return pushEditResult(state,"edit_failed"); }
        return pushEditResult(state,nullptr);
    });
    enum Operation { Find, Filter, Nearest, Position };
    const auto query=[](lua_State* state)->int {
        const auto operation=static_cast<Operation>(lua_tointeger(state,lua_upvalueindex(2)));
        const auto selector=stringArgument(state,1);
        const auto* edit=*static_cast<LuaEntityEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto point=operation==Nearest?pointArgument(state,2):SDL_FPoint{};
        try {
            if (edit && edit->query) {
                const auto data=edit->query(selector,operation==Filter || operation==Nearest);
                if (operation==Position) {
                    if (data.contains("x") && data.contains("y")) return pushPosition(state,SDL_FPoint{data.at("x"),data.at("y")});
                } else if (operation==Nearest) {
                    const Json* nearest=nullptr;
                    auto distance=std::numeric_limits<double>::infinity();
                    for (const auto& item:data) {
                        if (!item.contains("x") || !item.contains("y")) continue;
                        const auto candidate=std::hypot(item.at("x").get<double>()-point.x,item.at("y").get<double>()-point.y);
                        if (candidate<distance) { nearest=&item; distance=candidate; }
                    }
                    if (nearest) { pushJson(state,*nearest); return 1; }
                } else { pushJson(state,data); return 1; }
            }
        } catch (const std::exception&) {}
        lua_pushnil(state);
        return 1;
    };
    const std::pair<const char*,Operation> methods[]={{"find",Find},{"filter",Filter},{"nearest",Nearest},{"position",Position}};
    for (const auto& [name,operation]:methods) {
        lua_pushlightuserdata(state,entities);
        lua_pushinteger(state,operation);
        lua_pushcclosure(state,query,2);
        lua_setfield(state,-2,name);
    }
}

void LuaInventoryEdit::push(lua_State* state,LuaInventoryEdit** inventory) {
    enum Operation { Add, Remove, Count, Has, CanAdd, Slots, Selected, Select, Move, Split, Merge, Sort };
    using Transfer=ItemContainers::Transfer;
    lua_createtable(state,0,12);
    const auto callback=[](lua_State* state)->int {
        const auto operation=static_cast<Operation>(lua_tointeger(state,lua_upvalueindex(2)));
        const auto container=stringArgument(state,1);
        auto* inventory=*static_cast<LuaInventoryEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!inventory || !inventory->original) return pushEditResult(state,"no_inventory");
        const auto integer=[&](int arg,int fallback) {
            const auto value=luaL_optinteger(state,arg,fallback);
            if (value<std::numeric_limits<int>::min() || value>std::numeric_limits<int>::max())
                luaL_argerror(state,arg,"integer out of range");
            return static_cast<int>(value);
        };
        try {
            if (operation==Slots) {
                auto result=inventory->view().slots(container);
                for (std::size_t index=0;index<result.size();++index) {
                    if (result[index].is_null()) result[index]={{"count",0}};
                    result[index]["slot"]=index+1;
                }
                pushJson(state,result);
                return 1;
            }
            if (operation==Selected) {
                if (const auto slot=inventory->view().selected(container)) lua_pushinteger(state,*slot);
                else lua_pushnil(state);
                return 1;
            }
            bool success=false;
            if (operation==Select) success=inventory->edit().select(container,integer(2,0));
            else if (operation==Sort) success=inventory->edit().sort(container);
            else if (operation==Move || operation==Split || operation==Merge) {
                const auto from=integer(2,-1);
                const auto to=stringArgument(state,3);
                const auto slot=integer(4,-1), amount=integer(5,0);
                const auto mode=operation==Move?Transfer::Move:operation==Split?Transfer::Split:Transfer::Merge;
                success=inventory->edit().transfer(container,from,to,slot,amount,mode);
            } else {
                const auto item=stringArgument(state,2);
                const auto amount=operation==Count?0:integer(3,1);
                const int qualityArg=operation==Count?3:4;
                const auto quality=lua_isnoneornil(state,qualityArg)?std::nullopt:std::optional{integer(qualityArg,0)};
                if (operation==Count) {
                    lua_pushinteger(state,inventory->view().count(container,item,quality));
                    return 1;
                }
                if (operation==Has) success=amount>0 && inventory->view().count(container,item,quality)>=amount;
                else if (operation==CanAdd) success=inventory->view().canAdd(container,item,amount,quality);
                else {
                    if (inventory->events.size()>=64) return pushEditResult(state,"inventory_event_limit");
                    success=operation==Add?inventory->edit().add(container,item,amount,quality):
                        inventory->edit().remove(container,item,amount,quality);
                    if (success || operation==Add)
                        inventory->events.emplace_back(operation==Add?(success?"on_item_added":"on_inventory_full"):"on_item_removed",
                            Json{{"container",container},{"item",item},{"count",amount},{"quality",quality?Json(*quality):Json(nullptr)}});
                }
            }
            lua_pushboolean(state,success);
            return 1;
        } catch (const std::exception&) { return pushEditResult(state,"inventory_edit_failed"); }
    };
    const std::pair<const char*,Operation> methods[]={{"add",Add},{"remove",Remove},{"count",Count},{"has",Has},
        {"canAdd",CanAdd},{"slots",Slots},{"selected",Selected},{"select",Select},{"move",Move},{"split",Split},
        {"merge",Merge},{"sort",Sort}};
    for (const auto& [name,operation]:methods) {
        lua_pushlightuserdata(state,inventory);
        lua_pushinteger(state,operation);
        lua_pushcclosure(state,callback,2);
        lua_setfield(state,-2,name);
    }
}

void LuaTimeEdit::push(lua_State* state,LuaTimeEdit** clock) {
    lua_createtable(state,0,6);
    const auto* original=(*clock)->original;
    if (original && original->enabled()) {
        lua_pushinteger(state,original->day());
        lua_setfield(state,-2,"day");
        lua_pushinteger(state,original->dayOfWeek());
        lua_setfield(state,-2,"dayOfWeek");
        lua_pushnumber(state,original->seconds());
        lua_setfield(state,-2,"seconds");
        const auto phase=original->phase();
        lua_pushlstring(state,phase.data(),phase.size());
        lua_setfield(state,-2,"phase");
    }
    const auto bind=[&](const char* name,lua_CFunction callback) {
        lua_pushlightuserdata(state,clock);
        lua_pushcclosure(state,callback,1);
        lua_setfield(state,-2,name);
    };
    bind("sleep",[](lua_State* state) {
        auto* edit=*static_cast<LuaTimeEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->writable || !edit->original || !edit->original->enabled())
            return pushEditResult(state,"no_game_clock");
        if (!edit->changed) edit->changed=*edit->original;
        lua_pushboolean(state,edit->changed->sleep());
        return 1;
    });
    bind("set_time",[](lua_State* state) {
        const auto day=luaL_checkinteger(state,1);
        const auto seconds=luaL_checknumber(state,2);
        auto* edit=*static_cast<LuaTimeEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->writable || !edit->original || !edit->original->enabled())
            return pushEditResult(state,"no_game_clock");
        if (day<1 || day>std::numeric_limits<int>::max()) return pushEditResult(state,"invalid_day");
        if (!edit->changed) edit->changed=*edit->original;
        lua_pushboolean(state,edit->changed->setTime(static_cast<int>(day),seconds));
        return 1;
    });
}

void LuaTimerEdit::push(lua_State* state,LuaTimerEdit** timers) {
    lua_createtable(state,0,3);
    const auto schedule=[](lua_State* state)->int {
        const auto seconds=luaL_checknumber(state,1);
        const auto name=stringArgument(state,2);
        const auto repeats=lua_toboolean(state,lua_upvalueindex(2));
        auto* edit=*static_cast<LuaTimerEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->original) return pushEditResult(state,"no_timer_context");
        const auto top=lua_gettop(state);
        try {
            std::size_t budget=4096;
            auto payload=lua_isnoneornil(state,3)?Json(nullptr):readSerializable(state,3,0,budget);
            if (payload.dump().size()>65536) return pushEditResult(state,"timer_payload_too_large");
            if (!edit->changed) edit->changed=*edit->original;
            const auto id=edit->changed->schedule(seconds,repeats,{std::string(name),std::move(payload)});
            if (!id) return pushEditResult(state,"timer_rejected");
            lua_pushinteger(state,id);
            return 1;
        } catch (const std::exception&) {
            lua_settop(state,top);
            return pushEditResult(state,"invalid_timer_payload");
        }
    };
    for (const auto* name:{"after","every"}) {
        lua_pushlightuserdata(state,timers);
        lua_pushboolean(state,std::string_view(name)=="every");
        lua_pushcclosure(state,schedule,2);
        lua_setfield(state,-2,name);
    }
    lua_pushlightuserdata(state,timers);
    lua_pushcclosure(state,[](lua_State* state) {
        const auto id=luaL_checkinteger(state,1);
        auto* edit=*static_cast<LuaTimerEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        try {
            if (!edit || !edit->original) return pushEditResult(state,"no_timer_context");
            if (!edit->changed) edit->changed=*edit->original;
            lua_pushboolean(state,edit->changed->cancel(id));
            return 1;
        } catch (const std::exception&) { return pushEditResult(state,"timer_edit_failed"); }
    },1);
    lua_setfield(state,-2,"cancel");
}

void LuaCraftEdit::push(lua_State* state,LuaCraftEdit** crafting) {
    enum Operation { Start, Cancel, Queue, CanCraft, Output };
    lua_createtable(state,0,5);
    const auto callback=[](lua_State* state)->int {
        const auto operation=static_cast<Operation>(lua_tointeger(state,lua_upvalueindex(2)));
        const auto id=stringArgument(state,1);
        auto* edit=*static_cast<LuaCraftEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->original || !edit->inventory.original) return pushEditResult(state,"no_crafting_context");
        const auto index=operation==Cancel?luaL_checkinteger(state,2):0;
        if (index<0 || index>std::numeric_limits<int>::max()) return pushEditResult(state,"invalid_order");
        try {
            const auto& view=edit->changed?*edit->changed:*edit->original;
            const auto& game=edit->variables?*edit->variables:edit->game;
            if (operation==Queue || operation==Output) {
                pushJson(state,operation==Queue?view.queue(id):view.output(id));
                return 1;
            }
            if (operation==CanCraft) {
                lua_pushboolean(state,view.canCraft(id,edit->inventory.view(),game));
                return 1;
            }
            if (!edit->changed) edit->changed=*edit->original;
            if (!edit->variables) edit->variables=edit->game;
            auto& inventory=edit->inventory.edit();
            const auto success=operation==Start?edit->changed->start(id,inventory,*edit->variables):
                edit->changed->cancel(id,static_cast<int>(index),inventory,*edit->variables);
            lua_pushboolean(state,success);
            return 1;
        } catch (const std::exception&) { return pushEditResult(state,"crafting_failed"); }
    };
    const std::pair<const char*,Operation> methods[]={{"start",Start},{"cancel",Cancel},{"queue",Queue},
        {"can_craft",CanCraft},{"output",Output}};
    for (const auto& [name,operation]:methods) {
        lua_pushlightuserdata(state,crafting);
        lua_pushinteger(state,operation);
        lua_pushcclosure(state,callback,2);
        lua_setfield(state,-2,name);
    }
}

void LuaQuestEdit::push(lua_State* state,LuaQuestEdit** quests) {
    enum Operation { Status, Signal, Claim };
    lua_createtable(state,0,3);
    const auto callback=[](lua_State* state)->int {
        const auto operation=static_cast<Operation>(lua_tointeger(state,lua_upvalueindex(2)));
        const auto id=stringArgument(state,1);
        auto* edit=*static_cast<LuaQuestEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!edit || !edit->original || !edit->craft.inventory.original) return pushEditResult(state,"no_quests_context");
        const auto amount=operation==Signal?luaL_optinteger(state,2,1):1;
        if (amount<1 || amount>100000) return pushEditResult(state,"invalid_quantity");
        try {
            if (operation==Status) {
                pushJson(state,(edit->changed?*edit->changed:*edit->original).status(id));
                return 1;
            }
            if (!edit->changed) edit->changed=*edit->original;
            if (!edit->craft.variables) edit->craft.variables=edit->craft.game;
            auto& inventory=edit->craft.inventory.edit();
            auto& game=*edit->craft.variables;
            const auto success=operation==Claim?edit->changed->claim(id,inventory,game,edit->events):
                edit->changed->signal(id,static_cast<int>(amount),inventory,game,edit->events);
            lua_pushboolean(state,success);
            return 1;
        } catch (const std::exception&) { return pushEditResult(state,"quest_action_failed"); }
    };
    const std::pair<const char*,Operation> methods[]={{"status",Status},{"signal",Signal},{"claim",Claim}};
    for (const auto& [name,operation]:methods) {
        lua_pushlightuserdata(state,quests);
        lua_pushinteger(state,operation);
        lua_pushcclosure(state,callback,2);
        lua_setfield(state,-2,name);
    }
}

void LuaEventEdit::push(lua_State* state,LuaEventEdit** events) {
    lua_createtable(state,0,2);
    const auto callback=[](lua_State* state)->int {
        const auto name=stringArgument(state,1);
        auto* edit=*static_cast<LuaEventEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        const auto emit=lua_toboolean(state,lua_upvalueindex(2));
        if (!edit || !edit->available) return pushEditResult(state,"no_event_context");
        if (name.empty() || name.size()>128) return pushEditResult(state,"invalid_event_name");
        const auto channelIndex=emit?3:2;
        const auto channel=lua_isnoneornil(state,channelIndex)?std::string_view("scene"):stringArgument(state,channelIndex);
        if (channel!="scene" && channel!="global") return pushEditResult(state,"invalid_event_scope");
        const auto scope=channel=="global"?ScriptEventScope::Global:ScriptEventScope::Scene;
        const auto top=lua_gettop(state);
        try {
            if (emit) {
                if (edit->emitted.size()>=64) return pushEditResult(state,"event_limit");
                std::size_t budget=4096;
                auto payload=lua_isnoneornil(state,2)?Json(nullptr):readSerializable(state,2,0,budget);
                if (payload.dump().size()>65536) return pushEditResult(state,"event_payload_too_large");
                edit->emitted.push_back({std::string(name),std::move(payload),scope});
            } else {
                if (edit->subscriptions.size()>=64) return pushEditResult(state,"subscription_limit");
                edit->subscriptions.emplace(scope,name);
            }
        } catch (const std::exception&) {
            lua_settop(state,top);
            return pushEditResult(state,"invalid_event_payload");
        }
        return pushEditResult(state,nullptr);
    };
    for (const auto* name:{"on","emit"}) {
        lua_pushlightuserdata(state,events);
        lua_pushboolean(state,std::string_view(name)=="emit");
        lua_pushcclosure(state,callback,2);
        lua_setfield(state,-2,name);
    }
}

void LuaAudioEdit::push(lua_State* state,LuaAudioEdit** audio) {
    using Kind=AudioEdit::Kind;
    lua_createtable(state,0,4);
    const auto callback=[](lua_State* state)->int {
        const auto kind=static_cast<Kind>(lua_tointeger(state,lua_upvalueindex(2)));
        const auto id=stringArgument(state,1);
        const auto volume=kind==Kind::Volume?luaL_checknumber(state,2):1.;
        const auto bus=kind==Kind::Bus?stringArgument(state,2):std::string_view("sfx");
        auto* edit=*static_cast<LuaAudioEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        if (!std::isfinite(volume) || volume<0. || volume>1. || (bus!="sfx" && bus!="ui"))
            return pushEditResult(state,"invalid_audio_setting");
        try {
            if (!edit || !edit->source || !edit->source(id)) return pushEditResult(state,"unknown_audio_source");
            if (edit->changes.size()>=64) return pushEditResult(state,"audio_action_limit");
            edit->changes.push_back({kind,std::string(id),static_cast<float>(volume),bus=="ui"?AudioBus::Ui:AudioBus::Sfx});
        } catch (const std::exception&) { return pushEditResult(state,"audio_action_failed"); }
        return pushEditResult(state,nullptr);
    };
    const std::pair<const char*,Kind> methods[]={{"play",Kind::Play},{"stop",Kind::Stop},{"set_volume",Kind::Volume},{"set_bus",Kind::Bus}};
    for (const auto& [name,kind]:methods) {
        lua_pushlightuserdata(state,audio);
        lua_pushinteger(state,static_cast<int>(kind));
        lua_pushcclosure(state,callback,2);
        lua_setfield(state,-2,name);
    }
}

LuaGameplay::LuaGameplay(const fs::path& path,const std::string* source)
    :module_(loadLuaGameplayModule(vm_,path,source)) {}

bool LuaGameplay::has(Callback callback) const {
    return module_.callbacks.at(static_cast<size_t>(callback))!=LUA_REFNIL;
}

ScriptChanges LuaGameplay::run(Callback callback,const Json& game,const Json& scene,
                               const LuaGameplayOptions& options) {
    if (!has(callback)) return {};
    world_=options.world;
    LuaCanvasEdit canvas{options.canvases,{}};
    LuaSaveEdit save{options.savedState,options.slotsAvailable,{},{}};
    LuaEntityEdit entities{options.entities,options.entityQuery,{}};
    LuaInventoryEdit inventory{options.inventory,{},{}};
    LuaTimeEdit time{options.clock,callback!=Callback::Save,{}};
    LuaTimerEdit timers{options.timers,{}};
    LuaCraftEdit crafting{options.crafting,inventory,game,{},{}};
    LuaQuestEdit quests{options.quests,crafting,{},{}};
    LuaEventEdit events{options.eventsAvailable,{},{}};
    LuaAudioEdit audio{options.audioSource,{}};
    LuaAnimationEdit animation{options.animation,{}};
    canvas_=&canvas;
    save_=&save;
    entities_=&entities;
    inventory_=&inventory;
    time_=&time;
    timers_=&timers;
    crafting_=&crafting;
    quests_=&quests;
    events_=&events;
    audio_=&audio;
    animation_=&animation;
    options_=&options;
    const Context context{game,scene,options,&world_,&canvas_,&save_,&entities_,&inventory_,&time_,&timers_,
                          &crafting_,&quests_,&events_,&audio_,&animation_,&options_};
    auto* state=vm_.state();
    struct ResetContext {
        lua_State* state;
        MapPropEdit*& world;
        LuaCanvasEdit*& canvas;
        LuaSaveEdit*& save;
        LuaEntityEdit*& entities;
        LuaInventoryEdit*& inventory;
        LuaTimeEdit*& time;
        LuaTimerEdit*& timers;
        LuaCraftEdit*& crafting;
        LuaQuestEdit*& quests;
        LuaEventEdit*& events;
        LuaAudioEdit*& audio;
        LuaAnimationEdit*& animation;
        const LuaGameplayOptions*& options;
        ~ResetContext() {
            lua_settop(state,0);
            world=nullptr;
            canvas=nullptr;
            save=nullptr;
            entities=nullptr;
            inventory=nullptr;
            time=nullptr;
            timers=nullptr;
            crafting=nullptr;
            quests=nullptr;
            events=nullptr;
            audio=nullptr;
            animation=nullptr;
            options=nullptr;
        }
    };
    const ResetContext reset{state,world_,canvas_,save_,entities_,inventory_,time_,timers_,crafting_,quests_,events_,audio_,animation_,options_};
    lua_pushcfunction(state,invoke);
    lua_pushlightuserdata(state,const_cast<Context*>(&context));
    lua_pushinteger(state,static_cast<lua_Integer>(callback));
    lua_pushinteger(state,module_.callbacks.at(static_cast<size_t>(callback)));
    lua_pushinteger(state,module_.self);
    if (LuaVm::call(state,4,1)!=LUA_OK) throw std::runtime_error(LuaVm::error(state));
    auto changes=readChanges(state,callback);
    changes.canvases=std::move(canvas.changes);
    changes.scriptState=std::move(save.changed);
    changes.slot=save.request;
    changes.entityState=std::move(entities.state);
    changes.inventory=std::move(inventory.changed);
    changes.inventoryEvents=std::move(inventory.events);
    changes.clock=std::move(time.changed);
    changes.timers=std::move(timers.changed);
    if (crafting.variables) for (const auto& [name,value]:crafting.variables->items()) {
        if (game.at(name)==value) continue;
        if (changes.game.contains(name)) throw std::runtime_error("A gameplay module and the callback both changed "+name);
        changes.game[name]=value;
    }
    changes.crafting=std::move(crafting.changed);
    changes.quests=std::move(quests.changed);
    changes.questEvents=std::move(quests.events);
    changes.subscriptions=std::move(events.subscriptions);
    changes.events=std::move(events.emitted);
    changes.audio=std::move(audio.changes);
    changes.animations=std::move(animation.changes);
    return changes;
}

void LuaAnimationEdit::push(lua_State* state,LuaAnimationEdit** animation) {
    lua_createtable(state,0,1);
    lua_pushlightuserdata(state,animation);
    lua_pushcclosure(state,[](lua_State* state) {
        const auto id=stringArgument(state,1);
        const auto clip=stringArgument(state,2);
        auto* edit=*static_cast<LuaAnimationEdit**>(lua_touserdata(state,lua_upvalueindex(1)));
        try {
            if (!edit || !edit->available || !edit->available(id,clip) || edit->changes.size()>=32)
                return pushEditResult(state,"animation_unavailable");
            edit->changes.emplace_back(id,clip);
            lua_pushboolean(state,true);
            return 1;
        } catch (const std::exception&) { return pushEditResult(state,"animation_failed"); }
    },1);
    lua_setfield(state,-2,"play");
}

}
