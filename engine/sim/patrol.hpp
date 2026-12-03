// Ground patrols and unit masks (docs/orders-spec.md 2.1): PATROL (opcode 10) -> Group::action_patrol @7030c0, the
// GROUP_PATROL order (Unit::add_patrol_order @5e4560, Unit::do_patrol @5f1910), and UNITMASK (opcode 32) ->
// Group::action_unitmask @6fcb90 (AUTO_EXPLORE on the command card).
// Evidence (local, gitignored): re/decomp/ui-orders/.
#pragma once

#include <cstdint>

#include "sim/objects.hpp"

namespace ron::sim {

class Game;
struct Group;

// Group::action_patrol: planes go to action_air_patrol (LAUNCH_PATROL); the other on-map, non-busy members get a
// GROUP_PATROL order between the group's location and (x, y) (Coords). QUEUE_LAST starts from the group's queued
// destination (get_loc_to) and, when the leader already patrols, appends (x, y) as a waypoint to each member's patrol.
void group_action_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q);
// Unit::add_patrol_order: waypoints (ux1, uy1) and (ux2, uy2) in UCoords, the move id, slot, leader o / who.
void add_patrol_order(Game& g, Unit& u, int32_t ux1, int32_t uy1, int32_t ux2, int32_t uy2, int32_t id, int32_t slot,
                      int32_t leader_o, int32_t leader_who, QueuePos q);
// Unit::do_patrol: the group leader walks the group to the next waypoint (ATTACK_TO group move, QUEUE_FIRST); a unit
// without a group gets an ATTACK_TO order to it. Returns 0.
int32_t do_patrol(Game& g, Unit& u, Order& o);

// Group::redo_patrol_order @706d90 (Group::finish_insert): every on-map member that is not a plane gets a copy of
// the saved patrol (all its waypoints and the current one) at the end of its orders.
void group_redo_patrol_order(Game& g, Group& gr, const Order& saved);

// Group::action_unitmask: toggles `mask` on the members (set: 1 on, 0 off; mask 0x40000 always clears). AUTO_EXPLORE
// (0x100) skips planes and restarts the unit's orders.
void group_action_unitmask(Game& g, Group& gr, uint32_t mask, int32_t set);

}  // namespace ron::sim
