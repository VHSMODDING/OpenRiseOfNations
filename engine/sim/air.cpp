// Aircraft: see air.hpp. Order field use (Order has no AirOrder part of its own):
//   oxx / whose   home base (AirOrder::oxx / whose)          timer    cruising altitude above ground (cruising_alt)
//   started       returning (AirOrder::returning)            loaded   frames until the next shot
//   x / y         patrol point                                ox / whom / uid   target
//   attempts      bombs dropped (bombers head home after one run)
#include "sim/air.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "sim/animals.hpp"
#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/fog.hpp"
#include "sim/garrison.hpp"
#include "sim/guard.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/rules.hpp"
#include "sim/search.hpp"
#include "sim/spells.hpp"
#include "sim/trig.hpp"
#include "sim/ai.hpp"

namespace ron::sim {

int32_t unit_set_new_location(Game& g, Unit& u, int32_t x, int32_t y, bool p3, bool p4);
int32_t find_tcoord_z(const Game& g, int32_t tx, int32_t ty, int32_t mode);
int32_t unit_come_out(Game& g, Unit& u, int32_t param);
void unit_go_inside(Game& g, Unit& u, int32_t o, int32_t who);

namespace {

constexpr int32_t kTile = 0xc0;  // range units are tcoords
constexpr int32_t kFramesBetweenLaunches = 15;  // FRAMES_BETWEEN_LAUNCHES (.data)
constexpr int32_t kStealthBomber = 306;         // STEALTHBOMBER
constexpr int32_t kAntiAir = 0x20b;             // the anti-aircraft building the computer's planes avoid
constexpr int32_t kWonderSkip = 0x213;          // a wonder the computer does not bomb

int32_t C(const Game& g, const char* name) {
	const int off = constant_offset(name);
	return off < 0 ? 0 : g.rules->constants.at(uint32_t(off));
}

bool is_missile(const Unit& u) { return (u.ptype->obj_masks & 0x8000000) != 0; }
bool is_carrier_plane(const Game& g, const Unit& u) { return unit_is(g, u, ptype::kFighterBomber) && false; }
bool is_bomber(const Game& g, const Unit& u) { return unit_is(g, u, ptype::kBomber); }

bool base_is(const Object& b, int32_t t) { return type_is(*b.ptype, t, false); }

Object* object_at(Game& g, int32_t o, int32_t who) {
	if (o < 0 || who < 0 || who >= kNumLeaders) return nullptr;
	Object* ob = g.object(who, o);
	return ob && ob->alive() ? ob : nullptr;
}

// The nearest base of the plane's owner that takes it (check_fuel's search: buildings, then carriers).
Object* nearest_base(Game& g, const Unit& u) {
	Object* best = nullptr;
	int32_t bd = 0;
	const ObjectList& L = g.objects[size_t(u.who)];
	auto consider = [&](Object* b) {
		if (!b || !b->alive() || !can_carry_plane(g, *b, u)) return;
		const int32_t d = vector_dist(b->x - u.x, b->y - u.y);
		if (!best || d < bd) best = b, bd = d;
	};
	for (const auto& b : L.builds) consider(b.get());
	for (const auto& c : L.units)
		if (c && c->alive() && c->on_map() && base_is(*c, ptype::kCarrier)) consider(c.get());
	return best;
}

// The container at the head of the inside chain the unit is in (inside_up links to the previous object of the chain).
const Object* container_of(const Game& g, const Unit& u) {
	const Object* cur = &u;
	for (int guard = 0; guard < 2000; guard++) {
		if (!cur->is_unit) return cur;
		const Unit& cu = static_cast<const Unit&>(*cur);
		if (cu.on_map()) return &cu == &u ? nullptr : cur;
		const Object* up = g.object(cu.inside_up_who, cu.inside_up);
		if (!up) return nullptr;
		cur = up;
	}
	return nullptr;
}

// The planes inside a base (its inside chain).
std::vector<Unit*> planes_inside(Game& g, const Object& base) {
	std::vector<Unit*> out;
	int32_t o = base.inside_down, w = base.inside_down_who;
	for (int guard = 0; o >= 0 && guard < 2000; guard++) {
		Object* c = g.object(w, o);
		if (!c) break;
		if (c->is_unit && unit_is_plane(static_cast<Unit&>(*c))) out.push_back(static_cast<Unit*>(c));
		o = c->inside_down, w = c->inside_down_who;
	}
	return out;
}

int32_t ground_z(const Game& g, int32_t x, int32_t y) {
	const int32_t tx = tcoord_of(x), ty = tcoord_of(y);
	return g.world.in_t(tx, ty) ? find_tcoord_z(g, tx, ty, 1) : 0;
}

uint32_t ang_diff(uint32_t a, uint32_t b) {
	const uint32_t d = a - b;
	return d > 0x80000000u ? ~d : d;
}

int32_t map_w(const Game& g) { return g.world.xs * kWCoordUnits; }
int32_t map_h(const Game& g) { return g.world.ys * kWCoordUnits; }

// WorldData::restrict: clamp a Coord pair onto the map; true when it moved.
bool restrict_xy(const Game& g, int32_t* x, int32_t* y) {
	const int32_t nx = std::clamp(*x, 0, map_w(g) - 1), ny = std::clamp(*y, 0, map_h(g) - 1);
	const bool moved = nx != *x || ny != *y;
	*x = nx, *y = ny;
	return moved;
}

// LeaderData::get_heal_level @6e12e0: the HEAL_FASTER_1..3 techs owned (0..3).
int32_t heal_level(const Game& g, int32_t who) {
	int32_t n = 0;
	for (int32_t t = 751; t <= 753; t++) n += has_preq(g, who, t) ? 1 : 0;
	return n;
}

bool is_heli(const Unit& u) { return (u.ptype->unit_flags & 0x20) != 0; }
bool is_air_unit(const Object& o) { return o.is_unit && o.ptype->domain == kDomainAir; }
bool is_air_order(OrderType t) { return t == kAirPatrol || t == kStrafe || t == kAirAttackGround; }

// The turn speed (UnitTypeData +0x2c4 >> 8, times UNIT_TURN_SPEED), at least 0x5b05b0 for planes.
uint32_t base_turn_speed(const Game& g, const Unit& u) {
	uint32_t ts = (uint32_t(u.ptype->turn_speed) >> 8) * uint32_t(std::max(1, C(g, "unit_turn_speed")));
	if (!is_heli(u) && ts < 0x5b05b0u) ts = 0x5b05b0u;
	return ts;
}

// Unit::air_turn_speed @5ea390: the heading change for the current bank (55 degrees: the full turn speed).
uint32_t air_turn_speed(const Game& g, const Unit& u, float roll) {
	const uint32_t ts = base_turn_speed(g, u);
	const float r = std::fabs(is_heli(u) ? roll * 5.0f : roll);
	uint32_t v = uint32_t(ts / 55u) * uint32_t(r);
	if (!is_heli(u) && v < 0x5b05b0u) v = 0x5b05b0u;
	return v;
}

int32_t cur_z(const Unit& u) { return u.guys.empty() ? u.z : u.guys[0].z; }
float cur_roll(const Unit& u) { return u.guys.empty() ? 0.0f : u.guys[0].roll; }
float cur_pitch(const Unit& u) { return u.guys.empty() ? 0.0f : u.guys[0].pitch; }

// Unit::bank_aircraft @5e9520: bank toward the wanted heading (share of the turn speed x 55 x 0.33, halved under
// 5 degrees, 55 at most, eased 10 degrees a frame, level within 200 of the ground unless returning, doubled when
// returning), then turn by air_turn_speed of the bank. dir forces the bank side (a dogfight circle). A returning
// plane snaps onto the heading within 3 degrees, never turns past it, and slows to 3/4 while banked.
void bank_aircraft(Game& g, Unit& u, const Order& o, uint32_t want, int32_t* speed, int32_t dir) {
	float roll = cur_roll(u);
	const uint32_t d = want - u.angle;
	const uint32_t ad = d > 0x80000000u ? ~d : d;
	if (dir == 0) dir = d > 0x80000000u ? -1 : 1;
	const uint32_t ts = base_turn_speed(g, u);
	float tb = float(ad) / float(ts) * 55.0f * 0.33f;
	if (tb < 5.0f) tb *= 0.5f;
	if (o.started && !is_heli(u)) {
		tb = std::min(tb * 2.0f, 55.0f);
	} else {
		const int32_t above = cur_z(u) - ground_z(g, u.x, u.y);
		if (u.who < 8 && std::abs(above) <= 199) tb = 0.0f;
		tb = std::min(tb, 55.0f);
	}
	const float delta = float(dir) * tb - roll;
	int32_t sgn = 0;
	if (std::fabs(delta) < 2.0f && std::fabs(roll) < 2.0f) {
		roll = 0.0f;
		if (ad < 0x38e38e3u) u.angle = want;  // within 5 degrees: on the heading
	} else {
		if (std::fabs(delta) >= 2.0f) {
			if (delta > 0.0f) {
				if (roll < 55.0f) roll += std::min(10.0f, delta);
			} else if (roll > -55.0f) {
				roll -= std::min(10.0f, -delta);
			}
		}
		sgn = roll > 0.0f ? 1 : roll < 0.0f ? -1 : 0;
		if (sgn == 0 && ad < 0x38e38e3u) u.angle = want;
	}
	const uint32_t step = sgn ? air_turn_speed(g, u, roll) : 0u;
	if (o.started) {
		if (ang_diff(u.angle, want) < 0x2222220u) {
			u.angle = want;
		} else if (sgn) {
			const uint32_t na = u.angle + uint32_t(sgn) * step;
			if (ang_diff(na, want) < ang_diff(u.angle, want)) u.angle = na;
		}
		if (roll != 0.0f) *speed = *speed * 3 / 4;
	} else if (sgn) {
		u.angle += uint32_t(sgn) * step;
	}
	for (Guy& gy : u.guys) gy.roll = roll;
}

// Unit::pitch_aircraft @5e8de0: climb or dive toward the wanted height (the cruising altitude over the ground 0x240
// ahead; a dogfighter stacks above or below its air target, dives to half altitude on a ground one; a returning
// plane glides down toward land_z) with a pitch eased 2 degrees a frame up to 40; the height changes by pitch x 25 /
// 20 a frame. Steep climbs slow the plane; the last 0x600 of an approach halves the speed.
void pitch_aircraft(Game& g, Unit& u, Order& o, int32_t dist, int32_t land_z, int32_t* speed) {
	const bool heli = is_heli(u);
	int32_t ax = 0, ay = 0;
	project(u.x, u.y, u.angle, 0x240, &ax, &ay);
	restrict_xy(g, &ax, &ay);
	const int32_t gz_ahead = ground_z(g, ax, ay);
	int32_t want = o.timer + gz_ahead;
	bool slow = false;
	if (!o.started) {
		if ((u.ptype->unit_flags & 0x400000) && o.type == kStrafe) {
			Object* t = object_at(g, o.ox, o.whom);
			if (t && !is_ally(g, u.who, t->who) && ang_diff(u.angle, find_angle(t->x - u.x, t->y - u.y)) <= 0x40000000u) {
				if (is_air_unit(*t)) {
					const Unit& tu = static_cast<const Unit&>(*t);
					const int32_t sep = std::clamp((0x600 - vector_dist(t->x - u.x, t->y - u.y)) * 5, 0, 300);
					want = cur_z(tu);
					if (t->o == u.o) want += t->who < u.who ? sep : -sep;
					else want += t->o < u.o ? sep : -sep;
				} else {
					want = o.timer / 2 + gz_ahead;
				}
			}
		}
	} else {
		const Object* base = object_at(g, o.oxx, o.whose);
		if (base && base->is_unit)
			slow = *speed < 3 * std::max(1, get_speed(g, static_cast<const Unit&>(*base), base->x, base->y, true));
		want = std::max(gz_ahead + 100, land_z + dist / std::max(1, *speed) * 25);
		if (dist < 0x600 && !heli && !slow) *speed /= 2;
	}
	want = std::min(want, o.timer + gz_ahead);
	const int32_t gz = ground_z(g, u.x, u.y);
	want = std::max(want, gz + (o.started ? 50 : 200));
	float bias = 0.0f;
	if (!heli && o.started && want < gz + 500) bias = -20.0f;
	float p = cur_pitch(u);
	int32_t z = cur_z(u);
	int32_t tp;
	if (!heli) {
		const int32_t frames = std::max(1, dist / std::max(1, *speed));
		tp = (want - z) / 25 * 20 / frames;
	} else {
		tp = want - z > 200 ? 10 : want - z < -200 ? -10 : 0;
	}
	const float e = float(tp) - (bias + p);
	if (e > 1.0f) {
		if (p < 40.0f) p += 2.0f;
	} else if (e < -1.0f && p > -40.0f) {
		p -= 2.0f;
	}
	if (std::fabs(bias + p) < 1.0f) p = -bias;
	const float tot = bias + p;
	if (tot != 0.0f) {
		if (!heli) {
			z += int32_t(tot * 25.0f / 20.0f);
		} else {
			const int32_t step = (tot > 0 ? 1 : -1) * 25;
			if (std::abs(z - want) < std::abs(step)) z = want;
			else z += step;
		}
	}
	if (z < gz) z = gz;
	if (std::fabs(p) > 20.0f && !slow) *speed = int32_t((40.0f - std::fabs(p)) * float(*speed / 2) / 20.0f + float(*speed / 2));
	u.z = z;
	for (Guy& gy : u.guys) gy.last_z = gy.z, gy.z = z, gy.pitch = p;
}

Object* home_base(Game& g, const Unit& u, const Order& o) {
	Object* base = object_at(g, o.oxx, o.whose);
	if (base && can_carry_plane(g, *base, u)) return base;
	return nullptr;
}

// Unit::check_fuel @5e9be0: an empty tank (not a missile) turns the order into a return. Returning, the plane heads
// for its home base, else the nearest one that takes it; with none it is lost (3689 "Your planes are crashing...").
// The approach lines the plane up with the runway (buildings: from the south when in the north half of the map,
// carriers: their heading); land_z is the glide height. False when the plane died.
bool check_fuel(Game& g, Unit& u, Order& o, int32_t* tx, int32_t* ty, int32_t* land_z) {
	if (!o.started && u.ptype->mana > 0 && !is_missile(u) && unit_mana(g, u) - u.mana_burn <= 0) o.started = 1;
	if (!o.started) return true;
	Object* base = home_base(g, u, o);
	if (!base) base = nearest_base(g, u);
	if (!base) {
		GameEvent e;
		e.frame = g.frame, e.kind = 15, e.who = u.who, e.x = u.x, e.y = u.y;
		g.events.push_back(e);
		object_die(g, u, 2, -1, 0.0f);
		return false;
	}
	o.oxx = base->o, o.whose = base->who;
	int32_t bx = base->x, by = base->y;
	uint32_t runway = by <= g.world.ys * 0x240 ? 0u : 0x80000000u;
	if (!base->is_unit) bx -= 0xc0;
	else runway = static_cast<const Unit&>(*base).angle;
	const int32_t dist = vector_dist(bx - u.x, by - u.y);
	*tx = bx, *ty = by;
	if (!is_heli(u)) {
		const uint32_t diff = ang_diff(runway, find_angle(bx - u.x, by - u.y));
		int32_t px = bx, py = by, reach;
		if (diff < 0x15555556u) {
			reach = dist / 2;
		} else {
			// Come round beside the runway first.
			const uint32_t side = (find_angle(u.x - bx, u.y - by) - runway) < 0x80000000u ? 0x40000000u : 0xc0000000u;
			px = bx + sin_a(runway + side, 0x300), py = by - cos_a(runway + side, 0x300);
			reach = dist + 0x300;
		}
		if (reach < 0xc1 || diff > 0x55555554u) {
			*tx = px, *ty = py;
		} else {
			project(px, py, runway + 0x80000000u, std::min(reach, 0x1800), tx, ty);
		}
		restrict_xy(g, tx, ty);
	}
	*land_z = base->z + dist / 2;
	return true;
}

void land_plane(Game& g, Unit& u, Order& o);

// Unit::do_air_physics @5e86d0: one frame of flight toward (tx, ty) (ignored when returning: check_fuel picks the
// approach). Rerolls the cruising altitude every 8 frames ((13..19) x 100, 1600 for bombers), lands a returning plane
// within 1.5 frames of the approach point, flies through a target too close to turn onto (the strafing pass), turns
// away from the map edge, banks, pitches, moves. dir: the forced bank of a dogfight. 0 when the plane landed or died.
int32_t air_physics(Game& g, Unit& u, Order& o, int32_t tx, int32_t ty, int32_t dir = 0) {
	const Type& T = *u.ptype;
	if (((g.frame + u.o) & 7) == 0) {
		if (!is_bomber(g, u) && !is_heli(u)) o.timer = (g.rnd_draw(7) + 13) * 100;
		else o.timer = 1600;
	}
	int32_t land_z = 0;
	if (!check_fuel(g, u, o, &tx, &ty, &land_z)) return 0;
	if (tx < 0 || ty < 0) tx = u.x, ty = u.y;
	const bool clipped = restrict_xy(g, &tx, &ty);
	int32_t speed = std::max(8, get_speed(g, u, u.x, u.y, true));
	const int32_t dx = tx - u.x, dy = ty - u.y;
	const int32_t dist = vector_dist(dx, dy);
	if (o.started && std::abs(dx) + std::abs(dy) < speed * 3 / 2 && !clipped) {
		land_plane(g, u, o);
		return 0;
	}
	uint32_t want = find_angle(dx, dy);
	if (!is_heli(u) && ang_diff(want, u.angle) > 0x20000000u) {
		const int32_t lim = o.started ? 0 : std::max(0, T.min_range) * kTile;
		if (dist < lim + 0x300) want = u.angle;
	}
	if (o.retry) want = u.angle + uint32_t(o.retry) * 0x40000000u;
	bank_aircraft(g, u, o, want, &speed, dir);
	pitch_aircraft(g, u, o, dist, land_z, &speed);
	int32_t nx = u.x, ny = u.y;
	project(u.x, u.y, u.angle, speed, &nx, &ny);
	if (restrict_xy(g, &nx, &ny)) {
		if (o.retry == 0) o.retry = (g.rnd_draw(2) != 0) ? 1 : -1;
	} else {
		o.retry = 0;
	}
	unit_set_new_location(g, u, nx, ny, true, true);
	for (Guy& gy : u.guys) gy.angle = u.angle;
	if (!u.guys.empty() && unit_anim_cat(u.guys[0].cur_anim) == kCharAttack2 && u.guys[0].cur_time < u.guys[0].end_time)
		return 1;
	unit_set_anim(g, u, kCharWalk);
	return 1;
}

// Unit::land_plane @5e9950: the return is over. A recall / rebase (STRAFE without a target) ends (its flag: all
// orders); the others stay for the next launch, no longer explicit. The plane goes inside its base.
void land_plane(Game& g, Unit& u, Order& o) {
	Object* base = object_at(g, o.oxx, o.whose);
	o.started = 0;
	bool dropped = false;
	if (o.type == kStrafe && (o.ox < 0 || o.whom < 0)) {
		if (o.mandatory == 0) kill_current_order(g, u, false);
		else clear_orders(g, u);
		dropped = true;
	}
	if (!dropped && !u.orders.empty()) u.orders.front().flags &= uint8_t(~orderflag::kExplicit);
	update_action(g, u);
	for (Guy& gy : u.guys) gy.roll = 0.0f, gy.pitch = 0.0f;
	if (base) unit_go_inside(g, u, base->o, base->who);
	else object_die(g, u, 2, -1, 0.0f);
}

Order make_air_order(OrderType t, const Object* base, bool expl) {
	Order o;
	o.type = t;
	o.oxx = base ? base->o : -1;
	o.whose = base ? base->who : -1;
	o.timer = 0x640;  // cruising_alt
	o.loaded = 0;
	if (expl) o.flags |= orderflag::kExplicit;
	return o;
}

// The base a new air order names as home: the one the plane sits in, its current air order's, else the nearest.
Object* order_base(Game& g, Unit& u) {
	if (!u.on_map()) {
		const Object* cont = container_of(g, u);
		if (cont) return object_at(g, cont->o, cont->who);
	}
	if (!u.orders.empty() && is_air_order(u.orders.front().type)) {
		Object* b = object_at(g, u.orders.front().oxx, u.orders.front().whose);
		if (b) return b;
	}
	return nearest_base(g, u);
}

// The target, if it is still a valid one for this plane.
Object* target_of(Game& g, Unit& u, const Order& o) {
	Object* t = object_at(g, o.ox, o.whom);
	if (!t || (o.uid != 0xffff && t->uid != o.uid)) return nullptr;
	if (t->is_unit && !static_cast<Unit*>(t)->on_map()) return nullptr;
	if (!valid_target(g, u, o.ox, o.whom)) return nullptr;
	return t;
}

// Unit::find_new_air_target / find_new_bomber_target: something to shoot near (x, y) within the respond range: enemy
// units (aircraft first for fighters), then buildings for bombers.
bool find_target(Game& g, Unit& u, int32_t x, int32_t y, int32_t r, int32_t* ox, int32_t* whom) {
	int32_t best = -1, bw = -1, bd = 0, bscore = 0;
	for (int32_t w = 0; w < 8; w++) {
		if (!is_enemy(g, u.who, w)) continue;
		const ObjectList& L = g.objects[size_t(w)];
		for (const auto& c : L.units) {
			if (!c || !c->alive() || !c->on_map()) continue;
			const int32_t d = vector_dist(c->x - x, c->y - y);
			if (d > r || !valid_target(g, u, c->o, w)) continue;
			const int32_t score = c->ptype->domain == kDomainAir ? 2 : 1;
			if (best < 0 || score > bscore || (score == bscore && d < bd)) best = c->o, bw = w, bd = d, bscore = score;
		}
		if (bscore == 0 && is_bomber(g, u)) {
			for (const auto& b : L.builds) {
				if (!b || !b->alive()) continue;
				const int32_t d = vector_dist(b->x - x, b->y - y);
				if (d > r || !valid_target(g, u, b->o, w)) continue;
				if (best < 0 || d < bd) best = b->o, bw = w, bd = d;
			}
		}
	}
	if (best < 0) return false;
	*ox = best, *whom = bw;
	return true;
}

// An enemy building standing at (x, y) (ObjectsData::find_building_at, SEARCH_ENEMY).
Object* enemy_building_at(Game& g, int32_t who, int32_t x, int32_t y) {
	for (int32_t w = 0; w < 8; w++) {
		if (!is_enemy(g, who, w)) continue;
		for (const auto& b : g.objects[size_t(w)].builds) {
			if (!b || !b->alive()) continue;
			if (vector_dist(b->x - x, b->y - y) <= std::max(0x180, b->ptype->big_radius)) return b.get();
		}
	}
	return nullptr;
}

// One shot (do_strafe / do_air_attack_ground @5ea420): planes with a fire projectile and no bomb bay fire ammo at the
// target (ox < 0: the order's ground point), the others play CHAR_ATTACK2 whose release events drop the bombs. The
// recharge restarts; a bomber pays bombing_mana_cost fuel; a missile is spent (it dies once its warhead is away).
void shoot(Game& g, Unit& u, Order& o, int32_t ox, int32_t whom) {
	const bool proj = !g.fire_proj.empty() && g.fire_proj[size_t(u.type)] >= 0;
	set_attack(g, u, ox, whom);
	if (!(u.ptype->unit_flags & 0x400000) && !is_bomber(g, u) && proj) fire_ammo(g, u, ox, whom);
	else unit_set_anim(g, u, kCharAttack2, 0, 1);
	if (is_missile(u)) {
		if (!proj) fire_ammo(g, u, ox, whom);  // the warhead must leave before the missile is removed
		object_die(g, u, 0, -1, 0.0f);
		return;
	}
	int32_t sup = -1;
	o.loaded = std::max(1, unit_recharge(g, u, &sup) + 1);
	if (is_bomber(g, u)) u.mana_burn = int16_t(std::min<int32_t>(0x7fff, u.mana_burn + C(g, "bombing_mana_cost")));
}

// Unit::do_strafe @5eab00: attack run on the target (leading an aircraft more than 0xc00 away). Gone: back to the
// order underneath (the patrol), else home; a missile without a target is lost. STRAFE without a target is a return
// (recall, rebase).
int32_t do_strafe(Game& g, Unit& u, Order& o) {
	Object* t = nullptr;
	int32_t tx = -1, ty = -1;
	if (!o.started) {
		t = target_of(g, u, o);
		if (!t) {
			if (is_missile(u)) {
				object_die(g, u, 0, -1, 0.0f);
				return 0;
			}
			if (u.orders.size() > 1) {
				kill_current_order(g, u, false);
				unit_set_anim(g, u, kCharWalk, 1, 1);
				return 1;
			}
			o.started = 1;
			o.ox = o.whom = -1;
		} else {
			o.x = t->x, o.y = t->y;
			tx = t->x, ty = t->y;
			if (is_air_unit(*t) && !is_heli(static_cast<Unit&>(*t))) {
				const int32_t d = vector_dist(t->x - u.x, t->y - u.y);
				if (d > 0xc00) {
					project(t->x, t->y, static_cast<Unit&>(*t).angle, d / 4, &tx, &ty);
					restrict_xy(g, &tx, &ty);
				}
			}
		}
	}
	// A fighter on an air target inside its minimum range and in front circles with it (do_air_physics' dogfight).
	int32_t dir = 0;
	if (t && is_air_unit(*t)) {
		const int32_t d = vector_dist(t->x - u.x, t->y - u.y);
		if (d < std::max(0, u.ptype->min_range) * kTile && ang_diff(find_angle(t->x - u.x, t->y - u.y), u.angle) < 0x40000000u)
			dir = 1;
	}
	if (!air_physics(g, u, o, tx, ty, dir) || !u.alive()) return 0;
	if (o.started || !t) return 1;
	if (o.loaded > 0) o.loaded--;
	const int32_t d = vector_dist(t->x - u.x, t->y - u.y);
	const int32_t range = std::max(1, u.ptype->max_range) * kTile + t->ptype->big_radius;
	if (o.loaded == 0 && d <= range && ang_diff(find_angle(t->x - u.x, t->y - u.y), u.angle) < 0x20000000u)
		shoot(g, u, o, t->o, t->who);
	return u.alive() ? 1 : 0;
}

// The patrol point i in Coords (stored relative to a carrier home base).
void patrol_point(Game& g, const Order& o, size_t i, int32_t* x, int32_t* y) {
	*x = o.wp_x[i], *y = o.wp_y[i];
	const Object* home = object_at(g, o.oxx, o.whose);
	if (home && home->is_unit) {
		*x += home->x, *y += home->y;
		restrict_xy(g, x, y);
	}
}

// Unit::do_air_patrol @5ea620: fly the waypoints in turn and circle the last one (an order queued behind ends the
// patrol there). Every 16 frames: a target near the last waypoint (aircraft anywhere on the way, the rest once there)
// gets a STRAFE in front of the patrol; every 32: an enemy building seen at the current waypoint is strafed.
int32_t do_air_patrol(Game& g, Unit& u, Order& o) {
	if (o.wp_x.empty()) o.wp_x.assign(1, o.x), o.wp_y.assign(1, o.y);
	if (is_animal(u)) animal_think_bird(g, u, o, 0);  // vtable +0x180 (a no-op for other units)
	const int32_t n = int32_t(o.wp_x.size());
	if (o.wp_index >= n) o.wp_index = 0;
	int32_t tx = -1, ty = -1;
	if (!o.started) patrol_point(g, o, size_t(o.wp_index), &tx, &ty);
	if (!air_physics(g, u, o, tx, ty) || !u.alive()) return 0;
	if (o.started) return 1;
	if (vector_dist(tx - u.x, ty - u.y) < 0x240) {
		if (o.wp_index < n - 1) {
			o.wp_index++;
		} else if (u.orders.size() > 1) {
			kill_current_order(g, u, false);
			return 1;
		}
	}
	const int32_t home_o = o.oxx, home_who = o.whose;
	if (((u.o + g.frame) & 15) == 0) {
		int32_t lx = 0, ly = 0;
		patrol_point(g, o, size_t(n - 1), &lx, &ly);
		const int32_t r = std::max(C(g, "aircraft_respond_range"), 4) * kTile;
		int32_t ox = -1, whom = -1;
		if (find_target(g, u, lx, ly, r, &ox, &whom)) {
			const Object* t = object_at(g, ox, whom);
			if (t && (o.wp_index == n - 1 || is_air_unit(*t))) {
				add_strafe_order(g, u, ox, whom, kQueueFirst, home_o, home_who, false, false);
				return 1;
			}
		}
	}
	if (((u.o + g.frame) & 31) == 0) {
		int32_t cx = 0, cy = 0;
		patrol_point(g, o, size_t(o.wp_index), &cx, &cy);
		Object* b = enemy_building_at(g, u.who, cx, cy);
		if (b && !was_seen_wcoord(g, wcoord_of(b->x), wcoord_of(b->y), u.who)) b = nullptr;  // ObjectData +0x62
		if (b && valid_target(g, u, b->o, b->who)) add_strafe_order(g, u, b->o, b->who, kQueueFirst, home_o, home_who, true, false);
	}
	return 1;
}

}  // namespace

int32_t num_aircraft_limit(const Game& g, const Object& b) {
	if (base_is(b, ptype::kCarrier)) return C(g, "max_aircraft_per_carrier");
	if (base_is(b, ptype::kAirbase)) return C(g, "max_aircraft_per_airbase");
	return base_is(b, ptype::kMissileSilo) ? 1 : 0;
}

int32_t num_aircraft_here(const Game& g, const Object& b) {
	// Planes inside, plus airborne planes whose order names this base as home.
	int32_t n = 0;
	const ObjectList& L = g.objects[size_t(b.who)];
	for (const auto& c : L.units) {
		if (!c || !c->alive() || !unit_is_plane(*c)) continue;
		if (!c->on_map()) {
			if (container_of(g, *c) == &b) n++;
		} else if (!c->orders.empty()) {
			const Order& o = c->orders.front();
			if (is_air_order(o.type) && o.oxx == b.o && o.whose == b.who) n++;
		}
	}
	return n;
}

bool can_carry_plane(const Game& g, const Object& b, const Unit& u) {
	if (!b.alive() || b.who != u.who || (&b == &u)) return false;
	if (!b.is_unit && !(static_cast<const Build&>(b).flags & objflag::kActive)) return false;
	if (is_missile(u)) {
		if (base_is(b, ptype::kAirbase) || base_is(b, ptype::kCarrier)) return false;
		if (!base_is(b, ptype::kMissileSilo)) return false;
	} else {
		if (base_is(b, ptype::kMissileSilo)) return false;
		if (!base_is(b, ptype::kAirbase) && !base_is(b, ptype::kCarrier)) return false;
		// Carriers take the carrier wing (fighters and fighter-bombers), bombers need an airbase.
		if (base_is(b, ptype::kCarrier) && unit_is(g, u, ptype::kBomber)) return false;
	}
	(void)is_carrier_plane;
	if (!u.on_map() && container_of(g, u) == &b) return true;  // already home
	return num_aircraft_here(g, b) < num_aircraft_limit(g, b);
}

// Unit::add_air_patrol_order @5e4350. Always a new order list; the patrol point is kept relative to a carrier home
// base. A plane inside a base keeps the order there until the base launches it (do_launch).
void add_air_patrol_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q, int32_t base_o, int32_t base_who, bool expl) {
	restrict_xy(g, &x, &y);
	// QUEUE_LAST onto a patrol: one more waypoint (find_patrol_order / Build::train).
	if (q == kQueueLast && !u.orders.empty() && u.orders.front().type == kAirPatrol) {
		Order& f = u.orders.front();
		if (f.wp_x.empty()) f.wp_x.assign(1, f.x), f.wp_y.assign(1, f.y);
		const Object* home = object_at(g, f.oxx, f.whose);
		const bool rel = home && home->is_unit;
		f.wp_x.push_back(rel ? x - home->x : x);
		f.wp_y.push_back(rel ? y - home->y : y);
		return;
	}
	Object* base = base_o >= 0 ? object_at(g, base_o, base_who) : nullptr;
	if (!base) base = order_base(g, u);
	close_orders(g, u, false);
	Order o = make_air_order(kAirPatrol, base, expl);
	if (base && base->is_unit) x -= base->x, y -= base->y;
	o.x = x, o.y = y;
	o.wp_x.assign(1, x), o.wp_y.assign(1, y);
	o.wp_index = 0;
	add_order(g, u, o, kQueueLast);
	if (u.on_map()) update_action(g, u);
}

