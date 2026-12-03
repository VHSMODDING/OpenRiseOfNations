// Aircraft (sim/air.cpp): airbases and carriers, launching, patrols, airstrikes, fuel and landing.
//
// Simplified port of the originals in re/decomp/air (Unit::do_air_physics @5e86d0, check_fuel @5e9be0, land_plane
// @5e9950, do_air_patrol @5ea620, do_strafe @5eab00, ObjectData::can_carry @6483c0 / num_aircraft_here / _limit,
// Group::action_launch_patrol @703580, Group::action_flight @6fb260). Integer flight only: heading turned by the type's
// turn speed, constant cruise speed, a cruising altitude for the renderer; no banking / pitching physics, shots are
// direct damage (no projectile visuals). Helicopters (unit_flags 0x20) keep the ground movement code.
#pragma once

#include <cstdint>
#include <vector>

#include "sim/game.hpp"

namespace ron::sim {

struct Group;

bool can_carry_plane(const Game& g, const Object& base, const Unit& plane);  // ObjectData::can_carry (aircraft)
int32_t num_aircraft_here(const Game& g, const Object& base);
int32_t num_aircraft_limit(const Game& g, const Object& base);

// Orders. kAirPatrol: (x, y) patrol point. kStrafe: target (ox, whom). Both carry the home base in (oxx, whose).
void add_air_patrol_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q);
void add_strafe_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q);
void add_return_order(Game& g, Unit& u, int32_t base_o = -1, int32_t base_who = -1);  // fly home (or to a new base)
// AIR_ATTACK_GROUND (Unit::add_air_attack_ground_order @5e41c0 / do_air_attack_ground @5ea420): (x, y) target point,
// home base (oxx, whose). Missiles die once they fire.
void add_air_attack_ground_order(Game& g, Unit& u, int32_t x, int32_t y, int32_t base_o, int32_t base_who, QueuePos q);
int32_t do_air_attack_ground(Game& g, Unit& u, Order& o);
int32_t do_air_order(Game& g, Unit& u, Order& o);  // per frame (orders.cpp do_job)
// Object::attempt_launch @643a10 (from do_damage when a base is hit): a base holding a fighter (type 0x11f) with a full
// tank sends the last such one on an air patrol over the attacker (x, y). One scramble per kFramesBetweenLaunches.
void attempt_launch(Game& g, Object& base, int32_t x, int32_t y);
void air_idle(Game& g, Unit& u);                    // an airborne plane without an order heads home

// Group actions (commands LAUNCH_PATROL 11 and FLIGHT 28). Buildings / carriers in the group launch their aircraft.
void group_action_launch_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q);
// Group::action_air_attack_ground @703d80 over `members` (planes, or what the bases of an ATTACK_GROUND group hold):
// a group with nukes launches nukes only; one missile per order, after the war / missile-shield / peace / range checks.
void group_action_air_attack_ground(Game& g, int32_t who, const std::vector<Unit*>& members, int32_t x, int32_t y,
                                    QueuePos q);
// The planes among `objs`, and those inside the bases among them (the group swap of Group::action_attack_ground).
std::vector<Unit*> planes_in_bases(Game& g, int32_t who, const std::vector<int32_t>& objs);
// ox/whom: an enemy target (airstrike), one of our bases (rebase), or ox < 0 (recall).
void group_action_flight(Game& g, Group& gr, int32_t ox, int32_t whom);

}  // namespace ron::sim
