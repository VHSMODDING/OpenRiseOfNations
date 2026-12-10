// Garrisons, ported from the decompiled originals (re/decomp/garrison): UnitTypeData::can_garrison @61d7d0,
// ObjectData::num_inside @646d50, Group::action_garrison @700490 / Unit::add_garrison_order @5e4080 (GARRISON),
// Unit::do_garrison @5e6b80, Unit::action_come_out @5e20b0 (COME_OUT), Group::action_eject_all @710b40 (EJECTALL).
// Entering and leaving (Unit::go_inside, Unit::come_out) are in queues.cpp; garrison arrows in combat_build.
//
// Object::eject_contents's capture branch (citizens of a destroyed building becoming militia or walking to another city)
// is ported, though no call reaches it outside the editor: every kill call ejects everyone, which a building defers.
// The transport tail of eject_contents (barge unloading: damage, caravan, orders / path or group hand-over) is
// transport.cpp's transport_unload; its unload sound is presentation (not played).
// Not modelled: UnitData::is_entering_or_exiting (transport boarding orders, which the port does not create) and the
// presentation of do_garrison (Options::rebuild, the names in the 0x12070 line).
#include "sim/garrison.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "sim/ai.hpp"
#include "sim/air.hpp"
#include "sim/combat.hpp"
#include "sim/economy.hpp"
#include "sim/pathfinder.hpp"
#include "sim/spells.hpp"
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

// ObjectData::get_inside @651a80: the outermost container (o, *who) of a carried unit, -1 when on the map.
int32_t outer_container(const Game& g, const Unit& u, int32_t* who) {
	*who = -1;
	if (u.inside_up < 0) return -1;
	int32_t w = u.inside_up_who, o = u.inside_up;
	for (const Object* c = g.object(w, o); c && c->is_unit;) {
		const Unit& cu = static_cast<const Unit&>(*c);
		if (cu.inside_up < 0) break;
		w = cu.inside_up_who, o = cu.inside_up;
		c = g.object(w, o);
	}
	*who = w;
	return o;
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

void add_garrison_order(Game& g, Unit& u, int32_t ox, int32_t whom, bool find, QueuePos q, bool expl) {
	if (q == kQueueNew) {
		u.unit_masks &= ~umask::kMultimove;
		u.queue_time = 0;
		close_orders(g, u, false);
		clear_partial_path(u);
		update_action(g, u);
	}
	Order o;
	o.type = kGarrison;
	o.ox = ox;
	o.whom = whom;
	const Object* t = ox >= 0 && whom >= 0 ? g.object(whom, ox) : nullptr;
	o.uid = t ? t->uid : 0xffff;
	o.goto_build = find ? 1 : 0;  // the "find another building" flag (+0x14)
	if (expl) o.flags |= orderflag::kExplicit;
	add_order(g, u, o, q == kQueueFirst ? kQueueFirst : kQueueLast);
	update_action(g, u);
}

// The garrison limit test of Group::action_garrison / do_garrison: get_garrison_limit, and an airbase (limit 0)
// still takes the group (its helicopters land there through do_garrison's air branch).
static bool takes_garrison(const Game& g, const Build& b) {
	return get_garrison_limit(g, b.type, b.who) != 0 || type_is(*b.ptype, ptype::kAirbase, false);
}

void group_action_garrison(Game& g, Group& gr, int32_t ox, int32_t whom, QueuePos q, int32_t find) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // action_begin
	if (q == kQueueFirst) {
		// The insert pattern: the explicit orders are saved, the group halts, garrisons (QUEUE_NEW) and re-issues them.
		std::vector<Order> saved = group_set_up_insert(g, gr);
		group_action_halt(g, gr, 0);
		group_action_garrison(g, gr, ox, whom, kQueueNew, 0);
		group_finish_insert(g, gr, saved);
		return;
	}
	const int32_t who = gr.who;
	gr.form = -1;
	if (whom < 0 || whom >= kNumLeaders) return;
	if (!may_use(g, who, whom)) {
		game_message(g, who, 0x84e4, kMsgFeedback, "INVALID_ORDER");  // "Can't garrison in enemy buildings!"
		return;
	}
	Build* b = g.build(whom, ox);
	if (!b || !b->alive()) return;
	if (!takes_garrison(g, *b)) return;
	if (is_unassimilated(g, *b)) {
		game_message(g, who, 0x84f8, kMsgFeedback, "INVALID_ORDER");  // "Can't garrison until city is assimilated!"
		return;
	}
	int32_t dest = -1;  // (kept from one member to the next, as the original's local)
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		if (u->ptype->domain == 2 && !(u->ptype->unit_flags & 0x20)) continue;  // planes (helicopters may)
		// (UnitData::is_entering_or_exiting: transport boarding orders, never true here.)
		if (action_type(*u) == kGarrison) {
			repath(g, *u);
			kill_current_order(g, *u, false);
		}
		if (!type_can_garrison(g, *u->ptype, b->type)) continue;
		if (find) dest = find_garrison_build(g, *u, b->city, whom);
		if (dest < 0) dest = ox;
		QueuePos uq = q;
		if (q == kQueueNew) {
			if (g.editor) {
				// The editor puts the unit straight in when there is room.
				Build* d = g.build(whom, dest);
				if (d && object_num_inside(g, *d, false) + ((u->unit_masks & umask::kDecoy) ? 0 : u->ptype->control_cost) <=
				             get_garrison_limit(g, d->type, d->who))
					unit_go_inside(g, *u, dest, whom);
				continue;
			}
			if (u->ptype->type >= 50 && u->ptype->type <= 53) {  // ObjectData::is_worker
				uq = kQueueFirst;  // citizens and scholars go in ahead of their work
			} else if ((u->ptype->unit_flags2 & utflag2::kPacker) && (unit_is_packing(*u) || unit_is_unpacking(*u))) {
				// Siege units in the middle of (un)packing: an unpacking one starts over; a packing one keeps only its
				// last order (the pack cast) and garrisons after it.
				if (unit_is_unpacking(*u)) {
					uq = kQueueNew;
				} else {
					if (!u->orders.empty()) {
						Order last = u->orders.back();
						clear_orders(g, *u);
						u->orders.push_back(last);
						update_action(g, *u);
					}
					uq = kQueueLast;
				}
			}
		}
		add_garrison_order(g, *u, dest, whom, find != 0, uq, true);
	}
}

