#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace cn {

enum class BehaviorIntent { Wait, Approach, Retreat, ReturnHome, Attack, Patrol };

enum class BehaviorEvent { PlayerDetected, Damage, Death };

struct BehaviorEventData {
    float x=0, y=0;
    int health=0, damage=0;
};

std::string_view behaviorEventName(BehaviorEvent event);

struct BehaviorContext {
    float distance;
    float distanceFromHome;
    float attackRange;
    float sightRange;
    float leashRange;
    int health;
    bool seesPlayer;
    bool attackReady;
    bool alerted=false;
    float retreatRange=0.f;
};

class LuaBehavior {
public:
    explicit LuaBehavior(const std::filesystem::path& path,const std::string* overrideSource=nullptr);
    ~LuaBehavior();
    bool start();
    BehaviorIntent update(float dt,const BehaviorContext& context);
    bool notify(BehaviorEvent event,const BehaviorEventData& data);
    const std::string& error() const { return error_; }

private:
    struct State;
    std::unique_ptr<State> vm_;
    std::string error_;
};

}
