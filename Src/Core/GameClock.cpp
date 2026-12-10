#include "Core/GameClock.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace cn {
namespace {

constexpr int maxDays=1000000;

std::int64_t ticks(const Json& seconds,double limit,bool includeEnd=false) {
    if (!seconds.is_number()) throw std::runtime_error("Clock seconds must be a number");
    const auto value=seconds.get<double>();
    if (!std::isfinite(value) || value<0. || value>limit || (!includeEnd && value==limit))
        throw std::runtime_error("Clock seconds are outside the configured day");
    return static_cast<std::int64_t>(std::floor(value*simulationTicksPerSecond));
}

}

GameClock::GameClock(const Json& manifest) {
    const auto config=manifest.find("clock");
    if (config==manifest.end()) return;
    if (!config->is_object()) throw std::runtime_error("clock must be an object");
    const auto secondsPerDay=config->value("daySeconds",450.);
    dayTicks_=ticks(secondsPerDay,86400.,true);
    if (dayTicks_<simulationTicksPerSecond) throw std::runtime_error("A game day must last at least one second");
    const auto week=config->value("daysPerWeek",Json(7));
    if (!week.is_number_integer() || week<1 || week>365) throw std::runtime_error("daysPerWeek must be between 1 and 365");
    daysPerWeek_=week.get<int>();
    startTicks_=ticks(config->value("startSeconds",Json(0)),secondsPerDay);
    if (startTicks_>=dayTicks_) throw std::runtime_error("Clock start falls beyond the configured day");
    tick_=startTicks_;
    const auto definitions=config->value("phases",Json::array({
        {{"id","day"},{"seconds",0}},{{"id","night"},{"seconds",secondsPerDay*.75}}
    }));
    if (!definitions.is_array() || definitions.empty()) throw std::runtime_error("Clock needs at least one phase");
    std::set<std::string,std::less<>> ids;
    for (const auto& entry:definitions) {
        const auto id=entry.at("id").get<std::string>();
        const auto start=ticks(entry.at("seconds"),secondsPerDay);
        if (id.empty() || !ids.insert(id).second || start>=dayTicks_ ||
            (phases_.empty()?start!=0:start<=phases_.back().first))
            throw std::runtime_error("Clock phases must have unique IDs and strictly increasing times starting at zero");
        phases_.emplace_back(start,id);
    }
}

int GameClock::day() const { return enabled()?int(tick_/dayTicks_)+1:0; }
int GameClock::dayOfWeek() const { return enabled()?(day()-1)%daysPerWeek_+1:0; }
double GameClock::seconds() const { return enabled()?double(tick_%dayTicks_)/simulationTicksPerSecond:0.; }

std::string_view GameClock::phase() const {
    if (!enabled()) return {};
    const auto elapsed=tick_%dayTicks_;
    const auto next=std::ranges::upper_bound(phases_,elapsed,{},&std::pair<std::int64_t,std::string>::first);
    return std::prev(next)->second;
}

bool GameClock::hasPhase(std::string_view phase) const {
    return std::ranges::any_of(phases_,[phase](const auto& entry){ return entry.second==phase; });
}

void GameClock::step() {
    if (enabled() && tick_+1<dayTicks_*maxDays) ++tick_;
}

bool GameClock::setTime(int day,double seconds) {
    if (!enabled() || day<1 || day>maxDays || !std::isfinite(seconds) || seconds<0. ||
        seconds>=double(dayTicks_)/simulationTicksPerSecond) return false;
    tick_=(day-1)*dayTicks_+static_cast<std::int64_t>(std::floor(seconds*simulationTicksPerSecond));
    return true;
}

bool GameClock::sleep() {
    if (!enabled() || day()==maxDays) return false;
    tick_=(tick_/dayTicks_+1)*dayTicks_+startTicks_;
    return true;
}

Json GameClock::snapshot() const {
    return {{"day",day()},{"dayOfWeek",dayOfWeek()},{"seconds",seconds()},{"phase",phase()}};
}

Json GameClock::save() const { return {{"version",1},{"ticks",tick_}}; }

void GameClock::restore(const Json& state) {
    if (!enabled() || !state.at("version").is_number_integer() || state.at("version")!=1 ||
        !state.at("ticks").is_number_integer() || state.at("ticks")<0 || state.at("ticks")>=dayTicks_*maxDays)
        throw std::runtime_error("Invalid saved game clock");
    tick_=state.at("ticks").get<std::int64_t>();
}

}
