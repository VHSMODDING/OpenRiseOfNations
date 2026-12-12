// Per-unit AI (docs/ai-spec.md 12.6): the AI branches of Unit::think after the economy part, Unit::think_scout
// (T1-T6), Unit::think_spellcaster (including its spell orders), Unit::find_goody_box and
// Unit::explore_goody (G1 draws).
//
// Evidence (local, gitignored): re/decomp/ai/Unit_think@005f6e40.c, Unit_think_scout@005f6010.c,
// Unit_think_spellcaster@005f27a0.c, Unit_explore_goody@005f9780.c, re/decomp/ai_port/Unit_find_goody_box@005f2540.c,
// ObjectsData_find_unit_ordered (+ asm: the distance is to the unit's orders_x / orders_y).
#include <algorithm>
#include <cstdio>

#include "sim/ai_internal.hpp"
#include "sim/search.hpp"
#include "sim/combat.hpp"
#include "sim/economy.hpp"
#include "sim/orders.hpp"
#include "sim/spells.hpp"
#include "sim/transport.hpp"
#include "sim/garrison.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

using namespace ai;

namespace {

bool is_special(const Unit& u) { return (u.ptype->unit_flags2 & 0x10) != 0; }
bool is_hero(const Unit& u) { return (u.ptype->unit_flags2 & 0x20) != 0; }
bool is_supply(const Unit& u) { return (u.ptype->unit_flags2 & 0x40) != 0; }

// ObjectsData::find_unit_ordered(x, y, FRIENDLY, who, r, 0x200, BASE_TYPE bt, NOT_ME o) @65bc40: an own unit of base
// type bt (not o) whose current order is a move-family order (1-4, 18, 19, 21) heading within r of (x, y).
int32_t find_unit_ordered(const Game& g, int32_t x, int32_t y, int32_t who, int32_t r, int32_t bt, int32_t o) {
	if (who < 0 || who >= 8) return -1;
	const int32_t wx = wcoord_of(x), wy = wcoord_of(y);
	const int16_t reg = g.world.in_w(wx, wy) ? g.world.w(wx, wy).region : int16_t(-1);
	g.find_who = who;
	g.find_dist = 99999999;
	int32_t best = -1;
	for (int32_t k = 0; k < g.objects[size_t(who)].unit_mark; k++) {
		const Unit* u = g.unit(who, k);
		if (!u || !u->alive() || k == o || !type_is(*u->ptype, bt, false)) continue;
		const Order* a = u->front();
		if (!a) continue;
		const int32_t t = a->type;
		if (!(t == 1 || t == 2 || t == 3 || t == 4 || t == 18 || t == 19 || t == 21)) continue;
		if (g.world.w(wcoord_of(u->x), wcoord_of(u->y)).region != reg) continue;
		const int32_t d = vector_dist(u->orders_x - x, u->orders_y - y);
		if (d <= g.find_dist && d <= r) {
			g.find_dist = d;
			best = k;
		}
	}
	return best;
}

int32_t base_type_of(const Game& g, const Unit& u) {  // UnitType vslot 0xe4 (basic_type)
	int32_t t = u.ptype->type;
	for (int guard = 0; guard < 32; guard++) {
		const int32_t f = g.type(t).from;
		if (f < kUnits || f >= 402) break;
		t = f;
	}
	return t;
}

}  // namespace

