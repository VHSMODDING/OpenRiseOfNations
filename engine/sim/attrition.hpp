// Attrition (docs/combat-spec.md 7.4; sim/attrition.cpp).
#pragma once

#include <cstdint>

#include "sim/game.hpp"

namespace ron::sim {

int32_t leader_attrition(const Game& g, int32_t who);          // Leader::calc_attrition (LeaderData +0x7f0)
float leader_anti_attrition(const Game& g, int32_t who);       // Leader::calc_anti_attrition (+0x7f4)
int32_t unit_get_attrition(const Game& g, const Unit& u, int32_t owner);  // UnitData::get_attrition
bool unit_process_supply(const Game& g, const Unit& u);         // Unit::process_supply
void unit_process_attrition(Game& g, Unit& u);                  // Unit::process_attrition (every 32 frames)
void unit_suffer_attrition(Game& g, Unit& u);                   // Unit::suffer_attrition

}  // namespace ron::sim
