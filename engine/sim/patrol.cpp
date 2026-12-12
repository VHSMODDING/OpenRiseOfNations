// Ground patrols and unit masks (see patrol.hpp). Evidence (local, gitignored): re/decomp/ui-orders/
// Group_action_patrol@007030c0.c, Unit_add_patrol_order@005e4560.c, Unit_do_patrol@005f1910.c,
// Group_action_unitmask@006fcb90.c.
#include "sim/patrol.hpp"

#include "sim/air.hpp"
#include "sim/combat.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/orders.hpp"
#include "sim/pathfinder.hpp"
#include "sim/production.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

void add_patrol_order(Game& g, Unit& u, int32_t ux1, int32_t uy1, int32_t ux2, int32_t uy2, int32_t id, int32_t slot,
                      int32_t leader_o, int32_t leader_who, QueuePos q) {
	Order o;
	o.type = kGroupPatrol;
	o.oxx = leader_o, o.whose = leader_who, o.id = id, o.in_group = slot;
	o.wp_x = {ux1 * 0x30 + 0x18, ux2 * 0x30 + 0x18};
	o.wp_y = {uy1 * 0x30 + 0x18, uy2 * 0x30 + 0x18};
	o.wp_index = 0;
	o.flags |= orderflag::kExplicit;
	// QUEUE_NEW: clear the unit's orders first (add_order's preamble); QUEUE_FIRST: the new order goes in front.
	add_order(g, u, o, q);
}

// Unit::update_patrol_order @5e35e0 with id -1: the unit's first GROUP_PATROL order, or null.
static Order* find_patrol_order(Unit& u) {
	for (Order& o : u.orders)
		if (o.type == kGroupPatrol) return &o;
	return nullptr;
}

void group_action_patrol(Game& g, Group& gr, int32_t x, int32_t y, QueuePos q) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // vfunc +0x14 action_begin
	const World& w = g.world;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x >= w.xs * 0x300) x = w.xs * 0x300 - 1;
	if (y >= w.ys * 0x300) y = w.ys * 0x300 - 1;
	const QueuePos qq = q == kQueueFirst ? kQueueNew : q;
	if (gr.buildings) return;
	gr.form = -1;
	if (gr.num < 1) return;
	const int32_t li = group_find_leader(g, gr);
	if (li < 0) return;
	const int32_t who = gr.who;
	const int32_t lo = gr.list[size_t(li)];
	Unit* L = g.unit(who, lo);
	if (!L) return;
	// GroupData::count(COUNT_DOMAIN, 4): any live plane in the group also sends it to action_air_patrol.
	bool planes = unit_is_plane(*L);
	for (int32_t i = 0; !planes && i < gr.num; i++) {
		const Unit* m = g.unit(who, gr.list[size_t(i)]);
		planes = m && m->alive() && unit_is_plane(*m);
	}
	if (planes) {
		group_action_launch_patrol(g, gr, x, y, qq);  // action_air_patrol
		return;
	}
	int32_t fx = L->x, fy = L->y;
	bool append = false;
	if (qq == kQueueLast) {
		// QUEUE_LAST: the patrol starts where the group's queued orders end (get_loc_to); when the leader already
		// patrols, each member's patrol gets (x, y) as one more waypoint instead.
		if (group_get_loc_to(g, gr, &fx, &fy) != 0) return;
		append = find_patrol_order(*L) != nullptr;
	} else if (group_get_loc(g, gr, &fx, &fy) != 0) {
		return;
	}
	const int32_t id = (gr.id + g.frame * 10) * 100 + gr.order_num;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(who, gr.list[size_t(i)]);
		if (!ob || !ob->alive() || !ob->is_unit) continue;
		Unit& u = *static_cast<Unit*>(ob);
		if (!u.on_map()) {
			if (u.ptype->unit_flags & 0x20) add_move_order(g, u, x, y, 1, false, kQueueNew, true, -1, -1);
			continue;
		}
		if (unit_is_plane(u) || unit_is_busy(u)) continue;
		if (append) {
			if (Order* po = find_patrol_order(u)) {
				po->wp_x.push_back(x);
				po->wp_y.push_back(y);
				continue;
			}
		}
		add_patrol_order(g, u, fx / 0x30, fy / 0x30, x / 0x30, y / 0x30, id, i, lo, who, qq);
	}
	gr.order_num++;
}

