#include "AI/LuaBehavior.hpp"
#include "Runtime/CombatWorld.hpp"
#include "World/Navigation.hpp"

#include <cmath>
#include <iostream>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

cn::Json actor(const char* id,int x,int y,const char* script,bool projectile=false) {
    return {{"id",id},{"type","Object"},{"x",x},{"y",y},
        {"sprite",{{"width",8},{"height",8}}},{"script",{{"asset",script}}},
        {"health",{{"max",1}}},{"loot",{{"orbs",2}}},
        {"navigationAgent",{{"sight",100}}},
        {"attack",{{"mode",projectile?"projectile":"melee"},{"range",projectile?70:18},
            {"windup",.1},{"recovery",.2},{"projectileSpeed",100}}}};
}

void checkOriginalAttacks(const cn::Project& project,cn::Map2D map) {
    using namespace cn;
    map.columns=map.rows=16;
    constexpr float dt=1.f/60.f;
    constexpr SDL_FPoint origin{128,158};
    Json wallet=Json::object();
    writeText(project.asset("Assets/area-attack.lua"),R"(
        return {fixed_update=function(self, context)
            if context.sees_player and context.distance < context.retreat_range - 0.05 then return "retreat" end
            if context.sees_player and context.distance <= context.attack_range then return "attack" end
            return context.alerted and "approach" or "wait"
        end}
    )");
    auto crawler=actor("monster",124,152,"Assets/area-attack.lua");
    crawler["health"]["max"]=2;
    crawler["attack"]={{"mode","melee"},{"range",17},{"radius",22},{"windup",.43},
                        {"recovery",.72},{"hitRecovery",.29}};
    crawler["navigationAgent"].update(Json{{"speed",42},{"sight",60},{"axisAligned",true}});
    auto wisp=crawler;
    wisp["attack"]={{"mode","groundArea"},{"range",65},{"radius",13},{"windup",.78},
                     {"recovery",1.28},{"hitRecovery",.29}};
    wisp["navigationAgent"]={{"speed",34},{"sight",76},{"retreatRange",34}};
    {
        Json save;
        CombatWorld fight(project,map,Json::array({crawler}),save);
        fight.step(dt,{158,190},wallet);
        fight.step(dt,{158,190},wallet);
        const auto feet=fight.state().at("actors").at("monster").at("position");
        require(feet.at(0)==origin.x && std::abs(feet.at(1).get<float>()-(origin.y+2.f*42.f*dt))<.01f,
                "The crawler must keep one axis during diagonal pursuit");
    }
    {
        Json save;
        CombatWorld fight(project,map,Json::array({wisp}),save);
        fight.step(dt,{145,158},wallet);
        require(fight.state().at("actors").at("monster").at("position").at(0).get<float>()<origin.x,
                "The wisp must retreat when the player starts within 34 pixels");
    }
    for (const auto& kind : {crawler,wisp}) {
        const auto ranged=kind.at("attack").at("mode")=="groundArea";
        const SDL_FPoint aimed{ranged?173.f:145.f,158};
        const SDL_FPoint inside{ranged?185.f:149.f,158};
        const SDL_FPoint outside{ranged?193.f:151.f,158};
        const auto windup=ranged?.78f:.43f;
        for (const auto hit : {false,true}) {
            Json save;
            CombatWorld fight(project,map,Json::array({kind}),save);
            fight.step(dt,aimed,wallet);
            const auto first=fight.state().at("actors").at("monster").at("attackArea");
            require(first.at("radius")==int(ranged?13:22) &&
                    first.at("center")==Json({ranged?aimed.x:origin.x,origin.y}),
                    "Attack must telegraph the original radius and center");
            const auto player=hit?inside:outside;
            fight.step(windup-.01f,player,wallet);
            require(fight.state().at("actors").at("monster").at("attackArea").at("center")==first.at("center") &&
                    fight.lives()==5,"An attack must remain telegraphed at its original center until windup ends");
            fight.step(.02f,player,wallet);
            require(fight.lives()==(hit?4:5) && fight.state().at("projectiles")==0,
                    "Only the player still in the original attack area must take damage");
        }
        {
            Json save;
            CombatWorld fight(project,map,Json::array({kind}),save);
            fight.step(dt,aimed,wallet);
            require(fight.strike({143,158},{-1,0}),"A dark monster must be hittable");
            const auto stagger=fight.state().at("actors").at("monster");
            require(stagger.at("health")==1 && stagger.at("state")=="recover",
                    "A nonlethal hit must interrupt an attack and briefly stagger the monster");
            fight.step(windup+.01f,{211,158},wallet);
            require(fight.lives()==5 && !fight.state().at("actors").at("monster").contains("attackArea"),
                    "When hit, a monster must lose its pending attack");
        }
        {
            Json save;
            CombatWorld fight(project,map,Json::array({kind}),save);
            fight.step(dt,aimed,wallet);
            map.lights.push_back(readMapLight({{"id","decorative"},{"x",origin.x},{"y",origin.y},{"radius",56}}));
            fight.step(dt,aimed,wallet);
            require(fight.state().at("actors").at("monster").at("state")=="windup",
                    "Decorative light must leave an attack running");
            map.lights.push_back(readMapLight({{"id","safe"},{"x",aimed.x},{"y",aimed.y},
                {"combatSafe",true},{"safeWidth",10},{"safeHeight",10}}));
            fight.step(windup,aimed,wallet);
            auto snapshot=fight.state().at("actors").at("monster");
            require(fight.lives()==5 && snapshot.at("opacity")==1 && !snapshot.contains("attackArea"),
                    "Restored light must protect the player and cancel the warning across the boundary");
            map.lights.pop_back();
            map.lights.push_back(readMapLight({{"id","safe"},{"x",origin.x},{"y",origin.y},
                {"combatSafe",true},{"safeWidth",10},{"safeHeight",10}}));
            fight.step(dt,{30,158},wallet);
            snapshot=fight.state().at("actors").at("monster");
            require(snapshot.at("state")=="lit" && snapshot.at("opacity")==1,
                    "A distant lit monster must wait before starting to fade");
            require(!fight.strike({143,158},{-1,0}),"A lit monster must be immune to a strike");
            fight.step(.15f,aimed,wallet);
            snapshot=fight.state().at("actors").at("monster");
            require(snapshot.at("state")=="light_fade" && snapshot.at("opacity").get<float>()>.6f &&
                    snapshot.at("opacity").get<float>()<.7f && fight.playerCanMove(aimed,origin),
                    "A nearby lit monster must fade over 0.45 seconds and release its collision");
            fight.step(.31f,aimed,wallet);
            require(fight.state().at("actors").at("monster").at("state")=="dispelled" &&
                    fight.state().at("progress").empty() && wallet.empty(),
                    "Light must dispel without treating the monster as killed or dropping loot");
            CombatWorld loaded(project,map,Json::array({kind}),save);
            require(loaded.state().at("actors").at("monster").at("opacity")==0,
                    "A monster in a section already restored when loading must be hidden immediately");
            map.lights.clear();
        }
    }
}
}

