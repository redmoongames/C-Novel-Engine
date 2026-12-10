#include "Runtime/CombatWorld.hpp"

#include "AI/LuaBehavior.hpp"
#include "Core/Gameplay.hpp"
#include "Core/Combat.hpp"
#include "World/Navigation.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <limits>
#include <numbers>
#include <random>

namespace cn {
namespace {

float distance(SDL_FPoint a,SDL_FPoint b) {
    return std::hypot(a.x-b.x,a.y-b.y);
}
constexpr float lightFadeDuration=.45f;
SDL_FPoint towards(SDL_FPoint from,SDL_FPoint to,float length) {
    const auto norm=distance(from,to);
    if (norm<=.001f) return {};
    return {(to.x-from.x)*length/norm,(to.y-from.y)*length/norm};
}
SDL_FPoint offset(SDL_FPoint point,SDL_FPoint change) {
    return {point.x+change.x,point.y+change.y};
}

const Json& component(const Json& node,const char* key) {
    static const Json empty=Json::object();
    const auto match=node.find(key);
    return match==node.end()?empty:*match;
}

struct Actor {
    std::string id,name;
    SDL_FPoint home{},feet{},aim{},lastSeen{};
    MapSprite sprite{};
    fs::path overlay;
    std::unique_ptr<LuaBehavior> script;
    std::string scriptError;
    enum class Phase { Ready, Windup, Recover } phase=Phase::Ready;
    BehaviorIntent intent=BehaviorIntent::Wait;
    int health=1,damage=1,orbs=1;
    float speed=35,footprint=8,sight=88,leash=144,patrol=0,range=18,windup=.43f,recovery=.72f;
    float projectileSpeed=85,chance=1,phaseTime=0,nextDecision=0,nextPerception=0,repath=0;
    float attackRadius=21,hitRecovery=0,hitTime=0,retreatRange=0,lightFade=-1;
    bool canAttack=true,flip=false,patrolFar=true,seesPlayer=false,alerted=false;
    bool axisAligned=false,verticalPursuit=false,inSafeLight=false;
    AttackMode attack=AttackMode::Melee;
    int animationFrames=1;
    float animationCycle=.8f,animationTime=0;
    std::vector<SDL_FPoint> route;
    size_t waypoint=0;
    SDL_FPoint routeGoal{};
    BehaviorIntent routeIntent=BehaviorIntent::Wait;

    SDL_FPoint attackCenter() const { return attack==AttackMode::GroundArea?aim:feet; }
    float opacity() const { return health>0?1.f-std::clamp(lightFade/lightFadeDuration,0.f,1.f):0.f; }
    bool solid() const { return health>0 && lightFade<0.f; }

    const char* phaseName() const {
        if (health<=0) return "dead";
        if (lightFade>=lightFadeDuration) return "dispelled";
        if (lightFade>=0.f) return "light_fade";
        if (inSafeLight) return "lit";
        if (phase==Phase::Windup) return "windup";
        if (phase==Phase::Recover) return "recover";
        switch (intent) {
            case BehaviorIntent::Approach: return "chase";
            case BehaviorIntent::Retreat: return "retreat";
            case BehaviorIntent::ReturnHome: return "return";
            case BehaviorIntent::Patrol: return "patrol";
            default: return "idle";
        }
    }
};

struct Spawner {
    Json node, prefab;
    std::string id;
    SpawnWaves rules;
    SDL_FPoint position;
    float radius;
    float footprint;
    uint64_t round=0;
    int wave=0;
    float wait=0.f;
    enum class Phase { Waiting, Active, Cooldown, Complete } phase=Phase::Waiting;

    std::string member(int slot) const {
        if (round==0 && wave==0 && slot==0) return id; // First spawn is compatible with older saves.
        return id+"\x1f"+std::to_string(round)+"/"+std::to_string(wave)+"/"+std::to_string(slot);
    }

    Json state() const { return {{"round",round},{"wave",wave},{"phase",int(phase)},{"wait",wait}}; }