// Unit::think_spellcaster @5f27a0. Humans: special units cast COUNTERINTEL on the nearest valid target in range.
// Computer (difficulty >= 2, not a decoy): cloaked spies cast COUNTERINTEL on a friendly target within 5x range, else
// BRIBE on an undamaged enemy combat unit within 5x range; heroes cast their self spells (decoys when idle, forced
// march or ambush on the move); special units SNIPE an undamaged enemy combat unit in range, then make the S1 draw
// and (one time in three, or always in an army) cast COUNTERINTEL in range.
int32_t think_spellcaster(Game& g, Unit& u) {
	const Leader& L = LD(g, u.who);
	auto mana_for = [&](int32_t t) { return unit_mana(g, u) >= u.mana_burn + g.type(t).mana; };
	auto castable = [&](int32_t t) { return spell_is_castable(g, t, u.o, u.who, false) != 0 && mana_for(t); };
	auto cast_at = [&](int32_t o, int32_t t) {
		add_cast_order(g, u, o, g.find_who, u.x, u.y, t, kQueueFirst, false);
		return 1;
	};
	// ObjectsData::find(..., FILTER_SPELL_TARGET, t, who) / find_unit(SEARCH_ENEMY, ..., FILTER_COMBAT).
	auto find_any = [&](int32_t s, int32_t t, int32_t mul) {
		return objects_find(g, u.x, u.y, s, u.who, spell_get_range(g, t, u.who, -1, -1) * mul, filter::kSpellTarget, t,
		                    u.who);
	};
	auto find_enemy = [&](int32_t t, int32_t mul) {
		return objects_find_unit(g, u.x, u.y, search::kEnemy, u.who, spell_get_range(g, t, u.who, -1, -1) * mul, 0,
		                         filter::kSpellTarget, t, u.who, filter::kCombat, 0, 0);
	};
	if (L.flags & leaderflag::kHuman) {
		if (!is_special(u) || !castable(spell::kCounterintel)) return 0;
		const int32_t o = find_any(search::kAll, spell::kCounterintel, 1);
		return o < 0 ? 0 : cast_at(o, spell::kCounterintel);
	}
	if (get_diff(g, u.who) < 2 || (u.unit_masks & umask::kDecoy)) return 0;
	if (type_is(*u.ptype, ptype::kSpy)) {
		if (!unit_is_cloaked(u)) return 0;
		if (castable(spell::kCounterintel)) {
			const int32_t o = find_any(search::kFriendly, spell::kCounterintel, 5);
			if (o >= 0) return cast_at(o, spell::kCounterintel);
		}
		if (castable(spell::kBribe)) {
			const int32_t o = find_enemy(spell::kBribe, 5);
			if (o >= 0) return cast_at(o, spell::kBribe);
		}
		return 0;
	}
	if (!is_special(u)) {
		if (!(u.ptype->unit_flags2 & 0x20)) return 0;  // UnitData::is_hero
		int32_t t;
		if (!unit_is_moving(u)) {
			// Idle: Create Decoys, unless the leader already has a decoy.
			const int32_t mark = g.objects[size_t(u.who)].unit_mark;
			for (int32_t o = 0; o < mark; o++) {
				const Unit* d = g.unit(u.who, o);
				if (d && d->alive() && d->o_up < 0 && (d->unit_masks & umask::kDecoy)) return 0;
			}
			if (!mana_for(spell::kDecoy)) return 0;
			t = spell::kDecoy;
		} else {
			if (u.guys.empty() || u.guys[0].avg_speed == 0) return 0;
			if (!(L.flags & 0x8000) && (rnd_raw(g) & 1)) {  // no forced march running: a coin
				if (!mana_for(spell::kMarch)) return 0;
				t = spell::kMarch;
			} else {
				// Ambush, in someone else's territory.
				const int32_t wx = wcoord_of(u.x), wy = wcoord_of(u.y);
				const int32_t terr = g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
				if (terr < 0 || terr == u.who) return 0;
				if (!mana_for(spell::kAmbush)) return 0;
				t = spell::kAmbush;
			}
		}
		add_cast_order(g, u, -1, -1, u.x, u.y, t, kQueueFirst, false);
		return 1;
	}
	if (castable(spell::kSniper)) {
		const int32_t o = find_enemy(spell::kSniper, 1);
		if (o >= 0) return cast_at(o, spell::kSniper);
	}
	const int32_t r = rnd_raw(g);
	if (r % 3 != 0 && object_get_army(g, u) < 0) return 0;
	if (!castable(spell::kCounterintel)) return 0;
	const int32_t o = find_any(search::kAll, spell::kCounterintel, 1);
	return o < 0 ? 0 : cast_at(o, spell::kCounterintel);
}

