// Garrisons, ported from the decompiled originals (re/decomp/garrison): UnitTypeData::can_garrison @61d7d0,
// ObjectData::num_inside @646d50, Group::action_garrison @700490 / Unit::add_garrison_order @5e4080 (GARRISON),
// Unit::do_garrison @5e6b80, Unit::action_come_out @5e20b0 (COME_OUT), Group::action_eject_all @710b40 (EJECTALL).
// Entering and leaving (Unit::go_inside, Unit::come_out) are in queues.cpp; garrison arrows in combat_build.
//
// Simplified for now (TODO): Object::eject_contents is a loop of come_out (the original's per-unit placement and the
// "back to work" re-gather are not ported); aircraft at airbases / carriers (strafe orders, can_carry); the
// QUEUE_FIRST insert of action_garrison (treated as QUEUE_NEW); packing siege units before they enter; the city
// branch of do_garrison (assimilation strength check); the "find another building of the city" retry; scholars'
// university bookkeeping in action_come_out; scenario objects that ignore orders.
#include "sim/garrison.hpp"

#include <algorithm>

#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/groups.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

bool unit_adjacent_to(const Game& g, const Unit& u, int32_t ox, int32_t whom);

namespace {

constexpr int32_t kGVillage = 414, kGUniversity = 420, kBarracks = 427, kStable = 428, kAutoPlant = 429, kSiegeFactory = 430,
                  kFactory = 431, kGDock = 432, kTower = 439, kFort = 443;

bool bt_is(const Game& g, int32_t bt, int32_t t) { return bt >= 0 && type_is(g.type(bt), t, false); }

// Mutual allies (or the same leader): the owner may garrison the building.
bool may_use(const Game& g, int32_t who, int32_t whom) {
	return who == whom || (g.leaders[size_t(who)].diplos(whom) == 2 && g.leaders[size_t(whom)].diplos(who) == 2);
}

Unit& captain_of(Game& g, Unit& u) {
	Unit* c = &u;
	for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) {
		Unit* p = g.unit(c->who, c->o_up);
		if (!p) break;
		c = p;
	}
	return *c;
}

}  // namespace

bool type_can_garrison(const Game& g, const Type& T, int32_t bt) {
	const int32_t where = T.where;
	if (T.domain == 1 && ((T.unit_flags & 0x10) || type_is(T, ptype::kCarrier, true))) return false;
	if (T.unit_flags & 0x1800) {  // foot soldiers: forts, towers and cities
		if (bt < 0) return true;
		if (bt_is(g, bt, kFort) || bt_is(g, bt, kTower) || bt_is(g, bt, kGVillage)) return true;
	}
	if (bt < 0) return false;
	if (T.domain == 1) return bt_is(g, bt, kGDock);
	if (bt == where && bt != kGUniversity) return true;
	// The training buildings of the land army take each other's units (patch 4 rules).
	const bool barracks_line = bt == kBarracks || bt == kStable || bt == kAutoPlant;
	if (where == kBarracks) return barracks_line;
	if (where == kStable || where == kAutoPlant) return barracks_line || bt == kSiegeFactory || bt == kFactory;
	if (where == kSiegeFactory || where == kFactory)
		return barracks_line || bt == kSiegeFactory || bt == kFactory || bt_is(g, bt, kFort) || bt_is(g, bt, kGVillage);
	return false;
}

int32_t object_num_inside(const Game& g, const Object& ob, bool count_all) {
	int32_t n = 0;
	int32_t o = ob.inside_down, w = ob.inside_down_who;
	for (int guard = 0; o >= 0 && guard < 2000; guard++) {
		const Object* c = g.object(w, o);
		if (!c) break;
		if (c->is_unit) {
			const Unit& u = static_cast<const Unit&>(*c);
			if (u.o_up < 0) {  // captains
				if (count_all) n++;
				else if (u.ptype->unit_flags & 0x4000000) n++;  // government heroes count 1
				else if (!(u.unit_masks & umask::kDecoy)) n += u.ptype->control_cost;
			}
		}
		o = c->inside_down;
		w = c->inside_down_who;
	}
	return n;
}

bool garrison_has_room(const Game& g, const Build& b, const Unit& u) {
	const int32_t limit = get_garrison_limit(g, b.type, b.who);
	const int32_t size = (u.unit_masks & umask::kDecoy) ? 0 : u.ptype->control_cost;
	return object_num_inside(g, b, false) + size <= limit;
}

void add_garrison_order(Game& g, Unit& u, int32_t ox, int32_t whom, bool find, QueuePos q) {
	if (q == kQueueNew) {
		u.unit_masks &= ~umask::kMultimove;
		close_orders(g, u, false);
		update_action(g, u);
	}
	Order o;
	o.type = kGarrison;
	o.ox = ox;
	o.whom = whom;
	const Object* t = ox >= 0 && whom >= 0 ? g.object(whom, ox) : nullptr;
	o.uid = t ? t->uid : 0xffff;
	o.goto_build = find ? 1 : 0;  // the "find another building" flag (+0x14)
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	update_action(g, u);
}