    void restore(const Json& data) {
        round=data.value("round",uint64_t{0});
        wave=std::clamp(data.value("wave",0),0,rules.waveCount-1);
        phase=Phase(std::clamp(data.value("phase",0),0,int(Phase::Complete)));
        wait=std::clamp(data.value("wait",0.f),0.f,600.f);
    }
};

struct Shot {
    SDL_FPoint position,velocity;
    float time;
    int damage;
};

std::unique_ptr<LuaBehavior> loadBehavior(const Project& project,const Json& source,const ScriptSources& sources) {
    const auto& script=component(source,"script");
    const auto file=script.value("asset",std::string{});
    if (!script.value("enabled",true) || file.empty() || scriptMode(script)!=ScriptMode::Behavior) return {};
    const auto path=project.asset(file);
    const auto draft=sources.find(fs::weakly_canonical(path));
    auto behavior=std::make_unique<LuaBehavior>(path,draft!=sources.end()?&draft->second:nullptr);
    if (!behavior->start()) throw std::runtime_error(file+": "+behavior->error());
    return behavior;
}

Actor makeActor(const Project& project,const Json& node,const Json& source,const ScriptSources& sources,bool required) {
    Actor actor;
    actor.id=node.at("id").get<std::string>();
    actor.name=source.value("name",actor.id);
    const auto& sprite=component(source,"sprite");
    const auto width=sprite.value("width",24.f),height=sprite.value("height",24.f);
    actor.home=actor.feet={node.value("x",0.f)+width/2,node.value("y",0.f)+height*.75f};
    const auto image=sprite.value("asset",std::string{});
    actor.sprite={{0,0,width,height},image.empty()?fs::path{}:project.asset(image),0};
    actor.sprite.layer=objectLayer(node);
    const auto overlay=sprite.value("overlayAsset",std::string{});
    if (!overlay.empty()) actor.overlay=project.asset(overlay);
    if (sprite.contains("spriteRegion")) {
        const auto& region=sprite.at("spriteRegion");
        actor.sprite.source=SDL_FRect{region.at(0),region.at(1),region.at(2),region.at(3)};
    }
    actor.animationFrames=std::clamp(sprite.value("animationFrames",1),1,64);
    actor.animationCycle=std::max(.05f,sprite.value("animationCycle",.8f));
    const auto& nav=component(source,"navigationAgent");
    const auto& attack=component(source,"attack");
    const auto& loot=component(source,"loot");
    actor.health=component(source,"health").value("max",2);
    actor.speed=nav.value("enabled",true)?nav.value("speed",35.f):0.f;
    actor.footprint=nav.value("footprint",8.f);
    actor.sight=nav.value("sight",88.f);
    actor.leash=nav.value("leash",144.f);
    actor.patrol=nav.value("patrol",0.f);
    actor.retreatRange=nav.value("retreatRange",0.f);
    actor.axisAligned=nav.value("axisAligned",false);
    actor.canAttack=source.contains("attack") && attack.value("enabled",true);
    actor.damage=attack.value("damage",1);
    actor.range=attack.value("range",18.f);
    actor.windup=attack.value("windup",.43f);
    actor.recovery=attack.value("recovery",.72f);
    actor.attack=attackMode(attack);
    actor.attackRadius=attack.value("radius",actor.attack==AttackMode::Melee?actor.range+3.f:13.f);
    actor.hitRecovery=attack.value("hitRecovery",0.f);
    actor.projectileSpeed=attack.value("projectileSpeed",85.f);
    actor.orbs=source.contains("loot") && loot.value("enabled",true)?loot.value("orbs",1):0;
    actor.chance=loot.value("chance",1.f);
    try { actor.script=loadBehavior(project,source,sources); }
    catch (const std::exception& exception) {
        if (required) throw std::runtime_error(actor.id+": "+exception.what());
        actor.scriptError=exception.what();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"%s: %s",actor.id.c_str(),actor.scriptError.c_str());
    }
    return actor;
}

bool clearOfBodies(SDL_FPoint from,SDL_FPoint to,float footprint,std::span<const SDL_FRect> blockers) {
    const auto body=actorBody(from,footprint);
    const SDL_FPoint delta{to.x-from.x,to.y-from.y};
    return std::ranges::none_of(blockers,[&](auto obstacle){return blocksMovement(body,delta,obstacle);});
}

std::optional<SDL_FPoint> approachGoal(const Map2D& map,const Actor& actor,SDL_FPoint target,
                                      std::span<const SDL_FRect> blockers) {
    const auto angle=std::atan2(actor.feet.y-target.y,actor.feet.x-target.x);
    const auto radius=std::max(actor.footprint, std::min(actor.range*.75f,14.f));
    for (const auto ring : {radius,radius+8.f}) {
        std::optional<SDL_FPoint> nearest;
        auto best=std::numeric_limits<float>::max();
        for (int sector=0;sector<12;++sector) {
            const auto theta=angle+sector*std::numbers::pi_v<float>/6.f;
            const auto site=offset(target,{ring*std::cos(theta),ring*std::sin(theta)});
            const auto length=distance(actor.feet,site);
            if (length>=best || !clearOfBodies(site,site,actor.footprint,blockers) ||
                !canStand(map,site,actor.footprint)) continue;
            nearest=site;
            best=length;
        }
        if (nearest) return nearest;
    }
    return {};
}

SDL_FPoint retreatGoal(const Map2D& map,const Actor& actor,SDL_FPoint desired,
                       std::span<const SDL_FRect> blockers) {
    const auto angle=std::atan2(desired.y-actor.feet.y,desired.x-actor.feet.x);
    const auto length=distance(actor.feet,desired);
    for (const auto stride : {length,length/2.f}) {
        for (const auto turn : {0,-1,1,-2,2}) {
            const auto theta=angle+turn*std::numbers::pi_v<float>/4.f;
            const auto site=offset(actor.feet,{stride*std::cos(theta),stride*std::sin(theta)});
            if (clearOfBodies(actor.feet,site,actor.footprint,blockers) &&
                clearRoute(map,actor.feet,site,actor.footprint)) return site;
        }
    }
    return desired;
}

std::vector<SDL_FPoint> planRoute(const Map2D& map,Actor& actor,SDL_FPoint destination,
                                 std::span<const SDL_FRect> blockers) {
    if (actor.axisAligned && actor.intent==BehaviorIntent::Approach) {
        const auto clear=[&](SDL_FPoint from,SDL_FPoint to) {
            return clearOfBodies(from,to,actor.footprint,blockers) && clearRoute(map,from,to,actor.footprint);
        };
        for (const auto vertical : {actor.verticalPursuit,!actor.verticalPursuit}) {
            const auto corner=vertical?SDL_FPoint{actor.feet.x,destination.y}:SDL_FPoint{destination.x,actor.feet.y};
            if (!clear(actor.feet,corner) || !clear(corner,destination)) continue;
            actor.verticalPursuit=vertical;
            if (distance(actor.feet,corner)>.01f) return {corner,destination};
            return {destination};
        }
    }
    return findRoute(map,actor.feet,destination,actor.footprint,blockers);
}

struct RouteWork {
    static constexpr int limit=2;
    uint64_t searches=0;
    int thisTick=0;
    double totalUs=0, tickUs=0, maxSearchUs=0, maxTickUs=0;

