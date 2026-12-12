// Guard, follow and attack-ground orders (see guard.hpp). Evidence (local, gitignored): re/decomp/ui-orders2/
// Group_action_guard@006fcd30.c, Unit_add_guard_order@005e3e40.c, Unit_update_guard_order@005e3220.c,
// Unit_do_guard@005e5c70.c, Group_action_follow@006fd510.c, Unit_add_follow_order@005e3f60.c, Unit_do_follow@005e65d0.c,
// Group_action_attack_ground@00704520.c, Unit_add_attack_ground_order@005e4290.c, Unit_do_attack_ground@005f1410.c;
// re/decomp/ui-orders3/ (can_attack_ground, is_peace, doguard.asm for the offset rotation).
#include "sim/ai.hpp"
#include "sim/guard.hpp"

#include "sim/air.hpp"

#include "sim/combat.hpp"
#include "sim/combat_internal.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/search.hpp"
#include "sim/spells.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

using combat_detail::as_unit;

namespace {

// div_3_table[c >> 4]: a Coord to its ucoord (c / 48).
inline int32_t ucoord(int32_t c) { return c / 0x30; }

bool unit_is_captain(const Unit& u) { return u.o_up < 0; }  // UnitData::is_captain (bit 15 of +0x8e)

// The domain test shared by action_guard's two member scans: helicopters (unit_flags 0x20) and units of the
// target's domain may guard; units with unit_flags 0x10 may guard land (domain 0) targets.
bool guard_domain_ok(const Unit& u, const Object& T) {
	const uint32_t f = u.ptype->unit_flags;
	if (f & 0x20) return true;
	if (u.ptype->domain == T.ptype->domain) return true;
	return (f & 0x10) && T.ptype->domain == 0;
}

}  // namespace

bool is_peace(const Game& g, int32_t a, int32_t b) {
	if (a == b || a < 0 || b < 0 || a >= kNumLeaders || b >= kNumLeaders) return false;
	const int32_t ab = g.leaders[size_t(a)].diplos(b), ba = g.leaders[size_t(b)].diplos(a);
	if (ab == 0 || ba == 0) return false;
	return !(ab == 2 && ba == 2);
}

bool type_can_attack_ground(const Game& g, const Type& t) {
	// Game::war_allowed inlined: no ground attacks under rush rules before the rule's age (or minutes, rules >= 9).
	if (g.info.rush_rules != 0 && !war_allowed(g)) return false;
	if (t.unit_flags & 0x102000u) return false;
	const uint32_t m = uint32_t(t.obj_masks);
	if (m & (0x800000u | 0x40000u | 0x2000u | 0x2u)) return true;
	return type_is(t, 0x7b);
}

// ---------------------------------------------------------------- GUARD

void add_guard_order(Game& g, Unit& u, int32_t ox, int32_t whom, int32_t dx, int32_t dy, QueuePos q) {
	Order o;
	o.type = kGuard;
	o.ox = ox, o.whom = whom;
	const Object* T = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	if (!T) {
		o.uid = 0xffff;
		o.guard_x = u.x, o.guard_y = u.y;
	} else {
		o.uid = T->uid;
		o.guard_x = T->x, o.guard_y = T->y;
	}
	o.guard_dx = dx, o.guard_dy = dy;
	o.guard_idle = 0, o.guard_retry = 0;
	o.flags |= orderflag::kExplicit;
	add_order(g, u, o, q);
}

Order* find_guard_order(Unit& u, int32_t ox, int32_t whom) {
	for (Order& o : u.orders)
		if (o.type == kGuard && o.ox == ox && o.whom == whom) return &o;
	return nullptr;
}

