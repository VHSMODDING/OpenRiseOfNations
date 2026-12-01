// Aircraft (sim/air.cpp): airbases and carriers, launching, patrols, airstrikes, fuel and landing.
//
// Simplified port of the originals in re/decomp/air (Unit::do_air_physics @5e86d0, check_fuel @5e9be0, land_plane
// @5e9950, do_air_patrol @5ea620, do_strafe @5eab00, ObjectData::can_carry @6483c0 / num_aircraft_here / _limit,
// Group::action_launch_patrol @703580, Group::action_flight @6fb260). Integer flight only: heading turned by the type's
// turn speed, constant cruise speed, a cruising altitude for the renderer; no banking / pitching physics, shots are
// direct damage (no projectile visuals). Helicopters (unit_flags 0x20) keep the ground movement code.
#pragma once

#include <cstdint>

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
int32_t do_air_order(Game& g, Unit& u, Order& o);  // per frame (orders.cpp do_job)
void air_idle(Game& g, Unit& u);                    // an airborne plane without an order heads home

// Group actions (commands LAUNCH_PATROL 11 and FLIGHT 28). Buildings / carriers in the group launch their aircraft.
void group_action_launch_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q);
// ox/whom: an enemy target (airstrike), one of our bases (rebase), or ox < 0 (recall).
void group_action_flight(Game& g, Group& gr, int32_t ox, int32_t whom);

}  // namespace ron::sim