    void record(std::chrono::steady_clock::duration elapsed) {
        const auto us=std::chrono::duration<double,std::micro>(elapsed).count();
        ++searches;
        ++thisTick;
        totalUs+=us;
        tickUs+=us;
        maxSearchUs=std::max(maxSearchUs,us);
        maxTickUs=std::max(maxTickUs,tickUs);
    }
};

void navigate(const Map2D& map,Actor& actor,SDL_FPoint goal,float dt,
              std::span<const SDL_FRect> blockers,RouteWork& work) {
    const bool approach=actor.intent==BehaviorIntent::Approach;
    if (actor.speed<=0.f || (!approach && distance(actor.feet,goal)<.01f)) {
        actor.route.clear();
        actor.waypoint=0;
        return;
    }
    if (actor.routeIntent!=actor.intent) {
        actor.route.clear();
        actor.waypoint=0;
        actor.repath=0.f;
        actor.routeIntent=actor.intent;
    }
    actor.repath-=dt;
    const bool seekAnotherGoal=actor.waypoint>=actor.route.size() &&
        (actor.intent==BehaviorIntent::Retreat || (approach && actor.seesPlayer && distance(actor.feet,goal)>actor.range));
    if (actor.repath<=0 && work.thisTick<RouteWork::limit &&
        (actor.route.empty() || seekAnotherGoal || distance(goal,actor.routeGoal)>8.f)) {
        const auto start=std::chrono::steady_clock::now();
        std::optional<SDL_FPoint> destination=goal;
        if (approach) destination=approachGoal(map,actor,goal,blockers);
        else if (actor.intent==BehaviorIntent::Retreat) destination=retreatGoal(map,actor,goal,blockers);
        actor.route=destination?planRoute(map,actor,*destination,blockers):std::vector<SDL_FPoint>{};
        work.record(std::chrono::steady_clock::now()-start);
        actor.waypoint=0;
        actor.routeGoal=goal;
        actor.repath=.2f;
    }
    if (actor.waypoint>=actor.route.size()) return;
    const auto next=actor.route[actor.waypoint];
    const auto delta=towards(actor.feet,next,std::min(distance(actor.feet,next),actor.speed*dt));
    const auto proposed=offset(actor.feet,delta);
    if (!clearOfBodies(actor.feet,proposed,actor.footprint,blockers) ||
        !clearRoute(map,actor.feet,proposed,actor.footprint)) {
        actor.route.clear();
        actor.waypoint=0;
        return;
    }
    actor.feet=proposed;
    if (std::abs(delta.x)>.01f) actor.flip=delta.x<0;
    if (distance(actor.feet,next)<.1f) ++actor.waypoint;
}

}

struct CombatWorld::State {
    const Project& project;
    Map2D& map;
    Json& progress;
    ScriptSources sources;
    std::vector<Actor> actors;
    std::vector<Spawner> spawners;
    std::vector<Shot> shots;
    std::vector<SDL_FRect> bodies;
    size_t firstActor=0;
    RouteWork routeWork;
    struct ScriptEvent {
        std::string actor;
        BehaviorEvent kind;
        BehaviorEventData data;
        bool handled;
    };
    std::deque<ScriptEvent> scriptEvents;