// UnitData::home_base @609dc0: the base the plane is in, else its air order's base if that still takes it.
Object* unit_home_base(Game& g, const Unit& u) {
	if (!u.on_map()) {
		const Object* c = container_of(g, u);
		return c ? object_at(g, c->o, c->who) : nullptr;
	}
	if (u.orders.empty() || !is_air_order(u.orders.front().type)) return nullptr;
	Object* b = object_at(g, u.orders.front().oxx, u.orders.front().whose);
	return b && b->alive() && can_carry_plane(g, *b, u) ? b : nullptr;
}

// Unit::add_strafe_order @5e48c0: STRAFE on (ox, whom); ox < 0: a return (recall / rebase) to the home base, which
// ends the order list on landing when clear_on_land. Missiles go for the ground under the target instead.
void add_strafe_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q, int32_t base_o, int32_t base_who,
                      bool clear_on_land, bool expl) {
	const Object* t = ox >= 0 ? object_at(g, ox, whom) : nullptr;
	if (ox >= 0 && !t) return;
	Object* base = base_o >= 0 ? object_at(g, base_o, base_who) : nullptr;
	if (!base) base = order_base(g, u);
	if (is_missile(u)) {
		if (t && valid_target(g, u, ox, whom))
			add_air_attack_ground_order(g, u, t->x, t->y, base ? base->o : -1, base ? base->who : -1, q);
		return;
	}
	if (q == kQueueNew) close_orders(g, u, false);
	Order o = make_air_order(kStrafe, base, expl);
	o.ox = t ? ox : -1, o.whom = t ? whom : -1;
	o.uid = t ? t->uid : 0xffff;
	o.started = t ? 0 : 1;
	o.x = t ? t->x : -1, o.y = t ? t->y : -1;
	o.mandatory = clear_on_land ? 1 : 0;
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	if (u.on_map()) update_action(g, u);
}

