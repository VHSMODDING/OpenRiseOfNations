// Amphibious transport (see transport.hpp).
#include "sim/transport.hpp"

#include "sim/ai.hpp"

#include "sim/combat.hpp"
#include "sim/combat_internal.hpp"
#include "sim/garrison.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/search.hpp"
#include "sim/spells.hpp"

namespace ron::sim {

namespace {

constexpr int32_t kMerchantFleet = 0x13e;

Unit* chain_next(Game& g, const Unit& u) {
	if (u.o_down < 0) return nullptr;
	Unit* d = g.unit(u.who, u.o_down);
	return d && d->alive() ? d : nullptr;
}

bool is_caravan(const Unit& u) { return type_is(*u.ptype, ptype::kCara, false); }

// Move every order of `from` to the end of `to`'s list, then the path in the same order (the original inverts the
// source stack and pops it onto the destination).
void move_orders_and_path(Game& g, Unit& from, Unit& to) {
	while (!from.orders.empty()) {
		to.orders.push_back(from.orders.front());
		from.orders.pop_front();
	}
	update_action(g, to);
	for (const PathData& p : from.path) to.path.push_back(p);
	from.path.clear();
}

}  // namespace

int32_t unit_total_damage(const Game& g, const Unit& u0) {
	// From the captain: own damage, plus the followers' (recursively), plus the dead followers' share of the
	// captain's hits; whole hit points from the summed sixteenths.
	const Unit* u = &u0;
	for (int guard = 0; u->o_up >= 0 && guard < 64; guard++) {
		const Unit* p = g.unit(u->who, u->o_up);
		if (!p) break;
		u = p;
	}
	int32_t dmg = 0, frac = 0;
	for (const Unit* c = u; c;) {
		dmg += c->damage;
		frac += c->damage_frac;
		const Unit* d = c->o_down >= 0 ? g.unit(c->who, c->o_down) : nullptr;
		c = d && d->alive() ? d : nullptr;
	}
	const int32_t hits = obj_hits(g, *u), us = u->ptype->uber_size > 0 ? u->ptype->uber_size : 1;
	dmg += ((us - unit_curr_uber_size(g, *u, true)) * hits) / us;
	if (frac > 0xf) dmg += frac >> 4;
	return dmg;
}

void unit_same_damage(Game& g, Unit& self, int32_t ox, int32_t whom) {
	Unit* tail = &self;
	for (Unit* n = chain_next(g, *tail); n; n = chain_next(g, *tail)) tail = n;
	const Unit* other = g.unit(whom, ox);
	if (!other) return;
	const int32_t hits = obj_hits(g, *tail);
	const int32_t us = tail->ptype->uber_size > 0 ? tail->ptype->uber_size : 1;
	const int32_t per = hits / us;
	const int32_t own = unit_total_damage(g, *tail);
	int32_t r = hits > 0 ? (own << 8) / hits : 0;
	const int32_t oh = obj_hits(g, *other);
	const int32_t ro = oh > 0 ? (unit_total_damage(g, *other) << 8) / oh : 0;
	if (ro > r) r = ro;
	int32_t d = (hits * r) / 256 - own;  // (x + (x >> 31 & 0xff)) >> 8: rounds toward zero
	if (d <= 0) return;
	// From the chain's end upward: followers die while the extra damage covers them, the captain keeps at least 1.
	for (Unit* c = tail; c && c->alive();) {
		if (c->o_up < 0) {
			const int32_t room = obj_hits(g, *c) - unit_total_damage(g, *c) - 1;
			c->damage = d < room ? d : room;
			return;
		}
		Unit* up = g.unit(c->who, c->o_up);
		if (d < per) {
			c->damage = d;
			return;
		}
		object_die(g, *c, 0, -1, 0.0f);
		d -= per;
		if (d == 0) return;
		c = up;
	}
}

void unit_reset_move_orders(Unit& u) {
	for (Order& o : u.orders)
		if (order_is_move(o.type)) o.orig_x = o.x, o.orig_y = o.y;
}

bool transport_check_location(Game& g, Unit& u, int32_t tx, int32_t ty) {
	if (!unit_can_transport(u)) return false;
	const World& w = g.world;
	if (!w.in_t(tx, ty)) return false;
	const bool water = (w.t(tx, ty) & tmask::kMedium) == tmask::kWater;
	const int32_t dom = u.ptype->domain;
	if (dom == 0 && water) {
		add_cast_order(g, u, -1, -1, -1, -1, kSpellTransport, kQueueFirst, false);
		return true;
	}
	if (dom == 1 && !water) {
		transport_unload(g, u);
		if (u.alive() && object_num_inside(g, u, true) == 0) object_die(g, u, 0, -1, 0.0f);
		return true;
	}
	return false;
}

bool transport_can_start(Game& g, const Unit& u) {
	const int32_t t = current_upgrade(g, u.who, ptype::kTransportBarge) >= 0 ? current_upgrade(g, u.who, ptype::kTransportBarge)
	                                                                          : ptype::kTransportBarge;
	int32_t sx = 0, sy = 0;
	return find_nearby_spot(g, g.type(t), u.x, u.y, &sx, &sy, 0, RON_K(g, "unit_board_distance"), 0, 0x55555555u,
	                        kFilterNotMe, -1, -1, 0, 0, -1, 0, -1) == 0;
}

void cast_transport(Game& g, int32_t o, int32_t who) {
	Unit* up = g.unit(who, o);
	if (!up || !up->alive() || !up->on_map()) return;
	if (up->ptype->domain == 2 || up->ptype->domain == 1) return;
	const bool cara = is_caravan(*up);
	int32_t T = current_upgrade(g, who, cara ? kMerchantFleet : ptype::kTransportBarge);
	if (T < 0) T = cara ? kMerchantFleet : ptype::kTransportBarge;
	int32_t sx = 0, sy = 0;
	if (find_nearby_spot(g, g.type(T), up->x, up->y, &sx, &sy, 0, RON_K(g, "unit_board_distance"), 0, 0x55555555u,
	                     kFilterNotMe, -1, -1, 0, 0, -1, 0, -1) != 0) {
		return;  // (S_NOT_NEAR_OCEAN_FOR_TRANSPORT for the console)
	}
	const int32_t bo = init_unit(g, who, T, up->x, up->y);
	if (bo < 0) return;
	Unit& u = *g.unit(who, o);  // (init_unit may grow the slot list)
	Unit& boat = *g.unit(who, bo);
	// (S_TRANSPORTLOAD when on screen and seen.) Marines (is 0x77) make it a marine barge: unit_masks2 0x200, then
	// update_hits (vslot 0x15c: + americans_marine_hp_bonus) and update_speed (its marine term is still a TODO there).
	if (unit_is(g, u, 0x77)) {
		boat.unit_masks2 |= umask2::kMarineBarge;
		boat.myhits += RON_K(g, "americans_marine_hp_bonus");  // update_hits(0) (other terms TODO)
		update_speed(g, boat);
	}
	unit_same_damage(g, boat, o, who);
	unit_set_new_location(g, boat, sx, sy, true, true);
	unit_set_angle(g, boat, u.angle, true);
	if (cara) {
		boat.cara = u.cara;
		if (u.cara >= 0 && size_t(u.cara) < g.caravans[size_t(who)].size()) g.caravans[size_t(who)][size_t(u.cara)].o = int16_t(bo);
		if (u.unit_masks & 0x200) boat.unit_masks |= 0x200;
		else boat.unit_masks &= ~0x200u;
	}
	move_orders_and_path(g, u, boat);
	kill_current_order(g, boat, false);  // the boat-transform cast order
	boat.unit_masks |= umask::kCanTransport;
	if (!boat.path.empty()) {
		PathData& top = boat.path.back();
		if (g.world.get_tregion(tcoord_of(top.x), tcoord_of(top.y)) == g.world.get_tregion(tcoord_of(sx), tcoord_of(sy)))
			top.flags &= ~pathflag::kTransport;
	}
	clear_orders(g, u);
	// (The console selection and hot units switch to the barge: presentation.)
	unit_go_inside(g, u, bo, who);
}

void transport_unload(Game& g, Unit& boat) {
	const Leader& L = g.leaders[size_t(boat.who)];
	for (int guard = 0; boat.inside_down >= 0 && guard < 64; guard++) {
		Unit* c = g.unit(boat.inside_down_who, boat.inside_down);
		if (!c) break;
		while (c->o_up >= 0) {
			Unit* p = g.unit(c->who, c->o_up);
			if (!p) break;
			c = p;
		}
		Unit& u = *c;
		clear_orders(g, u);
		if (unit_come_out(g, u, 0) != 0) break;  // no room on land: stays inside
		// (S_TRANSPORTUNLOAD when on screen and seen.)
		unit_same_damage(g, u, boat.o, boat.who);
		if (is_caravan(boat)) {
			u.cara = boat.cara;
			if (boat.cara >= 0 && size_t(boat.cara) < g.caravans[size_t(boat.who)].size())
				g.caravans[size_t(boat.who)][size_t(boat.cara)].o = u.o;
			boat.cara = -1;
			if (boat.unit_masks & 0x200) u.unit_masks |= 0x200;
			else u.unit_masks &= ~0x200u;
		}
		if (u.ptype->uber_size == 1) {
			move_orders_and_path(g, boat, u);
			if (!u.path.empty()) u.path.back().flags &= ~pathflag::kTransport;
		} else {
			unit_reset_move_orders(boat);
			if (!(u.unit_masks & umask::kAiControl) || object_get_army(g, u) < 0) {
				Group tmp;
				group_clear(tmp, -1);
				group_add(g, tmp, boat.o, boat.who, 0, 0);
				std::vector<Order> saved = group_set_up_insert(g, tmp);
				group_kill(g, tmp, boat.o, boat.who, 0, 0);
				group_add(g, tmp, u.o, u.who, 0, 0);
				const int32_t id = groups_push_group(g, u.who, tmp, 1);
				if (id >= 0) group_finish_insert(g, g.groups.g[size_t(id)], saved);
			}
		}
		if (unit_transport_type(u) <= leader_transport_level(L) &&
		    (!type_is(*u.ptype, ptype::kScout, false) || (L.options_flags & 2)))
			u.unit_masks |= umask::kCanTransport;
		// (The console selection and hot units switch back to the unit: presentation.)
	}
}

void group_action_set_transport(Game& g, Group& gr, int32_t flag) {
	// (ScenarioData::ignore_orders and the group's vfunc +0x14 refresh as in the other group actions.)
	if (gr.buildings) return;
	const bool on = flag != 0 && leader_transport_level(g.leaders[size_t(gr.who)]) != 0;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(gr.who, gr.list[size_t(i)]);
		if (!ob || !ob->alive() || !ob->is_unit) continue;
		Unit& u = *static_cast<Unit*>(ob);
		if (!unit_can_ever_transport(g, u)) continue;
		if (on) u.unit_masks |= umask::kCanTransport;
		else u.unit_masks &= ~umask::kCanTransport;
	}
}

bool units_can_transport(const Game& g, int32_t who, const std::vector<int32_t>& objs) {
	bool any = false;
	for (int32_t o : objs) {
		const Unit* u = g.unit(who, o);
		if (!u || !u->alive()) continue;
		if (!unit_can_transport(*u)) return false;
		any = true;
	}
	return any;
}

bool group_can_transport(const Game& g, const Group& gr) {
	if (gr.buildings) return false;
	std::vector<int32_t> objs(gr.list.begin(), gr.list.begin() + gr.num);
	return units_can_transport(g, gr.who, objs);
}

}  // namespace ron::sim