int32_t find_garrison_build(const Game& g, const Unit& u, int32_t city, int32_t whom) {
	// Unit::find_garrison_build @605040: the nearest active building of the city with room that the unit may enter.
	if (city < 0 || size_t(city) >= g.cities[size_t(whom)].size()) return -1;
	const City& C = g.cities[size_t(whom)][size_t(city)];
	if (!C.valid()) return -1;
	int32_t best = -1, best_d = 99999999;
	for (int32_t o = C.o, guard = 0; o >= 0 && guard < 4096; guard++) {
		const Build* b = g.build(whom, o);
		if (!b) break;
		if (b->alive() && (b->flags & objflag::kActive) && garrison_has_room(g, *b, u) &&
		    type_can_garrison(g, *u.ptype, b->type)) {
			const int32_t d = vector_dist(u.x - b->x, u.y - b->y);
			if (d < best_d) best = o, best_d = d;
		}
		o = b->city_down;
	}
	return best;
}

int32_t do_garrison(Game& g, Unit& u, Order& ord) {
	const int32_t ox = ord.ox, whom = ord.whom;
	Build* b = (ox >= 0 && whom >= 0) ? g.build(whom, ox) : nullptr;
	auto fail = [&]() {
		kill_current_order(g, u, false);
		return 0;
	};
	// A helicopter sent to an airbase lands there as aircraft do (a return STRAFE to that base, in front); a full base
	// sends it to the building's foot with the feedback line 0x12034.
	if ((u.ptype->unit_flags & 0x20) && b && type_is(*b->ptype, ptype::kAirbase, false)) {
		if (!can_carry_plane(g, *b, u)) {
			kill_current_order(g, u, false);
			add_move_order(g, u, b->x, b->y, 1, false, kQueueFirst, false, -1, -1);
			order_feedback(g, u.who, 0x12034);
			return 0;
		}
		kill_current_order(g, u, false);
		add_strafe_order(g, u, -1, -1, kQueueFirst, ox, whom, true, true);  // (started +0x3c = 1: set for a return)
		return 0;
	}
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
	// A city takes units only once assimilated and while above a tenth of its hit points (feedback lines 0x12048 /
	// 0x1205c for the unit's owner).
	if (b->flags & objflag::kCity) {
		const City* C = b->city >= 0 && size_t(b->city) < g.cities[size_t(whom)].size() ? &g.cities[size_t(whom)][size_t(b->city)] : nullptr;
		if (!C || C->race != whom) {
			order_feedback(g, u.who, 0x12048);
			return fail();
		}
		if (obj_hits(g, *b) / 10 > obj_hits(g, *b) - b->damage) {
			order_feedback(g, u.who, 0x1205c);
			return fail();
		}
	}
	// At the building: in if there is room and it does not stand in hostile territory.
	if (!garrison_has_room(g, *b, u)) {
		// Full: an order that may look further (find, +0x14) goes to the nearest building of the same city with room.
		if (ord.goto_build && b->city >= 0 && size_t(b->city) < g.cities[size_t(whom)].size() &&
		    g.cities[size_t(whom)][size_t(b->city)].valid()) {
			const int32_t nb = find_garrison_build(g, u, b->city, whom);
			if (nb >= 0) {
				const bool expl = (ord.flags & orderflag::kExplicit) != 0;
				kill_current_order(g, u, false);
				add_garrison_order(g, u, nb, whom, true, kQueueFirst, expl);
				return 0;
			}
		}
		order_feedback(g, u.who, 0x12070);  // "$1 cannot fit in $2" (names: presentation)
		return fail();
	}
	const int32_t wx = wcoord_of(b->x), wy = wcoord_of(b->y);
	const int32_t terr = (wx >= 0 && wy >= 0 && wx < g.world.xs && wy < g.world.ys) ? g.world.w(wx, wy).who : -1;
	if (terr >= 0 && terr != whom && !is_ally(g, whom, terr)) {
		order_feedback(g, u.who, 0x12084);
		return fail();
	}
	Unit& c = captain_of(g, u);
	unit_go_inside(g, c, ox, whom);
	kill_current_order(g, c, false);  // Unit::kill_garrison_order
	return 0;
}