void add_return_order(Game& g, Unit& u, int32_t base_o, int32_t base_who) {
	Object* base = object_at(g, base_o, base_who);
	if (!u.on_map()) {
		// Rebasing from inside: a return order the base launches.
		if (!base) return;
		add_strafe_order(g, u, -1, -1, kQueueNew, base->o, base->who, true, true);
		return;
	}
	add_strafe_order(g, u, -1, -1, kQueueNew, base ? base->o : -1, base ? base->who : -1, true, true);
}

int32_t do_air_order(Game& g, Unit& u, Order& o) {
	if (!u.on_map()) return 0;
	if (o.type == kStrafe) return do_strafe(g, u, o);
	return do_air_patrol(g, u, o);
}

// Unit::add_air_attack_ground_order @5e41c0: AIR_ATTACK_GROUND at (x, y), home base (base_o, base_who).
void add_air_attack_ground_order(Game& g, Unit& u, int32_t x, int32_t y, int32_t base_o, int32_t base_who, QueuePos q) {
	if (q == kQueueNew) close_orders(g, u, false);
	Object* base = object_at(g, base_o, base_who);
	if (!base) base = order_base(g, u);
	Order o = make_air_order(kAirAttackGround, base, true);
	o.x = x, o.y = y;
	o.ox = o.whom = -1;
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	if (u.on_map()) update_action(g, u);
}