void group_action_guard(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q, int32_t siege_off) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // vfunc +0x14 action_begin
	if (gr.buildings || ox < 0 || whom < 0 || gr.num <= 0) return;
	Object* T0 = g.object(whom, ox);
	if (!T0 || !T0->alive()) return;
	const Unit* Tu0 = as_unit(T0);
	if (!(Tu0 ? Tu0->on_map() : true)) return;
	if (q == kQueueFirst) {
		std::vector<Order> saved = group_set_up_insert(g, gr);
		group_action_halt(g, gr, 0);
		group_action_guard(g, gr, ox, whom, kQueueNew, 0);
		group_finish_insert(g, gr, saved);
		return;
	}
	gr.form = -1;
	const int32_t who = gr.who;
	if (!is_ally(g, who, whom)) return;
	if (ox < kUnitLimit && ox >= g.objects[size_t(whom)].unit_mark) return;  // "Invalid order"
	if (Tu0 && unit_is_plane(*Tu0)) return;
	if (!Tu0) {
		// A building: every member guards it, without a formation.
		for (int32_t i = 0; i < gr.num; i++) {
			Unit* m = g.unit(who, gr.list[size_t(i)]);
			if (m) add_guard_order(g, *m, ox, whom, -1, -1, q);
		}
	} else {
		ox = obj_captain(g, *T0);  // a unit target: its captain
	}
	Object* T = g.object(whom, ox);
	if (!T) return;
	Group G;
	group_clear(G, -1);
	// The leader's units already guarding this target join the formation.
	if (g.leaders[size_t(who)].flags & 4) {
		for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {
			Unit* m = g.unit(who, o);
			if (!m || !m->alive() || !find_guard_order(*m, ox, whom)) continue;
			if (group_member(g, gr, o, who)) continue;
			if (!guard_domain_ok(*m, *T)) continue;
			if (unit_is_captain(*m) && (o != obj_captain(g, *T) || who != whom)) group_add(g, G, o, who, 0, 0);
		}
	}
	for (int32_t i = 0; i < gr.num; i++) {
		const int32_t o = gr.list[size_t(i)];
		Unit* m = g.unit(who, o);
		if (!m || !m->alive() || !m->on_map() || unit_is_plane(*m)) continue;
		if (!guard_domain_ok(*m, *T)) continue;
		if (siege_off != 0 && type_is_siege(*m->ptype)) continue;
		if (o == obj_captain(g, *T) && who == whom) continue;
		group_add(g, G, o, who, 0, 0);
	}
	// Patch version > 3: a target unit guarding one of the members drops its orders (no mutual guards).
	if (Unit* Tu = as_unit(T); Tu && Tu->order_type() != kOrderNone) {
		for (int32_t i = 0; i < gr.num; i++) {
			if (find_guard_order(*Tu, gr.list[size_t(i)], who)) {
				clear_orders(g, *Tu);
				break;
			}
		}
	}
	if (group_get_num_cap(g, G) <= 0) return;
	int32_t lx = 0, ly = 0;
	group_get_loc(g, G, &lx, &ly);
	uint32_t angle = 0;
	const int32_t form = int32_t((g.leaders[size_t(who)].flags >> 2) & 1);
	FormData* F = group_compute_form(g, G, T->x, T->y, form, 0x32, true, &angle, lx, ly, 1);
	if (!F) return;
	for (int32_t i = 0; i < G.num; i++) {
		const int32_t o = G.list[size_t(i)];
		if (o == ox) continue;
		Unit* m = g.unit(who, o);
		if (!m || obj_captain(g, *m) == ox) continue;
		const int32_t dx = F->off_x[size_t(i)], dy = F->off_y[size_t(i)];
		if (Order* go = find_guard_order(*m, ox, whom)) {
			go->guard_dx = dx, go->guard_dy = dy;
		} else {
			add_guard_order(g, *m, ox, whom, dx, dy, q);
		}
	}
	F->clear_scratch();
}

