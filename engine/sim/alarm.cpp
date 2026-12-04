// Alarms (see alarm.hpp). Evidence (local, gitignored): re/decomp/ui-orders/Group_action_alarm@0070ec30.c,
// Group_action_alarm_peasant@006fd980.c, Search::valid_filter case FILTER_CAN_GARRISON (vf21.asm).
#include "sim/alarm.hpp"

#include "sim/ai.hpp"
#include "sim/ai_internal.hpp"
#include "sim/game.hpp"
#include "sim/garrison.hpp"
#include "sim/groups.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/spells.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

namespace {

bool is_citizen(const Unit& u) { return u.type == ptype::kPeasants || u.type == ptype::kPeasantsKorean; }

// The unit's current GARRISON actions are dropped (repath + kill_current_order while the action is a GARRISON).
void drop_garrison_actions(Game& g, Unit& u) {
	for (int guard = 0; guard < 64; guard++) {
		const Order* a = get_action(u);
		if (!a || a->type != kGarrison) break;
		repath(g, u);
		kill_current_order(g, u, false);
	}
}

// The citizen garrison size of a unit (+0x2f0, 0 for decoys).
int32_t unit_size(const Unit& u) { return (u.unit_masks & umask::kDecoy) ? 0 : u.ptype->control_cost; }

// Walks the owner's objects over the wcoord circle around city C (ring (radius + 3) / 4), calling f(Object&).
template <class F>
void for_city_objects(Game& g, int32_t who, const City& C, int32_t radius, F f) {
	const Circles& CI = circles();
	const World& w = g.world;
	const int32_t wx = C.x / 0x300, wy = C.y / 0x300;
	const int32_t ring = std::min((radius + 3) / 4, int32_t(CI.radius.size()) - 1);
	for (int32_t i = 0; i < CI.radius[size_t(ring)]; i++) {
		const int32_t cx = wx + CI.x[size_t(i)], cy = wy + CI.y[size_t(i)];
		if (!w.in_w(cx, cy)) continue;
		int32_t co = w.w(cx, cy).down, cw = w.w(cx, cy).down_who;
		for (int guard = 0; co >= 0 && guard < 4096; guard++) {
			Object* ob = g.object(cw, co);
			if (!ob) break;
			const int32_t no = ob->down, nw = ob->down_who;
			if (cw == who && f(*ob)) return;
			co = no;
			cw = nw;
		}
	}
}

void city_alarm(Game& g, int32_t who, int32_t ci) {
	City& C = g.cities[size_t(who)][size_t(ci)];
	Build* center = g.build(who, C.o);
	if (!center) return;
	// The citizen capacity of the city: the city building, then every building of its list that takes citizens.
	const int32_t ct = tribe_can_type(g, who, ptype::kPeasants) ? ptype::kPeasants : get_graft(g, who, ptype::kPeasants);
	int32_t inside = object_num_inside(g, *center, false);
	int32_t limit = get_garrison_limit(g, center->type, who);
	for (int32_t o = center->city_down, guard = 0; o >= 0 && guard < 4096; guard++) {
		Build* b = g.build(who, o);
		if (!b) break;
		if (type_can_garrison(g, g.type(ct), b->type)) {
			inside += object_num_inside(g, *b, false);
			limit += get_garrison_limit(g, b->type, who);
		}
		o = b->city_down;
	}
	const int32_t radius = city_get_radius(g, who, ci);
	Group tmp;
	group_clear(tmp, -1);
	const int32_t ctx = tcoord_of(C.x), cty = tcoord_of(C.y);
	auto take = [&](Unit& u) {
		if (group_add(g, tmp, u.o, who, 0, 0)) inside += unit_size(u);
	};
	// The wcoords of the circle that belong to this city (find_city_at); on each, the owner's citizens on the map
	// within the radius, and the citizens gathering for a gather building standing there (BuildType vslot 0x90:
	// its gatherer list, at any distance).
	const Circles& CI = circles();
	const int32_t wx0 = C.x / 0x300, wy0 = C.y / 0x300;
	const int32_t ring = std::min((radius + 3) / 4, int32_t(CI.radius.size()) - 1);
	for (int32_t i = 0; i < CI.radius[size_t(ring)] && inside < limit; i++) {
		const int32_t cx = wx0 + CI.x[size_t(i)], cy = wy0 + CI.y[size_t(i)];
		if (!g.world.in_w(cx, cy)) continue;
		if (find_city_at(g, cx * 0x300 + 0x180, cy * 0x300 + 0x180, who, -1, 0) != ci) continue;
		int32_t co = g.world.w(cx, cy).down, cw = g.world.w(cx, cy).down_who;
		for (int guard = 0; co >= 0 && guard < 4096 && inside < limit; guard++) {
			Object* ob = g.object(cw, co);
			if (!ob) break;
			const int32_t no = ob->down, nw = ob->down_who;
			if (cw == who) {
				if (ob->is_unit && static_cast<Unit&>(*ob).on_map()) {
					Unit& u = static_cast<Unit&>(*ob);
					if (is_citizen(u) && vector_dist(tcoord_of(u.x) - ctx, tcoord_of(u.y) - cty) <= radius) take(u);
				} else if (!ob->is_unit && is_gather_type(*ob->ptype)) {
					for (int32_t go = static_cast<Build&>(*ob).gather_down, k = 0; go >= 0 && k < 4096 && inside < limit; k++) {
						Unit* gu = g.unit(who, go);
						if (!gu) break;
						if (is_citizen(*gu)) take(*gu);
						go = gu->gather_down;
					}
				}
			}
			co = no;
			cw = nw;
		}
	}
	if (tmp.num == 0) return;
	// action_garrison(city, who, QUEUE_NEW, find another building = 1)
	for (int32_t i = 0; i < tmp.num; i++) {
		Unit* u = g.unit(who, tmp.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		drop_garrison_actions(g, *u);
		if (!type_can_garrison(g, *u->ptype, center->type)) continue;
		add_garrison_order(g, *u, C.o, who, true, kQueueNew);
	}
	C.city_flags |= cityflag::kAlarm;
}

void city_all_clear(Game& g, int32_t who, int32_t ci) {
	City& C = g.cities[size_t(who)][size_t(ci)];
	const int32_t radius = city_get_radius(g, who, ci);
	const int32_t ctx = tcoord_of(C.x), cty = tcoord_of(C.y);
	for_city_objects(g, who, C, radius, [&](Object& ob) {
		if (!ob.alive() || !ob.is_unit) return false;
		Unit& u = static_cast<Unit&>(ob);
		if (!u.on_map() || !is_citizen(u)) return false;
		if (vector_dist(tcoord_of(u.x) - ctx, tcoord_of(u.y) - cty) > radius) return false;
		const Order* a = get_action(u);
		if (a && a->type == kGarrison) {
			repath(g, u);
			kill_current_order(g, u, false);
		}
		return false;
	});
	for (int32_t o = C.o, guard = 0; o >= 0 && guard < 4096; guard++) {
		Build* b = g.build(who, o);
		if (!b) break;
		if (b->flags & objflag::kActive) {
			// The militia inside turn back into citizens at once (SpellType::cast_civilian), then the citizens leave.
			for (int32_t io = b->inside_down, iw = b->inside_down_who, k = 0; io >= 0 && k < 4096; k++) {
				Unit* iu = g.unit(iw, io);
				if (!iu) break;
				if (unit_is(g, *iu, ptype::kMilitia)) cast_civilian(g, io, iw);
				io = iu->inside_down, iw = iu->inside_down_who;
			}
			object_eject_contents(g, *b, 0, ptype::kPeasants, 0);  // eject_contents(0, CITIZENS 0x32, 0, 0)
		}
		o = b->city_down;
	}
	C.city_flags &= uint16_t(~cityflag::kAlarm);
}

}  // namespace

void group_action_alarm_peasant(Game& g, Group& gr) {
	// TODO(scenarios): the ScenarioData::ignore_orders prelude.
	const int32_t who = gr.who;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !is_citizen(*u)) continue;
		const int32_t b = objects_find_building(g, u->x, u->y, search::kFriendly, who, -1, 0x200, filter::kCanGarrison,
		                                        u->o, who);
		if (b < 0) continue;
		drop_garrison_actions(g, *u);
		add_garrison_order(g, *u, b, who, true, kQueueFirst);  // GARRISON {b, who, uid, find = 1}, explicit, in front
		g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
	}
}