namespace {

int32_t find_goody_box(Game& g, Unit& u) {  // Unit::find_goody_box @5f2540
	if (u.ptype->domain != 0) return 0;
	const World& w = g.world;
	const int32_t ux = wcoord_of(u.x), uy = wcoord_of(u.y);
	if (!w.in_w(ux, uy)) return 0;
	const int16_t reg = w.w(ux, uy).region;
	for (int32_t k = 0; k < 49; k++) {
		const int32_t x = ux + move_x[k], y = uy + move_y[k];
		if (!w.in_w(x, y)) continue;
		const WData& d = w.w(x, y);
		if (d.region != reg || !(d.flags & wflag::kGoody)) continue;
		if (!(was_seen(g, 2 * x + 1, 2 * y + 1, u.who) || was_seen(g, 2 * x, 2 * y + 1, u.who) ||
		      was_seen(g, 2 * x + 1, 2 * y, u.who) || was_seen(g, 2 * x, 2 * y, u.who)))
			continue;
		bool take = World::is_ocean(d);
		if (!take) {
			const int32_t it = find_goody_at_wcoord(g, x, y);
			take = it < 0 || item_is_seen(g, g.items[size_t(it)], u.who);
		}
		if (!take) continue;
		if (x == wcoord_of(u.orders_x) && y == wcoord_of(u.orders_y)) return 0;
		unit_get_goody_box(g, u, x, y);
		return 1;
	}
	return 0;
}

}  // namespace

// ---------------------------------------------------------------- explore_goody (G1)

void explore_goody(Game& g, Unit& u) {  // Unit::explore_goody @5f9780
	World& w = g.world;
	const int32_t wx = wcoord_of(u.x), wy = wcoord_of(u.y);
	if (!w.in_w(wx, wy)) return;
	const int32_t it = find_goody_at_wcoord(g, wx, wy);
	if (it >= 0) g.items[size_t(it)].flags = uint8_t(g.items[size_t(it)].flags & ~objflag::kValid);  // Item close
	WData& d = w.w(wx, wy);
	if (d.down >= 0) {  // the item terminal at the end of the object chain is cut
		int32_t co = d.down, cw = d.down_who;
		while (co >= 0) {
			Object* ob = g.object(cw, co);
			if (!ob) break;
			if (ob->down == -3) ob->down = -1;
			co = ob->down;
			cw = ob->down_who;
		}
	}
	d.flags = uint16_t(d.flags & 0x7fff);
	if (g.frame == 0) return;
	Leader& L = LD(g, u.who);
	int32_t best_g = -1, best_v = 99999999;
	for (int32_t gd = 0; gd < 6; gd++) {
		if (type_avail(g, u.who, gd, 1) == 0 || gd == 3) continue;
		const int32_t v = L.bucket[size_t(gd)] + rnd_raw(g) % 25;
		if (v < best_v) {
			best_v = v;
			best_g = gd;
		}
	}
	int32_t amount = has_tribe_bonus(g, u.who, 9) ? L.science * K("spanish_ruins") + K("spanish_ruins_base")
	                                              : L.science * K("goody_box_age") + K("goody_box");
	if (best_g < 0) best_g = 2;
	L.bucket[size_t(best_g)] += amount;
	L.goody_box_resources += amount;
	GameEvent e;  // the "EXPLORATION: +n good" line (presentation)
	e.frame = g.frame, e.kind = 13, e.who = u.who, e.value = best_g, e.o = amount, e.x = u.x, e.y = u.y;
	g.events.push_back(e);
}