int32_t do_patrol(Game& g, Unit& u, Order& o) {
	if (o.wp_x.empty()) {
		kill_current_order(g, u, false);
		return 0;
	}
	if (u.group < 0) {
		// No group: an ATTACK_TO order to the next waypoint, in front of the patrol.
		int32_t k = o.wp_index + 1;
		if (k >= int32_t(o.wp_x.size())) k = 0;
		o.wp_index = k;
		const int32_t ux = o.wp_x[size_t(k)] / 0x30, uy = o.wp_y[size_t(k)] / 0x30;
		const uint32_t a = find_angle(o.wp_x[size_t(k)] - u.x, o.wp_y[size_t(k)] - u.y);
		Order m;
		m.type = kAttackTo;
		m.x = ux * 0x30 + 0x18, m.y = uy * 0x30 + 0x18, m.angle = a;
		m.dest_x = m.x, m.dest_y = m.y, m.last_x = -1, m.last_y = -1;
		m.off_x = int16_t(m.x % 0x300), m.off_y = int16_t(m.y % 0x300);
		m.orig_x = -1, m.orig_y = -1;
		add_order(g, u, m, kQueueFirst);
	} else if (o.oxx == u.o && o.whose == u.who) {
		// The leader: walk the whole group to the next waypoint (attack-move), in front of the patrol.
		int32_t k = o.wp_index + 1;
		if (k >= int32_t(o.wp_x.size())) k = 0;
		o.wp_index = k;
		const int32_t wx = o.wp_x[size_t(k)], wy = o.wp_y[size_t(k)];
		group_action_move_to(g, g.groups.g[size_t(u.group)], wx, wy, kQueueFirst, false, 0, kAttackTo, 0, -1, -1, 0);
	} else {
		unit_set_anim(g, u, kCharDefault, 0, 1);
	}
	// A carrier (type 0x15f) with planes inside scrambles them (Group::action_scramble over the carrier alone).
	if (u.inside_down >= 0 && unit_is(g, u, ptype::kCarrier, true)) action_scramble(g, u);
	return 0;
}

void group_redo_patrol_order(Game& g, Group& gr, const Order& saved) {
	group_normalize(g, gr);
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(gr.who, gr.list[size_t(i)]);
		if (!ob || !ob->alive() || !ob->is_unit) continue;
		Unit& u = *static_cast<Unit*>(ob);
		if (!u.on_map() || unit_is_plane(u) || (u.ptype->obj_masks & 0x8000000u)) continue;  // OBJMASK_MISSILE
		Order o = saved;
		o.flags |= orderflag::kExplicit;
		add_order(g, u, o, kQueueLast);
	}
}

void group_action_unitmask(Game& g, Group& gr, uint32_t mask, int32_t set) {
	if (gr.buildings) return;
	bool on = mask != 0x40000;
	(void)set;  // the original ignores `set`: the first member's state decides (toggle)
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(gr.who, gr.list[size_t(i)]);
		if (!ob || !ob->alive() || !ob->is_unit) continue;  // vfunc +8 is_valid_unit
		Unit& u = *static_cast<Unit*>(ob);
		if (mask == umask::kAutoExplore && unit_is_plane(u)) continue;
		const bool turn_on = (u.unit_masks & mask) == 0 && on;
		if (turn_on) u.unit_masks |= mask;
		else u.unit_masks &= ~mask;
		on = turn_on;
		if (mask == umask::kAutoExplore) {
			u.flags |= objflag::kNewThink;
			clear_orders(g, u);  // MULTIMOVE off, path cleared, close_orders, clear_partial_path, update_action
		}
	}
}

}  // namespace ron::sim
