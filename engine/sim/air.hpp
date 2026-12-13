// Aircraft (sim/air.cpp): airbases and carriers, launching, patrols, airstrikes, fuel and landing.
//
// Port of re/decomp/air, air2, airai and nuke: Unit::do_air_physics @5e86d0 with bank_aircraft @5e9520 /
// pitch_aircraft @5e8de0 / air_turn_speed @5ea390 (banked turns, pitch-driven climbs, speed lost in steep climbs, banked
// returns and final approach), check_fuel @5e9be0 (runway approach), land_plane @5e9950, do_air_patrol @5ea620
// (waypoints, relative to a carrier), do_strafe @5eab00, Object::do_launch @64f3b0 (launch queue, computer targeting),
// Build::do_missile_launch @622670, Object::attempt_launch @643a10, Group::action_scramble @7111c0, the Build::train
// rally points and carrier wing, UnitData::is_flying_low @60a140. Helicopters (unit_flags 0x20) keep the ground
// movement code.
#pragma once

#include <cstdint>
#include <vector>

#include "sim/game.hpp"

namespace ron::sim {

struct Group;

bool can_carry_plane(const Game& g, const Object& base, const Unit& plane);  // ObjectData::can_carry (aircraft)
int32_t num_aircraft_here(const Game& g, const Object& base);
int32_t num_aircraft_limit(const Game& g, const Object& base);
Object* unit_home_base(Game& g, const Unit& u);  // UnitData::home_base @609dc0 (container, else the air order's base)

// Orders. kAirPatrol: (x, y) patrol point. kStrafe: target (ox, whom). Both carry the home base in (oxx, whose).
// Orders given to a plane inside a base wait there until the base launches it (do_launch). QUEUE_LAST onto an air
// patrol adds a waypoint. A STRAFE with ox < 0 is a return to the home base (recall / rebase).
void add_air_patrol_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q, int32_t base_o = -1, int32_t base_who = -1,
                          bool expl = true);
void add_strafe_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q, int32_t base_o = -1, int32_t base_who = -1,
                      bool clear_on_land = true, bool expl = true);
void add_return_order(Game& g, Unit& u, int32_t base_o = -1, int32_t base_who = -1);  // fly home (or to a new base)
// AIR_ATTACK_GROUND (Unit::add_air_attack_ground_order @5e41c0 / do_air_attack_ground @5ea420): (x, y) target point,
// home base (oxx, whose). Missiles die once they fire.
void add_air_attack_ground_order(Game& g, Unit& u, int32_t x, int32_t y, int32_t base_o, int32_t base_who, QueuePos q);
int32_t do_air_attack_ground(Game& g, Unit& u, Order& o);
int32_t do_air_order(Game& g, Unit& u, Order& o);  // per frame (orders.cpp do_job)
// Object::attempt_launch @643a10 (from do_damage when a base is hit): a base holding a fighter (type 0x11f) with a full
// tank gives the last such one an air patrol over the attacker (x, y), once the launch counter is full.
void attempt_launch(Game& g, Object& base, int32_t x, int32_t y);
// Object::do_launch @64f3b0, every frame for a base holding aircraft (Build::process) or a carrier (Unit::work).
void do_launch(Game& g, Object& base);
void do_missile_launch(Game& g, Build& silo);       // Build::do_missile_launch @622670 (event 20: 0 missile, 1 nuke)
void air_unit_process(Game& g, Unit& u);            // Unit::process: fuel burn in the air, refuel / heal inside
void action_scramble(Game& g, Object& carrier);     // Group::action_scramble @7111c0 (a patrolling carrier)
void carrier_full_wing(Game& g, Unit& carrier);     // Build::train: a new carrier's fighter-bombers
// Group::action_spell @6fe1a0 with an aircraft unit type: every member that may cast 0x295 queues one current
// fighter-bomber (paid now) while it has fewer than 10 queued and room aboard.
void carrier_queue_aircraft(Game& g, Group& gr);
void carrier_process_queue(Game& g, Unit& u);        // Unit::process @610bc0: trains the queued planes
void unit_action_unqueue(Game& g, Unit& u, bool refund);  // Unit::action_unqueue @5e1f20
void air_rally(Game& g, Build& b, Unit& u);         // Build::train: a new aircraft and the base's rally points
bool is_flying_low(const Game& g, const Unit& u);   // UnitData::is_flying_low @60a140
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
// GroupData::is_in_air_range @70b6b0 (the console's airstrike check): a unit group needs one plane (domain AIR, not a
// helicopter) parked in a base whose fuel x speed reaches the target from there; a building group needs one carried
// plane in one of its air bases (can_carry AIR) that reaches it. Airborne planes do not count.
bool group_in_air_range(const Game& g, int32_t who, const std::vector<int32_t>& objs, bool buildings, const Object& target);

}  // namespace ron::sim
