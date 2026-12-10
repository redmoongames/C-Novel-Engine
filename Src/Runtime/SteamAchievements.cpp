#include "Runtime/SteamAchievements.hpp"

#ifdef CNE_WITH_STEAMWORKS
#include "Core/GameplayModules.hpp"

#include <SDL3/SDL.h>
#include <steam/steam_api.h>
#endif

namespace cn {

struct SteamAchievements::Session {
#ifdef CNE_WITH_STEAMWORKS
    struct Binding {
        SteamAchievementBinding achievement;
        bool earned=false, applied=false, submitted=false, confirmed=false, warned=false;
        std::uint64_t retryAt=0;
    };

    std::vector<Binding> bindings;
    AppId_t appId=0;
    bool initialized=false, awaitingStore=false;
    std::uint64_t storeAt=0;
    CCallback<Session, UserStatsStored_t> stored{nullptr,nullptr};

    ~Session() {
        stored.Unregister();
        if (initialized) SteamAPI_Shutdown();
    }

    void onStored(UserStatsStored_t* result) {
        if (!awaitingStore || CGameID(result->m_nGameID).AppID()!=appId) return;
        for (auto& binding:bindings) {
            if (!binding.submitted) continue;
            binding.confirmed=result->m_eResult==k_EResultOK;
            if (!binding.confirmed) binding.applied=false;
            else SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,"Steam confirmed achievement %s (App ID %u)",
                             binding.achievement.apiName.c_str(),unsigned(appId));
            binding.submitted=false;
        }
        awaitingStore=false;
        if (result->m_eResult!=k_EResultOK)
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Steam achievement storage failed (%d)",int(result->m_eResult));
    }
#endif
};

SteamAchievements::SteamAchievements()=default;
SteamAchievements::~SteamAchievements()=default;

void SteamAchievements::start(const Json& manifest) {
#ifdef CNE_WITH_STEAMWORKS
    const auto id=steamAppId(manifest);
    if (!id) return;
    auto active=std::make_unique<Session>();
    active->appId=*id;
    for (auto& binding:steamAchievementBindings(manifest))
        active->bindings.push_back({std::move(binding)});
    active->initialized=SteamAPI_Init();
    if (!active->initialized) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Steamworks unavailable. Launch the game through Steam (App ID %u).",unsigned(*id));
        return;
    }
    if (!SteamUtils() || SteamUtils()->GetAppID()!=*id || !SteamUserStats()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Steamworks did not initialize for App ID %u.",unsigned(*id));
        return;
    }
    active->stored.Register(active.get(),&Session::onStored);
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,"Steamworks connected (App ID %u, %zu achievements)",
                unsigned(*id),active->bindings.size());
    session_=std::move(active);
#else
    (void)manifest;
#endif
}

void SteamAchievements::update(const Json& gameVariables,bool exiting) {
#ifdef CNE_WITH_STEAMWORKS
    if (!session_) return;
    auto& active=*session_;
    SteamAPI_RunCallbacks();
    const auto now=SDL_GetTicks();
    auto* stats=SteamUserStats();
    bool ready=false;
    for (auto& binding:active.bindings) {
        if (binding.confirmed) continue;
        if (!binding.earned) {
            const auto value=gameVariables.find(binding.achievement.variable);
            binding.earned=value!=gameVariables.end() && *value==true;
        }
        if (binding.earned && !binding.applied && (exiting || now>=binding.retryAt)) {
            bool unlocked=false;
            const auto* name=binding.achievement.apiName.c_str();
            binding.applied=stats->GetAchievement(name,&unlocked) && (unlocked || stats->SetAchievement(name));
            binding.retryAt=now+5000;
            if (!binding.applied && !binding.warned) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,"Steam achievement %s is unavailable. Check its published API Name.",name);
                binding.warned=true;
            }
        }
        ready|=binding.applied && !binding.submitted;
    }
    if (!ready || active.awaitingStore || (!exiting && now<active.storeAt)) return;
    active.awaitingStore=stats->StoreStats();
    active.storeAt=active.awaitingStore?now:now+5000;
    if (active.awaitingStore)
        for (auto& binding:active.bindings) binding.submitted=binding.applied && !binding.confirmed;
#else
    (void)gameVariables;
    (void)exiting;
#endif
}

}
