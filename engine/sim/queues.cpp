// Training and research queues, spawning and rally points (docs/production-spec.md section 6): BuildQueue,
// Build::queue_up / could_queue / can_make, Group::action_queue_up, Build::do_queue / finished / train,
// Unit::come_out, unqueue and refunds, gather points, BUILDMASK, libraries, Unit::set_type, containment.
#include <algorithm>

#include "sim/garrison.hpp"
#include "sim/plunder.hpp"
#include "sim/air.hpp"
#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/spells.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/transport.hpp"
#include "sim/heroes.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/production_internal.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

bool object_has_missile(const Game& g, const Build& b);
bool object_can_carry_type(const Game& g, const Object& b, int32_t t);

using prod::is_t;
using prod::tb;

namespace {
Leader& LD(Game& g, int32_t who) { return g.leaders[size_t(who)]; }
const Leader& LD(const Game& g, int32_t who) { return g.leaders[size_t(who)]; }
}  // namespace

// ---------------------------------------------------------------- BuildQueue

void BuildQueue::set_queue(int32_t i, int32_t type, const int32_t* cost6, bool keep_jc) {
	if (i < 0 || i >= queue_size) return;
	QueueItem& it = queue[size_t(i)];
	it.type = int16_t(type);
	if (!keep_jc) it.job_counter = 0;
	if (!cost6) return;
	int32_t k = 0;
	for (int32_t gd = 0; gd < 6 && k < 3; gd++) {
		if (cost6[gd] == 0) continue;
		it.good[size_t(k)] = int16_t(gd);
		it.cost[size_t(k)] = int16_t(cost6[gd]);
		k++;
	}
	for (; k < 3; k++) {
		it.good[size_t(k)] = -1;
		it.cost[size_t(k)] = 0;
	}
}

void BuildQueue::un_queue(int32_t i, int32_t n) {
	if (i < 0 || n - i - 1 <= 0) return;
	for (int32_t k = i; k < n - 1 && k + 1 < queue_size; k++) queue[size_t(k)] = queue[size_t(k + 1)];
}

// ---------------------------------------------------------------- containment

namespace {

// ObjectData::get_inside @651a80: the outermost container of a unit (o, *who_out), -1 if not inside.
int32_t get_inside(const Game& g, const Unit& u, int32_t* who_out) {
	if (who_out) *who_out = -1;
	if (u.inside_up < 0) return -1;
	int32_t o = u.inside_up, w = u.inside_up_who;
	for (int guard = 0; guard < 64; guard++) {
		const Object* ob = g.object(w, o);
		if (!ob || !ob->is_unit) break;
		const Unit& c = static_cast<const Unit&>(*ob);
		if (c.inside_up < 0) break;
		w = c.inside_up_who;
		o = c.inside_up;
	}
	if (who_out) *who_out = w;
	return o;
}

// The "in a building" counters of insert_inside / remove_from_inside (Leader +0xa28..+0xa34): a captain that is not
// a decoy, inside a building; a change asks for an income recompute when the Lakota / American bonus reads it.
void count_in_building(Game& g, Unit& u, int32_t d) {
	if ((u.unit_masks & umask::kDecoy) || u.o_up >= 0) return;
	int32_t cw = -1;
	const int32_t co = get_inside(g, u, &cw);
	const Object* c = co >= 0 ? g.object(cw, co) : nullptr;
	if (!c || c->is_unit) return;  // ObjectData::in_a_building
	Leader& L = g.leaders[size_t(u.who)];
	int32_t* n = nullptr;
	bool lakota = true;
	if (u.ptype->type == 0x32 || u.ptype->type == 0x33) n = &L.garr_peasants;  // ObjectData::is_peasant
	else if (u.ptype->where == 0x1ac) n = &L.garr_stable;
	else if (u.ptype->unit_flags2 & 0x10) n = &L.garr_special;  // UnitData::is_special
	else if (u.ptype->where == 0x1ab) n = &L.garr_barracks, lakota = false;
	if (!n) return;
	*n += d;
	if (lakota ? has_tribe_bonus(g, u.who, 0x13) && K("lakota_food") != 0
	           : has_tribe_bonus(g, u.who, 0x14) && K("americans_barracks_gather") != 0)
		L.flags |= leaderflag::kRecompute;
}

}  // namespace

// Object::insert_inside(o, who) @647e90.
void insert_inside(Game& g, Unit& u, int32_t o, int32_t who) {
	Object* c = g.object(who, o);
	if (!c) return;
	// ObjectData::inside_bottom: the last object of the container's chain.
	Object* bottom = c;
	for (int guard = 0; bottom->inside_down >= 0 && guard < 1000; guard++) {
		Object* n = g.object(bottom->inside_down_who, bottom->inside_down);
		if (!n) break;
		bottom = n;
	}
	remove_from_world(g, u);
	bottom->inside_down = u.o;
	bottom->inside_down_who = u.who;
	u.inside_up = bottom->o;
	u.inside_up_who = bottom->who;
	count_in_building(g, u, 1);
}

namespace {

}  // namespace

// Object::remove_from_inside @6480f0.
void remove_from_inside(Game& g, Unit& u) {
	if (u.inside_up < 0) return;
	count_in_building(g, u, -1);  // (the original tests the container first, then counts after unlinking)
	Object* up = g.object(u.inside_up_who, u.inside_up);
	if (up) {
		up->inside_down = u.inside_down;
		up->inside_down_who = u.inside_down_who;
	}
	if (u.inside_down >= 0) {
		if (Unit* d = g.unit(u.inside_down_who, u.inside_down)) {
			d->inside_up = u.inside_up;
			d->inside_up_who = u.inside_up_who;
		}
	}
	u.inside_up = -1;
	u.inside_down = -1;
	add_to_world(g, u);
}

namespace {

void unit_set_stance(Game& g, Unit& u, int32_t s) {
	Unit* c = &u;
	for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) {
		Unit* p = g.unit(c->who, c->o_up);
		if (!p) break;
		c = p;
	}
	for (int guard = 0; c && guard < 64; guard++) {
		c->stance = int8_t(s);
		if (c->o_down < 0) break;
		Unit* d = g.unit(c->who, c->o_down);
		if (!d || !d->alive()) break;
		c = d;
	}
}

}  // namespace

void unit_go_inside(Game& g, Unit& u, int32_t o, int32_t who) {
	Unit* c = &u;
	for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) {  // followers go inside through their captain
		Unit* p = g.unit(c->who, c->o_up);
		if (!p) break;
		c = p;
	}
	insert_inside(g, *c, o, who);
	// (UI: the console selection drops it.)
	const Object* cont = g.object(who, o);
	if (cont && cont->is_unit && c->ptype->uber_size > 1) {
		c->unit_masks &= ~umask::kMultimove;
		c->path.clear();
		close_orders(g, *c, false);
		clear_partial_path(*c);
		update_action(g, *c);
	}
	if (c->o_down >= 0) {
		Unit* d = g.unit(c->who, c->o_down);
		if (d && d->alive()) {
			insert_inside(g, *d, o, who);  // go_inside(follower, o, who, 1)
			for (Unit* q = d; q->o_down >= 0;) {
				Unit* n = g.unit(q->who, q->o_down);
				if (!n || !n->alive()) break;
				insert_inside(g, *n, o, who);
				q = n;
			}
		}
	}
	if (c->type == ptype::kScholars || c->type == ptype::kScholarsKorean) {
		LD(g, c->who).flags |= leaderflag::kRecompute;
		if (cont) unit_set_new_location(g, *c, cont->x, cont->y, true, true);
		unit_set_angle(g, *c, 0, true);
		unit_set_anim(g, *c, kCharDefault, 1, 1);
	}
}

// ---------------------------------------------------------------- Unit::set_type (6.8.1)

