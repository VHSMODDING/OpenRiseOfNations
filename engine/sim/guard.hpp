// Guard, follow and attack-ground orders (docs/orders-spec.md 2.1, 6): GUARD (opcode 31) -> Group::action_guard
// @6fcd30 (Unit::add_guard_order @5e3e40, Unit::do_guard @5e5c70), FOLLOW (30) -> Group::action_follow @6fd510
// (Unit::add_follow_order @5e3f60, Unit::do_follow @5e65d0), ATTACK_GROUND (9) -> Group::action_attack_ground @704520
// (Unit::add_attack_ground_order @5e4290, Unit::do_attack_ground @5f1410).
// Evidence (local, gitignored): re/decomp/ui-orders2/, re/decomp/ui-orders3/.
#pragma once

#include <cstdint>

#include "sim/objects.hpp"

namespace ron::sim {

class Game;
struct Group;

// UnitTypeData::can_attack_ground @61db20 (rush-rules restriction: TODO with rush rules).
bool type_can_attack_ground(const Game& g, const Type& t);

// Unit::add_guard_order: guard objects[whom][ox] at the formation offset (dx, dy) (-1, -1: none).
void add_guard_order(Game& g, Unit& u, int32_t ox, int32_t whom, int32_t dx, int32_t dy, QueuePos q);
// Unit::update_guard_order @5e3220: u's GUARD order on (ox, whom), or null.
Order* find_guard_order(Unit& u, int32_t ox, int32_t whom);
// Group::action_guard: the group (and the leader's units already guarding the same target) guards an allied
// object; a unit target is guarded in formation around its captain. `siege_off` != 0 leaves siege units out.
void group_action_guard(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q, int32_t siege_off = 0);
int32_t do_guard(Game& g, Unit& u, Order& o);

void add_follow_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q);
void group_action_follow(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q);
int32_t do_follow(Game& g, Unit& u, Order& o);

void add_attack_ground_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q, bool expl, int32_t attack_unit,
                             int32_t accuracy);
// Group::action_attack_ground: units that can attack the ground fire at (x, y) (not in a peaceful leader's
// territory). TODO(air): plane groups go to action_air_attack_ground.
void group_action_attack_ground(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q);
int32_t do_attack_ground(Game& g, Unit& u, Order& o);

// LeaderData::is_peace @6e1200: neither self, war, nor alliance on both sides.
bool is_peace(const Game& g, int32_t a, int32_t b);

}  // namespace ron::sim
