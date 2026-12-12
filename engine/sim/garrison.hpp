// Garrisons (sim/garrison.cpp): who may enter which building, the GARRISON order, COME_OUT and EJECTALL.
#pragma once

#include <cstdint>

#include "sim/game.hpp"

namespace ron::sim {

// ObjectData::num_inside(p) @646d50 (script_funcs_query.cpp): p != 0 counts each carried captain once, p == 0 counts
// heroes as 1 and other units by their control cost (decoys 0).
int32_t num_inside(Game& g, const Object& ob, int32_t p);

struct Group;

bool type_can_garrison(const Game& g, const Type& unit_type, int32_t build_type);  // UnitTypeData::can_garrison
int32_t object_num_inside(const Game& g, const Object& ob, bool count_all);       // ObjectData::num_inside
bool garrison_has_room(const Game& g, const Build& b, const Unit& u);
void add_garrison_order(Game& g, Unit& u, int32_t ox, int32_t whom, bool find, QueuePos q, bool expl);  // @5e4080
// Group::action_garrison @700490 (find: each member goes to the nearest building of the target's city with room).
void group_action_garrison(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q, int32_t find);
int32_t find_garrison_build(const Game& g, const Unit& u, int32_t city, int32_t whom);  // @605040
int32_t do_garrison(Game& g, Unit& u, Order& ord);                                            // @5e6b80
void unit_action_come_out(Game& g, Unit& u);                                                  // @5e20b0
// Object::eject_contents(kill, only_type, -, clear) @64cd20: kill = stuck occupants die; only_type < 0 = everyone
// (a building then ejects one per frame); clear = orders cleared (else kept: back to work).
void object_eject_contents(Game& g, Object& ob, int32_t kill, int32_t only_type, int32_t clear);
// Object::remove_from_inside @6480f0: unlinks a carried unit from its container's chain and puts it back on the map
// (queues.cpp; the gatherer counts of Leader +0xa28.. for gather buildings are not kept: TODO).
void remove_from_inside(Game& g, Unit& u);
// ObjectData::can_carry(AIR): airbases, missile silos and carriers.
bool carries_air(const Game& g, const Object& ob);
// Object::kill_contents @645550: every occupant comes out and dies with its uber chain (Unit::die_uber @606460).
void object_kill_contents(Game& g, Object& ob);
void unit_die_uber(Game& g, Unit& u, int32_t dt);
// Build::process_ejection @6201e0: one occupant a frame while EJECTING; a destroyed building keeps its slot meanwhile
// (Objects::process_all calls it for dead buildings too).
void build_process_ejection(Game& g, Build& b);
void group_action_eject_all(Game& g, Group& gr, int32_t back_to_work, int32_t who, int32_t eject_o, int32_t eject_who);

}  // namespace ron::sim