int main(int argc,char** argv) {
    if (argc!=2) return 1;
    try {
        using namespace cn;
        const fs::path directory=argv[1];
        const Project project{directory/"project.cnproj",Json::object()};
        const std::string callbacks=R"(
            on_start=function(self) self.started=true end,
            on_player_detected=function(self, event)
                if not self.started or event.source ~= "player" or event.damage ~= 0 then invalid_event() end
                self.detected=true
            end,
            on_damage=function(self, event)
                if event.source ~= "player" or event.damage ~= 1 then invalid_event() end
                self.received_damage=true
            end,
            on_death=function(self, event)
                if not self.received_damage or event.health ~= 0 then invalid_event() end
            end,
        )";
        writeText(directory/"Assets/chase.lua","return {"+callbacks+R"(
            fixed_update=function(self, context)
                if self.detected and context.sees_player then return "approach" end
                return "wait"
            end}
        )");
        writeText(directory/"Assets/fire.lua","return {"+callbacks+R"(
            fixed_update=function(self) return self.detected and "attack" or "wait" end}
        )");
        writeText(directory/"Assets/loop.lua","return {fixed_update=function() while true do end end}");
        LuaBehavior looping(directory/"Assets/loop.lua");
        require(looping.update(.1f,{})==BehaviorIntent::Wait && looping.error().find("budget")!=std::string::npos,
                "A runaway Lua script must produce a bounded runtime error");
        writeText(directory/"Assets/event-loop.lua",R"(
            return {fixed_update=function() return "wait" end,
                    on_damage=function() while true do end end}
        )");
        LuaBehavior loopingEvent(directory/"Assets/event-loop.lua");
        require(!loopingEvent.notify(BehaviorEvent::Damage,{60,48,0,1}) &&
                loopingEvent.error().find("budget")!=std::string::npos,
                "A runaway Lua event handler must respect the same instruction budget");

        Map2D map;
        map.columns=map.rows=12;
        map.obstacles.push_back({80,0,16,88});
        const auto route=findRoute(map,{56,48},{120,48},8);
        require(route.size()>2,"Navigation must route around a wall");
        SDL_FPoint point{56,48};
        for (auto next : route) {
            require(clearRoute(map,point,next,8),"Every navigation segment must clear the wall");
            point=next;
        }
        map.doors.push_back({"door",{80,88,16,96},{},{},false});
        require(findRoute(map,{56,48},{120,48},8).empty(),"Navigation must respect a closed door");
        map.doors.back().open=true;
        require(!findRoute(map,{56,48},{120,48},8).empty(),"Navigation must use the route after the door opens");

        map.doors.clear();
        map.obstacles.clear();
        checkOriginalAttacks(project,map);
        {
            writeText(directory/"Assets/patrol.lua","return {fixed_update=function() return 'patrol' end}");
            auto mover=actor("patrol",40,58,"Assets/patrol.lua");
            mover["navigationAgent"]["patrol"]=80;
            auto idle=actor("idle",64,58,"Assets/patrol.lua",true);
            idle["navigationAgent"]["enabled"]=false;
            const SDL_FPoint hero{92,64};
            const auto heroBody=playerBody(map,hero);
            const auto obstacle=actorBody({68,64},8);
            require(blocksMovement(actorBody({44,64},8),{80,0},obstacle),
                    "A full segment through another character must be blocked");
            Json crowdSave,resources=Json::object();
            CombatWorld crowd(project,map,Json::array({mover,idle}),crowdSave);
            require(!crowd.playerCanMove(hero,{60,64}),"The player must also stop at a living actor");
            require(crowd.playerCanMove(hero,{92,80}),"The player must be able to move alongside enemies");
            bool passed=false;
            for (int tick=0;tick<240 && !passed;++tick) {
                crowd.step(1.f/60.f,hero,resources);
                const auto snapshot=crowd.state();
                const auto& position=snapshot.at("actors").at("patrol").at("position");
                auto body=actorBody({position.at(0),position.at(1)},8);
                // Allow numerical contact at an exact edge between foot rectangles.
                body={body.x+.002f,body.y+.002f,body.w-.004f,body.h-.004f};
                require(!SDL_HasRectIntersectionFloat(&body,&obstacle) &&
                        !SDL_HasRectIntersectionFloat(&body,&heroBody),
                        "A patrolling actor must avoid the player and a stationary actor");
                require(snapshot.at("navigation").at("lastTickSearches").get<int>()<=2,
                        "Path recalculations must respect the per-tick budget");
                passed|=position.at(0).get<float>()>105.f;
            }
            require(passed,"A patrolling actor must reach the other side of both live obstacles");
            require(crowd.strike({84,64},{-1,0}),"The stationary actor must remain hittable");
            require(crowd.playerCanMove(hero,{60,64}),"A defeated actor must stop blocking movement immediately");
        }
        const Json nodes=Json::array({actor("crawler",36,42,"Assets/chase.lua"),
                                     actor("wisp",100,42,"Assets/fire.lua",true)});
        Json progress, wallet={{"orbs",0}};
        {
            CombatWorld world(project,map,nodes,progress);
            constexpr float dt=1.f/60.f;
            bool fired=false;
            bool routePublished=false;
            for (int tick=0;tick<45;++tick) {
                world.step(dt,{60,48},wallet);
                const auto snapshot=world.state();
                fired|=snapshot.at("projectiles").get<int>()>0;
                routePublished|=!snapshot.at("actors").at("crawler").at("route").empty();
            }
            require(routePublished,"Combat snapshots must publish the remaining live chase route");
            const auto seen=world.state().at("scriptEvents");
            require(seen.size()==2 && seen.at(0).at("actor")=="crawler" && seen.at(1).at("actor")=="wisp" &&
                    seen.at(0).at("event")=="on_player_detected" && seen.at(1).at("event")=="on_player_detected" &&
                    seen.at(0).at("handled")==true && seen.at(1).at("handled")==true,
                    "Detection must reach both Lua scripts only once while the player stays visible");
            const auto running=world.state().at("actors");
            require(running.at("crawler").at("position").at(0).get<float>()>45.f,"Lua melee actor must approach");
            require(running.at("wisp").at("position").at(0)==104 && fired,"Lua ranged actor must fire from a distance");
            require(world.strike({60,48},{-1,0}),"A close facing player must hit the crawler");
            world.step(dt,{60,48},wallet);
            world.step(dt,{60,48},wallet);
            require(wallet.at("orbs")==2,"A defeated actor must grant a collectible reward");
            world.step(.31f,{88,48},wallet);
            require(world.strike({88,48},{1,0}),"A close facing player must hit the wisp");
            world.step(dt,{88,48},wallet);
            world.step(dt,{94,48},wallet);
            const auto events=world.state().at("scriptEvents");
            require(events.size()==6,"Each actor must deliver one damage and one death callback");
            for (size_t i=2;i<events.size();i+=2) {
                const auto& damage=events.at(i);
                const auto& death=events.at(i+1);
                require(damage.at("event")=="on_damage" && death.at("event")=="on_death" &&
                        damage.at("actor")==death.at("actor") && damage.at("health")==0 &&
                        death.at("health")==0 && damage.at("handled")==true && death.at("handled")==true,
                        "A lethal hit must run on_damage before on_death with committed health");
            }
            require(wallet.at("orbs")==4,"Both completed defeats must keep their usual loot");
        }
        {
            CombatWorld reloaded(project,map,nodes,progress);
            reloaded.step(1.f/60.f,{60,48},wallet);
            require(reloaded.state().at("actors").at("crawler").at("state")=="dead" &&
                    reloaded.state().at("scriptEvents").empty() && wallet.at("orbs")==4,
                    "Reloading the room must preserve the kill and avoid granting loot twice");
        }
        {
            Json fresh;
            CombatWorld world(project,map,nodes,fresh);
            world.step(.1f,{60,48},wallet);
            world.step(.1f,{190,180},wallet);
            world.step(.1f,{60,48},wallet);
            const auto events=world.state().at("scriptEvents");
            require(events.size()==4 && events.at(2).at("event")=="on_player_detected" &&
                    events.at(3).at("event")=="on_player_detected",
                    "Both actors must detect the player again after losing sight");
        }
        writeText(directory/"Assets/wave.png","Fixture image");
        auto enemy=actor("template",0,0,"Assets/chase.lua");
        enemy["sprite"]["asset"]="Assets/wave.png";
        enemy["navigationAgent"]["enabled"]=false;
        writeJson(directory/"Assets/wave.prefab",{{"schema",1},{"object",enemy}});
        Json spawner={{"id","wave"},{"type","Object"},{"x",96},{"y",96},
                      {"spawner",{{"asset","Assets/wave.prefab"},{"waveCount",2},{"waveDelay",.25}}}};
        constexpr SDL_FPoint outside{184,184}, near{80,96}, pickup{84,96};
        Json waveSave, resources={{"orbs",0}};
        {
            CombatWorld waves(project,map,Json::array({spawner}),waveSave);
            waves.step(.01f,outside,resources);
            require(waves.state().at("actors").empty(),"Spawner must wait for the activation radius");
            waves.step(.01f,near,resources);
            require(waves.state().at("actors").size()==1,"Entering the radius must start the first wave");
            require(waves.strike(near,{1,0}),"First wave actor should be hittable");
            waves.step(.01f,near,resources);
            waves.step(.01f,pickup,resources);
            require(resources.at("orbs")==2 && waves.state().at("actors").empty(),
                    "Loot must remain collectible between waves");
            waves.step(.1f,near,resources);
        }
        {
            CombatWorld waves(project,map,Json::array({spawner}),waveSave);
            waves.step(.1f,near,resources);
            require(waves.state().at("actors").empty(),"Reloading must preserve the remaining delay");
            waves.step(.1f,near,resources);
            require(waves.state().at("actors").size()==1 && !waves.state().at("actors").contains("wave"),
                    "Second wave must have a distinct spawn identity after reload");
            require(waves.strike(near,{1,0}),"Second wave actor should be hittable");
            waves.step(.01f,near,resources);
            waves.step(.01f,pickup,resources);
            waves.step(2.f,pickup,resources);
            require(resources.at("orbs")==4 && waves.state().at("spawners").at("wave").at("phase")==3,
                    "Clearing a non-repeatable spawner must stop spawning and preserve the second reward");
        }
        {
            spawner["spawner"]["waveCount"]=1;
            spawner["spawner"]["respawnDelay"]=.2;
            spawner["spawner"]["enemiesPerWave"]=2;
            Json repeatSave;
            CombatWorld waves(project,map,Json::array({spawner}),repeatSave);
            waves.step(.01f,near,resources);
            require(waves.state().at("actors").size()==2,"Both members must spawn in clear, distinct positions");
            require(waves.strike(near,{1,0}),"First member should be hittable");
            waves.step(.32f,near,resources);
            require(waves.state().at("spawners").at("wave").at("round")==0,
                    "One defeat must not clear a two-member wave");
            require(waves.strike({100,96},{1,0}),"Second member should be hittable");
            waves.step(.01f,{100,96},resources);
            waves.step(.01f,pickup,resources);
            waves.step(.21f,near,resources);
            require(waves.state().at("actors").size()==2 &&
                    waves.state().at("spawners").at("wave").at("round")==1,
                    "A repeatable spawner should start a fresh round after the delay");
        }
        {
            spawner["spawner"]={{"asset","Assets/wave.prefab"}};
            Json legacy={{"wave",{{"dead",true},{"x",96},{"y",96},{"orbs",0}}}};
            CombatWorld waves(project,map,Json::array({spawner}),legacy);
            waves.step(.01f,pickup,resources);
            require(waves.state().at("actors").empty() &&
                    waves.state().at("spawners").at("wave").at("phase")==3,
                    "An older save must not restore a defeated single-wave spawn");
        }
        std::cout << "Lua budget, navigation, distinct combat behaviors and persistent loot verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