// Region::go_here @6810f0: 1 an unclaimed resource region (no own city or citizen, no rival city that fills it),
// 2 a region with an enemy city where I have no city (or the strategy marks it 4), 4 an enemy city next to mine.
static int32_t region_go_here(const Game& g, const Region& r, int32_t me) {
	int32_t v = 0;
	const Leader& M = g.leaders[size_t(me)];
	const int32_t ri = r.region & 63;
	if ((r.flags & region_flag::kResource) && M.reg_cities[size_t(ri)] == 0 && M.reg_peasants[size_t(ri)] == 0) {
		v = 1;
		for (int32_t i = 0; i < 8; i++) {
			const Leader& L = g.leaders[size_t(i)];
			if (i != me && (L.flags & leaderflag::kActive) && L.reg_cities[size_t(ri)] != 0 &&
			    r.size < int32_t(uint16_t(L.reg_cities[size_t(ri)])) * 200) { v = 0; break; }
		}
	}
	for (int32_t i = 0; i < 8; i++) {
		const Leader& L = g.leaders[size_t(i)];
		if (!(L.flags & leaderflag::kActive) || i == me) continue;
		if (M.diplos(i) != 0 && L.diplos(me) != 0) continue;
		if (L.reg_cities[size_t(ri)] == 0) continue;
		if (M.reg_cities[size_t(ri)] == 0 || (M.strategy[size_t(ri)] & 4)) v |= 2;
		else v |= 4;
	}
	return v;
}

// Region::coast_here @681020: the direction (1..8) from wcoord (x, y) of region r (or of the sea) to the other one.
static int32_t region_coast_here(const Game& g, const Region& r, int32_t sea, int32_t x, int32_t y) {
	if (!g.regions.is_coast(r.region, sea)) return 0;
	const int32_t here = g.world.w(x, y).region;
	if (here != r.region) {
		if (here != sea) return 0;
		sea = r.region;
	}
	for (int32_t k = 1; k < 9; k++) {
		const int32_t nx = x + move_x[k], ny = y + move_y[k];
		if (!g.world.in_w(nx, ny)) continue;
		if (g.world.get_tregion(nx * 4 + 2, ny * 4 + 2) == sea) return k;
	}
	return 0;
}

// WorldData::num_waterhalf @6b4db0: the water tcoords of a half-water wcoord (flag 0x100), else 0.
static int32_t num_waterhalf(const World& w, int32_t x, int32_t y) {
	if (!(w.w(x, y).flags & 0x100)) return 0;
	int32_t n = 0;
	for (int32_t i = 0; i < 16; i++)
		if ((w.t(x * 4 + (i & 3), y * 4 + (i >> 2)) & 0x30) == 0x20) n++;
	return n;
}

