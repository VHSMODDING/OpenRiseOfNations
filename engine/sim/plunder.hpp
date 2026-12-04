#pragma once
// Plunder (Unit::plunder @605b00, Build::plunder @623660); see sim/plunder.cpp.
#include <cstdint>

namespace ron::sim {

class Game;
struct Unit;
struct Build;

// The dying unit `u` plundered by leader att_who (object att_o); att_o / att_who = the unit itself: Inca refund.
void unit_plunder(Game& g, Unit& u, int32_t att_o, int32_t att_who, bool aztec, bool despot);
// Leader `who` plunders building `b` (an enemy destroying it, or its owner disbanding it).
void build_plunder(Game& g, Build& b, int32_t who);

}  // namespace ron::sim