void unit_action_come_out(Game& g, Unit& u) {
	// Unit::action_come_out @5e20b0: the orders are dropped; a scholar leaving its own university marks the leader for a
	// recompute and hands its animation clock (guy 0 cur_time / cur_anim) down the scholars inside after it, each
	// passing its own on (a rotation along the inside chain; the guys' +0xd0 render field is not kept here).
	u.unit_masks &= ~umask::kMultimove;
	u.queue_time = 0;
	close_orders(g, u, false);
	clear_partial_path(u);
	update_action(g, u);
	int32_t bw = -1;
	const int32_t bo = outer_container(g, u, &bw);
	if (bo >= 0 && (u.ptype->type == 0x34 || u.ptype->type == 0x35) && bw == u.who) {
		const Object* in = g.object(bw, bo);
		if (in && !in->is_unit && type_is(*in->ptype, kGUniversity, false)) {
			g.leaders[size_t(u.who)].flags |= leaderflag::kRecompute;
			if (!u.guys.empty()) {
				uint32_t t = u.guys[0].cur_time;
				int8_t a = u.guys[0].cur_anim;
				for (Object* c = &u; c->inside_down >= 0;) {
					Object* n = g.object(c->inside_down_who, c->inside_down);
					if (!n) break;
					c = n;
					if (!c->is_unit || !(c->type == 0x34 || c->type == 0x35)) continue;
					Unit& s = static_cast<Unit&>(*c);
					if (s.guys.empty()) continue;
					std::swap(s.guys[0].cur_time, t);
					std::swap(s.guys[0].cur_anim, a);
				}
			}
		}
	}
	unit_come_out(g, u, 0);
}