// Unit::do_air_attack_ground @5ea420: fly at the point; in range and facing it (within 15 degrees, 45 for bombers
// lining up their run), shoot the ground. Missiles are spent by the shot; planes keep bombing until the fuel runs out.
int32_t do_air_attack_ground(Game& g, Unit& u, Order& o) {
	if (!u.on_map()) return 0;
	int32_t tx = o.started ? -1 : o.x, ty = o.started ? -1 : o.y;
	if (!air_physics(g, u, o, tx, ty) || !u.alive()) return 0;
	if (o.started) return 1;
	const int32_t d = vector_dist(o.x - u.x, o.y - u.y);
	const uint32_t diff = ang_diff(find_angle(o.x - u.x, o.y - u.y), u.angle);
	if (o.loaded > 0) {
		o.loaded--;
		return 1;
	}
	if (is_missile(u)) {
		// Missiles have no MAX_RANGE: the warhead goes off over the point (within two frames of flight).
		if (d > 2 * std::max(8, get_speed(g, u, u.x, u.y, true)) + 0x60) return 1;
	} else if (!is_in_range_point(g, u, o.x, o.y, u.x, u.y)) {
		return 1;
	}
	if (!is_missile(u) && diff > 0xaaaaaa9u && (!is_bomber(g, u) || diff > 0x2aaaaaaau)) return 1;
	shoot(g, u, o, -1, -1);
	return u.alive() ? 1 : 0;
}