int32_t do_guard(Game& g, Unit& u, Order& o) {
	const int32_t ox = o.ox, whom = o.whom;
	Object* T = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	if (!T || !T->alive()) {
		unit_set_anim(g, u, kCharDefault, 0, 1);
		kill_current_order(g, u, false);
		return 0;
	}
	if (o.guard_retry != 0) {
		o.guard_retry--;
		return 0;
	}
	Unit* Tu = as_unit(T);
	const bool moving = Tu && Tu->on_map() && unit_is_moving(*Tu);
	if (!moving) {
		const int32_t f = u.o + g.frame;
		if ((f + 8) % 16 == 0) {
			find_melee_target(g, u, -1, nullptr, false, true, 0);
			return 0;
		}
		if (f % 16 == 0) {
			o.guard_idle++;
			return 0;
		}
	}
	if (!Tu) {
		// A building: stay within 0x600 of it; captains out of reach walk back near it.
		if (attack_dist(g, u, ox, whom) < 0x601) return 0;
		if (!unit_is_captain(u)) return 0;
		const Type& BT = *T->ptype;
		int32_t sx = 0, sy = 0;
		int32_t X, Y;
		if (find_nearby_spot(g, *u.ptype, T->x, T->y, &sx, &sy, (BT.x_size + BT.y_size) * 0x30,
		                     (BT.y_size + 0x20 + BT.x_size) * 0x30, 0, 0x55555555u, kFilterNotMe, u.o, u.who, 0, 1,
		                     -1, 0, -1) == 0) {
			X = sx, Y = sy;
		} else {
			X = T->x, Y = T->y;
		}
		Group tmp;
		group_clear(tmp, -1);
		group_add(g, tmp, u.o, u.who, 0, 0);
		const int32_t id = groups_push_group(g, u.who, tmp, 1);
		if (id >= 0)
			group_action_move_near(g, g.groups.g[size_t(id)], X, Y, 0, kQueueNew, false, 0, kMoveTo, 0, -1, -1, 0);
		return 0;
	}
	// A unit: the formation slot (dx, dy) rotated by the target's angle (mirrored when it faces backwards).
	int32_t dx = o.guard_dx;
	const int32_t dy = o.guard_dy;
	if (Tu->unit_masks & umask::kFacing) dx = -dx;
	const uint32_t a = Tu->angle;
	int32_t X = T->x + sin_a(a, dy) + cos_a(a, dx);
	int32_t Y = T->y - cos_a(a, dy) + sin_a(a, dx);
	int32_t ux = ucoord(X), uy = ucoord(Y);
	if (unit_invalid_loc(g, u, ux >> 2, uy >> 2, false, false, false, false, false) != 0) {
		const uint32_t f = u.ptype->unit_flags;
		const World& w = g.world;
		if (!(f & 0x10) || (w.in_t(ux >> 2, uy >> 2) && (w.t(ux >> 2, uy >> 2) & tmask::kMedium) == tmask::kWater)) {
			int32_t sx = 0, sy = 0;
			if (find_nearby_spot(g, *u.ptype, ux * 0x30 + 0x18, uy * 0x30 + 0x18, &sx, &sy, 0xc0, 0x180, 0x60,
			                     0x55555555u, kFilterNotMe, u.o, u.who, 0, 0, -1, 0, -1) == 0) {
				X = sx, Y = sy;
			} else {
				const int32_t d = vector_dist(ux * 0x30 + 0x18 - T->x, uy * 0x30 + 0x18 - T->y);
				if (find_nearby_spot(g, *u.ptype, T->x, T->y, &sx, &sy, d, d + 0x180, 0xc0, 0x55555555u, kFilterNotMe,
				                     u.o, u.who, 0, 0, -1, 0, -1) == 0) {
					X = sx, Y = sy;
				} else {
					X = u.x, Y = u.y;
				}
			}
		} else {
			X = ux * 0x30 + 0x18, Y = uy * 0x30 + 0x18;
		}
		ux = ucoord(X), uy = ucoord(Y);
	}
	const int32_t gx = ux * 0x30 + 0x18, gy = uy * 0x30 + 0x18;
	o.guard_x = gx, o.guard_y = gy;
	uint32_t face = moving ? Tu->angle : find_angle(gx - u.x, gy - u.y);
	// Units under AI control (0x40000) that are not siege (type vslot 0x10c), supply or hero units keep their angle
	// only when they are one of those; the others face like the target.
	if (u.unit_masks & umask::kAiControl) {
		const uint32_t f2 = u.ptype->unit_flags2;
		if (type_is_siege(*u.ptype) || (f2 & 0x40) || (f2 & 0x20)) face = Tu->angle;
	}
	if (ucoord(u.x) != ux || ucoord(u.y) != uy) {
		o.guard_idle = 0;
		Order* m = add_move_facing_order(g, u, ux, uy, face, 2, false, kQueueFirst, false, -1, -1, -1, false);
		// The move timer: 30 frames per wcoord of distance (at least one).
		const int32_t d = iabs(wcoord_of(u.x) - wcoord_of(gx)) + iabs(wcoord_of(u.y) - wcoord_of(gy));
		if (m) m->timer = (d > 1 ? d : 1) * 0x1e;  // MoveOrder +0x24
		Order* cur = update_order(u);
		if (cur && order_is_move(cur->type)) do_move(g, u, *cur);
		if (u.order_type() == kGuard) {
			unit_set_anim(g, u, kCharDefault, 0, 1);
			Order* go = update_order(u);
			const int32_t r = g.rng.get(0, 0xffff);
			if (go) go->guard_retry = r % 3 + 6;
		}
		return 0;
	}
	if (u.angle != face && !moving) unit_set_angle(g, u, face, false);
	o.guard_idle++;
	// An idle packed packer on PACKER_AUTO unpacks after 70 checks (30 for type 0x7b).
	if ((u.ptype->unit_flags2 & 4) && unit_packer_stance(u) == 0 && (u.unit_masks & umask::kPacked) &&
	    !unit_is_unpacking(u) && o.guard_idle >= (unit_is(g, u, 0x7b) ? 0x1e : 0x46)) {
		add_cast_order(g, u, -1, -1, -1, -1, spell::kUnpack, kQueueFirst, false);
		return 0;
	}
	unit_set_anim(g, u, kCharDefault, 0, 1);
	return 0;
}