    void reportScriptError(Actor& actor) {
        if (!actor.script || !actor.scriptError.empty() || actor.script->error().empty()) return;
        actor.scriptError=actor.script->error();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,"%s: %s",actor.id.c_str(),actor.scriptError.c_str());
    }

    void dispatchScriptEvent(Actor& actor,BehaviorEvent event,SDL_FPoint player,int damage=0) {
        if (!actor.script) return;
        const BehaviorEventData data{player.x,player.y,actor.health,damage};
        const auto handled=actor.script->notify(event,data);
        reportScriptError(actor);
        if (scriptEvents.size()>=48) scriptEvents.pop_front();
        scriptEvents.push_back({actor.id,event,data,handled});
    }

    float strikeCooldown=0,invulnerability=0;
    int playerHealth=5,maxHealth=5;
    std::mt19937 random{std::random_device{}()};

    Json& defeats() { return progress.at("actors"); }
    const Json& defeats() const { return progress.at("actors"); }
    void saveSpawner(const Spawner& spawner) { progress.at("spawners")[spawner.id]=spawner.state(); }

    bool damage(int amount) {
        if (invulnerability>0 || playerHealth<=0) return false;
        playerHealth=std::max(0,playerHealth-amount);
        invulnerability=.7f;
        return true;
    }

    void addActor(const Json& node,const Json& definition,const std::string& id,std::optional<SDL_FPoint> at={}) {
        auto actor=makeActor(project,node,definition,sources,!at.has_value());
        actor.id=id;
        if (at) actor.home=actor.feet=*at;
        const auto saved=defeats().find(id);
        if (saved!=defeats().end() && saved->value("dead",false)) {
            actor.health=0;
            actor.feet={saved->at("x"),saved->at("y")};
        }
        if (combatSafeAt(map,actor.feet)) actor.lightFade=lightFadeDuration;
        actors.push_back(std::move(actor));
    }

    std::optional<SDL_FPoint> spawnPoint(const Spawner& spawner,int slot,SDL_FPoint player) const {
        if (combatSafeAt(map,spawner.position)) return {};
        static constexpr SDL_Point offsets[]={{0,0},{1,0},{0,1},{-1,0},{0,-1},{1,1},{-1,1},{-1,-1},{1,-1}};
        const auto tile=std::max(spawner.footprint+3.f,float(std::min(map.tileWidth,map.tileHeight)));
        for (size_t i=0;i<std::size(offsets);++i) {
            const auto delta=offsets[(i+size_t(slot))%std::size(offsets)];
            const auto point=offset(spawner.position,{delta.x*tile,delta.y*tile});
            if (combatSafeAt(map,point) || distance(point,player)<spawner.footprint+4.f || !canStand(map,point,spawner.footprint) ||
                !clearRoute(map,spawner.position,point,spawner.footprint)) continue;
            const auto body=actorBody(point,spawner.footprint);
            const auto hero=playerBody(map,player);
            if (SDL_HasRectIntersectionFloat(&body,&hero)) continue;
            const auto clear=std::ranges::none_of(actors,[&](const auto& actor) {
                if (!actor.solid()) return false;
                const auto occupied=actorBody(actor.feet,actor.footprint);
                return SDL_HasRectIntersectionFloat(&body,&occupied) ||
                       distance(actor.feet,point)<(actor.footprint+spawner.footprint)/2.f+2.f;
            });
            if (clear) return point;
        }
        return {};
    }

    bool advanceSpawner(Spawner& spawner,SDL_FPoint player,float dt) {
        using Phase=Spawner::Phase;
        if (spawner.phase==Phase::Complete) return false;
        if (spawner.phase==Phase::Cooldown) {
            spawner.wait=std::max(0.f,spawner.wait-dt);
            if (spawner.wait>0.f) { saveSpawner(spawner); return false; }
            spawner.phase=Phase::Waiting;
        }
        bool changed=false;
        if (spawner.phase==Phase::Waiting) {
            if (distance(player,spawner.position)>spawner.radius) { saveSpawner(spawner); return false; }
            spawner.phase=Phase::Active;
            changed=true;
        }
        bool defeated=true;
        for (int slot=0;slot<spawner.rules.enemiesPerWave;++slot) {
            const auto id=spawner.member(slot);
            if (const auto saved=defeats().find(id);saved!=defeats().end() && saved->value("dead",false)) continue;
            defeated=false;
            if (distance(player,spawner.position)>spawner.radius ||
                std::ranges::any_of(actors,[&](const auto& actor){ return actor.id==id; })) continue;
            if (const auto point=spawnPoint(spawner,slot,player)) addActor(spawner.node,spawner.prefab,id,point);
        }
        if (defeated) {
            changed=true;
            const bool final=spawner.wave+1>=spawner.rules.waveCount;
            if (final && spawner.rules.respawnDelay<=0.f) spawner.phase=Phase::Complete;
            else {
                for (int slot=0;slot<spawner.rules.enemiesPerWave;++slot) {
                    const auto id=spawner.member(slot);
                    std::erase_if(actors,[&](const auto& actor){ return actor.id==id; });
                    if (defeats().at(id).value("orbs",0)==0) defeats().erase(id);
                }
                if (final) { ++spawner.round; spawner.wave=0; }
                else ++spawner.wave;
                spawner.phase=Phase::Cooldown;
                spawner.wait=final?spawner.rules.respawnDelay:spawner.rules.waveDelay;
            }
        }
        saveSpawner(spawner);
        return changed;
    }
};