// The checks of Group::action_air_attack_ground for a missile aimed at (x, y) from (sx, sy): war allowed, the
// territory's owner (the nearest land tile's for open water) has no missile shield and is not at peace with us, and
// the target within fuel * speed. Feedback for `who` on refusal.
static bool missile_may_fly(Game& g, Unit& m, int32_t who, int32_t sx, int32_t sy, int32_t x, int32_t y) {
	if (!war_allowed(g)) {
		order_feedback(g, who, kMsgSayNoWar, x, y);
		return false;
	}
	const int32_t wx = wcoord_of(x), wy = wcoord_of(y);
	int32_t owner = -1;
	if (!g.world.is_ocean(wx, wy)) {
		owner = g.world.w(wx, wy).who;
	} else {
		for (int32_t k = 1; k <= 120; k++) {
			const int32_t nx = wx + move_x[k], ny = wy + move_y[k];
			if (!g.world.in_w(nx, ny) || g.world.is_ocean(nx, ny)) continue;
			owner = g.world.w(nx, ny).who;
			if (owner >= 0) break;
		}
	}
	if (owner >= 0 && owner != who) {
		if (has_preq(g, owner, 693)) {  // MISSILE_DEFENSE_BONUS
			order_feedback(g, who, 0x83b8, x, y);
			return false;
		}
		if (is_peace(g, who, owner)) {
			order_feedback(g, who, kMsgTellNoWar, x, y);  // Console::tell_no_war
			return false;
		}
	}
	const int32_t reach = std::max(1, m.ptype->mana) * std::max(8, get_speed(g, m, sx, sy, true));
	if (vector_dist(x - sx, y - sy) > reach) {
		order_feedback(g, who, 0x83cc, x, y);  // 0x83cc: out of range
		return false;
	}
	return true;
}

void group_action_air_attack_ground(Game& g, int32_t who, const std::vector<Unit*>& members, int32_t x, int32_t y,
                                    QueuePos q) {
	restrict_xy(g, &x, &y);
	// A group holding nukes launches only nukes.
	bool nukes = false;
	for (Unit* u : members)
		if (u && u->alive() && u->type == ptype::kNuke) nukes = true;
	bool missile_away = false;
	for (Unit* u : members) {
		if (missile_away) break;  // one missile per order
		if (!u || !u->alive() || !unit_is_plane(*u) || unit_is_busy(*u)) continue;
		if (nukes && u->type != ptype::kNuke) continue;
		Object* base = nullptr;
		if (u->on_map() && !u->orders.empty()) {
			const Order& f = u->orders.front();
			if (is_air_order(f.type)) base = object_at(g, f.oxx, f.whose);
		} else if (!u->on_map()) {
			const Object* c = container_of(g, *u);
			base = c ? object_at(g, c->o, c->who) : nullptr;
		}
		if (!base) continue;
		if (!is_missile(*u)) {
			if (u->ptype->mana > 0 && u->mana_burn >= u->ptype->mana) order_feedback(g, who, 0x83e0, x, y);
			add_air_attack_ground_order(g, *u, x, y, base->o, base->who, q);
			continue;
		}
		if (!missile_may_fly(g, *u, who, base->x, base->y, x, y)) continue;
		missile_away = true;
		if (u->type == ptype::kNuke) g.leaders[size_t(who)].nukes_in_flight++;
		add_air_attack_ground_order(g, *u, x, y, base->o, base->who, q);
	}
}

std::vector<Unit*> planes_in_bases(Game& g, int32_t who, const std::vector<int32_t>& objs) {
	std::vector<Unit*> out;
	for (int32_t o : objs) {
		Object* ob = g.object(who, o);
		if (!ob || !ob->alive()) continue;
		if (ob->is_unit && unit_is_plane(static_cast<Unit&>(*ob))) out.push_back(static_cast<Unit*>(ob));
		else
			for (Unit* p : planes_inside(g, *ob)) out.push_back(p);
	}
	return out;
}

// Object::attempt_launch @643a10 (a hit on the base): with the launch counter full, nothing being launched and no plane
// inside already holding an order on a full tank, the last fighter (0x11f) with a full tank gets an air patrol over the
// attacker; do_launch sends it.
void attempt_launch(Game& g, Object& base, int32_t x, int32_t y) {
	if (base.launch_count < kFramesBetweenLaunches) return;
	if (base.inside_down < 0 || num_aircraft_limit(g, base) == 0 || base_is(base, ptype::kMissileSilo)) return;
	if (!base.launching.empty()) return;
	Unit* pick = nullptr;
	for (Unit* p : planes_inside(g, base)) {
		if (!p->orders.empty() && p->mana_burn == 0) return;
		if (type_is(*p->ptype, 0x11f, false) && p->mana_burn == 0) pick = p;
	}
	if (!pick) return;
	add_air_patrol_order(g, *pick, x, y, kQueueNew, base.o, base.who, true);
}