// Unit::think_civilian_transport @5f40d0: ship the unit to a coastal wcoord of another landmass that shares a sea with
// its own. mode 1 (think_peasant): AI citizens on own territory, one transported citizen per city at most.
int32_t think_civilian_transport(Game& g, Unit& u, int32_t mode) {
	const int32_t who = u.who;
	Leader& L = LD(g, who);
	const int32_t dom = u.ptype->domain;
	if (dom == 1 && !(u.ptype->unit_flags & 0x10)) return 0;
	if (dom != 2) {
		const uint32_t f = L.flags;
		const int32_t lvl = (f & 0x100) ? 3 : (f & 0x200) ? 2 : int32_t((f >> 10) & 1);
		// ObjectData::is_cargo @653600: a land unit type.
		const bool cargo = u.type >= 50 && u.type < 0x19e && dom == 0;
		if (lvl < unit_transport_type(u) || !unit_can_transport(u) || !cargo) {
			if (!(u.unit_masks & umask::kAutoExplore)) return 0;
			return think_scout(g, u, 1);
		}
	}
	const int32_t uwx = wcoord_of(u.x), uwy = wcoord_of(u.y);
	const int32_t R = g.world.get_tregion(tcoord_of(u.x), tcoord_of(u.y));
	if (mode != 0) {
		if (L.city_num <= L.xport_peasants) return 0;
		if (g.world.w(uwx, uwy).who != who) return 0;
		if (L.reg_cities[size_t(R & 63)] == 0) return 0;
	}
	int32_t found_r = -1, best = 99999999, bx = 0, by = 0;
	for (int32_t ri = 1; ri < 64; ri++) {
		const Region& T = g.regions.r[size_t(ri)];
		if (T.size == 0) continue;
		const int32_t gh = region_go_here(g, T, who);
		bool want;
		if (gh & 1) want = mode == 0 ? !(T.scouted & (1u << who)) : L.reg_xport_peasants[size_t(ri)] == 0;
		else if (mode == 0 && (gh & 2)) want = !(T.scouted & (1u << who));
		else continue;
		if (!want) continue;
		int32_t sea = 0x41;
		for (; sea < 0x7f; sea++)
			if (g.regions.r[size_t(sea)].size != 0 && g.regions.is_coast(sea, R) && g.regions.is_coast(sea, ri)) break;
		if (sea == 0x7f) continue;
		const int32_t step = std::max(16, T.size / 50);
		const int32_t n = int32_t(T.coords.size());
		int32_t start = u.o + g.frame;
		for (int32_t a = 0; a < step; a++, start++) {
			int32_t i = start % step;
			if (i >= n) continue;
			bool hit = false;
			for (; i < n; i += step) {
				const int32_t x = T.coords[size_t(i)].x, y = T.coords[size_t(i)].y;
				if (!region_coast_here(g, T, sea, x, y) || num_waterhalf(g.world, x, y) != 0) continue;
				hit = true;
				const int32_t v = vector_dist(x - uwx, y - uwy) * std::max(1, danger_at_w(g, who, x, y));
				if (v >= 0 && v < best) best = v, found_r = ri, bx = x, by = y;
			}
			if (hit) break;
		}
	}
	if (found_r < 0) {
		if (!(u.unit_masks & umask::kAutoExplore)) return 0;
		return think_scout(g, u, 1);
	}
	Group group;
	group_clear(group, -1);
	group_add(g, group, u.o, who, 0, 0);
	const int32_t id = groups_push_group(g, who, group, 1);
	if (id >= 0)
		group_action_move_near(g, g.groups.g[size_t(id)], bx * 0x300 + 0x180, by * 0x300 + 0x180, 0, kQueueNew, false, 0,
		                       (u.unit_masks & umask::kAutoExplore) ? kExploreTo : kMoveTo, 0, -1, -1, 0);
	if (mode != 0) {
		L.xport_peasants++;
		const int32_t r2 = g.world.w(bx, by).region;
		if (r2 >= 0 && r2 < 64) L.reg_xport_peasants[size_t(r2)]++;
	}
	return 1;
}

void unit_go_to(Game& g, Unit& u, int32_t x, int32_t y, int32_t ord, int32_t r0, int32_t r1) {
	if (find_nearby_spot(g, *u.ptype, x, y, &x, &y, r0, r1, 0, 0x55555555u, kFilterNotMe, u.o, u.who, 0, 1, -1, 0, -1) != 0)
		return;
	Group tmp;
	group_clear(tmp, -1);
	group_add(g, tmp, u.o, u.who, 0, 0);
	const int32_t id = groups_push_group(g, u.who, tmp, 1);
	if (id >= 0) group_action_move_to(g, g.groups.g[size_t(id)], x, y, kQueueNew, false, 0, ord, 0, -1, -1, 0);
}

void unit_go_to_city(Game& g, Unit& u, int32_t city, int32_t who, int32_t ord) {
	if (who < 0 || who >= 8 || city < 0 || size_t(city) >= g.cities[size_t(who)].size()) return;
	const Object* c = g.object(who, g.cities[size_t(who)][size_t(city)].o);
	if (!c) return;
	if (vector_dist(c->x - u.x, c->y - u.y) > 0x480) unit_go_to(g, u, c->x, c->y, ord, 0x240, 0);
}