CombatWorld::CombatWorld(const Project& project,Map2D& map,const Json& nodes,Json& progress,const ScriptSources& sources,
                         int playerHealth,int maxHealth,std::optional<std::uint32_t> seed)
    :world_(std::make_unique<State>(State{project,map,progress,sources})) {
    if (seed) world_->random.seed(*seed);
    world_->maxHealth=maxHealth;
    world_->playerHealth=std::clamp(playerHealth,0,maxHealth);
    if (!progress.is_object() || !progress.contains("version") || progress.at("version")!=1) {
        auto defeats=progress.is_object()?std::move(progress):Json::object();
        progress={{"version",1},{"actors",std::move(defeats)},{"spawners",Json::object()}};
    }
    const auto gather=[&](const auto& self,const Json& objects)->void {
        for (const auto& object : objects) {
            if (!object.value("enabled",true)) continue;
            validateCombatComponents(project,object);
            const auto id=object.at("id").get<std::string>();
            const auto& spec=component(object,"spawner");
            const auto asset=spec.value("asset",std::string{});
            const bool spawn=!asset.empty() && spec.value("enabled",true);
            const bool placed=object.contains("health") && component(object,"health").value("enabled",true);
            if (spawn) {
                auto prefab=combatPrefab(project,asset);
                try { loadBehavior(project,prefab,sources); }
                catch (const std::exception& error) { throw std::runtime_error(id+": "+error.what()); }
                const auto foot=component(prefab,"navigationAgent").value("footprint",8.f);
                Spawner spawner{object,std::move(prefab),id,spawnWaves(spec),
                    {object.value("x",0.f),object.value("y",0.f)},spec.value("radius",96.f),foot};
                const auto& saved=progress.at("spawners");
                if (const auto found=saved.find(id);found!=saved.end()) spawner.restore(*found);
                else if (world_->defeats().contains(id)) spawner.phase=Spawner::Phase::Active;
                world_->spawners.push_back(std::move(spawner));
            } else if (placed) world_->addActor(object,object,id);
            if (placed) std::erase_if(map.sprites,[&](const auto& sprite){ return sprite.objectId==id; });
            if (object.contains("children")) self(self,object.at("children"));
        }
    };
    gather(gather,nodes);
}

CombatWorld::~CombatWorld()=default;
bool CombatWorld::active() const { return !world_->actors.empty() || !world_->spawners.empty(); }
bool CombatWorld::engaged() const {
    return world_->playerHealth<=0 || std::ranges::any_of(world_->actors,[](const auto& actor) {
        return actor.solid() && (actor.phase!=Actor::Phase::Ready ||
            actor.intent==BehaviorIntent::Approach || actor.intent==BehaviorIntent::Retreat);
    });
}
bool CombatWorld::cleared() const {
    return std::ranges::all_of(world_->actors,[](const auto& actor) { return actor.health<=0; }) &&
        std::ranges::all_of(world_->spawners,[](const auto& spawn) { return spawn.phase==Spawner::Phase::Complete; });
}

int CombatWorld::lives() const { return world_->playerHealth; }
void CombatWorld::heal(int hearts) { world_->playerHealth=std::min(world_->maxHealth,world_->playerHealth+hearts); }
void CombatWorld::setMaxHealth(int health) {
    world_->playerHealth=std::clamp(world_->playerHealth+health-world_->maxHealth,0,health);
    world_->maxHealth=health;
}

bool CombatWorld::playerCanMove(SDL_FPoint from,SDL_FPoint to) const {
    const auto body=playerBody(world_->map,from);
    const SDL_FPoint delta{to.x-from.x,to.y-from.y};
    return std::ranges::none_of(world_->actors,[&](const auto& actor) {
        return actor.solid() && blocksMovement(body,delta,actorBody(actor.feet,actor.footprint));
    });
}

std::optional<SDL_FPoint> CombatWorld::defeatedPosition(std::string_view id) const {
    const auto found=world_->defeats().find(id);
    if (found==world_->defeats().end() || !found->value("dead",false)) return {};
    return SDL_FPoint{found->at("x").get<float>(),found->at("y").get<float>()};
}

bool CombatWorld::blocksProp(SDL_FRect body,SDL_FPoint delta) const {
    const SDL_FRect target{body.x+delta.x,body.y+delta.y,body.w,body.h};
    return std::ranges::any_of(world_->actors,[&](const auto& actor) {
        if (!actor.solid()) return false;
        const auto current=actorBody(actor.feet,actor.footprint);
        return blocksMovement(body,delta,current) || blocksMovement(target,{},current) ||
            blocksMovement(target,{},actorBody(actor.home,actor.footprint));
    });
}