void unit_set_type(Game& g, Unit& u, int32_t t, int32_t mode) {
	const Type& old = *u.ptype;
	const Type& T = g.type(t);
	auto counted = [&](const Unit& v) {
		if (v.o_up >= 0) return false;
		return v.ptype->control_cost != 0 || unit_is(g, v, ptype::kFighterBomber) || (v.ptype->unit_flags & 0x4000000);
	};
	if (mode == 0) {
		if (counted(u) && !(u.unit_masks & umask::kDecoy)) {
			track_unit_type(g, u.who, u.type, -1, u.o);
			LD(g, u.who).control -= old.control_cost;
			LD(g, u.who).active--;
		}
		if (old.unit_flags2 & 8) LD(g, u.who).caras--;
		const int32_t nguys0 = int32_t(u.guys.size());
		for (int32_t gi = T.squad_size; gi < u.guy_mark; gi++) kill_guy(g, u.who, u.o, gi, 0, -1, 0.0f);
		for (int32_t gi = old.squad_size; gi < nguys0; gi++) kill_guy(g, u.who, u.o, gi, 0, -1, 0.0f);
		const int32_t n = T.squad_size + T.crew_size;
		u.guys.resize(size_t(std::max(n, nguys0)));
		for (int32_t gi = nguys0; gi < T.squad_size; gi++) u.guys[size_t(gi)] = Guy();  // (null: not refilled)
		u.guys.resize(size_t(n));
		for (int32_t gi = T.squad_size; gi < n; gi++) u.guys[size_t(gi)] = Guy();
		u.type = t;
		u.ptype = &T;
		u.guy_mark = int8_t(std::min<int32_t>(u.guy_mark, T.squad_size));
		for (int32_t gi = 0; gi < u.guy_mark; gi++) {
			Guy& gy = u.guys[size_t(gi)];
			gy.type = t;
			guy_init_real(g, u, gy, 1);
			gy.guy_num = int8_t(gi);
		}
		for (int32_t gi = T.squad_size; gi < n; gi++) {
			Guy& gy = u.guys[size_t(gi)];
			gy.type = t;
			gy.guy_num = int8_t(gi);
			gy.who = u.who;
			gy.o = u.o;
			guy_init_real(g, u, gy, 1);
		}
	}
	u.type = t;
	u.ptype = &T;
	if (mode != 2) {
		if (unit_is(g, u, 0x165, true)) u.unit_masks2 |= umask2::kTheCeo;
		else u.unit_masks2 &= ~umask2::kTheCeo;
		if (unit_is(g, u, 0x77)) u.unit_masks2 |= umask2::kMarines;
		unit_update_hits(g, u);  // update_hits(0)
		unit_update_los(g, u);
		unit_update_armor(g, u);
		update_speed(g, u);
	}
	if (mode == 0) unit_update_gpiece(g, u);
	if (mode != 2) {
		if (counted(u) && !(u.unit_masks & umask::kDecoy)) {
			track_unit_type(g, u.who, t, 1, u.o);
			LD(g, u.who).control += T.control_cost;
			LD(g, u.who).active++;
		}
		if (T.unit_flags2 & 8) LD(g, u.who).caras++;
	}
	if (mode != 0) return;
	for (int32_t gi = 0; gi < u.guy_mark; gi++) guy_set_new_location(g, u, u.guys[size_t(gi)], u.x, u.y, true);
	// Supplies registration follows unit_flags2 0x40 (Unit::set_type tail; only reached in NORMAL mode).
	if (u.who < 8) {
		if (!(T.unit_flags2 & 0x40) && u.supply >= 0) {
			supplies_close(g, u.who, u.supply);
			u.supply = -1;
		}
		if ((T.unit_flags2 & 0x40) && u.supply < 0) u.supply = int16_t(supplies_init(g, u.who, u.o));
	}
}

// ---------------------------------------------------------------- gates (6.2.4)

bool queue_here(const Game& g, int32_t bt, int32_t t) {
	if (t == ptype::kDisband) return true;
	const Type& ty = g.type(t);
	if (ty.preq[0] == -2 || ty.where < 0) return false;
	const Type& b = g.type(bt);
	if (is_unit_type(t)) {
		if (type_is(b, ty.where)) return true;
		const int32_t up = g.type(ty.where).upgrade;
		return up >= 0 && type_is(b, up);
	}
	if (is_build_type(t)) return type_is(b, ty.where, true);
	return type_is(b, ty.where);
}

int32_t build_count_queue(const Game& g, const Build& b, int32_t kind, int32_t t) {
	int32_t n = 0;
	for (int32_t i = 0; i < b.queued; i++) {
		const int32_t v = b.build_queue.get_queue(i);
		if (kind == 0) n += (v == 50 || v == 51) ? 1 : 0;
		else if (kind == 1) n += (v >= 0 && type_is(g.type(v), t, true)) ? 1 : 0;
		else n += (is_unit_type(v) && LD(g, b.who).has_tech_bit(v)) ? 1 : 0;
	}
	return n;
}

int32_t build_can_make(const Game& g, const Build& b, int32_t t, int32_t p) {
	if (!(b.flags & objflag::kActive)) return 0;
	if (!g.editor && t != ptype::kDisband && t != ptype::kDepopulate) {
		if (is_unassimilated(g, b)) return 0;  // (is_neutralized is always 0 for buildings)
	}
	if (!queue_here(g, b.type, t)) return 0;
	const int32_t a = type_avail(g, b.who, t, p);
	if (a == 0) return 0;
	if (is_tech_type(t)) return (has_tech(g, b.who, t) || researching(g, b.who, t, b.o, false, false)) ? 0 : a;
	if (is_unit_type(t)) {
		if (LD(g, b.who).has_tech_bit(t) && !(b.ptype->build_flags & 0x10)) return (is_unassimilated(g, b) && a >= 2) ? 3 : a;
		return a;
	}
	if (is_spell_type(t)) {
		// An owned spell needs SpellTypeData::is_castable == 3 at this building. The only owned spell a building queues
		// here is DISBAND (DEPOPULATE is redirected to it by is_castable); its city checks (is_disbanding, the
		// sieging leaders) are made where DISBAND is queued (construct.cpp, Build::disband) and the others are
		// unit-only casts, which is_castable refuses for a building.
		if (LD(g, b.who).has_tech_bit(t)) return t == ptype::kDisband ? a : 0;
		return type_is(*b.ptype, g.type(t).where) ? a : 0;
	}
	if (is_build_type(t) && b.city >= 0 && is_t(g, t, ptype::kTown)) {
		// CityData::can_upgrade(city, t)
		(void)0;  // the city-upgrade path is normally pre-empted by City::check_upgrade (5.4)
	}
	return a;
}

