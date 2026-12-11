#pragma once

#include "AI/LuaGameplayModule.hpp"
#include "AI/LuaVm.hpp"
#include "Core/Gameplay.hpp"
#include "Core/ItemContainers.hpp"
#include "Core/GameClock.hpp"
#include "Core/Crafting.hpp"
#include "Core/QuestBook.hpp"
#include "Runtime/InputState.hpp"

#include <SDL3/SDL_rect.h>
#include <utility>

namespace cn {

class MapPropEdit;
struct LuaCanvasEdit;
struct LuaSaveEdit;
struct LuaEntityEdit;
struct LuaInventoryEdit;
struct LuaTimeEdit;
struct LuaTimerEdit;
struct LuaCraftEdit;
struct LuaQuestEdit;
struct LuaEventEdit;
struct LuaAudioEdit;
struct LuaAnimationEdit;

struct AudioEdit {
    enum class Kind { Play, Stop, Volume, Bus };
    Kind kind;
    std::string source;
    float volume=1.f;
    AudioBus bus=AudioBus::Sfx;
};

class ScriptTimers {
public:
    using Id=std::int64_t;
    struct Event {
        std::string name;
        Json payload;
    };
    Id schedule(double seconds,bool repeating,Event event);
    bool cancel(Id id) { return pending_.erase(id)!=0; }
    std::vector<Id> step();
    std::optional<Event> take(Id id);
    bool empty() const { return pending_.empty(); }

private:
    struct Timer { Id due, period; Event event; };
    std::map<Id,Timer> pending_;
    Id tick_=0,next_=1;
};

inline constexpr int manualSaveSlotCount=3;
struct SaveSlotRequest {
    enum class Kind { Save, Load, Delete };
    Kind kind;
    int slot;
};

enum class ScriptEventScope { Scene, Global };
struct ScriptEvent {
    std::string name;
    Json payload;
    ScriptEventScope scope=ScriptEventScope::Scene;
};
using ScriptSubscriptions=std::set<std::pair<ScriptEventScope,std::string>>;

struct ScriptChanges {
    Json game=Json::object();
    Json scene=Json::object();
    std::vector<std::pair<std::string,std::string>> actions;
    std::string loadScene;
    std::vector<std::pair<InteractionAction::Kind,std::string>> canvases;
    std::optional<Json> scriptState;
    std::optional<SaveSlotRequest> slot;
    std::optional<std::pair<std::string,std::string>> entityState;
    std::optional<ItemContainers> inventory;
    std::vector<std::pair<std::string,Json>> inventoryEvents;
    std::optional<GameClock> clock;
    std::optional<ScriptTimers> timers;
    std::optional<Crafting> crafting;
    std::optional<QuestBook> quests;
    QuestBook::Events questEvents;
    ScriptSubscriptions subscriptions;
    std::vector<ScriptEvent> events;
    std::vector<AudioEdit> audio;
    std::vector<std::pair<std::string,std::string>> animations;
    bool handled=false;
};

struct PlayerCommand {
    enum class Kind { Move, Cancel, Face };
    Kind kind;
    SDL_FPoint point{};
};

struct LuaGameplayOptions {
    using CanvasLookup=std::function<std::optional<bool>(std::string_view)>;
    using StateLookup=std::function<std::optional<std::string>(std::string_view object,std::string_view state)>;
    std::string_view event,source;
    const Json* payload=nullptr;
    MapPropEdit* world=nullptr;
    float dt=0.f;
    CanvasLookup canvases;
    StateLookup entities;
    const Json* savedState=nullptr;
    bool slotsAvailable=false;
    const ItemContainers* inventory=nullptr;
    const GameClock* clock=nullptr;
    const ScriptTimers* timers=nullptr;
    const Crafting* crafting=nullptr;
    const QuestBook* quests=nullptr;
    bool eventsAvailable=false;
    std::function<bool(std::string_view)> audioSource;
    std::function<Json(std::string_view,bool)> entityQuery;
    std::function<bool(std::string_view,std::string_view)> animation;
    std::function<std::optional<ActionState>(std::string_view)> input;
    std::function<std::optional<float>(SDL_FPoint)> route;
    std::function<std::string_view()> movement;
    std::function<bool(PlayerCommand)> playerCommand;
    const Json* settings=nullptr;
    const Json* buildFlags=nullptr;
};

class LuaGameplay {
public:
    enum class Callback { Start, Event, FixedUpdate, Interact, EnterTrigger, Save, Load, ItemAdded, ItemRemoved,
                          InventoryFull, DayChanged, PhaseChanged, QuestStageChanged, QuestCompleted, Input };

    explicit LuaGameplay(const fs::path& path,const std::string* source=nullptr);
    bool has(Callback callback) const;
    ScriptChanges run(Callback callback,const Json& game,const Json& scene,
                      const LuaGameplayOptions& options={});

private:
    LuaVm vm_;
    LuaGameplayModule module_;
    MapPropEdit* world_=nullptr;
    LuaCanvasEdit* canvas_=nullptr;
    LuaSaveEdit* save_=nullptr;
    LuaEntityEdit* entities_=nullptr;
    LuaInventoryEdit* inventory_=nullptr;
    LuaTimeEdit* time_=nullptr;
    LuaTimerEdit* timers_=nullptr;
    LuaCraftEdit* crafting_=nullptr;
    LuaQuestEdit* quests_=nullptr;
    LuaEventEdit* events_=nullptr;
    LuaAudioEdit* audio_=nullptr;
    LuaAnimationEdit* animation_=nullptr;
    const LuaGameplayOptions* options_=nullptr;
};

}