// ---------------------------------------------------------------- FOLLOW

void add_follow_order(Game& g, Unit& u, int32_t ox, int32_t whom, QueuePos q) {
	Order o;
	o.type = kFollow;
	o.ox = ox, o.whom = whom;
	const Object* T = g.object(whom, ox);
	o.uid = T ? T->uid : 0xffff;
	const Unit* Tu = as_unit(const_cast<Object*>(T));
	if (Tu && Tu->inside_up >= 0) {
		// Inside a ship: follow the ship, remember the passenger (oxx / whose / uid2).
		o.whose = Tu->inside_up_who, o.oxx = Tu->inside_up;
		const Object* S = g.object(o.whose, o.oxx);
		o.uid2 = S ? S->uid : 0xffff;
	} else {
		o.oxx = ox, o.whose = whom, o.uid2 = o.uid;
	}
	o.flags |= orderflag::kExplicit;
	add_order(g, u, o, q);
}

void group_action_follow(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;
	if (gr.buildings || ox < 0 || whom < 0) return;
	if (q == kQueueFirst) {
		std::vector<Order> saved = group_set_up_insert(g, gr);
		group_action_halt(g, gr, 0);
		group_action_follow(g, gr, ox, whom, kQueueNew);
		group_finish_insert(g, gr, saved);
		return;
	}
	gr.form = -1;
	Object* T = g.object(whom, ox);
	if (!T || !T->alive()) return;
	Unit* Tu = as_unit(T);
	if (!Tu || !Tu->on_map() || unit_is_plane(*Tu)) return;
	const int32_t who = gr.who;
	for (int32_t i = 0; i < gr.num; i++) {
		const int32_t o = gr.list[size_t(i)];
		Unit* m = g.unit(who, o);
		if (!m || !m->alive() || !m->on_map() || unit_is_plane(*m)) continue;
		if (o == obj_captain(g, *T) && who == whom) continue;
		add_follow_order(g, *m, ox, whom, q);
	}
}