void group_action_alarm(Game& g, Group& gr) {
	// TODO(scenarios): the ScenarioData::ignore_orders prelude.
	if (!gr.buildings) {
		group_action_alarm_peasant(g, gr);
		return;
	}
	gr.disband = 0;  // action_begin
	const int32_t who = gr.who;
	g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
	// The first city decides: an alarm turns every selected city's alarm on, an all clear turns them off.
	bool raised = false, cleared = false;
	for (int32_t i = 0; i < gr.num; i++) {
		Build* b = g.build(who, gr.list[size_t(i)]);
		if (!b || !b->alive() || !(b->flags & objflag::kCity) || b->city < 0) continue;
		const int32_t ci = b->city;
		if (size_t(ci) >= g.cities[size_t(who)].size()) continue;
		const City& C = g.cities[size_t(who)][size_t(ci)];
		if (!C.valid()) continue;
		// S_SOUND_ALARM / S_ALL_CLEAR for the console player, on the first city of the command (event 28).
		if (!(C.city_flags & cityflag::kAlarm)) {
			if (cleared) continue;
			if (!raised) game_notice(g, 28, who, 1);
			raised = true;
			city_alarm(g, who, ci);
		} else {
			if (raised) continue;
			if (!cleared) game_notice(g, 28, who, 0);
			cleared = true;
			city_all_clear(g, who, ci);
		}
	}
}

}  // namespace ron::sim