namespace {

int32_t hp_of(const Game& g, const Object& o) { return obj_hits_left(g, o); }

// An enemy anti-aircraft building (0x20b) within 0x900 of (x, y): the AI keeps its planes away without STEALTHBOMBER.
bool flak_near(const Game& g, int32_t who, int32_t x, int32_t y) {
	if (has_tech(g, who, kStealthBomber)) return false;
	for (int32_t w = 0; w < 8; w++) {
		if (!is_enemy(g, who, w)) continue;
		for (const auto& b : g.objects[size_t(w)].builds)
			if (b && b->alive() && type_is(*b->ptype, kAntiAir, false) && vector_dist(b->x - x, b->y - y) <= 0x900) return true;
	}
	return false;
}

// ObjectsData::find(SEARCH_FRIENDLY, 0x1800): one of ours near (x, y) (a nuke spares it).
bool friendly_near(const Game& g, int32_t who, int32_t x, int32_t y) {
	const ObjectList& L = g.objects[size_t(who)];
	for (const auto& c : L.units)
		if (c && c->alive() && c->on_map() && vector_dist(c->x - x, c->y - y) <= 0x1800) return true;
	for (const auto& b : L.builds)
		if (b && b->alive() && vector_dist(b->x - x, b->y - y) <= 0x1800) return true;
	return false;
}

bool seen_by(const Game& g, const Object& o, int32_t who) { return was_seen_wcoord(g, wcoord_of(o.x), wcoord_of(o.y), who); }

int32_t wonder_weight(const Game& g, int32_t who, int32_t score) {
	if (get_team_wonder_value(g, who) < get_enemy_wonder_value(g, who)) score *= 10;
	const int32_t win = get_diff(g, who) > 2 ? wonder_winning(g) : -1;
	if (win >= 0 && !is_ally(g, who, win)) score *= 100;
	return score;
}

// Object::do_launch's computer targeting for an airbase / carrier (every 32 frames): the best city under attack
// (an ally's counts double), enemy fort or enemy wonder, by hit points over distance / 0x300 + 1.
const Object* ai_air_target(Game& g, const Object& base) {
	const int32_t who = base.who;
	const Object* best = nullptr;
	int32_t bs = -1;
	auto offer = [&](const Object* o, int32_t score) {
		if (!o) return;
		score /= vector_dist(o->x - base.x, o->y - base.y) / 0x300 + 1;
		if (bs < score) bs = score, best = o;
	};
	for (int32_t w = 0; w < 8; w++) {
		const Leader& L = g.leaders[size_t(w)];
		if ((L.flags & 3) != 3 || is_peace(g, who, w)) continue;
		for (const City& c : g.cities[size_t(w)]) {
			if ((c.city_flags & 3) != 3) continue;
			const Object* o = object_at(g, c.o, w);
			if (!o || flak_near(g, who, o->x, o->y)) continue;
			int32_t s = hp_of(g, *o) / 100 + 1000;
			if (is_ally(g, w, who)) s *= 2;
			offer(o, s);
		}
		if (!is_enemy(g, w, who)) continue;
		for (const Fort& f : g.forts[size_t(w)]) {
			if (!(f.fort_flags & 1)) continue;
			const Object* o = object_at(g, f.o, w);
			if (!o || flak_near(g, who, o->x, o->y)) continue;
			offer(o, hp_of(g, *o) / 100 + 1000);
		}
		for (const Wonder& wd : g.wonder_records[size_t(w)]) {
			if (!(wd.wonder_flags & 1)) continue;
			const Object* o = object_at(g, wd.o, w);
			if (!o || type_is(*o->ptype, kWonderSkip, false) || flak_near(g, who, o->x, o->y)) continue;
			offer(o, wonder_weight(g, who, hp_of(g, *o) / 1000 + 1000));
		}
	}
	return best;
}

// The missile silo's computer targeting (every 128 frames): enemies without a missile shield; nukes go for cities by
// buildings x (hit points + 1000), forts and wonders, never with one of ours within 0x1800, and not when one more
// would bring Armageddon; other missiles for cities under attack (others 1 time in 10, / 50), forts, wonders and any
// building over 499 hit points. Score over distance / 0x1200 + 1, within fuel x speed.
const Object* ai_missile_target(Game& g, const Object& silo, Unit& m) {
	const int32_t who = silo.who;
	const bool nuke = type_is(*m.ptype, ptype::kNuke, false);
	if (nuke && get_armageddon(g) - 2 <= g.armageddon) return nullptr;
	const int32_t reach = std::max(1, unit_mana(g, m)) * std::max(8, get_speed(g, m, silo.x, silo.y, true));
	const Object* best = nullptr;
	int32_t bs = -1;
	auto offer = [&](const Object* o, int32_t score, int32_t per) {
		const int32_t d = vector_dist(o->x - silo.x, o->y - silo.y);
		if (d > reach) return;
		score /= d / per + 1;
		if (bs < score) bs = score, best = o;
	};
	for (int32_t w = 0; w < 8; w++) {
		if (!(g.leaders[size_t(w)].flags & 1) || !is_enemy(g, who, w) || has_preq(g, w, 693)) continue;
		for (size_t ci = 0; ci < g.cities[size_t(w)].size(); ci++) {
			const City& c = g.cities[size_t(w)][ci];
			if (!c.valid()) continue;
			const Object* o = object_at(g, c.o, w);
			if (!o || !seen_by(g, *o, who)) continue;
			if (nuke) {
				if (friendly_near(g, who, o->x, o->y)) continue;
				offer(o, city_num_buildings(g, w, int32_t(ci)) * (hp_of(g, *o) + 1000), 0x1200);
			} else {
				if (hp_of(g, *o) <= 499) continue;
				int32_t s = hp_of(g, *o) + 1000;
				if (!(c.city_flags & cityflag::kUnderAttack)) {
					if (g.rnd_draw(10) != 0) continue;
					s /= 50;
				}
				offer(o, s, 0x1200);
			}
		}
		for (const Fort& f : g.forts[size_t(w)]) {
			if (!(f.fort_flags & 1)) continue;
			const Object* o = object_at(g, f.o, w);
			if (!o || !seen_by(g, *o, who)) continue;
			if (nuke ? friendly_near(g, who, o->x, o->y) : hp_of(g, *o) <= 499) continue;
			offer(o, hp_of(g, *o) + 1000, 0x1200);
		}
		for (const Wonder& wd : g.wonder_records[size_t(w)]) {
			if (!(wd.wonder_flags & 1)) continue;
			const Object* o = object_at(g, wd.o, w);
			if (!o || type_is(*o->ptype, kWonderSkip, false) || !seen_by(g, *o, who)) continue;
			if (nuke && friendly_near(g, who, o->x, o->y)) continue;
			offer(o, wonder_weight(g, who, hp_of(g, *o) / 100 + 1000), 0x1200);
		}
		if (!nuke) {
			for (const auto& b : g.objects[size_t(w)].builds) {
				if (!b || !b->alive() || !seen_by(g, *b, who)) continue;
				offer(b.get(), hp_of(g, *b) + 1000, 0x300);
			}
		}
	}
	return best;
}

void launch_event(Game& g, const Object& silo, int32_t kind) {
	GameEvent e;
	e.frame = g.frame, e.kind = 20, e.who = silo.who, e.value = kind, e.x = silo.x, e.y = silo.y;
	g.events.push_back(e);
}

}  // namespace

// Build::do_missile_launch @622670: the silo's launch countdown (its recharging); at 0 the first missile queued
// leaves: S_MISSILE_LAUNCHED for its owner, 0x8fc "missile detected" for the others; a nuke: 0x8e8 "nuke launched",
// 0x8d4 "nuke detected" (with the notice). Event 20 carries the kind (0 missile, 1 nuke).
void do_missile_launch(Game& g, Build& silo) {
	if (!base_is(silo, ptype::kMissileSilo)) return;
	if (silo.launching.empty()) {
		silo.recharging = 0;
		return;
	}
	if (--silo.recharging != 0) return;
	const int32_t mo = silo.launching.front();
	silo.launching.erase(silo.launching.begin());
	Unit* m = g.unit(silo.who, mo);
	if (!m || !m->alive()) return;
	const OrderType t = m->order_type();
	if (t == kAirAttackGround || (t == kStrafe && !is_ally(g, silo.who, silo.who)))
		launch_event(g, silo, type_is(*m->ptype, ptype::kNuke, false) ? 1 : 0);
	unit_come_out(g, *m, 0);
	update_action(g, *m);
}