bool build_could_queue(Game& g, const Build& b, int32_t t) {
	g.queue_fail = 0;
	if (build_can_make(g, b, t, 1) == 0) {
		g.queue_fail = 1;
		return false;
	}
	if (b.queued >= b.build_queue.queue_size) {
		g.queue_fail = 2;
		return false;
	}
	if (type_is(*b.ptype, ptype::kUniversity) && (t == 52 || t == 53)) {
		// count_queue(TYPE, SCHOLARS) + num_gatherers(0, 0) > 6.
		if (build_count_queue(g, b, 1, ptype::kScholars) + build_num_gatherers(g, b, false, false) > 6) {
			g.queue_fail = 2;
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------- QUEUE_UP (6.2)

int32_t pop_limit_value(const Rules& rules, int32_t i) {
	const CategoryList* pl = rules.category_list("pop_limits");
	if (!pl || pl->items.empty()) return 200;
	const int32_t n = int32_t(pl->items.size());
	if (i >= n && i - n < kNumExtraPopLimits) return kExtraPopLimits[i - n];
	return pl->items[size_t(std::clamp<int32_t>(i, 0, n - 1))].data[0];
}

int32_t game_pop_limit(const Game& g) {
	// pop_limits[GameInfo.pop_limit] (+0x3c of the 0x58 entry): the game's population limit (port: up to 600).
	return pop_limit_value(*g.rules, g.info.pop_limit);
}

int32_t build_queue_up(Game& g, Build& b0, int32_t t, int32_t use_escrow) {
	Build* bp = &b0;
	const int32_t who = b0.who;
	if (type_is(*b0.ptype, ptype::kLibrary) && t != ptype::kDisband) {
		const int32_t lib = get_first_library(g, who);
		if (lib < 0) return 1;
		if (lib != b0.o) return build_queue_up(g, *g.build(who, lib), t, use_escrow);
		// A final technology queued by someone else: 116 "$GOVERNORVENTURA0 is researching $INFORMATIONAGE1!" for every
		// other player (owner's neon, located at the library), S_WONDER_STARTED when the owner is one age short of the
		// game's ending technology, else S_WONDER_WARNING.
		if (is_final_type(t))
			game_message(g, -1, 0x910, kMsgNeon, LD(g, who).age + 1 == g.info.ending_technology ? "WONDER_STARTED" : "WONDER_WARNING",
			             b0.x, b0.y, who, t);  // (the front end skips the owner)
		// Tech race (victory 9): an age queued by a player one age short of the game's ending technology while war is not
		// yet allowed is gained at once; otherwise every other player is told (0x910, the same sounds).
		if (is_age_type(t) && g.info.victory == 9) {
			const bool last = LD(g, who).age + 1 == g.info.ending_technology;
			if (last && !war_allowed(g)) {
				gain_tech(g, who, t, -1, -1, true, true);
				return 0;
			}
			game_message(g, -1, 0x910, kMsgNeon, last ? "WONDER_STARTED" : "WONDER_WARNING", b0.x, b0.y, who, t);
		}
	}
	Build& b = *bp;
	if (!can_pay_cost(g, t, who, -1, b.o, 1)) {
		g.queue_fail = 5;
		return 1;
	}
	if (!build_could_queue(g, b, t)) return 1;
	Leader& l = LD(g, who);
	// Queue-time warnings for the owner (YELLOW feedback): 118 / 117 population limit (S_POP_LIMIT; 118 while the cap
	// is under the game's limit), 119 caravan limit.
	if (is_unit_type(t)) {
		if (l.has_tech_bit(t) && l.pop_cap <= l.control) {
			const int32_t limit = game_pop_limit(g);
			game_message(g, who, l.pop_cap < limit ? 0x938 : 0x924, kMsgYellow, "POP_LIMIT").style = 1;
		}
		if ((g.type(t).unit_flags2 & 8) && get_units(g, who, t, 0) >= get_caravan_limit(g, who, 0))
			game_message(g, who, 0x94c, kMsgYellow, "").style = 1;
	}
	if (is_tech_type(t) || type_avail(g, who, t, 1) == 2) l.tech_frame = g.frame;
	if (is_tech_type(t)) l.tech_cat_frame[size_t(g.type(t).cat & 3)] = g.frame;
	int32_t cost6[6] = {0, 0, 0, 0, 0, 0};
	if (!g.editor) pay_cost(g, t, who, b.o, -1, use_escrow, cost6);
	const int32_t slot = b.queued;
	b.queued++;
	b.build_queue.set_queue(slot, t, cost6, false);
	if (b.queued == 1) b.build_queue.queue[0].job_counter = 0;
	if (t >= 0) {
		l.num_queued[size_t(t)]++;
		if (is_unit_type(t) && g.type(t).attack != 0) {
			const Type& ty = g.type(t);
			switch (ty.where) {
			case ptype::kBarracks: l.barracks_queued++; l.combat_queued++; break;
			case ptype::kStable: l.stable_queued++; l.combat_queued++; break;
			case ptype::kSiegeFactory: l.factory_queued++; break;
			case ptype::kDock: l.dock_queued++; break;
			default:
				if (ty.domain == 2) l.air_queued++;
				break;
			}
		}
	}
	if (is_age_type(t)) l.ages_queued++;
	if (is_epoch_type(t)) l.epochs_queued++;
	return 0;
}

void group_action_queue_up(Game& g, Group& gr, int32_t t, int32_t num) {
	group_drop_ignoring(g, gr);  // prelude (orders-spec 2.1)
	gr.disband = 0;            // action_begin
	if (!gr.buildings) return;
	const int32_t who = gr.who;
	std::vector<int16_t> S(gr.list.begin(), gr.list.begin() + gr.num);
	auto bld = [&](int16_t o) { return g.build(who, o); };
	for (int32_t i = 0; i + 1 < int32_t(S.size()); i++) {
		Build* bi = bld(S[size_t(i)]);
		if (!bi || !bi->alive() || !(bi->flags & objflag::kActive)) continue;
		for (int32_t j = i + 1; j < int32_t(S.size()); j++) {
			Build* bj = bld(S[size_t(j)]);
			Build* bi2 = bld(S[size_t(i)]);
			if (bj && bi2 && bj->queued < bi2->queued) std::swap(S[size_t(i)], S[size_t(j)]);
		}
	}
	gr.disband = 0;
	const bool trains = (is_unit_type(t) && LD(g, who).has_tech_bit(t)) || (is_build_type(t) && !(g.type(t).build_flags & 4));
	if (trains) {
		for (int32_t r = 0; r < num; r++) {
			for (int16_t o : S) {
				Build* b = bld(o);
				if (!b || !b->alive() || !(b->flags & objflag::kActive)) continue;
				// Missile silos skip unit types they cannot carry (ObjectData::can_carry: one missile at a time).
				if (type_is(*b->ptype, ptype::kMissileSilo) && is_unit_type(t) && !object_can_carry_type(g, *b, t)) continue;
				build_queue_up(g, *b, t, 1);
			}
		}
		return;
	}
	if (researching(g, who, t, -1, false, false)) {
		game_message(g, who, 0x8264, kMsgFeedback, "INVALID_ORDER");  // "Already researching." (+ a random S_ sound)
		return;
	}
	for (int pass = 0; pass < 2; pass++) {
		for (int16_t o : S) {
			Build* b = bld(o);
			if (!b || !b->alive() || !(b->flags & objflag::kActive)) continue;
			if (pass == 0 && b->queued != 0) continue;
			if (build_queue_up(g, *b, t, 1) == 0) return;
		}
	}
}

// ---------------------------------------------------------------- unqueue (6.5)

namespace {
void build_unpay_cost(Game& g, Build& b, int32_t i) {
	if (g.editor || i < 0 || i >= b.build_queue.queue_size) return;
	const QueueItem& it = b.build_queue.queue[size_t(i)];
	for (int32_t k = 0; k < 3; k++) {
		if (it.good[size_t(k)] >= 0) LD(g, b.who).bucket[size_t(it.good[size_t(k)])] += it.cost[size_t(k)];
	}
}
}  // namespace

void build_unqueue(Game& g, Build& b, int32_t i, bool cancel) {
	const bool disband = b.queued && i < b.queued && i < b.build_queue.queue_size &&
	                     b.build_queue.queue[size_t(i)].type == ptype::kDisband;
	if (type_is(*b.ptype, ptype::kLibrary) && !disband) {
		const int32_t lib = get_first_library(g, b.who);
		if (lib != b.o && lib >= 0) {
			build_unqueue(g, *g.build(b.who, lib), i - b.queued, cancel);
			return;
		}
	}
	if (b.queued == 0 || i > b.queued - 1 || i < 0) return;
	if (cancel) {
		while (i + 1 < b.queued && b.build_queue.get_queue(i) == b.build_queue.get_queue(i + 1)) i++;
	}
	b.build_queue.queue[size_t(i)].job_counter = 0;
	const int32_t t = b.build_queue.queue[size_t(i)].type;
	Leader& l = LD(g, b.who);
	if (t >= 0) {
		if (l.num_queued[size_t(t)] != 0) l.num_queued[size_t(t)]--;
		if (is_unit_type(t) && g.type(t).attack != 0) {
			const Type& ty = g.type(t);
			auto dec = [](int32_t& c) {
				if (c != 0) c--;
			};
			switch (ty.where) {
			case ptype::kBarracks: dec(l.barracks_queued); dec(l.combat_queued); break;
			case ptype::kStable: dec(l.stable_queued); dec(l.combat_queued); break;
			case ptype::kSiegeFactory: dec(l.factory_queued); break;
			case ptype::kDock: dec(l.dock_queued); break;
			default:
				if (ty.domain == 2) dec(l.air_queued);
				break;
			}
		}
	}
	if (is_age_type(t)) l.ages_queued--;
	if (is_epoch_type(t)) l.epochs_queued--;
	if (cancel) build_unpay_cost(g, b, i);
	if (i < b.queued - 1) b.build_queue.un_queue(i, b.queued);
	b.queued--;
	if (b.queued == 0) b.build_masks &= ~bmask::kInfinite;
}

void build_action_unqueue(Game& g, Build& b0, int32_t i) {
	Build* b = &b0;
	for (int guard = 0; guard < 8; guard++) {
		if (!type_is(*b->ptype, ptype::kLibrary)) break;
		const int32_t idx = std::max(i, 0);
		if (idx < b->build_queue.queue_size && b->build_queue.get_queue(idx) == ptype::kDisband) break;
		const int32_t lib = get_first_library(g, b->who);
		if (lib == b->o || lib < 0) break;
		b = g.build(b->who, lib);
	}
	if (b->queued == 0) return;
	if (b->build_masks & bmask::kInfinite) {
		b->build_masks &= ~bmask::kInfinite;
		// 122 "Infinite Queue Deactivated" (GREEN feedback, S_INFINITE_QUEUE_OFF)
		game_message(g, b->who, 0x988, 0xFF00FF00, "INFINITE_QUEUE_OFF").style = 1;
		if (i >= -1) return;
	}
	if (i <= -10) {
		while (b->queued) build_unqueue(g, *b, b->queued - 1, true);
	} else if (i <= -5) {
		for (int32_t k = std::min<int32_t>(b->queued, 5); k > 0; k--) build_unqueue(g, *b, b->queued - 1, true);
	} else {
		build_unqueue(g, *b, i < 0 ? b->queued - 1 : i, true);
	}
}

void build_clean_queue(Game& g, Build& b, bool refund) {
	for (int guard = 0; b.queued && guard < 100; guard++) build_unqueue(g, b, b.queued - 1, refund);
	b.build_masks &= ~bmask::kInfinite;
}

// ---------------------------------------------------------------- libraries (7.10)

void build_new_library(Game& g, Build& b) {
	if (!type_is(*b.ptype, ptype::kLibrary)) return;
	const int32_t first = get_first_library(g, b.who);
	if (first < 0 || b.o >= first) return;
	Build& f = *g.build(b.who, first);
	b.queued = f.queued;
	for (int32_t i = 0; i < f.queued && i < b.build_queue.queue_size && i < f.build_queue.queue_size; i++)
		b.build_queue.queue[size_t(i)] = f.build_queue.queue[size_t(i)];
	f.queued = 0;
}

// ---------------------------------------------------------------- gather points (6.6)

bool build_gather_inside(const Build& b) {
	if (b.gather.empty()) return false;
	const GatherPoint& p = b.gather.front();
	return p.action != 3 && (p.x < 0 || p.y < 0);
}

namespace {
// The leader's planes based at airbase b (Build::clear_gather / add_gather_point: alive, AIR domain, home_base == b).
template <class F>
void for_based_planes(Game& g, Build& b, F f) {
	for (int32_t o = 0; o < g.objects[size_t(b.who)].unit_mark; o++) {
		Unit* u = g.unit(b.who, o);
		if (!u || !(u->flags & objflag::kValid) || u->ptype->domain != 2) continue;
		if (unit_home_base(g, *u) == &b) f(*u);
	}
}
}  // namespace

// ObjectData::has_nuke @643d40: a missile queued here, inside, or launched from here (a STRAFE whose base is b).
bool object_has_missile(const Game& g, const Build& b) {
	for (int32_t i = 0; i < b.queued && size_t(i) < b.build_queue.queue.size(); i++) {
		const int32_t t = b.build_queue.queue[size_t(i)].type;
		if (t >= 0 && is_unit_type(t) && (g.type(t).obj_masks & 0x8000000)) return true;
	}
	for (int32_t o = 0; o < g.objects[size_t(b.who)].unit_mark; o++) {
		const Unit* u = g.unit(b.who, o);
		if (!u || !(u->flags & objflag::kValid) || !(u->ptype->obj_masks & 0x8000000)) continue;
		if (!u->orders.empty() && u->orders.front().type == kStrafe && u->orders.front().oxx == b.o) return true;
		if (u->inside_up == b.o && u->inside_up_who == b.who) return true;
	}
	return false;
}

// ObjectData::can_carry(TypeIndex) @645e00: whether base b takes a unit of type t.
bool object_can_carry_type(const Game& g, const Object& b, int32_t t) {
	if (!is_unit_type(t)) return false;
	const Type& T = g.type(t);
	if (type_is(*b.ptype, ptype::kMissileSilo))
		return (T.obj_masks & 0x8000000) && !(!b.is_unit && object_has_missile(g, static_cast<const Build&>(b)));
	if (type_is(*b.ptype, ptype::kAirbase)) return T.domain == 2 && !(T.obj_masks & 0x8000000) && !type_is(T, 0x134);
	if (type_is(*b.ptype, ptype::kCarrier)) return type_is(T, 0x134);
	return T.domain == 0 && b.is_unit && b.ptype->carry != 0;
}

void build_clear_gather(Game& g, Build& b) {
	// Build::clear_gather @623180
	b.gather.clear();
	if (!(b.flags & objflag::kActive) || !type_is(*b.ptype, ptype::kAirbase)) return;
	// An active airbase calls its flying planes home and clears the orders of those inside.
	for_based_planes(g, b, [&](Unit& u) {
		if (u.on_map()) add_strafe_order(g, u, -1, -1, kQueueNew, b.o, b.who, false, false);
		else clear_orders(g, u);
	});
}

void build_add_gather_point(Game& g, Build& b, int32_t x, int32_t y, int32_t action, QueuePos q) {
	// Build::add_gather_point @622e70
	if (q == kQueueNew) build_clear_gather(g, b);
	GatherPoint p{x, y, uint8_t(action)};
	if (q == kQueueLast) b.gather.push_back(p);  // add before the head, then head = head.next: the new tail
	else b.gather.insert(b.gather.begin(), p);   // the new head
	if (!(b.flags & objflag::kActive) || !type_is(*b.ptype, ptype::kAirbase)) return;
	// An active airbase re-issues its planes' orders from the point list: action 3 strafes the target (ox, whom) kept
	// in (x, y); the first other point starts an air patrol, the following ones are its waypoints.
	for_based_planes(g, b, [&](Unit& u) {
		bool patrol = false;
		for (const GatherPoint& gp : b.gather) {
			if (gp.action == 3) {
				add_strafe_order(g, u, gp.x, gp.y, kQueueNew, b.o, b.who, true, false);
			} else {
				add_air_patrol_order(g, u, gp.x, gp.y, patrol ? kQueueLast : kQueueNew, b.o, b.who, true);
				patrol = true;
			}
		}
	});
}

void group_action_gather_point(Game& g, Group& gr, int32_t x, int32_t y, int32_t action, int32_t add_to_end) {
	gr.disband = 0;
	const int32_t who = gr.who;
	auto eligible = [&](const Build* b) {
		return b && b->alive() && !type_is(*b->ptype, ptype::kUniversity) && !type_is(*b->ptype, ptype::kMissileSilo);
	};
	std::vector<Build*> members;
	for (int32_t i = 0; i < gr.num; i++) {
		Object* ob = g.object(who, gr.list[size_t(i)]);
		members.push_back(ob && !ob->is_unit ? static_cast<Build*>(ob) : nullptr);
	}
	if (x < 0 || y < 0) {
		for (Build* b : members)
			if (eligible(b)) build_clear_gather(g, *b);
		return;
	}
	x = std::min(x, g.world.xs * 0x300 - 1);
	y = std::min(y, g.world.ys * 0x300 - 1);
	bool q_last = add_to_end != 0;
	for (Build* b : members)
		if (b && b->alive() && eligible(b) && build_gather_inside(*b)) q_last = false;
	if (action == 3) {
		// Airbases: the target goes in their point lists, then they send their planes (action_flight, ATTACK).
		Group tmp;
		group_clear(tmp, -1);
		for (Build* b : members) {
			if (b && b->alive() && type_is(*b->ptype, ptype::kAirbase)) {
				build_add_gather_point(g, *b, x, y, 3, q_last ? kQueueLast : kQueueNew);
				group_add(g, tmp, b->o, who, 0, 0);
			}
		}
		if (tmp.num != 0) group_action_flight(g, tmp, x, y);
	} else if (gr.buildings && gr.num > 0) {
		// A group of cities only: a point on a forest / mine tile snaps to an own woodcutter / mine within 0x600 (the
		// console's green ping is presentation).
		int32_t cities = 0;
		for (Build* b : members) cities += b && b->alive() && type_is(*b->ptype, ptype::kVillage) ? 1 : 0;
		const int32_t ttx = tcoord_of(x), tty = tcoord_of(y);
		if (cities == gr.num && g.world.in_t(ttx, tty)) {
			const uint16_t m = g.world.t(ttx, tty);
			const int32_t want = (m & 0x30) == 0x30 ? ptype::kWoodcutter : (m & 3) == 2 ? ptype::kMine : -1;
			if (want >= 0) {
				const int32_t f = objects_find_building(g, x, y, search::kFriendly, who, 0x600, 0, filter::kType, want, 0);
				if (f >= 0)
					if (const Object* fb = g.object(g.find_who, f)) x = fb->x, y = fb->y;
			}
		}
	}
	bool inside = false, set = false;
	const int32_t tx = tcoord_of(x), ty = tcoord_of(y);
	if (action != 3 && g.world.in_t(tx, ty) && (g.world.t(tx, ty) & 3) == 3 && !q_last) {
		for (Build* b : members) {
			if (!eligible(b)) continue;
			const Footprint f = footprint(*b->ptype, b->x, b->y);
			if (tx >= f.x0 && tx < f.x0 + f.w && ty >= f.y0 && ty < f.y0 + f.h) {
				inside = true;
				if (b->type == ptype::kTerraCotta || b->type == ptype::kKremlin || b->type == ptype::kSenate) {
					for (Build* e : members) {
						if (eligible(e)) {
							build_clear_gather(g, *e);
							break;
						}
					}
					return;
				}
				break;
			}
		}
	}
	for (Build* b : members) {
		if (!eligible(b) || (type_is(*b->ptype, ptype::kAirbase) && action == 3)) continue;
		const int32_t basic = basic_type(g, b->type);
		if (!(g.type(basic).build_flags & 0x80000000u) && get_garrison_limit(g, b->type, who) == 0 &&
		    b->type != ptype::kTerraCotta && b->type != ptype::kKremlin && b->type != ptype::kSenate)
			continue;
		if (inside) build_add_gather_point(g, *b, -1, -1, 0, kQueueNew);
		else build_add_gather_point(g, *b, x, y, action, q_last ? kQueueLast : kQueueNew);
		set = true;
	}
	// WHITE feedback: 1707 "Newly created units will garrison INSIDE building." / 1709 "... go to the indicated spot."
	// (action 0) / 1708 "... join the group of the targeted unit." (action 3).
	if (set) {
		const int32_t m = inside ? 0x855c : action == 3 ? 0x8570 : action == 0 ? 0x8584 : 0;
		if (m) game_message(g, who, m, kMsgWhite, "").style = 1;
	}
}

void group_action_buildmask(Game& g, Group& gr, int32_t mask, int32_t set) {
	(void)set;  // ignored: the verb toggles
	if (!gr.buildings) return;
	bool all_on = true, changed = false;
	for (int32_t i = 0; i < gr.num; i++) {
		Build* b = g.build(gr.who, gr.list[size_t(i)]);
		if (!b || !b->alive()) continue;
		bool valid = false;
		if (mask & bmask::kInfinite) {
			// BuildData::can_infinite: a training building with a trainable item queued.
			valid = is_training_building(g, b->type) && build_count_queue(g, *b, 2, 0) != 0;
		}
		if (mask & bmask::kRepeatAir) valid = valid || (b->build_masks & bmask::kHoldsAir);
		if (!valid) continue;
		changed = true;
		if (!(b->build_masks & uint32_t(mask)) && all_on) {
			b->build_masks |= uint32_t(mask);
		} else {
			b->build_masks &= ~uint32_t(mask);
			all_on = false;
		}
	}
	// The infinite queue toggle: 1717 "Infinite Queue Activated." (S_INFINITE_QUEUE) / 1718 "... Deactivated."
	// (S_INFINITE_QUEUE_OFF), RED message lines.
	if (changed && uint32_t(mask) == bmask::kInfinite)
		game_message(g, gr.who, all_on ? 0x8624 : 0x8638, kMsgRed, all_on ? "INFINITE_QUEUE" : "INFINITE_QUEUE_OFF");
}

// ---------------------------------------------------------------- spawning (6.4)

namespace {

}  // namespace

// ObjectsData::find_any_building_at(tx, ty, search, who, filter, ...) @659180, with search = any leader and the
// filter (0x11, production-spec 6.15) not applied: a started building, or any building of `who`, covering the tcoord.
int32_t find_any_building_at(const Game& g, int32_t tx, int32_t ty, int32_t who, int32_t* who_out) {
	if (who_out) *who_out = -1;
	const World& w = g.world;
	if (!w.in_t(tx, ty)) return -1;
	const uint16_t m = w.t(tx, ty);
	if ((m & 3) != 3 && !(m & tmask::kStarted)) return -1;
	for (int32_t k = 0; k < 9; k++) {
		const int32_t wx = move_x[k] + (tx >> 2), wy = move_y[k] + (ty >> 2);
		if (!w.in_w(wx, wy)) continue;
		int32_t o = w.w(wx, wy).down, ow = w.w(wx, wy).down_who;
		while (o >= 0) {
			const Object* ob = g.object(ow, o);
			if (!ob) break;
			const int32_t no = ob->down, nw = ob->down_who;
			if (ow < 8 && !ob->is_unit && ob->alive() && ((ob->flags & objflag::kStarted) || ow == who)) {
				const Footprint f = footprint(*ob->ptype, ob->x, ob->y);
				if (f.x0 <= tx && tx < f.x0 + f.w && f.y0 <= ty && ty < f.y0 + f.h) {
					if (who_out) *who_out = ow;
					return o;
				}
			}
			o = no;
			ow = nw;
		}
	}
	return -1;
}

namespace {

}  // namespace

int32_t unit_come_out(Game& g, Unit& u0, int32_t param) {
	// ---- A
	for (Guy& gy : u0.guys) (void)gy;  // guys[g].+0xd0 = 0 (a render-side field)
	if (param == 0 && u0.o_up >= 0) {
		Unit* c = &u0;
		for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) {
			Unit* p = g.unit(c->who, c->o_up);
			if (!p) break;
			c = p;
		}
		return unit_come_out(g, *c, 0);
	}
	Unit& u = u0;
	const int32_t who = u.who;
	const Type& T = *u.ptype;
	int32_t Xwho = -1;
	int32_t X = get_inside(g, u, &Xwho);
	uint32_t ang = 0x80000000u;
	int32_t sx = 0, sy = 0, gp_x = 0, gp_y = 0;
	bool from_bld = false;
	int32_t gpiece = 0;
	int32_t slot = -1;
	int32_t S = 0;
	const bool captain = u.o_up < 0;
	if (X < 0) {
		// ---- B: not inside anything.
		const int32_t r0 = T.block_radius;
		if (find_nearby_spot(g, T, u.x, u.y, &sx, &sy, r0, r0 + K("unit_disembark_distance"), 0, 0x80000000u, kFilterNotMe, u.o,
		                     who, 0, 0, -1, 0, -1) != 0 &&
		    find_nearby_spot(g, T, u.x, u.y, &sx, &sy, r0, r0 + K("unit_disembark_distance"), 0, 0x80000000u, kFilterNotMe, u.o,
		                     who, 1, 0, -1, 0, -1) != 0) {
			sx = u.x;
			sy = u.y;
		}
	} else {
		Object* Xo = g.object(Xwho, X);
		if (Xo && !Xo->is_unit && type_is(*Xo->ptype, ptype::kOilPlatform) && T.domain == 0) {
			// A land unit leaving an oil platform: a transport barge (the leader's current upgrade of it) is made at the
			// platform with the unit's damage ratio, put inside the unit and brought out; when it finds water the unit
			// boards it (0), else the barge dies and the unit stays (1).
			int32_t bt = current_upgrade(g, who, ptype::kTransportBarge);
			if (bt < 0) bt = ptype::kTransportBarge;
			const int32_t bo = init_unit(g, who, bt, Xo->x, Xo->y, -1, -1, -1);
			if (bo < 0) return 1;
			Unit* barge = g.unit(who, bo);
			if (!barge) return 1;
			unit_same_damage(g, *barge, u.o, who);
			insert_inside(g, *barge, u.o, who);
			if (unit_come_out(g, *barge, 0) == 0) {
				remove_from_inside(g, u);
				insert_inside(g, u, bo, who);
				return 0;
			}
			object_die(g, *barge, 0, -1, 0.0f);
			return 1;
		}
		if (T.obj_masks & 0x8000000) {
			sx = Xo->x;
			sy = Xo->y;
		} else {
			if (!captain) {
				// followers are placed around their captain
				const Unit* c = &u;
				for (int guard = 0; c->o_up >= 0 && guard < 64; guard++) c = g.unit(c->who, c->o_up);
				X = c->o;
				Xwho = who;
				Xo = g.object(Xwho, X);
			}
			if (Xo && !Xo->is_unit) {
				from_bld = true;
				if (type_is(*Xo->ptype, ptype::kUniversity) || type_is(*Xo->ptype, ptype::kOilPlatform)) LD(g, who).flags |= leaderflag::kRecompute;
			}
			gpiece = 0;  // X.get_gpiece(): presentation
			const Build* XB = Xo && !Xo->is_unit ? static_cast<const Build*>(Xo) : nullptr;
			bool have_gp = false;
			if (XB && !XB->gather.empty() && !build_gather_inside(*XB)) {
				const GatherPoint& p = XB->gather.front();
				int32_t tx = p.x, ty = p.y;
				if (p.action == 3) {
					// (an object rally point: HotKeyGroups::copy is UI state, production-spec 6.15)
					const Object* t2 = (p.x >= 0 && p.y < 8) ? g.object(p.y, p.x) : nullptr;
					if (t2) {
						tx = t2->x;
						ty = t2->y;
					}
				}
				const bool br0 = T.block_radius == 0;
				gp_x = tx;
				gp_y = ty;
				if (find_nearby_spot(g, T, tx, ty, &gp_x, &gp_y, 0, 0x600, 0, 0x55555555u, br0 ? kFilterAll : kFilterNotMe, u.o, who, 0,
				                     br0 ? 1 : 0, -1, 0, -1) == 0) {
					ang = find_angle(gp_x - XB->x, gp_y - XB->y);
					u.angle = ang;
				}
				have_gp = true;
			}
			(void)have_gp;
			int32_t r0, r1;
			if (XB) {
				S = (XB->ptype->x_size + XB->ptype->y_size) * 48;
				int32_t d, m;
				if (T.domain == 1) {
					d = K("boat_train_distance");
					m = K("boat_train_max_distance");
					S += T.big_radius;
				} else {
					d = K("unit_train_distance");
					m = K("unit_train_max_distance");
				}
				r0 = (XB->flags & objflag::kValid) ? S + d : 0;
				r1 = S + m;
			} else {
				const Unit* XU = static_cast<const Unit*>(Xo);
				ang = XU ? XU->angle : 0;
				r0 = XU ? XU->ptype->block_radius : 0;
				r1 = r0 + K("unit_disembark_distance");
			}
			const int32_t px = Xo ? Xo->x : u.x, py = Xo ? Xo->y : u.y;
			if (T.block_radius == 0) {
				if (find_nearby_spot(g, T, px, py, &sx, &sy, r0, r1, 0, ang, kFilterAll, u.o, who, 0, 0, -1, 0, -1) != 0 &&
				    find_nearby_spot(g, T, px, py, &sx, &sy, 2 * r0, 2 * r1, 0, ang, kFilterAll, u.o, who, 1, 0, -1, 0, -1) != 0) {
					sx = px;
					sy = py;
				}
			} else if (find_nearby_spot(g, T, px, py, &sx, &sy, r0, r1, 0, ang, kFilterNotMe, u.o, who, 0, 0, -1, 0, -1) != 0 &&
			           find_nearby_spot(g, T, px, py, &sx, &sy, r0, r1, 0, ang, kFilterNotMe, u.o, who, 1, 0, -1, 0, -1) != 0) {
				return 1;  // stays inside
			}
		}
		// ---- D
		u.x = sx;
		u.y = sy;
		u.z = find_tcoord_z(g, tcoord_of(sx), tcoord_of(sy), 1);
		remove_from_inside(g, u);
	}
	// ---- E
	unit_set_new_location(g, u, sx, sy, true, true);
	if (u.unit_masks2 & umask2::kTheCeo) unit_update_ceo_position(g, u, -1, -1, tcoord_of(sx), tcoord_of(sy));
	// An aircraft takes its flying height; a unit_flags 0x20 one (helicopters) starts 500 above it.
	if (T.domain == 2 && !u.guys.empty()) {
		guy_update_z(g, u, u.guys[0]);
		if (T.unit_flags & 0x20) guy_set_new_z(u.guys[0], u.guys[0].z + 500, true);
	}
	if (u.o_down >= 0) {
		Unit* f = g.unit(who, u.o_down);
		if (f && f->alive()) unit_come_out(g, *f, 1);
	}
	if (u.type == 52 || u.type == 53) unit_set_anim(g, u, kCharDefault, 1, 1);
	if (!(LD(g, who).flags & leaderflag::kHuman) && !(unit_is_plane(u) && T.domain == 2 && !(T.unit_flags & 0x20)) &&
	    !(u.type >= 50 && u.type <= 53)) {
		u.unit_masks &= ~umask::kMultimove;
		u.path.clear();
		close_orders(g, u, false);
		clear_partial_path(u);
		update_action(g, u);
	}
	// ---- F: rally points (captain only; followers take the captain's angle)
	Object* Xo = X >= 0 ? g.object(Xwho, X) : nullptr;
	if (Xo && Xo->is_unit) unit_set_angle(g, u, static_cast<Unit*>(Xo)->angle, true);
	if (captain && Xo && !Xo->is_unit) {
		Build& XB = *static_cast<Build*>(Xo);
		if (T.uber_size > 1) {
			Group tmp;
			group_clear(tmp, -1);
			group_add(g, tmp, u.o, who, 0, 0);
			slot = groups_push_group(g, who, tmp, 1);
		}
		// An empty city centre on alarm: unless a worker of its owner is still on its way in (action GARRISON to it),
		// a human owner's alarm is over (CITY_ALARM cleared).
		if ((XB.flags & objflag::kCity) && XB.inside_down < 0 && XB.city >= 0 &&
		    size_t(XB.city) < g.cities[size_t(Xwho)].size() &&
		    (g.cities[size_t(Xwho)][size_t(XB.city)].city_flags & cityflag::kAlarm)) {
			bool pending = false;
			for (int32_t k = 0; k < g.objects[size_t(Xwho)].unit_mark && !pending; k++) {
				Unit* w = g.unit(Xwho, k);
				if (!w || !w->alive() || !(w->type >= 50 && w->type <= 53) || action_type(*w) != kGarrison) continue;
				const Order* a = update_action(g, *w);
				pending = a && a->ox == X && a->whom == Xwho;
			}
			if (!pending && (g.leaders[size_t(Xwho)].flags & leaderflag::kHuman))
				g.cities[size_t(Xwho)][size_t(XB.city)].city_flags &= ~cityflag::kAlarm;
		}
		bool final_pt = false;
		int32_t fx = 0, fy = 0, fact = 0, prevx = sx, prevy = sy;
		if (!XB.gather.empty() && !build_gather_inside(XB) && u.order_type() == kOrderNone) {
			const int32_t n = int32_t(XB.gather.size());
			for (int32_t i = 0; i < n; i++) {
				const GatherPoint& p = XB.gather[size_t(i)];
				int32_t qx, qy;
				if (i >= 1) {
					if (find_nearby_spot(g, T, p.x, p.y, &qx, &qy, 0, 0x600, 0, 0x55555555u, kFilterNotMe, u.o, who, 0, 0, -1, 0, -1) != 0)
						continue;
				} else {
					qx = gp_x;
					qy = gp_y;
				}
				if (i == n - 1) {
					final_pt = true;
					fx = p.x;
					fy = p.y;
					fact = p.action;
					break;
				}
				bool special = false, skip = false;
				if (p.action != 0) {
					int32_t bw = -1;
					const int32_t bo = find_any_building_at(g, tcoord_of(p.x), tcoord_of(p.y), who, &bw);
					if (bo >= 0) {
						const Build* bb = g.build(bw, bo);
						const bool peasant = u.type == 50 || u.type == 51;
						if (peasant && p.action == 1 && bw == who) {
							if (!(bb->flags & objflag::kActive)) special = true;
							else if (bb->damage != 0) special = true;
							else if (bb->alive() && is_gather_type(*bb->ptype) && !type_is(*bb->ptype, ptype::kUniversity) &&
							         build_num_gatherers(g, *bb, false, false) < bb->gather_max)
								special = true;
							else skip = true;
						}
						// A friendly building to garrison: the point ends the walk when the unit fits, else it is passed.
						if ((bb->flags & objflag::kActive) && is_ally(g, who, bw) && get_garrison_limit(g, bb->type, bw) != 0 &&
						    type_can_garrison(g, T, bb->type) && p.action == 1) {
							const int32_t cost = (u.unit_masks & umask::kDecoy) ? 0 : T.control_cost;
							if (get_garrison_limit(g, bb->type, bw) < object_num_inside(g, *bb, false) + cost) skip = true;
							else special = true;
						}
						if (T.attack != 0 && !(u.type >= 50 && u.type <= 53) && is_enemy(g, who, bw) && p.action == 2) special = true;
						if (skip) continue;
						if (special) {
							final_pt = true;
							fx = p.x;
							fy = p.y;
							fact = p.action;
							break;
						}
					} else if (T.attack != 0 && !(u.type >= 50 && u.type <= 53) && p.action == 2) {
						continue;
					}
				}
				if (T.uber_size > 1 && slot >= 0) {
					int32_t q2x = qx, q2y = qy;
					find_nearby_spot(g, T, qx, qy, &q2x, &q2y, 0, -1, 0, 0x55555555u, kFilterNotMe, u.o, who, 0, 1, -1, 0, -1);
					group_action_move_to(g, g.groups.g[size_t(slot)], q2x, q2y, kQueueLast, true,
					                     find_angle(q2x - prevx, q2y - prevy), 1, 1, -1, -1, 0);
				} else {
					add_move_facing_order(g, u, qx / 48, qy / 48, find_angle(qx - prevx, qy - prevy), 1, false, kQueueLast, true, -1, -1,
					                      -1, false);
				}
				prevx = qx;
				prevy = qy;
			}
		}
		// ---- G
		if (final_pt) {
			int32_t bw = -1;
			const int32_t bo = find_any_building_at(g, tcoord_of(fx), tcoord_of(fy), who, &bw);
			auto relocate = [&](int32_t tx, int32_t ty) {
				int32_t rx, ry;
				if (find_nearby_spot(g, T, XB.x, XB.y, &rx, &ry, S + K("unit_train_distance"), S + K("unit_train_max_distance"), 0,
				                     find_angle(tx - XB.x, ty - XB.y), kFilterAll, u.o, who, 0, 0, -1, 0, -1) == 0)
					unit_set_new_location(g, u, rx, ry, true, true);
			};
			bool done = false;
			if (bo >= 0) {
				Build& bb = *g.build(bw, bo);
				relocate(bb.x, bb.y);
				if (u.type >= 50 && u.type <= 53) {
					if (u.type <= 51) {
						if (!(bb.flags & objflag::kActive) && bw == who) {
							add_build_order(g, u, bo, bw, kQueueLast, false);
							final_pt = false;
						} else if (bb.damage != 0) {
							add_repair_order(g, u, bo, bw, kQueueLast, false);
							final_pt = false;
						} else if (fact && bb.alive() && is_gather_type(*bb.ptype) && !type_is(*bb.ptype, ptype::kUniversity) &&
						           bw == who) {
							add_gather_order(g, u, bo, kQueueLast, true);
							final_pt = false;
						}
					} else if (fact && bb.alive() && is_gather_type(*bb.ptype) && type_is(*bb.ptype, ptype::kUniversity) &&
					           bw == who) {
						add_gather_order(g, u, bo, kQueueLast, true);
						final_pt = false;
					}
				}
				if ((T.unit_flags2 & 8) && (bb.flags & objflag::kCity) && !is_enemy(g, who, bw)) {
					add_trade_order(g, u, bo, bw, -1, -1, kQueueLast, false);  // (vslot +0x24 is_trade: a city centre)
					final_pt = false;
				}
				// A friendly building with a garrison and room for the type: the captain and its followers garrison there.
				if (final_pt && bb.alive() && (bb.flags & objflag::kActive) && is_ally(g, who, bw) &&
				    get_garrison_limit(g, bb.type, bw) != 0 && type_can_garrison(g, T, bb.type) && fact != 0) {
					add_garrison_order(g, u, bo, bw, false, kQueueLast, false);
					final_pt = false;
					for (Unit* m = u.o_down >= 0 ? g.unit(who, u.o_down) : nullptr; m; m = m->o_down >= 0 ? g.unit(who, m->o_down) : nullptr) {
						add_garrison_order(g, *m, bo, bw, false, kQueueLast, false);
						if (m->o_down == m->o) break;
					}
				}
				if (T.attack != 0 && is_enemy(g, who, bw)) {
					if (fact != 0) {
						for (Unit* m = &u; m; m = m->o_down >= 0 ? g.unit(who, m->o_down) : nullptr) {
							add_attack_order(g, *m, bo, bw, kQueueLast, 1, true);
							if (m->o_down == m->o) break;
						}
					} else if (get_combat_stance(g, u) == kHoldFire) {
						if (slot >= 0) group_action_move_to(g, g.groups.g[size_t(slot)], fx, fy, kQueueNew, false, 0, 1, 0, -1, -1, 0);
						else add_move_order(g, u, fx, fy, 1, false, kQueueNew, false, -1, -1);
					} else if (!type_is_siege(T)) {
						if (slot >= 0) group_action_move_to(g, g.groups.g[size_t(slot)], fx, fy, kQueueNew, false, 0, 2, 0, -1, -1, 0);
						else if (T.uber_size <= 1) add_move_order(g, u, fx, fy, 2, false, kQueueNew, false, -1, -1);
						else
							for (Unit* m = &u; m; m = m->o_down >= 0 ? g.unit(who, m->o_down) : nullptr) add_attack_order(g, *m, bo, bw, kQueueLast, 1, false);
					} else {
						for (Unit* m = &u; m; m = m->o_down >= 0 ? g.unit(who, m->o_down) : nullptr) add_attack_order(g, *m, bo, bw, kQueueLast, 1, false);
					}
					done = true;
				}
			}
			if (!done && final_pt) {
				int32_t uw = -1;
				const int32_t uo = find_unit_with_radius(g, fx, fy, -1, 1, 0, u.o, who, &uw);
				bool attacked = false;
				if (uo >= 0) {
					const Unit* tu = g.unit(uw, uo);
					if (tu) relocate(tu->x, tu->y);
					if (T.attack != 0 && is_enemy(g, who, uw)) {
						for (Unit* m = &u; m; m = m->o_down >= 0 ? g.unit(who, m->o_down) : nullptr)
							add_attack_order(g, *m, uo, uw, kQueueLast, fact ? 1 : 0, fact != 0);
						attacked = true;
					}
				}
				if (!attacked) {
					int32_t orders = 1;
					if (T.attack != 0 && get_combat_stance(g, u) != kHoldFire && T.where >= 0 &&
					    (is_t(g, T.where, ptype::kBarracks) || is_t(g, T.where, ptype::kStable) || is_t(g, T.where, ptype::kDock)))
						orders = 2;
					if (T.uber_size > 1 && slot >= 0) {
						int32_t qx = fx, qy = fy;
						find_nearby_spot(g, T, fx, fy, &qx, &qy, 0, -1, 0, 0x55555555u, kFilterNotMe, u.o, who, 0, 1, -1, 0, -1);
						group_action_move_to(g, g.groups.g[size_t(slot)], qx, qy, kQueueLast, true, find_angle(qx - prevx, qy - prevy), orders,
						                     1, -1, -1, 0);
					} else {
						relocate(fx, fy);
						add_move_facing_order(g, u, fx / 48, fy / 48, find_angle(fx - u.x, fy - u.y), orders, false, kQueueLast, true, -1,
						                      -1, -1, false);
					}
				}
			}
		}
	}
	// ---- H
	if (from_bld && g.frame != 0) {
		// Unit::add_spec_anim_order(1, gpiece, 0) + do_spec_anim: for a type-1 order not leaving an airbase the
		// walk-out order is killed in the same call (do_spec_anim's frame test passes at once).
		Order sa;
		sa.type = kSpecialAnim;
		sa.flags = orderflag::kExplicit;
		add_order(g, u, sa, kQueueFirst);
		kill_current_order(g, u, false);
	}
	(void)gpiece;
	if ((u.unit_masks & umask::kAiControl) && !(T.unit_flags2 & 8) && u.type != ptype::kMerchant &&
	    u.type != ptype::kMerchantDutch && u.type != ptype::kFurTrapper) {
		bool join = false;
		if ((T.unit_flags2 & 0x10) || unit_is(g, u, ptype::kBark)) {
			const uint32_t v = g.rng.get(0, 0xffff);  // @61a1bb / @61a1d5
			join = unit_is(g, u, ptype::kBark) ? (g.frame & int32_t(v % 3)) != 0 : (g.frame & int32_t(v % 2)) != 0;
		} else {
			join = unit_is(g, u, ptype::kSpy);
		}
		if (join) unit_add_to_army(g, u);  // Unit::add_to_army @5f7740 (ai-spec 12.3)
	}
	return 0;
}

int32_t build_train(Game& g, Build& b, int32_t t) {
	const int32_t who = b.who;
	const int32_t uo = init_unit(g, who, t, b.x, b.y, -1, -1, -1);
	if (uo < 0) return uo;
	if (who < 8) g.scen.last_unit_built_o[size_t(who)] = uo;  // ScenarioData::last_unit_built_o
	LD(g, who).last_unit_finished[size_t(t - kUnits)] = int16_t(uo);
	Unit& U = *g.unit(who, uo);
	if (unit_stance_type(*U.ptype) == build_stance_type(g, b.type)) unit_set_stance(g, U, b.stance);
	unit_go_inside(g, U, b.o, who);
	if (b.ptype->obj_masks & 0x200) {
		// Build::train @62fb10: the base's rally points (air patrol waypoints, strafe, rebase; sim/air.cpp).
		air_rally(g, b, U);
		if (unit_is(g, U, ptype::kHelicopter) && unit_come_out(g, U, 0) != 0) {
			object_die(g, U, 0, -1, 0.0f);
			return -1;
		}
	} else {
		int32_t lim = get_garrison_limit(g, b.type, who);
		if (lim == 0) lim = 10;
		if (type_is(*b.ptype, ptype::kUniversity)) {
			// Scholars stay inside up to gather_max (then Build::check_gatherers); everything else leaves.
			if (!(t == 52 || t == 53)) unit_come_out(g, U, 0);
			else if (b.gather_max < object_num_inside(g, b, true)) unit_come_out(g, U, 0);
			else build_check_gatherers(g, b);
		} else if (build_gather_inside(b) && object_num_inside(g, b, false) <= lim && !unit_is(g, U, ptype::kCarrier, true)) {
			// Gathering inside with room: the unit stays garrisoned (the console player's text bubble 0x9b0 over the
			// building is presentation).
		} else if (unit_come_out(g, U, 0) != 0 && object_num_inside(g, b, false) > lim) {
			// Stuck inside an over-full building: the new unit dies.
			object_die(g, U, 0, -1, 0.0f);
			return -1;
		}
	}
	U.unit_masks &= ~umask::kMultimove;
	carrier_full_wing(g, U);  // Build::train: a new carrier comes with a full wing (sim/air.cpp)
	if (g.frame > 0) game_notice(g, 23, who, U.type, -1, b.x, b.y);  // "$UNITTYPE0(s) created." + S_CREATED
	return uo;
}

// ---------------------------------------------------------------- per frame (6.3)

int32_t build_finished(Game& g, Build& b, int32_t t) {
	const int32_t who = b.who;
	Leader& l = LD(g, who);
	const bool trainable = is_unit_type(t) && l.has_tech_bit(t);
	if (trainable) {
		if (l.pop_cap < g.type(t).control_cost + l.control) return 0;
		if ((g.type(t).unit_flags2 & 8) && get_units(g, who, t, 0) >= get_caravan_limit(g, who, 0)) return -1;
		// An airbase trains no plane (but unit_flags 0x20 helicopters) past its aircraft limit.
		if (type_is(*b.ptype, ptype::kAirbase) && !(g.type(t).unit_flags & 0x20) && num_aircraft_here(g, b) >= num_aircraft_limit(g, b))
			return -1;
		build_train(g, b, t);
		return 1;
	}
	if (is_spell_type(t) && leader_has_spell(g, who, t)) {
		build_spell_cast(g, b, t);  // SpellType::cast(o, who, 0, 0)
		return 1;
	}
	if (is_build_type(t) && !(g.type(t).build_flags & 4)) {
		const int32_t old = b.city >= 0 ? city_get_pop_value(g.build(who, g.cities[size_t(who)][size_t(b.city)].o)->type) : 0;
		wall_set_type(g, b, t, 0);
		wall_mask_me(g, b, true, Regen::None);
		l.flags |= leaderflag::kCalcWallStats;
		if (!(b.flags & objflag::kCity)) return 1;
		city_find_buildings(g, who, b.city);
		const int32_t d = city_get_pop_value(b.type) - old;
		l.pop += d;
		g.world_pop += d;
		const int32_t wx = wcoord_of(b.x), wy = wcoord_of(b.y);
		const int32_t reg = g.world.in_w(wx, wy) ? g.world.w(wx, wy).region : 64;
		if (reg < 64) l.reg_pop[size_t(reg)] = int16_t(l.reg_pop[size_t(reg)] + d);
		calc_pop_cap(g, who);
		regions_fix_all_borders(g);
		return 1;
	}
	gain_tech(g, who, t, b.x, b.y, true, true);
	// A Senate trains the government hero of the new government (none yet: gov_hero_frame < 0), else turns the
	// existing one into it (Unit::set_type NORMAL).
	if (type_is(*b.ptype, ptype::kSenate)) {
		const int32_t h = get_gov_hero(g, who);
		if (h >= 0) {
			if (l.gov_hero_frame < 0) {
				build_train(g, b, h);
				return 1;
			}
			const int32_t o = find_gov_hero(g, b.x, b.y, who);
			if (o >= 0) unit_set_type(g, *g.unit(who, o), h, 0);
		}
	}
	return 1;
}

void build_do_queue(Game& g, Build& b, int32_t slot) {
	if (b.queued == 0) return;
	const int32_t who = b.who;
	Leader& l = LD(g, who);
	const int32_t t = slot < b.build_queue.queue_size ? b.build_queue.queue[size_t(slot)].type : -1;
	if (type_is(*b.ptype, ptype::kLibrary) && get_first_library(g, who) != b.o && t != ptype::kDisband) return;
	if (type_is(*b.ptype, ptype::kMissileSilo, true) && b.inside_down >= 0 && l.has_tech_bit(t) && t != ptype::kDisband) return;
	const int32_t tt = train_time(g, b.o, who, t);
	int32_t acc;
	const bool trainable = is_unit_type(t) && l.has_tech_bit(t);
	if (is_build_type(t) || t == ptype::kDisband) {
		acc = K("accel_construct");
	} else if (trainable) {
		acc = K("accel_train");
		const uint8_t bit = uint8_t(who >= 0 && who < 8 ? 1u << who : 0u);
		if (check_population(g, who, t)) {
			l.pop_issues++;
			// Build::do_queue @61e410: the first time in the game, "POPULATION LIMIT REACHED!" (+ "Research military
			// at the library" while the cap is under the game's limit) and S_POP_LIMIT.
			if (bit && !(g.pop_warned & bit)) {
				g.pop_warned = uint8_t(g.pop_warned | bit);
				g.pop_cap_frame[size_t(who)] = g.frame;
				const int32_t limit = game_pop_limit(g);
				game_notice(g, 24, who, 0, l.pop_cap < limit ? 1 : 0, b.x, b.y);
			}
			// 131 "Population Limit!" text bubble over the building every 220 frames while under the game's limit.
			if ((b.o + g.frame) % 220 == 0) {
				const int32_t limit = game_pop_limit(g);
				if (l.pop_cap < limit) game_message(g, who, 0xa3c, kMsgNeon, "", b.x, b.y).style = 2;
			}
		} else if ((g.type(t).unit_flags2 & 8) && get_units(g, who, t, 0) >= get_caravan_limit(g, who, 0)) {
			if (bit && !(g.caravan_warned & bit)) {
				g.caravan_warned = uint8_t(g.caravan_warned | bit);
				game_notice(g, 24, who, 1, 0, b.x, b.y);  // "CARAVAN LIMIT REACHED! Research commerce..."
			}
			// 133 "Caravan Limit!" text bubble every 220 frames.
			if ((b.o + g.frame) % 220 == 0) game_message(g, who, 0xa64, kMsgNeon, "", b.x, b.y).style = 2;
		}
	} else {
		acc = K("accel_research");
	}
	if (g.ai_speed > 1) acc *= g.ai_speed;
	const int32_t jc = slot < b.build_queue.queue_size ? b.build_queue.queue[size_t(slot)].job_counter : -1;
	const int32_t eff = tt == 1 ? 1 : jc;
	const bool done = eff >= tt;
	const int32_t nv = std::min(eff + acc, tt);
	if (jc == 0 && t == ptype::kNuke) game_notice(g, 25, who, t);  // "$CAPTAINKIRK0 is developing NUCLEAR WEAPONS!"
	if (type_is(*b.ptype, ptype::kLibrary)) {
		if (slot + 1 < get_building_cities(g, who) && slot + 1 < b.queued) build_do_queue(g, b, slot + 1);
		if (done) {
			if (build_finished(g, b, t) && (b.flags & objflag::kValid)) build_unqueue(g, b, slot, false);
			return;
		}
		b.build_queue.queue[size_t(slot)].job_counter = nv;
		return;
	}
	if (!done) {
		b.build_queue.queue[size_t(slot)].job_counter = nv;
		return;
	}
	b.build_queue.queue[size_t(slot)].job_counter = tt;
	const int32_t r = build_finished(g, b, t);
	if (r > 0) {
		if (!(b.flags & objflag::kValid)) return;  // (a DISBAND demolished the building)
		const bool repeat = (b.build_masks & bmask::kInfinite) != 0;
		build_unqueue(g, b, slot, false);
		if (trainable && repeat) {
			b.build_masks &= ~bmask::kInfinite;
			if (build_queue_up(g, b, t, 0) == 0) b.build_masks |= bmask::kInfinite;
		}
		return;
	}
	if (slot != 0) return;
	auto non_unit = [&]() {
		for (int32_t i = 1; i < std::min<int32_t>(b.queued, b.build_queue.queue_size); i++) {
			const int32_t v = b.build_queue.queue[size_t(i)].type;
			if (!is_unit_type(v) || !has_tech(g, who, v)) return i;
		}
		return -1;
	};
	int32_t i = non_unit();
	if (i > 0) {
		build_do_queue(g, b, i);
		return;
	}
	if (b.queued < 2 || r >= 0) return;
	i = -1;
	for (int32_t k = 1; k < std::min<int32_t>(b.queued, b.build_queue.queue_size); k++) {
		const int32_t v = b.build_queue.queue[size_t(k)].type;
		const bool hit = type_is(*b.ptype, ptype::kAirbase) ? (v >= 0 && type_is(g.type(v), ptype::kHelicopter)) : v != ptype::kCara;
		if (hit) {
			i = k;
			break;
		}
	}
	if (i > 0) build_do_queue(g, b, i);
}

}  // namespace ron::sim
