#pragma once

#include "AI/LuaGameplayModule.hpp"
#include "AI/LuaVm.hpp"
#include "Core/Project.hpp"

#include <utility>

namespace cn {

class MapPropEdit;

struct ScriptChanges {
    Json game=Json::object();
    Json scene=Json::object();
    std::vector<std::pair<std::string,std::string>> actions;
    std::string loadScene;
};

class LuaGameplay {
public:
    enum class Callback { Start, Event, FixedUpdate };

    explicit LuaGameplay(const fs::path& path,const std::string* source=nullptr);
    bool has(Callback callback) const;
    ScriptChanges run(Callback callback,const Json& game,const Json& scene,
                      std::string_view event={},float dt=0.f,MapPropEdit* world=nullptr);

private:
    LuaVm vm_;
    LuaGameplayModule module_;
    MapPropEdit* world_=nullptr;
};

}
