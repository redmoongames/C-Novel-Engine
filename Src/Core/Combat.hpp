#pragma once

#include "Core/Project.hpp"

namespace cn {

inline constexpr std::string_view combatComponents[]={"script","health","navigationAgent","attack","loot","spawner"};

struct SpawnWaves {
    int waveCount=1, enemiesPerWave=1;
    float waveDelay=2.f, respawnDelay=0.f;
};

enum class AttackMode { Melee, Projectile, GroundArea };
AttackMode attackMode(const Json& component);
std::string_view attackModeName(AttackMode mode);
SpawnWaves spawnWaves(const Json& component);
bool isCombatComponent(std::string_view key);
void validateCombatComponents(const Project& project,const Json& object);
Json combatPrefab(const Project& project,const std::string& asset);

}