static void think_carry(Game& g, Unit& u) {
	if (!u.on_map() || !u.orders.empty()) return; // the original route remains authoritative
	if (u.inside_down < 0) {
		if (type_is(*u.ptype, ptype::kTransportBarge)) unit_die(g, u, 0);
		return;
	}
	const Unit* cargo = g.unit(u.inside_down_who, u.inside_down);
	if (!cargo) return;
	int32_t tx = -1, ty = -1;
	const int army = object_get_army(g, *cargo);
	if (army >= 0 && army < 16) {
		const Army& a = g.armies[size_t(cargo->who)][size_t(army)];
		if (a.valid) { tx = a.muster_x * 768 + 384; ty = a.muster_y * 768 + 384; }
	}
	if (tx < 0) {
		int32_t dist = -1;
		for (const City& c : g.cities[size_t(u.who)]) if (c.valid()) {
			int d = vector_dist(c.x - u.x, c.y - u.y);
			if (c.city_flags & cityflag::kUnderAttack) d /= 4;
			if (dist < 0 || d < dist) dist = d, tx = c.x, ty = c.y;
		}
	}
	if (tx < 0) return;
	Group group; group_clear(group, -1); group_add(g, group, u.o, u.who, 0, 0);
	const int id = groups_push_group(g, u.who, group, 1);
	if (id >= 0) group_action_move_near(g, g.groups.g[size_t(id)], tx, ty, 0, kQueueNew, false, 0, kMoveTo, 0, -1, -1, 0);
}

// ---------------------------------------------------------------- think_scout (T1-T6)

