// Aircraft: see air.hpp. Order field use (Order has no AirOrder part of its own):
//   oxx / whose   home base (AirOrder::oxx / whose)          timer    cruising altitude above ground (cruising_alt)
//   started       returning (AirOrder::returning)            loaded   frames until the next shot
//   x / y         patrol point                                ox / whom / uid   target
//   attempts      bombs dropped (bombers head home after one run)
#include "sim/air.hpp"

#include <algorithm>
#include <vector>

#include "sim/combat.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/rules.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

int32_t unit_set_new_location(Game& g, Unit& u, int32_t x, int32_t y, bool p3, bool p4);
int32_t find_tcoord_z(const Game& g, int32_t tx, int32_t ty, int32_t mode);
int32_t unit_come_out(Game& g, Unit& u, int32_t param);
void unit_go_inside(Game& g, Unit& u, int32_t o, int32_t who);

namespace {

constexpr int32_t kTile = 0xc0;  // range units are tcoords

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

uint32_t turn_toward(uint32_t from, uint32_t to, uint32_t rate) {
	const uint32_t d = to - from;
	const uint32_t rem = d > 0x80000000u ? ~d : d;
	if (rem <= rate) return to;
	return d < 0x80000000u ? from + rate : from - rate;
}

int32_t ground_z(const Game& g, int32_t x, int32_t y) {
	const int32_t tx = tcoord_of(x), ty = tcoord_of(y);
	return g.world.in_t(tx, ty) ? find_tcoord_z(g, tx, ty, 1) : 0;
}

// One frame of flight toward (tx, ty) at the cruising altitude (alt == 0: descending to land).
void fly(Game& g, Unit& u, int32_t tx, int32_t ty, int32_t alt, bool circle) {
	const Type& T = *u.ptype;
	int32_t speed = std::max(8, get_speed(g, u, u.x, u.y, true));
	const uint32_t rate = std::max<uint32_t>(0x5b05b0u, uint32_t(T.turn_speed));
	uint32_t want = find_angle(tx - u.x, ty - u.y);
	if (circle) want = u.angle + rate;  // orbiting: keep a constant bank
	u.angle = turn_toward(u.angle, want, rate);
	int32_t nx = u.x, ny = u.y;
	project(u.x, u.y, u.angle, speed, &nx, &ny);
	const int32_t mx = g.world.xs * kWCoordUnits - 1, my = g.world.ys * kWCoordUnits - 1;
	nx = std::clamp(nx, 0, mx);
	ny = std::clamp(ny, 0, my);
	unit_set_new_location(g, u, nx, ny, true, true);
	// Altitude for the renderer: climb / descend toward ground + alt.
	const int32_t gz = ground_z(g, nx, ny);
	const int32_t cur = u.guys.empty() ? gz : u.guys[0].z;
	int32_t z = std::clamp(gz + alt, cur - 40, cur + 40);
	if (z < gz) z = gz;
	u.z = z;
	for (Guy& gy : u.guys) gy.z = z, gy.last_z = z, gy.angle = u.angle;
	unit_set_anim(g, u, kCharWalk);
}

void land(Game& g, Unit& u, Object* base) {
	u.mana_burn = 0;  // refuelled
	close_orders(g, u, false);
	update_action(g, u);
	if (base && !base->is_unit) unit_go_inside(g, u, base->o, base->who);
	else if (base) unit_go_inside(g, u, base->o, base->who);  // carriers hold their wing too
}

Order make_air_order(OrderType t, const Unit& u, const Object* base) {
	Order o;
	o.type = t;
	o.oxx = base ? base->o : -1;
	o.whose = base ? base->who : -1;
	o.timer = 1300 + int32_t(u.o % 7) * 100;  // cruising_alt: (13..19) * 100 (the original rolls game_random)
	o.loaded = 0;
	return o;
}

// Leave the base the plane sits in (if any); returns the base it was in.
Object* take_off(Game& g, Unit& u) {
	Object* base = nullptr;
	if (!u.on_map()) {
		const Object* cont = container_of(g, u);
		base = cont ? object_at(g, cont->o, cont->who) : nullptr;
		unit_come_out(g, u, 0);
	}
	return base;
}

// The target, if it is still a valid one for this plane.
Object* target_of(Game& g, Unit& u, const Order& o) {
	Object* t = object_at(g, o.ox, o.whom);
	if (!t || (o.uid != 0xffff && t->uid != o.uid)) return nullptr;
	if (t->is_unit && !static_cast<Unit*>(t)->on_map()) return nullptr;
	if (!valid_target(g, u, o.ox, o.whom)) return nullptr;
	return t;
}

// Something to shoot near (x, y) within r: enemy units first (aircraft first for fighters), then buildings.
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

// Attack run on t: fly at it, fire when in range and facing it. Returns true when a shot was fired.
bool attack_run(Game& g, Unit& u, Order& o, Object& t) {
	const Type& T = *u.ptype;
	const int32_t d = vector_dist(t.x - u.x, t.y - u.y);
	const uint32_t a = find_angle(t.x - u.x, t.y - u.y);
	uint32_t diff = a - u.angle;
	if (diff > 0x80000000u) diff = ~diff;
	// Overshoot then come back around (do_strafe's pass): keep heading while too close and not facing.
	const bool pass = d < std::max(1, T.max_range) * kTile / 2 && diff > 0x30000000u;
	if (pass) fly(g, u, u.x + sin_a(u.angle, 0x600), u.y - cos_a(u.angle, 0x600), o.timer, false);
	else fly(g, u, t.x, t.y, o.timer, false);
	if (o.loaded > 0) o.loaded--;
	const int32_t range = std::max(1, T.max_range) * kTile + t.ptype->big_radius;
	if (o.loaded == 0 && d <= range && diff < 0x20000000u) {
		do_damage(g, u, t.o, t.who, a, std::max<int32_t>(1, u.guy_mark), -1, 0x100, false, false);
		o.loaded = std::max(1, T.recharge);
		return true;
	}
	return false;
}

// Fuel (check_fuel): mana is the fuel; an empty tank sends the plane home.
bool burn_fuel(Unit& u, Order& o) {
	if (u.ptype->mana <= 0) return false;
	if (u.mana_burn < 0x7fff) u.mana_burn++;
	if (u.mana_burn >= u.ptype->mana) o.started = 1;
	return o.started != 0;
}

// Returning: fly to the home base (or the nearest one) and land; no base at all: the plane is lost.
int32_t fly_home(Game& g, Unit& u, Order& o) {
	Object* base = object_at(g, o.oxx, o.whose);
	if (!base || !can_carry_plane(g, *base, u)) {
		base = nearest_base(g, u);
		if (!base) {
			if (u.ptype->mana > 0 && u.mana_burn >= u.ptype->mana) {
				GameEvent e;  // "Your planes are crashing..." (presentation)
				e.frame = g.frame, e.kind = 15, e.who = u.who, e.x = u.x, e.y = u.y;
				g.events.push_back(e);
				object_die(g, u, 2, -1, 0.0f);  // out of fuel
				return 0;
			}
			fly(g, u, u.x, u.y, o.timer, true);
			return 1;
		}
		o.oxx = base->o, o.whose = base->who;
	}
	const int32_t d = vector_dist(base->x - u.x, base->y - u.y);
	const int32_t speed = std::max(8, get_speed(g, u, u.x, u.y, true));
	fly(g, u, base->x, base->y, d < 0x3000 ? o.timer * d / 0x3000 : o.timer, false);
	if (d < speed * 3 / 2 + base->ptype->big_radius) {
		land(g, u, base);
		return 0;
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
			if ((o.type == kAirPatrol || o.type == kStrafe) && o.oxx == b.o && o.whose == b.who) n++;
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

void add_air_patrol_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q) {
	Object* base = take_off(g, u);
	if (!base) base = nearest_base(g, u);
	if (q != kQueueLast) close_orders(g, u, false);
	Order o = make_air_order(kAirPatrol, u, base);
	o.x = x, o.y = y;
	if (!u.on_map()) return;
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	update_action(g, u);
}

void add_strafe_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q) {
	const Object* t = object_at(g, ox, whom);
	if (!t) return;
	Object* base = take_off(g, u);
	if (!base) base = nearest_base(g, u);
	if (q != kQueueLast) close_orders(g, u, false);
	Order o = make_air_order(kStrafe, u, base);
	o.ox = ox, o.whom = whom, o.uid = t->uid;
	o.x = t->x, o.y = t->y;
	if (!u.on_map()) return;
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	update_action(g, u);
}

void add_return_order(Game& g, Unit& u, int32_t base_o, int32_t base_who) {
	if (!u.on_map()) {
		// Rebasing from inside: leave, then fly to the new base.
		if (base_o < 0) return;
		take_off(g, u);
		if (!u.on_map()) return;
	}
	Object* base = object_at(g, base_o, base_who);
	if (!base && !u.orders.empty()) {
		const Order& f = u.orders.front();
		if (f.type == kAirPatrol || f.type == kStrafe) base = object_at(g, f.oxx, f.whose);
	}
	if (!base) base = nearest_base(g, u);
	close_orders(g, u, false);
	Order o = make_air_order(kAirPatrol, u, base);
	o.started = 1;
	o.x = u.x, o.y = u.y;
	add_order(g, u, o, kQueueLast);
	update_action(g, u);
}

int32_t do_air_order(Game& g, Unit& u, Order& o) {
	if (!u.on_map()) return 0;
	if (burn_fuel(u, o) || o.started) return fly_home(g, u, o);
	if (o.type == kStrafe) {
		Object* t = target_of(g, u, o);
		if (!t) {
			o.started = 1;  // target gone: home
			return 1;
		}
		if (attack_run(g, u, o, *t) && is_bomber(g, u)) o.started = 1;  // one bombing run
		return 1;
	}
	// AIR_PATROL: fly to the point and orbit it; engage what comes within the respond range of the point.
	Object* t = target_of(g, u, o);
	if (!t && ((g.frame + u.o) & 7) == 0) {
		const int32_t r = std::max(C(g, "aircraft_respond_range"), 4) * kTile;
		int32_t ox = -1, whom = -1;
		if (find_target(g, u, o.x, o.y, r, &ox, &whom)) {
			o.ox = ox, o.whom = whom;
			const Object* nt = object_at(g, ox, whom);
			o.uid = nt ? nt->uid : 0xffff;
			t = target_of(g, u, o);
		}
	}
	if (t) {
		if (attack_run(g, u, o, *t) && is_bomber(g, u)) o.started = 1;
		return 1;
	}
	o.ox = o.whom = -1;
	const int32_t d = vector_dist(o.x - u.x, o.y - u.y);
	fly(g, u, o.x, o.y, o.timer, d < 0x600);
	return 1;
}

void air_idle(Game& g, Unit& u) {
	if (!u.on_map() || !unit_is_plane(u) || u.ptype->mana <= 0 || !u.orders.empty()) return;
	add_return_order(g, u);
}

void group_action_launch_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q) {
	const int32_t who = gr.who;
	std::vector<Unit*> planes;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(who, gr.list[size_t(i)]);
		if (!ob || !ob->alive()) continue;
		if (ob->is_unit && unit_is_plane(static_cast<Unit&>(*ob))) {
			planes.push_back(static_cast<Unit*>(ob));
			continue;
		}
		// A base: every plane inside takes off.
		for (Unit* p : planes_inside(g, *ob)) planes.push_back(p);
	}
	for (Unit* u : planes) add_air_patrol_order(g, *u, x, y, q);
}

void group_action_flight(Game& g, Group& gr, int32_t ox, int32_t whom) {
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
	for (Unit* u : planes) {
		if (rebase) {
			if (!can_carry_plane(g, *t, *u)) continue;
			add_return_order(g, *u, t->o, t->who);
		} else if (t && is_enemy(g, who, whom)) {
			add_strafe_order(g, *u, ox, whom, kQueueNew);
		} else if (u->on_map()) {
			add_return_order(g, *u);  // recall
		}
	}
}

}  // namespace ron::sim