// Object::do_launch @64f3b0 (Build::process for bases holding aircraft, Unit::work for carriers). Silo counting down:
// do_missile_launch. Otherwise one plane every FRAMES_BETWEEN_LAUNCHES frames: the first one inside holding an order
// on a full tank leaves (a missile starts the silo countdown instead); a rebase to a full base becomes a patrol over
// it, a STRAFE whose target and point are gone is dropped. Then the computer's own targeting.
void do_launch(Game& g, Object& base) {
	if (!base.is_unit && static_cast<Build&>(base).recharging != 0 && base_is(base, ptype::kMissileSilo)) {
		do_missile_launch(g, static_cast<Build&>(base));
		return;
	}
	if (base.inside_down < 0) return;
	const int32_t was = base.launch_count;
	base.launch_count = int8_t(std::min(was + 1, 127));
	if (was < kFramesBetweenLaunches) return;
	base.launch_count = kFramesBetweenLaunches;
	bool launched = false;
	for (Unit* p : planes_inside(g, base)) {
		if (p->orders.empty() || p->mana_burn != 0) continue;
		Order& o = p->orders.front();
		if (o.type == kStrafe) {
			if (o.ox < 0) {
				Object* nb = object_at(g, o.oxx, o.whose);
				if (nb && nb != &base && num_aircraft_here(g, *nb) >= num_aircraft_limit(g, *nb)) {
					add_air_patrol_order(g, *p, nb->x, nb->y, kQueueNew, base.o, base.who, true);
				} else if (!nb || nb == &base) {
					kill_current_order(g, *p, false);
					continue;
				}
			} else if (std::find(base.launching.begin(), base.launching.end(), int16_t(p->o)) == base.launching.end() &&
			           !valid_target(g, *p, o.ox, o.whom) && (o.x < 0 || o.y < 0)) {
				kill_current_order(g, *p, false);
				continue;
			}
		}
		Order& f = p->orders.front();
		if (f.type == kAirPatrol) f.wp_index = 0;
		if (launched) continue;
		if (is_missile(*p)) {
			if (std::find(base.launching.begin(), base.launching.end(), int16_t(p->o)) == base.launching.end())
				base.launching.push_back(int16_t(p->o));
			if (!base.is_unit) static_cast<Build&>(base).recharging = int16_t(std::max(1, base.ptype->recharge));
		} else {
			unit_come_out(g, *p, 0);
			update_action(g, *p);
		}
		base.launch_count = 0;
		launched = true;
	}
	// The computer's targeting.
	const Leader& L = g.leaders[size_t(base.who)];
	if (base.who >= 8 || (L.flags & leaderflag::kHuman) || (L.flags2 & leaderflag2::kCombatAiOff)) return;
	if (!base_is(base, ptype::kMissileSilo)) {
		if (((g.frame + base.o) & 31) != 0) return;
		const Object* t = ai_air_target(g, base);
		if (!t) return;
		const bool ally = is_ally(g, t->who, base.who);
		for (Unit* p : planes_inside(g, base)) {
			clear_orders(g, *p);
			const int32_t reach = std::max(8, get_speed(g, *p, base.x, base.y, true)) * std::max(1, unit_mana(g, *p));
			if (vector_dist(t->x - base.x, t->y - base.y) >= reach) continue;
			if (ally && !type_is(*p->ptype, 0x11f, false)) continue;  // over an ally's city: fighters only
			add_air_patrol_order(g, *p, t->x, t->y, kQueueNew, base.o, base.who, false);
		}
		return;
	}
	if (((g.frame + base.o) & 127) != 0) return;
	std::vector<Unit*> in = planes_inside(g, base);
	if (in.empty() || !in.front()->orders.empty()) return;
	const Object* t = ai_missile_target(g, base, *in.front());
	if (!t) return;
	if (type_is(*in.front()->ptype, ptype::kNuke, false)) g.leaders[size_t(base.who)].nukes_in_flight++;
	add_air_attack_ground_order(g, *in.front(), t->x, t->y, -1, -1, kQueueNew);
}

// Unit::process for aircraft (not decoys, unit_flags2 & 2 clear): in the air the fuel burns a unit a frame; inside a
// base it refills by AIR_UNIT_MANA_RECHARGE and the plane heals 1 every AIRCRAFT_HEAL_RATE[heal level] frames (2/3 of
// that for bombers).
void air_unit_process(Game& g, Unit& u) {
	if (u.ptype->domain != kDomainAir || (u.unit_masks & 1) || (u.ptype->unit_flags2 & 2)) return;
	if (u.on_map()) {
		if (unit_mana(g, u) - u.mana_burn > 0) u.mana_burn++;
		return;
	}
	const int32_t rr = C(g, "air_unit_mana_recharge");
	u.mana_burn = int16_t(u.mana_burn > rr ? u.mana_burn - rr : 0);
	static const int off = constant_offset("aircraft_heal_rate");
	int32_t rate = off >= 0 ? g.rules->constants.at(uint32_t(off) + 4 * uint32_t(heal_level(g, u.who))) : 0;
	if (is_bomber(g, u)) rate = (rate * 2 + 2) / 3;
	if (rate > 0 && u.damage > 0 && (u.o + g.frame) % rate == 0) u.damage--;
}

// Group::action_scramble @7111c0 (a patrolling carrier, Unit::do_patrol): every plane inside that is idle, not a
// missile and on a full tank patrols over the carrier (helicopters move there).
void action_scramble(Game& g, Object& carrier) {
	if (object_ignores_orders(g, carrier.o, carrier.who)) return;  // the prelude empties the one-carrier group
	for (Unit* p : planes_inside(g, carrier)) {
		if (unit_is_busy(*p) || is_missile(*p) || p->mana_burn != 0) continue;
		add_air_patrol_order(g, *p, carrier.x, carrier.y, kQueueNew, carrier.o, carrier.who, true);
	}
}

// Build::train @62f9b0: a new carrier comes with a full wing of the current fighter-bomber.
void carrier_full_wing(Game& g, Unit& carrier) {
	if (!type_is(*carrier.ptype, ptype::kCarrier, false)) return;
	const int32_t t = current_upgrade(g, carrier.who, ptype::kFighterBomber);
	if (t < 0) return;
	for (int32_t i = 0; i < num_aircraft_limit(g, carrier); i++) {
		const int32_t o = init_unit(g, carrier.who, t, carrier.x, carrier.y, -1, -1, -1);
		if (o < 0) break;
		if (Unit* p = g.unit(carrier.who, o)) unit_go_inside(g, *p, carrier.o, carrier.who);
	}
}

// Group::action_spell @6fe1a0, the branch for a unit type of domain 2 (the carrier's "build aircraft" button).
void carrier_queue_aircraft(Game& g, Group& gr) {
	const int32_t who = gr.who;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* c = g.unit(who, gr.list[size_t(i)]);
		if (!c || !c->alive() || !c->on_map()) continue;
		if (spell_is_castable(g, 0x295, c->o, who, false) == 0) continue;
		if (c->num_queued >= 10) {
			game_message(g, who, 0x8598, kMsgFeedback, "INVALID_ORDER");
			continue;
		}
		if (num_aircraft_here(g, *c) >= num_aircraft_limit(g, *c)) {
			game_message(g, who, 0x85ac, kMsgFeedback, "INVALID_ORDER");
			continue;
		}
		const int32_t t = current_upgrade(g, who, ptype::kFighterBomber);
		if (t < 0 || can_pay_cost(g, t, who, -1, -1, 0) == 0) return;  // (the whole command ends, no feedback)
		if (!g.editor) pay_cost(g, t, who, -1, -1, 0, nullptr);
		c->num_queued++;
		track_queued(g, who, t, 1);
	}
}

