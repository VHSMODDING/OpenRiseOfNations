// Garrisons (sim/garrison.cpp): who may enter which building, the GARRISON order, COME_OUT and EJECTALL.
#pragma once

#include <cstdint>

#include "sim/game.hpp"

namespace ron::sim {

struct Group;

bool type_can_garrison(const Game& g, const Type& unit_type, int32_t build_type);  // UnitTypeData::can_garrison
int32_t object_num_inside(const Game& g, const Object& ob, bool count_all);       // ObjectData::num_inside
bool garrison_has_room(const Game& g, const Build& b, const Unit& u);
void add_garrison_order(Game& g, Unit& u, int32_t ox, int32_t whom, bool find, QueuePos q);  // @5e4080
void group_action_garrison(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q);         // @700490
int32_t do_garrison(Game& g, Unit& u, Order& ord);                                            // @5e6b80
void unit_action_come_out(Game& g, Unit& u);                                                  // @5e20b0
void object_eject_contents(Game& g, Object& ob);                                              // @64cd20
void group_action_eject_all(Game& g, Group& gr, int32_t back_to_work, int32_t who, int32_t eject_o, int32_t eject_who);

}  // namespace ron::sim