// ObjectData::can_carry(AIR): airbases and missile silos (HOLDS_AIR), aircraft carriers.
bool carries_air(const Game& g, const Object& ob) {
	if (ob.is_unit) return type_is(*ob.ptype, ptype::kCarrier, true);
	(void)g;
	return (static_cast<const Build&>(ob).build_masks & bmask::kHoldsAir) != 0;
}

void unit_die_uber(Game& g, Unit& u, int32_t dt) {
	// A member first takes its captain's chain down (recursively), then its own followers, then itself.
	if (u.o_up >= 0)
		if (Unit* up = g.unit(u.who, u.o_up)) unit_die_uber(g, *up, dt);
	for (int guard = 0; guard < 64 && u.o_down >= 0; guard++) {
		Unit* d = g.unit(u.who, u.o_down);
		if (!d || !d->alive()) break;
		unit_die(g, *d, dt);
	}
	unit_die(g, u, dt);
}

void object_kill_contents(Game& g, Object& ob) {
	if (ob.is_unit && !static_cast<Unit&>(ob).on_map()) return;
	for (int guard = 0; guard < 4000 && ob.inside_down >= 0; guard++) {
		Unit* u = g.unit(ob.inside_down_who, ob.inside_down);
		if (!u) break;
		unit_come_out(g, *u, 0);
		unit_die_uber(g, *u, 0);
	}
}

void build_process_ejection(Game& g, Build& b) {
	if (b.inside_down < 0) {
		b.build_masks &= ~bmask::kEjecting;
		return;
	}
	// The first occupant's captain comes out (Unit::come_out(1): placed around the building).
	if (Unit* u = g.unit(b.inside_down_who, b.inside_down)) {
		Unit* c = u;
		for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) {
			Unit* up = g.unit(c->who, c->o_up);
			if (!up) break;
			c = up;
		}
		const int32_t r = unit_come_out(g, *c, 1);
		static const bool trace = std::getenv("RON_GARRISON_TRACE") != nullptr;
		if (trace)
			std::printf("  f%-5d EJECT %d:%d from %d:%d%s -> %d (at %d,%d)\n", g.frame, c->who, c->o, b.who, b.o,
			            b.alive() ? "" : " (destroyed)", r, c->x, c->y);
	}
	if (!b.alive()) b.hold_frames++;  // a destroyed building keeps its slot until it is empty
}