void CombatWorld::obstaclesChanged() {
    for (auto& actor : world_->actors) {
        actor.route.clear();
        actor.waypoint=0;
        actor.repath=0.f;
        actor.nextPerception=0.f;
    }
}

bool CombatWorld::step(float dt,SDL_FPoint player,Json& variables) {
    auto& world=*world_;
    world.strikeCooldown-=dt;
    world.invulnerability-=dt;
    bool changed=false;
    for (auto& spawner : world.spawners) changed|=world.advanceSpawner(spawner,player,dt);
    for (auto& [id,drop] : world.defeats().items()) {
        const auto count=drop.value("orbs",0);
        const auto balance=variables.value("orbs",0);
        const auto collected=std::min(count,std::max(0,999-balance));
        if (collected<=0) continue;
        const SDL_FPoint feet{drop.at("x"),drop.at("y")};
        if (distance(player,feet)<=14.f && clearRoute(world.map,player,feet,2.f)) {
            variables["orbs"]=balance+collected;
            drop["orbs"]=count-collected;
            changed=true;
        }
    }
    world.routeWork.thisTick=0;
    world.routeWork.tickUs=0;
    const auto count=world.actors.size();
    world.bodies.resize(count+1);
    world.bodies[0]=world.playerHealth>0?playerBody(world.map,player):SDL_FRect{};
    for (size_t i=0;i<count;++i) {
        const auto& actor=world.actors[i];
        world.bodies[i+1]=actor.solid()?actorBody(actor.feet,actor.footprint):SDL_FRect{};
    }
    const auto playerSafe=combatSafeAt(world.map,player);
    for (size_t i=0;i<count;++i) {
        const auto index=(world.firstActor+i)%count;
        auto& actor=world.actors[index];
        if (actor.health<=0) {
            if (!world.defeats().contains(actor.id)) {
                const auto count=std::generate_canonical<float,24>(world.random)<actor.chance?actor.orbs:0;
                world.defeats()[actor.id]={{"dead",true},{"x",actor.feet.x},{"y",actor.feet.y},{"orbs",count}};
                changed=true;
            }
            continue;
        }
        const auto range=distance(actor.feet,player);
        if (actor.lightFade>=lightFadeDuration) continue;
        actor.hitTime=std::max(0.f,actor.hitTime-dt);
        actor.inSafeLight=combatSafeAt(world.map,actor.feet);
        if (actor.inSafeLight || actor.lightFade>=0.f || playerSafe) {
            actor.phase=Actor::Phase::Ready;
            actor.intent=BehaviorIntent::Wait;
            actor.route.clear();
            actor.seesPlayer=actor.alerted=false;
            actor.nextPerception=actor.nextDecision=0.f;
            if (actor.lightFade>=0.f || (actor.inSafeLight && range<=5.f*world.map.tileWidth)) {
                actor.lightFade=std::max(0.f,actor.lightFade)+dt;
                world.bodies[index+1]={};
            }
            continue;
        }
        constexpr float interval=.1f;
        actor.nextPerception-=dt;
        if (actor.nextPerception<=0.f) {
            actor.nextPerception+=interval;
            const auto visible=world.playerHealth>0 && range<=actor.sight && clearRoute(world.map,actor.feet,player,2.f);
            if (visible) {
                if (!actor.alerted) actor.verticalPursuit=std::abs(player.y-actor.feet.y)>std::abs(player.x-actor.feet.x);
                actor.alerted=true;
                actor.lastSeen=player;
                if (!actor.seesPlayer) world.dispatchScriptEvent(actor,BehaviorEvent::PlayerDetected,player);
            }
            actor.seesPlayer=visible;
        }
        if (range>actor.leash*2.f && actor.phase==Actor::Phase::Ready &&
            distance(actor.feet,actor.home)<1.f) continue;
        actor.animationTime+=dt;
        if (actor.phase!=Actor::Phase::Ready) {
            actor.phaseTime-=dt;
            if (actor.phaseTime>0.f) continue;
            if (actor.phase==Actor::Phase::Windup) {
                if (actor.attack==AttackMode::Projectile) {
                    const auto velocity=towards(actor.feet,actor.aim,actor.projectileSpeed);
                    world.shots.push_back({actor.feet,velocity,actor.range*1.35f/actor.projectileSpeed,actor.damage});
                } else if (const auto center=actor.attackCenter();distance(center,player)<=actor.attackRadius &&
                           clearRoute(world.map,player,center,2.f))
                    changed|=world.damage(actor.damage);
                actor.phase=Actor::Phase::Recover;
                actor.phaseTime=actor.recovery;
                continue;
            }
            actor.phase=Actor::Phase::Ready;
        }
        actor.nextDecision-=dt;
        if (actor.nextDecision<=0.f) {
            actor.nextDecision+=interval;
            const BehaviorContext context{range,distance(actor.feet,actor.home),actor.range,actor.sight,actor.leash,
                actor.health,actor.seesPlayer,actor.canAttack && world.playerHealth>0,actor.alerted,actor.retreatRange};
            actor.intent=actor.script?actor.script->update(interval,context):BehaviorIntent::Wait;
            world.reportScriptError(actor);
            if (actor.intent==BehaviorIntent::Attack && context.attackReady && range<=actor.range &&
                actor.seesPlayer && clearRoute(world.map,actor.feet,player,2.f)) {
                actor.aim=player;
                if (std::abs(player.x-actor.feet.x)>.01f) actor.flip=player.x<actor.feet.x;
                actor.phase=Actor::Phase::Windup;
                actor.phaseTime=actor.windup;
                continue;
            }
        }
        const auto move=[&](SDL_FPoint goal) {
            auto& body=world.bodies[index+1];
            body={};
            navigate(world.map,actor,goal,dt,world.bodies,world.routeWork);
            body=actorBody(actor.feet,actor.footprint);
        };
        if (actor.intent==BehaviorIntent::Approach) move(actor.lastSeen);
        else if (actor.intent==BehaviorIntent::ReturnHome) move(actor.home);
        else if (actor.intent==BehaviorIntent::Retreat) {
            const auto stride=actor.retreatRange>0.f?std::clamp(actor.retreatRange-range,0.f,14.f):14.f;
            move(offset(actor.feet,towards(player,actor.feet,stride)));
        } else if (actor.intent==BehaviorIntent::Patrol && actor.patrol>0) {
            const auto far=offset(actor.home,{actor.patrol,0});
            const auto goal=actor.patrolFar?far:actor.home;
            if (distance(actor.feet,goal)<2.f ||
                (actor.patrolFar && !canStand(world.map,far,actor.footprint))) actor.patrolFar=!actor.patrolFar;
            move(actor.patrolFar?far:actor.home);
        }
    }
    world.firstActor=count?(world.firstActor+1)%count:0;
    std::erase_if(world.shots,[&](Shot& shot) {
        const auto next=offset(shot.position,{shot.velocity.x*dt,shot.velocity.y*dt});
        shot.time-=dt;
        if (shot.time<=0 || !clearRoute(world.map,shot.position,next,3.f)) return true;
        shot.position=next;
        if (distance(shot.position,player)>8.f) return false;
        if (!playerSafe) changed|=world.damage(shot.damage);
        return true;
    });
    return changed;
}