// Unit::process @610bc0: a carrier with queued planes trains the current fighter-bomber at accel_train per frame
// (times ai_speed) and puts it aboard; at the population limit the frame's progress is undone (pop_issues, and the
// first time in the game the RED "population limit" line).
void carrier_process_queue(Game& g, Unit& u) {
	if (u.num_queued == 0 || !(g.leaders[size_t(u.who)].flags & leaderflag::kActive)) return;
	const int32_t who = u.who;
	const int32_t t = current_upgrade(g, who, ptype::kFighterBomber);
	const int32_t tt = train_time(g, u.o, who, t);
	int32_t acc = C(g, "accel_train");
	if (g.ai_speed > 1) acc *= g.ai_speed;
	u.carrier_time += acc;
	if (u.carrier_time < tt) return;
	Leader& l = g.leaders[size_t(who)];
	if (check_population(g, who, t)) {
		l.pop_issues++;
		const uint8_t bit = uint8_t(1u << who);
		if (!(g.pop_warned & bit)) {
			g.pop_warned = uint8_t(g.pop_warned | bit);
			g.pop_cap_frame[size_t(who)] = g.frame;
			game_message(g, who, l.pop_cap < game_pop_limit(g) ? 0x121b0 : 0x1219c, kMsgFeedback, "POP_LIMIT");
		}
		u.carrier_time -= acc;
		return;
	}
	u.num_queued--;
	u.carrier_time = 0;
	track_queued(g, who, t, -1);
	const int32_t o = init_unit(g, who, t, u.x, u.y, -1, -1, -1);
	if (o < 0) return;
	if (Unit* p = g.unit(who, o)) unit_go_inside(g, *p, u.o, who);
}

// Unit::action_unqueue @5e1f20 (process_unqueue on a unit: refund 1). The original decrements even at 0; a queue
// that is already empty is left alone here (the button is only offered with planes queued).
void unit_action_unqueue(Game& g, Unit& u, bool refund) {
	if (u.num_queued <= 0) return;
	if (--u.num_queued == 0) u.carrier_time = 0;
	const int32_t t = current_upgrade(g, u.who, ptype::kFighterBomber);
	if (t < 0) return;
	track_queued(g, u.who, t, -1);
	if (refund) unpay_cost(g, t, u.who, -1, -1);
}

// Build::train @62f9b0: a new aircraft follows the base's rally points. Planes: every valid one becomes a waypoint
// of an air patrol. The first one on an enemy building: a strafe (a missile is refused by a missile shield, 0x99c
// RED + S_INVALID_ORDER); on another base of ours that takes it: a rebase.
void air_rally(Game& g, Build& b, Unit& u) {
	if (b.gather.empty() || is_heli(u)) return;
	auto valid = [&](const GatherPoint& gp) { return gp.x >= 0 && gp.y >= 0 && gp.x < map_w(g) && gp.y < map_h(g); };
	const GatherPoint& first = b.gather.front();
	if (valid(first)) {
		if (Object* e = enemy_building_at(g, b.who, first.x, first.y)) {
			if (is_missile(u) && has_preq(g, e->who, 693)) {
				order_feedback(g, b.who, 0x99c, e->x, e->y);
				return;
			}
			add_strafe_order(g, u, e->o, e->who, kQueueNew, b.o, b.who, true, true);
			return;
		}
		for (const auto& ob : g.objects[size_t(b.who)].builds) {
			if (!ob || ob.get() == &b || !ob->alive()) continue;
			if (vector_dist(ob->x - first.x, ob->y - first.y) > std::max(0x180, ob->ptype->big_radius)) continue;
			if (!is_missile(u) && can_carry_plane(g, *ob, u)) {
				add_strafe_order(g, u, -1, -1, kQueueNew, ob->o, ob->who, true, true);
				return;
			}
		}
	}
	if (is_missile(u)) return;
	bool any = false;
	for (const GatherPoint& gp : b.gather) {
		if (!valid(gp)) continue;
		add_air_patrol_order(g, u, gp.x, gp.y, any ? kQueueLast : kQueueNew, b.o, b.who, true);
		any = true;
	}
}

// UnitData::is_flying_low @60a140: a plane (not a helicopter or missile) on the map within 0x900 of its strafe target,
// ground attack point or (returning) its base.
bool is_flying_low(const Game& g, const Unit& u) {
	if (u.ptype->domain != kDomainAir || is_heli(u) || is_missile(u) || !u.on_map() || u.orders.empty()) return false;
	const Order& o = u.orders.front();
	if (o.started) {
		const Object* b = o.oxx >= 0 && o.whose >= 0 ? g.object(o.whose, o.oxx) : nullptr;
		return b && b->alive() && vector_dist(b->x - u.x, b->y - u.y) < 0x900;
	}
	if (o.type == kStrafe) {
		const Object* t = o.ox >= 0 && o.whom >= 0 ? g.object(o.whom, o.ox) : nullptr;
		return t && t->alive() && vector_dist(t->x - u.x, t->y - u.y) < 0x900;
	}
	if (o.type == kAirAttackGround) return vector_dist(o.x - u.x, o.y - u.y) < 0x900;
	return false;
}

void air_idle(Game& g, Unit& u) {
	if (!u.on_map() || !unit_is_plane(u) || u.ptype->mana <= 0 || !u.orders.empty()) return;
	add_return_order(g, u);
}

void group_action_launch_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q) {
	group_drop_ignoring(g, gr);
	const int32_t who = gr.who;
	std::vector<Unit*> planes;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(who, gr.list[size_t(i)]);
		if (!ob || !ob->alive()) continue;
		if (ob->is_unit && unit_is_plane(static_cast<Unit&>(*ob))) {
			planes.push_back(static_cast<Unit*>(ob));
			continue;
		}
		// A base: every plane inside gets the order; the base launches them one by one.
		for (Unit* p : planes_inside(g, *ob))
			if (!is_missile(*p)) planes.push_back(p);
	}
	for (Unit* u : planes) add_air_patrol_order(g, *u, x, y, q);
}

void group_action_flight(Game& g, Group& gr, int32_t ox, int32_t whom) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // action_begin
	const int32_t who = gr.who;
	Object* t = object_at(g, ox, whom);
	const bool rebase = t && whom == who && (base_is(*t, ptype::kAirbase) || base_is(*t, ptype::kCarrier));
	std::vector<Unit*> planes;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(who, gr.list[size_t(i)]);
		if (!ob || !ob->alive()) continue;
		if (ob->is_unit && unit_is_plane(static_cast<Unit&>(*ob))) {
			planes.push_back(static_cast<Unit*>(ob));
			continue;
		}
		for (Unit* p : planes_inside(g, *ob)) planes.push_back(p);
	}
	bool missile_launched = false;
	for (Unit* u : planes) {
		if (rebase) {
			if (!can_carry_plane(g, *t, *u)) continue;
			add_return_order(g, *u, t->o, t->who);
		} else if (t && is_enemy(g, who, whom)) {
			if (is_missile(*u)) {
				// Group::action_flight's missile branch: one missile, after the shield / peace / range checks.
				if (u->on_map()) {  // 1719 "Missiles can not be retargeted!" (RED feedback)
					game_message(g, who, 0x864c, kMsgFeedback, "INVALID_ORDER");
					continue;
				}
				if (missile_launched) continue;
				const Object* c = u->on_map() ? nullptr : container_of(g, *u);
				const int32_t sx = c ? c->x : u->x, sy = c ? c->y : u->y;
				if (!missile_may_fly(g, *u, who, sx, sy, t->x, t->y)) continue;
				missile_launched = true;
				if (u->type == ptype::kNuke) g.leaders[size_t(who)].nukes_in_flight++;
			}
			add_strafe_order(g, *u, ox, whom, kQueueNew);
		} else if (u->on_map()) {
			add_return_order(g, *u);  // recall
		}
	}
	// 1721 "Hostile actions not allowed yet!" (RED feedback) for an attack on a non-ally before war is allowed.
	if (t && !rebase && !war_allowed(g) && whom != who && !is_ally(g, who, whom))
		game_message(g, who, 0x8674, kMsgFeedback, "INVALID_ORDER");
}

bool group_in_air_range(const Game& g, int32_t who, const std::vector<int32_t>& objs, bool buildings, const Object& target) {
	auto reaches = [&](const Unit& p, const Object& base) {
		const int32_t reach = unit_mana(g, p) * get_speed(g, p, p.x, p.y, true);
		return vector_dist(target.x - base.x, target.y - base.y) <= reach;
	};
	for (int32_t o : objs) {
		const Object* ob = g.object(who, o);
		if (!ob || !ob->alive()) continue;
		if (!buildings) {
			const Unit* u = g.unit(who, o);
			if (!u || u->on_map() || !unit_is_plane(*u)) continue;
			const Object* base = g.object(u->inside_up_who, u->inside_up);
			if (base && reaches(*u, *base)) return true;
		} else {
			if (ob->is_unit || !carries_air(g, *ob)) continue;
			for (int32_t cw = ob->inside_down_who, co = ob->inside_down; co >= 0;) {
				const Unit* c = g.unit(cw, co);
				if (!c) break;
				if (reaches(*c, *ob)) return true;
				cw = c->inside_down_who, co = c->inside_down;
			}
		}
	}
	return false;
}

}  // namespace ron::sim
