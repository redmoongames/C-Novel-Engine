#include "Core/Combat.hpp"
#include "Core/Gameplay.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace cn {
namespace {

constexpr std::array attackModes{"melee","projectile","groundArea"};

void checkNumber(const Json& component,const char* key,double minimum,double maximum,bool integer=false) {
    if (!component.contains(key)) return;
    const auto& value=component.at(key);
    if (!value.is_number() || (integer && std::floor(value.get<double>())!=value.get<double>()) ||
        !std::isfinite(value.get<double>()) || value.get<double>()<minimum || value.get<double>()>maximum)
        throw std::runtime_error(std::string("Invalid combat parameter: ")+key);
}

void checkFile(const Project& project,const std::string& value,const char* extension) {
    if (value.empty()) return;
    const auto file=project.asset(value);
    if (file.extension()!=extension || !fs::is_regular_file(file))
        throw std::runtime_error("Invalid combat asset: "+value);
}

}

AttackMode attackMode(const Json& component) {
    const auto name=component.value("mode",std::string{"melee"});
    const auto it=std::ranges::find(attackModes,name);
    if (it==attackModes.end()) throw std::runtime_error("Unknown Attack mode: "+name);
    return AttackMode(it-attackModes.begin());
}

std::string_view attackModeName(AttackMode mode) { return attackModes.at(size_t(mode)); }

SpawnWaves spawnWaves(const Json& component) {
    checkNumber(component,"waveCount",1,16,true);
    checkNumber(component,"enemiesPerWave",1,8,true);
    checkNumber(component,"waveDelay",0,300);
    checkNumber(component,"respawnDelay",0,600);
    return {component.value("waveCount",1),component.value("enemiesPerWave",1),
            component.value("waveDelay",2.f),component.value("respawnDelay",0.f)};
}

bool isCombatComponent(std::string_view key) {
    return std::ranges::find(combatComponents,key)!=std::end(combatComponents);
}

void validateCombatComponents(const Project& project,const Json& object) {
    for (const auto key : combatComponents) {
        const auto part=object.find(key);
        if (part==object.end()) continue;
        const auto gameplayOnSceneObject=key=="script" && part->is_object() && object.contains("kind") &&
            scriptMode(*part)==ScriptMode::Gameplay;
        if (!part->is_object() || (object.value("type",std::string{})!="Object" && !gameplayOnSceneObject))
            throw std::runtime_error("Combat components belong to Object: "+std::string(key));
        part->value("enabled",true);
        if (key=="script") {
            scriptMode(*part);
            checkFile(project,part->value("asset",std::string{}),".lua");
        }
        else if (key=="spawner") {
            checkFile(project,part->value("asset",std::string{}),".prefab");
            checkNumber(*part,"radius",8,4096);
            spawnWaves(*part);
        } else if (key=="health") checkNumber(*part,"max",1,1000,true);
        else if (key=="navigationAgent") {
            checkNumber(*part,"speed",1,300);
            checkNumber(*part,"footprint",2,64);
            checkNumber(*part,"sight",8,1024);
            checkNumber(*part,"leash",8,2048);
            checkNumber(*part,"patrol",0,512);
            checkNumber(*part,"retreatRange",0,512);
            part->value("axisAligned",false);
        } else if (key=="attack") {
            attackMode(*part);
            checkNumber(*part,"damage",1,1000,true);
            checkNumber(*part,"range",3,512);
            checkNumber(*part,"radius",1,512);
            checkNumber(*part,"windup",.05,10);
            checkNumber(*part,"recovery",.05,10);
            checkNumber(*part,"hitRecovery",0,10);
            checkNumber(*part,"projectileSpeed",10,500);
        } else if (key=="loot") {
            checkNumber(*part,"orbs",0,999,true);
            checkNumber(*part,"chance",0,1);
        }
    }
}

Json combatPrefab(const Project& project,const std::string& asset) {
    checkFile(project,asset,".prefab");
    const auto source=readJson(project.asset(asset));
    const auto& object=source.at("object");
    if (source.value("schema",0)!=1 || object.value("type",std::string{})!="Object" ||
        object.contains("children") || object.contains("spawner") || !object.contains("health"))
        throw std::runtime_error("A combat prefab must contain one actor Object: "+asset);
    validateCombatComponents(project,object);
    const auto sprite=object.value("sprite",Json::object()).value("asset",std::string{});
    if (sprite.empty()) throw std::runtime_error("A combat prefab needs a Sprite: "+asset);
    checkFile(project,sprite,".png");
    checkFile(project,object.at("sprite").value("overlayAsset",std::string{}),".png");
    return object;
}

}