void group_action_garrison(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q) {
	const int32_t who = gr.who;
	if (whom < 0 || whom >= kNumLeaders || !may_use(g, who, whom)) return;
	Build* b = g.build(whom, ox);
	if (!b || !b->alive()) return;
	if (get_garrison_limit(g, b->type, b->who) == 0) return;  // TODO(aircraft): airbases (type is 0x... check)
	if (is_unassimilated(g, *b)) return;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		if (u->ptype->domain == 2 && !(u->ptype->unit_flags & 0x20)) continue;
		if (action_type(*u) == kGarrison) {
			repath(g, *u);
			kill_current_order(g, *u, false);
		}
		if (!type_can_garrison(g, *u->ptype, b->type)) continue;
		add_garrison_order(g, *u, ox, whom, false, q == kQueueFirst ? kQueueNew : q);
	}
}

int32_t do_garrison(Game& g, Unit& u, Order& ord) {
	const int32_t ox = ord.ox, whom = ord.whom;
	Build* b = (ox >= 0 && whom >= 0) ? g.build(whom, ox) : nullptr;
	auto fail = [&]() {
		kill_current_order(g, u, false);
		return 0;
	};
	if (!b || !b->alive() || !(b->flags & objflag::kActive)) return fail();
	if (!may_use(g, u.who, whom)) return fail();
	if (get_garrison_limit(g, b->type, b->who) == 0 || !type_can_garrison(g, *u.ptype, b->type)) return fail();
	if (!unit_adjacent_to(g, u, ox, whom)) {
		// Walk to a free spot at the foot of the building (radius from its footprint; forts further out).
		const Type& BT = *b->ptype;
		const int32_t half = std::min(BT.x_size, BT.y_size) * 0x60;
		int32_t r0 = half + 0x30, r1 = -1;
		if (type_is(BT, kFort, false)) r0 = half + 0x1b0, r1 = half + 0x330;
		int32_t sx = 0, sy = 0;
		const uint32_t ang = find_angle(u.x - b->x, u.y - b->y);
		if (find_nearby_spot(g, *u.ptype, b->x, b->y, &sx, &sy, r0, r1, 0, ang, kFilterNotMe, u.o, u.who, 0, 0, -1, 0, -1) != 0 &&
		    find_nearby_spot(g, *u.ptype, b->x, b->y, &sx, &sy, r0, r1, 0, ang, kFilterNotMe, u.o, u.who, 1, 0, -1, 0, -1) != 0)
			return fail();
		add_move_order(g, u, sx, sy, 1, false, kQueueFirst, false, -1, -1);
		return 0;
	}
	// At the building: in if there is room and it does not stand in hostile territory.
	if (!garrison_has_room(g, *b, u)) return fail();  // TODO: retry another garrison building of the city
	const int32_t wx = wcoord_of(b->x), wy = wcoord_of(b->y);
	const int32_t terr = (wx >= 0 && wy >= 0 && wx < g.world.xs && wy < g.world.ys) ? g.world.w(wx, wy).who : -1;
	if (terr >= 0 && terr != whom && !is_ally(g, whom, terr)) return fail();
	Unit& c = captain_of(g, u);
	unit_go_inside(g, c, ox, whom);
	kill_current_order(g, c, false);  // Unit::kill_garrison_order
	return 0;
}

void unit_action_come_out(Game& g, Unit& u) {
	// Unit::action_come_out: TODO the scholars' university bookkeeping (leader flag recompute, gatherer swap).
	unit_come_out(g, u, 0);
}

void object_eject_contents(Game& g, Object& ob) {
	// Object::eject_contents (simplified): every captain inside comes out.
	for (int guard = 0; ob.inside_down >= 0 && guard < 2000; guard++) {
		Object* c = g.object(ob.inside_down_who, ob.inside_down);
		if (!c || !c->is_unit) break;
		Unit& u = captain_of(g, static_cast<Unit&>(*c));
		const int32_t before = ob.inside_down;
		unit_come_out(g, u, 0);
		if (ob.inside_down == before) break;  // could not get out
	}
}

void group_action_eject_all(Game& g, Group& gr, int32_t back_to_work, int32_t who, int32_t eject_o, int32_t eject_who) {
	(void)back_to_work;  // TODO: back_to_work re-gathers ejected workers
	if ((eject_who < 0 && who == gr.who) || who < 0) {
		for (int32_t i = gr.num - 1; i >= 0; i--) {
			Object* ob = g.object(gr.who, gr.list[size_t(i)]);
			if (!ob || !ob->alive() || object_num_inside(g, *ob, true) <= 0) continue;
			object_eject_contents(g, *ob);
		}
	} else if (eject_o >= 0) {
		// One container: its units of leader `who` come out.
		Object* ob = g.object(eject_who, eject_o);
		if (!ob || !ob->alive()) return;
		for (int guard = 0; guard < 2000; guard++) {
			int32_t o = ob->inside_down, w = ob->inside_down_who;
			Unit* found = nullptr;
			while (o >= 0) {
				Object* c = g.object(w, o);
				if (!c) break;
				if (w == who && c->is_unit) {
					found = static_cast<Unit*>(c);
					break;
				}
				o = c->inside_down;
				w = c->inside_down_who;
			}
			if (!found) break;
			unit_come_out(g, *found, 0);
		}
	}
}

}  // namespace ron::sim