int32_t think_scout(Game& g, Unit& u, int32_t region_mode) {  // Unit::think_scout @5f6010
	const int32_t who = u.who;
	Leader& L = LD(g, who);
	const World& w = g.world;
	if (u.ptype->domain == 0 && find_goody_box(g, u)) return 1;
	if (!(L.flags & leaderflag::kHuman) && u.alive() && (u.ptype->unit_flags2 & 2) && think_spellcaster(g, u)) return 1;
	const int32_t ux = wcoord_of(u.x), uy = wcoord_of(u.y);
	const int32_t R = w.get_tregion(tcoord_of(u.x), tcoord_of(u.y));
	const Region& RG = g.regions.r[size_t(R & 127)];
	int32_t tx = region_mode, ty = region_mode;
	auto issue = [&](int32_t x, int32_t y) {
		Group tmp;
		group_clear(tmp, -1);
		group_add(g, tmp, u.o, who, 0, 0);
		const int32_t id = groups_push_group(g, who, tmp, 1);
		if (id >= 0) group_action_move_to(g, g.groups.g[size_t(id)], x * 0xc0 + 0x60, y * 0xc0 + 0x60, kQueueNew, false, 0,
		                                  kExploreTo, 0, -1, -1, 0);
		return 1;
	};
	// (A) region mode: a random passable cell of the own region.
	if (region_mode != 0 && RG.size > 5) {
		const int32_t n = RG.size;
		int32_t i = (n == 1 || n - 1 < 0) ? 0 : rnd_raw(g) % n;  // T1
		int32_t tries = 0;
		while (w.w(RG.coords[size_t(i)].x, RG.coords[size_t(i)].y).flags & 0x70) {
			i = (n == 1 || n - 1 < 0) ? 0 : rnd_raw(g) % n;  // T1'
			if (++tries > 15) return 1;
		}
		return issue(RG.coords[size_t(i)].x * 4 + 2, RG.coords[size_t(i)].y * 4 + 2);
	}
	int32_t best = 99999999;
	int32_t home = objects_find_city(g, u.x, u.y, search::kFriendly, who, 0x200, filter::kAll, 0, 0);
	if (home < 0) home = 0;
	const int32_t dom = u.ptype->domain;
	const bool auto_explore = (u.unit_masks & umask::kAutoExplore) != 0;
	bool skipB = auto_explore || u.type == 50 || u.type == 51 || type_is(*u.ptype, ptype::kSpy) || dom == 1;
	int32_t evals = 0;
	bool doC = skipB || L.city_num == 0;
	if (!doC) {
		// (B) scout the cities (own first, from the home city; one foreign city per leader).
		int32_t rings = 12;
		const Circles& CI = circles();
		bool stop_all = false;
		for (int32_t jj = 0; jj < 8 && !stop_all; jj++) {
			const int32_t j = (who + jj) & 7;
			const Leader& J = LD(g, j);
			if (!(J.flags & leaderflag::kActive) || J.reg_cities[size_t(R & 63)] == 0) continue;
			if (j != who && is_ally(g, j, who)) continue;
			const int32_t cm = J.city_mark;
			auto& cl = g.cities[size_t(j)];
			for (int32_t ci = 0; ci < cm && !stop_all; ci++) {
				const int32_t idx = ((j == who ? home : 0) + ci) % cm;
				if (size_t(idx) >= cl.size()) continue;
				City& C = cl[size_t(idx)];
				if (!C.valid() || (dom == 0 && C.reg != R) || (C.scouted & (1 << who))) continue;
				int32_t step = 1, lim = rings;
				if (u.unit_masks & umask::kAiControl) {
					if (j == who) step = 2;
					else rings = lim = 3;
				}
				const int32_t cwx = wcoord_of(C.x), cwy = wcoord_of(C.y);
				int32_t r = 1;
				while (r < rings) {
					const int32_t m = g.frame % 8;
					const int32_t stride = r / 4 + m + 1;
					const int32_t cr = CI.radius[size_t(r)], cr0 = CI.radius[size_t(r - 1)];
					const int32_t s0 = (cr == 1 || cr - 1 < 0) ? 0 : rnd_raw(g) % cr;  // T2
					const int32_t jit = (r / 4 + m >= 1) ? rnd_raw(g) % stride : 0;  // T3
					for (int32_t p = cr0 + jit; p < cr; p += stride) {
						const int32_t q = cr0 + (s0 + p) % (cr - cr0);
						const int32_t cx = cwx + CI.x[size_t(q)], cy = cwy + CI.y[size_t(q)];
						if (lim + 1 < r) {  // two rings past the best ring: stop this city
							r = rings + 1;
							break;
						}
						if (!w.in_w(cx, cy)) continue;
						bool eligible = dom == 2;
						if (!eligible && w.w(cx, cy).region == R) {
							const bool water = (w.t(4 * cx + 2, 4 * cy + 2) & 0x30) == 0x20;
							eligible = dom == 0 ? !water : water;
						}
						if (!eligible) continue;
						if (++evals > 0x600) {
							stop_all = true;
							break;
						}
						int32_t q2 = w.w(cx, cy).who;
						if (q2 < 0) q2 = who;
						const bool cand = !was_really_seen(g, 2 * cx + 1, 2 * cy + 1, who) ||
						                  (q2 == who && (w.w(cx, cy).flags & wflag::kGoody));
						if (!cand || unit_invalid_loc(g, u, 4 * cx + 2, 4 * cy + 2, false, false, false, false, false)) continue;
						int32_t s = 8 * vector_dist(ux - cx, uy - cy) + (rnd_raw(g) & 7);  // T4
						if (j != who && (L.treaty(j) & 3) == 0) s *= (J.flags & leaderflag::kHuman) ? 2 : 4;
						s += (q2 != who ? 4 : 0) + danger_at_w(g, who, cx, cy);
						if (L.city_num == 0 && (w.w(cx, cy).goods & 2)) s /= 2;
						else if (L.city_num == 1 && (w.w(cx, cy).goods & 0x10)) s /= 2;
						if (s < best && find_unit_ordered(g, cx * 0x300 + 0x180, cy * 0x300 + 0x180, who, 0x600,
						                                  base_type_of(g, u), u.o) < 0) {
							best = s;
							tx = 4 * cx + 2;
							ty = 4 * cy + 2;
							lim = std::min(lim, r);
						}
					}
					if (stop_all) break;
					r += step;
				}
				if (stop_all) break;
				if (r == 8 + 4 * (j == who ? 1 : 0)) C.scouted = int16_t(C.scouted | (1 << who));
				rings = 8;
				if (j != who) break;
			}
		}
		doC = best > 199;
	}
	if (doC) {
		// (C) unexplored cells of the region.
		const bool spyish = !(L.flags & leaderflag::kHuman) && (type_is(*u.ptype, ptype::kSpy) || is_special(u) || dom == 1);
		const int32_t n = std::max(1, (RG.size + 99) / 100);
		const int32_t stride = n + g.frame % 8;
		int32_t i = (stride == 1 || stride - 1 < 0) ? 0 : rnd_raw(g) % stride;  // T5
		for (; i < RG.size && size_t(i) < RG.coords.size(); i += stride) {
			const int32_t cx = RG.coords[size_t(i)].x, cy = RG.coords[size_t(i)].y;
			if (!(who < 8 && g.info.reveal_map != 3 && !(L.flags & leaderflag::kRevealEnemy) &&
			      L.num_units[size_t(371 - kUnits)] == 0 &&
			      !(w.seen2[size_t(2 * cy + 1) * size_t(w.fog_xs) + size_t(2 * cx + 1)] & L.ally_mask)))
				continue;
			if (unit_invalid_loc(g, u, 4 * cx + 2, 4 * cy + 2, false, false, false, false, false)) continue;
			bool eligible;
			if (dom == 2) eligible = true;
			else if (dom == 0 || !u.on_map()) eligible = (w.t(4 * cx + 2, 4 * cy + 2) & 0x30) != 0x20;
			else eligible = World::is_ocean(w.w(cx, cy));
			if (!eligible) continue;
			int32_t s = 16 * vector_dist(ux - cx, uy - cy) + (rnd_raw(g) & 7);  // T6
			int32_t q2 = w.w(cx, cy).who;
			if (q2 < 0) q2 = who;
			if (!spyish) {
				s += danger_at_w(g, who, cx, cy) + (q2 != who ? 4 : 0);
			} else {
				if (q2 >= 0 && !is_ally(g, who, q2)) s /= 4;
				if (w.t(4 * cx + 2, 4 * cy + 2) & 0x100) s /= 2;
			}
			if (2 * s < best &&
			    find_unit_ordered(g, cx * 0x300 + 0x180, cy * 0x300 + 0x180, who, 0x600, base_type_of(g, u), u.o) < 0) {
				best = 2 * s;
				tx = 4 * cx + 2;
				ty = 4 * cy + 2;
			}
		}
	}
	if (best > 99999998) {
		g.regions.r[size_t(R & 127)].scouted |= uint8_t(1u << who);
		if (dom == 1) return unit_add_to_army(g, u) >= 0 ? 1 : 0;
		if ((u.type == 50 || u.type == 51) && !auto_explore && L.reg_cities[size_t(R & 63)] == 0) return 0;
		return think_civilian_transport(g, u, 0);
	}
	return issue(tx, ty);
}

// ---------------------------------------------------------------- Unit::think, AI part (12.6 steps 12-16)

void think_ai(Game& g, Unit& u, bool tick) {
	(void)tick;
	const Leader& L = LD(g, u.who);
	if (L.flags & leaderflag::kCoopSolo) return;  // step 12
	if (u.ptype->carry != 0 && !type_is(*u.ptype, ptype::kCarrier, true)) {
		think_carry(g, u);
		return;
	}
	if (is_supply(u) || is_hero(u)) {  // step 14
		unit_add_to_army(g, u);
		return;
	}
	if (!(u.ptype->role & 0x10) && !type_is(*u.ptype, ptype::kSpy)) return;  // step 15
	if (object_get_army(g, u) < 0) think_scout(g, u, 0);                     // step 16
}

int32_t ai_find_goody_box(Game& g, Unit& u) { return find_goody_box(g, u); }

}  // namespace ron::sim
