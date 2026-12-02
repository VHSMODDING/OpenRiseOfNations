// Amphibious transport (docs/movement-spec.md 10, orders-spec 6): a transport-capable land unit stepping onto water
// casts the boat transform (spell 0x28a), which SpellType::cast_transport @670db0 turns into a transport barge (or
// merchant fleet for caravans) that takes over the unit's orders and path and carries it; the barge reaching land
// ejects its cargo (Object::eject_contents @64cd20 with the transport arguments) and dies when empty.
// Evidence (local, gitignored): re/decomp/transport/, re/decomp/transport2/ (SpellType_cast_transport,
// Unit_set_new_location, Unit_do_cast, Object_eject_contents, Unit_same_damage, UnitData_total_damage,
// Unit_reset_move_orders).
#pragma once

#include <cstdint>
#include <vector>

#include "sim/objects.hpp"

namespace ron::sim {

class Game;
struct Group;

constexpr int32_t kSpellTransport = 0x28a;

// UnitData::total_damage @609c00 (the whole uber chain, from its captain); *frac = the sixteenths.
int32_t unit_total_damage(const Game& g, const Unit& u);
// Unit::same_damage @5f9400: u's uber chain takes at least the damage ratio of objects[whom][ox].
void unit_same_damage(Game& g, Unit& u, int32_t ox, int32_t whom);
// Unit::reset_move_orders @5fd080: move orders restart from their own target (orig = x, y).
void unit_reset_move_orders(Unit& u);

// The amphibious part of Unit::set_new_location @5f8f30. Returns true when the move must not happen (a land unit
// starts boarding, or a barge reached land and unloaded).
bool transport_check_location(Game& g, Unit& u, int32_t tx, int32_t ty);
// Unit::do_cast's boat-transform tests: at the start, no barge spot near the unit (-> the order is dropped: returns
// false); followers wait while their captain boards.
bool transport_can_start(Game& g, const Unit& u);
// SpellType::cast_transport @670db0 (unit o of leader who).
void cast_transport(Game& g, int32_t o, int32_t who);
// Object::eject_contents(0, -1, 1, 1) of a transport barge: every captain comes out on land with the barge's orders.
void transport_unload(Game& g, Unit& boat);
// Group::action_set_transport @7024b0 (SET_TRANSPORT, opcode 14): the group's units that can ever transport may
// (flag != 0, and the leader has a transport level) or may not board on their own (umask::kCanTransport).
void group_action_set_transport(Game& g, Group& gr, int32_t flag);
// GroupData::can_transport @70b5b0: every unit (or plane) of the group may board, and there is one.
bool group_can_transport(const Game& g, const Group& gr);
bool units_can_transport(const Game& g, int32_t who, const std::vector<int32_t>& objs);

}  // namespace ron::sim