bool CombatWorld::strike(SDL_FPoint player,SDL_Point facing,int damage) {
    auto& world=*world_;
    if (world.strikeCooldown>0.f || world.playerHealth<=0) return false;
    world.strikeCooldown=.3f;
    Actor* target=nullptr;
    auto nearest=25.f;
    for (auto& actor : world.actors) {
        if (!actor.solid() || actor.hitTime>0.f || combatSafeAt(world.map,actor.feet)) continue;
        const auto range=distance(actor.feet,player);
        const auto forward=(actor.feet.x-player.x)*facing.x+(actor.feet.y-player.y)*facing.y;
        if (range>=nearest || forward<-3.f || !clearRoute(world.map,player,actor.feet,2.f)) continue;
        target=&actor;
        nearest=range;
    }
    if (!target) return false;
    target->health=std::max(0,target->health-damage);
    target->lastSeen=player;
    if (!target->alerted)
        target->verticalPursuit=std::abs(player.y-target->feet.y)>std::abs(player.x-target->feet.x);
    target->alerted=true;
    if (target->hitRecovery>0.f) {
        target->hitTime=target->hitRecovery;
        target->phase=Actor::Phase::Recover;
        target->phaseTime=target->hitRecovery;
    }
    world.dispatchScriptEvent(*target,BehaviorEvent::Damage,player,damage);
    if (target->health==0) world.dispatchScriptEvent(*target,BehaviorEvent::Death,player,damage);
    return true;
}

std::optional<SDL_FPoint> CombatWorld::actorPosition(std::string_view id) const {
    const auto actor=std::ranges::find(world_->actors,id,&Actor::id);
    if (actor==world_->actors.end()) return std::nullopt;
    return actor->feet;
}

void CombatWorld::submitSprites(std::vector<MapSprite>& output) const {
    for (const auto& actor : world_->actors) {
        if (actor.opacity()<=0.f || actor.sprite.image.empty()) continue;
        auto sprite=actor.sprite;
        sprite.bounds.x=actor.feet.x-sprite.bounds.w/2;
        sprite.bounds.y=actor.feet.y-sprite.bounds.h*.75f;
        sprite.depth=actor.feet.y;
        sprite.flipX=actor.flip;
        sprite.opacity=actor.opacity();
        if (sprite.source && actor.animationFrames>1) {
            const auto time=std::fmod(actor.animationTime,actor.animationCycle)/actor.animationCycle;
            sprite.source->x+=std::floor(time*actor.animationFrames)*sprite.source->w;
        }
        output.push_back(sprite);
        if (!actor.overlay.empty()) {
            sprite.image=actor.overlay;
            output.push_back(std::move(sprite));
        }
    }
}

