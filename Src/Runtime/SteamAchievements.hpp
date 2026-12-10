#pragma once

#include "Core/Project.hpp"

namespace cn {

class SteamAchievements {
public:
    SteamAchievements();
    ~SteamAchievements();

    void start(const Json& manifest);
    void update(const Json& gameVariables, bool exiting=false);

private:
    struct Session;
    std::unique_ptr<Session> session_;
};

}