void object_eject_contents(Game& g, Object& ob, int32_t kill, int32_t only_type, int32_t clear) {
	if (ob.inside_down < 0) return;
	// A building ejecting everyone does it one occupant per frame (Build::process_ejection), outside the editor.
	if (only_type < 0 && !ob.is_unit && !g.editor && !carries_air(g, ob)) {
		static_cast<Build&>(ob).build_masks |= bmask::kEjecting;
		return;
	}
	// (prev_o, prev_who): the last occupant left inside; the next one is its inside_down (or ob's first).
	int32_t prev_o = -1, prev_who = -1;
	for (int guard = 0; guard < 4000; guard++) {
		const Object* prev = prev_o >= 0 ? g.object(prev_who, prev_o) : &ob;
		if (!prev || prev->inside_down < 0) break;
		const int32_t co = prev->inside_down, cwho = prev->inside_down_who;
		Object* cob = g.object(cwho, co);
		if (!cob || !cob->is_unit) break;
		Unit& c = static_cast<Unit&>(*cob);
		bool cast_branch = !clear;
		if (only_type >= 0 && !unit_is(g, c, only_type)) {
			// Militia (0x42) come out with the citizens, unless their orders are cleared.
			const bool citizens = only_type == ptype::kPeasants || only_type == ptype::kPeasantsKorean;
			if (!(citizens && unit_is(g, c, ptype::kMilitia) && !clear)) {
				prev_o = co;
				prev_who = cwho;
				continue;
			}
		}
		if (cast_branch) {
			// Back to work: the unit keeps its orders; militia cast the civilian spell (back to citizens).
			if (get_action(c)) repath(g, c);
			if (unit_is(g, c, ptype::kMilitia) && spell_is_castable(g, etype::kCivilianSpell, co, cwho, false))
				add_cast_order(g, c, -1, -1, ob.x, ob.y, etype::kCivilianSpell, kQueueFirst, true);
		} else {
			c.unit_masks &= ~umask::kMultimove;
			c.path.clear();
			close_orders(g, c, false);
			clear_partial_path(c);
			update_action(g, c);
		}
		if (unit_come_out(g, c, 0) != 0) {
			if (!kill) return;
			unit_die(g, c, 0);
			continue;
		}
		// Citizens (50..53) leaving a destroyed building (kill): with the militia line researched they arm (Unit::set_type
		// to the current militia upgrade, orders cleared); otherwise they walk to the nearest friendly city of the
		// region. Reached only in the editor (a building defers ejecting everyone).
		const int32_t ct = c.ptype->type;
		if (kill && !ob.is_unit && ct >= 0x32 && ct <= 0x35) {
			const int32_t city = static_cast<Build&>(ob).city;
			bool armed = false;
			if (ct == 0x32 || ct == 0x33) {
				const int32_t mil = tribe_can_type(g, cwho, ptype::kMilitia) ? ptype::kMilitia
				                                                            : get_graft(g, cwho, ptype::kMilitia);
				if (g.leaders[size_t(cwho)].has_tech_bit(mil)) {
					unit_set_type(g, c, current_upgrade(g, cwho, mil), 0);
					clear_orders(g, c);
					armed = true;
				}
			}
			if (!armed && city >= 0 && ob.who < 8 && size_t(city) < g.cities[size_t(ob.who)].size()) {
				const int32_t to = objects_find_city(g, ob.x, ob.y, search::kFriendly, cwho, 0x200, filter::kNotMe,
				                                     g.cities[size_t(ob.who)][size_t(city)].o, ob.who);
				if (to >= 0 && cwho < 8 && size_t(to) < g.cities[size_t(cwho)].size()) {
					const City& C = g.cities[size_t(cwho)][size_t(to)];
					add_move_order(g, c, C.x, C.y, 4, false, kQueueNew, false, -1, -1);
				}
			}
		}
		if (!ob.is_unit && type_is(*ob.ptype, ptype::kAirbase))
			add_strafe_order(g, c, -1, -1, kQueueNew, -1, -1, true, false);
		// (A transport's unloading tail: transport_unload, transport.cpp.)
	}
}

void group_action_eject_all(Game& g, Group& gr, int32_t back_to_work, int32_t who, int32_t eject_o, int32_t eject_who) {
	group_drop_ignoring(g, gr);
	if ((eject_who < 0 && who == gr.who) || who < 0) {
		for (int32_t i = gr.num - 1; i >= 0; i--) {
			Object* ob = g.object(gr.who, gr.list[size_t(i)]);
			if (!ob || !ob->alive() || object_num_inside(g, *ob, true) <= 0 || carries_air(g, *ob)) continue;
			// Back to work: only the citizens (and militia) come out, keeping their gather orders.
			object_eject_contents(g, *ob, 0, back_to_work ? ptype::kPeasants : -1, back_to_work ? 0 : 1);
			// Empty transport barges (0x140) and transports (0x13e) are spent.
			if (ob->is_unit && ob->alive() && (unit_is(g, static_cast<Unit&>(*ob), 320) || unit_is(g, static_cast<Unit&>(*ob), 318)) &&
			    object_num_inside(g, *ob, false) == 0)
				unit_die(g, static_cast<Unit&>(*ob), 0);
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
			if (unit_come_out(g, *found, 0) != 0) break;
		}
	}
}

}  // namespace ron::sim