int32_t do_follow(Game& g, Unit& u, Order& o) {
	int32_t ox = o.ox, whom = o.whom;
	if (ox >= 0) {
		Object* T = g.object(whom, ox);
		Unit* Tu = as_unit(T);
		// A passenger that boarded a ship: follow the ship and remember the passenger.
		if (Tu && Tu->alive() && !Tu->on_map() && Tu->inside_up >= 0) {
			const int32_t so = Tu->inside_up, sw = Tu->inside_up_who;
			Object* S = g.object(sw, so);
			if (S && S->alive() && (!S->is_unit || static_cast<Unit*>(S)->on_map())) {
				o.uid2 = o.uid, o.whose = whom, o.oxx = ox;
				o.ox = ox = so, o.whom = whom = sw, o.uid = S->uid;
			}
		}
		Object* F = g.object(whom, ox);
		Unit* Fu = as_unit(F);
		if (F && F->alive() && (!Fu || Fu->on_map())) {
			if (o.oxx != ox || o.whose != whom) {
				// Following a ship: once the passenger is out again, follow it (its captain).
				Object* P = g.object(o.whose, o.oxx);
				if (P && P->uid == o.uid2) {
					o.oxx = obj_captain(g, *P);
					const Object* C = g.object(o.whose, o.oxx);
					o.uid2 = C ? C->uid : 0xffff;
				} else {
					o.oxx = ox, o.whose = whom, o.uid2 = o.uid;
				}
			}
			if (obj_is_seen(g, *F, u.who, 0)) {
				const int32_t d = vector_dist(F->x - u.x, F->y - u.y);
				const int32_t los = object_los(g, u);
				int32_t k = (Fu && unit_speed(g, *Fu) < unit_speed(g, u)) ? los * 0x60 : (los * 0x300) / 5;
				if (Fu && unit_is_moving(*Fu)) k *= 2;
				int32_t thr = los * 0x180 - k;
				if (thr < 0x180) thr = 0x180;
				if (thr > 0x600) thr = 0x600;
				if (d <= thr + 0xc0) {
					unit_set_anim(g, u, kCharDefault, 0, 1);
					return 0;
				}
				const uint32_t fa = Fu ? Fu->angle : 0;
				int32_t px = 0, py = 0, sx = 0, sy = 0, X, Y;
				project(F->x, F->y, find_angle(u.x - F->x, u.y - F->y), thr, &px, &py);
				if (find_nearby_spot(g, *u.ptype, px, py, &sx, &sy, 0, -1, 0, 0x55555555u, kFilterNotMe, u.o, u.who, 0,
				                     0, -1, 0, -1) == 0) {
					X = sx, Y = sy;
				} else {
					project(F->x, F->y, fa + kAngle180, thr, &px, &py);
					if (find_nearby_spot(g, *u.ptype, px, py, &sx, &sy, 0, -1, 0, 0x55555555u, kFilterNotMe, u.o, u.who,
					                     0, 0, -1, 0, -1) == 0) {
						X = sx, Y = sy;
					} else if (find_nearby_spot(g, *u.ptype, F->x, F->y, &sx, &sy, thr, thr + 0xc0, 0x30, fa,
					                            kFilterNotMe, u.o, u.who, 0, 0, -1, 0, -1) == 0) {
						X = sx, Y = sy;
					} else {
						X = F->x, Y = F->y;
					}
				}
				add_move_facing_order(g, u, ucoord(X), ucoord(Y), fa, 1, false, kQueueFirst, false, -1, -1, -1, false);
				Order* cur = update_order(u);
				if (cur && order_is_move(cur->type)) do_move(g, u, *cur);
				return 0;
			}
			kill_current_order(g, u, false);
			return 0;
		}
	}
	if (o.oxx != ox || o.whose != whom) {
		// The ship is gone: follow the passenger again.
		o.whom = o.whose, o.ox = o.oxx, o.uid = o.uid2;
		work(g, u);
		return 0;
	}
	kill_current_order(g, u, false);
	return 0;
}

// ---------------------------------------------------------------- ATTACK_GROUND

void add_attack_ground_order(Game& g, Unit& u, int32_t x, int32_t y, QueuePos q, bool expl, int32_t attack_unit,
                             int32_t accuracy) {
	Order o;
	o.type = kAttackGround;
	o.x = x, o.y = y;
	o.attack_unit = attack_unit, o.accuracy = accuracy;
	o.flags &= uint8_t(~orderflag::kFlag80);
	if (expl) o.flags |= orderflag::kExplicit;
	add_order(g, u, o, q);
}

void group_action_attack_ground(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // action_begin
	if (gr.num == 0) return;
	const World& w = g.world;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x >= w.xs * 0x300) x = w.xs * 0x300 - 1;
	if (y >= w.ys * 0x300) y = w.ys * 0x300 - 1;
	const int32_t who = gr.who;
	const int32_t owner = w.w(wcoord_of(x), wcoord_of(y)).who;
	if (owner >= 0 && owner != who && is_peace(g, who, owner)) {
		order_feedback(g, who, 0x83a4, x, y);  // "You are not allowed to bombard allied territory" + S_INVALID_ORDER
		return;
	}
	if (gr.num < 1) return;
	const int32_t li = gr.buildings ? 0 : group_find_leader(g, gr);
	if (li < 0) return;
	Object* LO = g.object(who, gr.list[size_t(li)]);
	if (!LO) return;
	const bool base = type_is(*LO->ptype, ptype::kAirbase, false) || type_is(*LO->ptype, ptype::kCarrier, false) ||
	                  type_is(*LO->ptype, ptype::kMissileSilo, false);  // can_carry(AIR)
	if (base || (LO->is_unit && unit_is_plane(*static_cast<Unit*>(LO)))) {
		// Airbases, carriers, silos: the group becomes the aircraft inside them; planes: action_air_attack_ground.
		std::vector<int32_t> objs(gr.list.begin(), gr.list.begin() + gr.num);
		group_action_air_attack_ground(g, who, planes_in_bases(g, who, objs), x, y, q);
		return;
	}
	if (gr.buildings) return;
	Unit* L = g.unit(who, gr.list[size_t(li)]);
	if (!L) return;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* m = g.unit(who, gr.list[size_t(i)]);
		if (!m || !m->alive() || !m->on_map() || unit_is_plane(*m)) continue;
		if (!type_can_attack_ground(g, *m->ptype)) continue;
		add_attack_ground_order(g, *m, x, y, q, true, 0, 0);
	}
}