void CombatWorld::drawEffects(SDL_Renderer* renderer,SDL_FPoint origin) const {
    const auto square=[&](SDL_FPoint position,float size,SDL_Color color) {
        SDL_SetRenderDrawColor(renderer,color.r,color.g,color.b,color.a);
        const SDL_FRect bounds{std::floor(position.x-origin.x-size/2),std::floor(position.y-origin.y-size/2),size,size};
        SDL_RenderFillRect(renderer,&bounds);
    };
    const auto ring=[&](SDL_FPoint center,float radius) {
        const auto x=center.x-origin.x,y=center.y-origin.y,diagonal=radius*.7071f;
        const SDL_FPoint points[]={{x-radius,y},{x-diagonal,y-diagonal},{x,y-radius},
            {x+diagonal,y-diagonal},{x+radius,y},{x+diagonal,y+diagonal},{x,y+radius},
            {x-diagonal,y+diagonal},{x-radius,y}};
        SDL_RenderLines(renderer,points,int(std::size(points)));
    };
    for (const auto& actor : world_->actors) {
        if (actor.health>0 && actor.phase==Actor::Phase::Windup) {
            if (actor.attack==AttackMode::Projectile) {
                SDL_SetRenderDrawColor(renderer,248,172,111,225);
                const SDL_FRect box{actor.feet.x-origin.x-7,actor.feet.y-origin.y-5,14,9};
                SDL_RenderRect(renderer,&box);
                continue;
            }
            if (actor.attack==AttackMode::GroundArea) SDL_SetRenderDrawColor(renderer,213,163,255,255);
            else SDL_SetRenderDrawColor(renderer,255,180,106,255);
            const auto progress=1.f-actor.phaseTime/actor.windup;
            const auto center=actor.attackCenter();
            ring(center,actor.attackRadius);
            ring(center,actor.attackRadius*(.22f+.70f*progress));
        }
    }
    for (const auto& drop : world_->defeats()) {
        if (drop.value("orbs",0)<=0) continue;
        const SDL_FPoint feet{drop.at("x"),drop.at("y")};
        square(feet,7,{91,137,168,255});
        square(feet,3,{228,245,249,255});
    }
    for (const auto& shot : world_->shots) {
        square(shot.position,7,{180,102,234,225});
        square(shot.position,3,{242,216,255,255});
    }
}

Json CombatWorld::state() const {
    auto actors=Json::object();
    for (const auto& actor : world_->actors) {
        auto route=Json::array();
        if (actor.solid() && actor.phase==Actor::Phase::Ready &&
            (actor.intent==BehaviorIntent::Approach || actor.intent==BehaviorIntent::Retreat ||
             actor.intent==BehaviorIntent::ReturnHome || actor.intent==BehaviorIntent::Patrol)) {
            for (auto index=actor.waypoint;index<actor.route.size();++index)
                route.push_back({actor.route[index].x,actor.route[index].y});
        }
        auto& snapshot=actors[actor.id];
        snapshot={{"name",actor.name},{"state",actor.phaseName()},{"mode",attackModeName(actor.attack)},
                  {"health",actor.health},{"position",{actor.feet.x,actor.feet.y}},{"route",std::move(route)},
                  {"opacity",actor.opacity()},{"scriptError",actor.scriptError}};
        if (actor.phase==Actor::Phase::Windup && actor.attack!=AttackMode::Projectile) {
            const auto center=actor.attackCenter();
            snapshot["attackArea"]={{"center",{center.x,center.y}},{"radius",actor.attackRadius},
                                    {"remaining",actor.phaseTime}};
        }
    }
    auto events=Json::array();
    for (const auto& event : world_->scriptEvents)
        events.push_back({{"actor",event.actor},{"event",behaviorEventName(event.kind)},{"handled",event.handled},
                          {"source","player"},{"x",event.data.x},{"y",event.data.y},
                          {"health",event.data.health},{"damage",event.data.damage}});
    const auto& work=world_->routeWork;
    const Json navigation={{"searches",work.searches},{"lastTickSearches",work.thisTick},{"lastTickUs",work.tickUs},
        {"totalUs",work.totalUs},{"maxSearchUs",work.maxSearchUs},{"maxTickUs",work.maxTickUs}};
    return {{"actors",std::move(actors)},{"navigation",navigation},{"projectiles",world_->shots.size()},{"progress",world_->defeats()},
            {"spawners",world_->progress.at("spawners")},{"scriptEvents",std::move(events)},{"lives",world_->playerHealth}};
}

}
