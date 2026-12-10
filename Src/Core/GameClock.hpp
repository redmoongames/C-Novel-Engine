#pragma once

#include "Core/Project.hpp"

#include <cstdint>

namespace cn {

inline constexpr int simulationTicksPerSecond=60;

class GameClock {
public:
    explicit GameClock(const Json& manifest);
    bool enabled() const { return dayTicks_!=0; }
    int day() const;
    int dayOfWeek() const;
    double seconds() const;
    std::string_view phase() const;
    bool hasPhase(std::string_view phase) const;
    void step();
    bool sleep();
    bool setTime(int day,double seconds);
    Json snapshot() const;
    Json save() const;
    void restore(const Json& state);

private:
    std::int64_t tick_=0,dayTicks_=0,startTicks_=0;
    int daysPerWeek_=7;
    std::vector<std::pair<std::int64_t,std::string>> phases_;
};

}