int32_t do_attack_ground(Game& g, Unit& u, Order& o) {
	const int32_t X = o.x, Y = o.y;
	if (!type_can_attack_ground(g, *u.ptype)) {
		kill_current_order(g, u, false);
		return 0;
	}
	const int32_t au = o.attack_unit;
	if (au == 0) {
		const int32_t owner = g.world.w(wcoord_of(X), wcoord_of(Y)).who;
		if (owner >= 0 && is_peace(g, u.who, owner)) {
			kill_current_order(g, u, false);
			return 0;
		}
	}
	uint32_t a = find_angle(X - u.x, Y - u.y);
	if (u.ptype->unit_flags & 0x40) {
		// Broadside (attack sideways): the nearer of the two perpendiculars.
		const uint32_t l = a - kAngle90, r = a + kAngle90;
		a = angle_diff(u.angle, l) < angle_diff(u.angle, r) ? l : r;
	}
	if (au == 0 && !is_in_range_point(g, u, X, Y, u.x, u.y)) {
		// Out of range: move to a spot inside [min, max] range, searched from the side facing the unit (the
		// decompiler shows `angle - 0x10000000` on an 8-byte pointer type: a + 180 degrees).
		const int32_t d = vector_dist(X - u.x, Y - u.y) - u.ptype->big_radius;
		int32_t r;
		const int32_t mn = obj_min_range(g, u), mx = obj_max_range(g, u);
		if (d < mn * 0xc0 - 6) {
			r = mn * 0xc0 + 0x90;
		} else {
			r = d;
			if (mx * 0xc0 - 6 < d) r = mx * 0xc0 - 0x30;
		}
		int32_t sx = 0, sy = 0;
		const int32_t fr = find_nearby_spot(g, *u.ptype, X, Y, &sx, &sy, r, -1, 0, a + kAngle180, kFilterNotMe, u.o, u.who,
		                                    0, 0, -1, 0, -1);
			if (fr == 0 && is_in_range_point(g, u, X, Y, sx, sy)) {
			add_move_facing_order(g, u, ucoord(sx), ucoord(sy), a, 1, false, kQueueFirst, false, -1, -1, -1, false);
			return 0;
		}
		order_feedback(g, u.who, 0x11f58, X, Y);  // "Not able to reach target." + S_INVALID_ORDER
		kill_current_order(g, u, false);
		return 0;
	}
	if (u.recharging != 0) {
		if (o.flags & orderflag::kFlag80) return 0;
		// TODO(anims): the original holds the attack pose unless guy 0's animation category is 0..3.
		return 0;
	}
	if (o.attack_unit > 0) {
		if (o.attack_unit == 1) {
			kill_current_order(g, u, false);
			work(g, u);
			return 0;
		}
		o.attack_unit = 1;
	}
	set_attack(g, u, -1, -1);
	if ((u.ptype->unit_flags2 & 4) && (u.unit_masks & umask::kPacked)) {
		add_cast_order(g, u, -1, -1, -1, -1, spell::kUnpack, kQueueFirst, false);  // packed siege unpacks first
		return 0;
	}
	u.unit_masks |= umask::kBlowCover | umask::kCoverBlown;  // 0x11000
	if (a != u.angle) unit_set_angle(g, u, a, false);
	o.flags |= orderflag::kFlag80;
	int32_t anim = kCharAttack1, rnd = 1;
	if (u.ptype->unit_flags & 0x2000000u) {
		rnd = 0;
		if (int32_t(find_angle(X - u.x, Y - u.y) - a) >= 0) anim = kCharAttack2;
	}
	unit_set_anim(g, u, anim, 0, rnd);
	if (!g.fire_proj.empty() && g.fire_proj[size_t(u.type)] >= 0) fire_ammo(g, u, -1, -1);
	int32_t sup = -1;
	u.recharging = uint8_t(unit_recharge(g, u, &sup) + 1);
	return 0;
}

}  // namespace ron::sim
