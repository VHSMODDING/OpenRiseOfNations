// Heroes (docs/heroes-spec.md); see sim/heroes.hpp. Every function names the original it ports.
#include "sim/heroes.hpp"

#include <algorithm>

#include "sim/ai.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/rules.hpp"
#include "sim/spells.hpp"
#include "sim/placement.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

namespace {

inline Leader& LD(Game& g, int32_t who) { return g.leaders[size_t(who)]; }
inline const Leader& LD(const Game& g, int32_t who) { return g.leaders[size_t(who)]; }
int32_t konst(const Game& g, const char* name) {
	const int off = constant_offset(name);
	return off < 0 ? 0 : g.rules->constants.at(uint32_t(off));
}
const Unit* hero_unit(const Game& g, int32_t who, int32_t o) {
	const Unit* u = g.unit(who, o);
	return u && u->alive() ? u : nullptr;
}

}  // namespace

// Heroes::init_hero @73a330: the first unused slot below the mark; else slot `mark` when the list already holds it;
// else a new slot appended. The mark rises to cover the slot.
int32_t heroes_init(Game& g, int32_t who, int32_t o) {
	auto& v = g.heroes[size_t(who)];
	int32_t& mark = LD(g, who).hero_mark;
	int32_t slot = -1;
	for (int32_t i = 0; i < mark; i++)
		if (!(v[size_t(i)].flags & 1)) {
			slot = i;
			break;
		}
	if (slot < 0) {
		if (mark < int32_t(v.size())) {
			slot = mark;
			mark++;
		} else {
			v.emplace_back();
			slot = int32_t(v.size()) - 1;
		}
	}
	mark = std::max(mark, slot + 1);
	HeroRec& h = v[size_t(slot)];
	h.hero = int16_t(slot);
	h.o = int16_t(o);
	h.who = int8_t(who);
	h.spells.clear();  // Caster +8 count = 0
	h.flags = 1;
	return slot;
}

// Heroes::close_hero @73a480: the hero's running spells end (Caster::process_spells with `all`: TODO(spells)), the
// slot is freed and the mark drops over trailing free slots.
void heroes_close(Game& g, int32_t who, int32_t slot) {
	auto& v = g.heroes[size_t(who)];
	if (slot < 0 || size_t(slot) >= v.size()) return;
	if (v[size_t(slot)].o >= 0) caster_process_spells(g, who, slot, true);
	HeroRec& h = v[size_t(slot)];
	h.spells.clear();
	h.flags &= uint8_t(~1);
	h.who = -1;
	h.o = -1;
	int32_t& mark = LD(g, who).hero_mark;
	while (mark > 0 && !(v[size_t(mark - 1)].flags & 1)) mark--;
}

// LeaderData::get_general_upgrade @6e0830: GENERALS_UPGRADE_1..3 (773..775) held.
int32_t general_upgrade(const Game& g, int32_t who) {
	int32_t n = 0;
	for (int32_t t = 773; t <= 775; t++) n += has_preq(g, who, t) ? 1 : 0;
	return n;
}

// HeroData::get_radius @739e50 (tiles).
int32_t hero_radius(const Game& g, int32_t who, int32_t slot) {
	const HeroRec& h = g.heroes[size_t(who)][size_t(slot)];
	const Unit* u = g.unit(who, h.o);
	int32_t r = konst(g, "general_radius") * (general_upgrade(g, who) + 3) / 2;
	if (!u) return r;
	auto is = [&](int32_t t, bool strict) { return unit_is(g, *u, t, strict); };
	if (is(0x168, false)) r = (konst(g, "parmenio_radius_adjust") * r) / 256;  // PARMENIO (x/256, truncated)
	if (is(0x170, false)) r = konst(g, "wellington_radius") * r / 100;        // WELLINGTON
	if (is(0x176, false)) r = konst(g, "kutosov_radius") * r / 100;           // KUTUZOV
	if (has_wonder(g, who, 0x211)) r += konst(g, "terra_cotta_range");        // TERRA_COTTA_ARMY
	if (is(0x160, true) || is(0x162, true) || is(0x164, true)) r += konst(g, "mil_patriot_radius_bonus");
	if (is(0x161, true) || is(0x163, true) || is(0x165, true)) r += konst(g, "econ_patriot_radius_bonus");
	return r;
}

int32_t find_hero(const Game& g, int32_t x, int32_t y, int32_t who, uint32_t mask, int32_t type, int32_t slack) {
	if (who < 0 || who >= 8) return -1;
	const auto& v = g.heroes[size_t(who)];
	const int32_t mark = LD(g, who).hero_mark;
	for (int32_t i = 0; i < mark && size_t(i) < v.size(); i++) {
		const HeroRec& h = v[size_t(i)];
		if (!(h.flags & 1)) continue;
		const Unit* u = hero_unit(g, who, h.o);
		if (!u || !u->on_map()) continue;
		if (type >= 0 && !unit_is(g, *u, type, false)) continue;
		const int32_t r = hero_radius(g, who, i);
		if (vector_dist(u->x - x, u->y - y) - slack <= r * 0xc0 && (mask == 0 || (u->unit_masks & mask)))
			return h.o;
	}
	return -1;
}

int32_t has_general(const Game& g, const Object& ob, uint32_t mask, int32_t type) {
	if (ob.is_unit && ob.alive()) {
		const Unit& u = static_cast<const Unit&>(ob);
		if (u.ptype && (u.ptype->unit_flags2 & 0x20) && (mask == 0 || (u.unit_masks & mask)) &&
		    (type < 0 || unit_is(g, u, type, false)))
			return u.o;
	}
	int32_t slack = 0;
	if (!ob.is_unit && ob.ptype) slack = (ob.ptype->x_size + ob.ptype->y_size) * 0x60;
	if (ob.who < 0 || ob.who >= 8) return -1;
	if (type >= kUnits && type < kEndUnits && LD(g, ob.who).num_units[size_t(type - kUnits)] == 0) return -1;
	return find_hero(g, ob.x, ob.y, ob.who, mask, type, slack);
}

int32_t find_gov_hero(const Game& g, int32_t x, int32_t y, int32_t who) {
	return objects_find_unit(g, x, y, search::kFriendly, who, -1, 0x20000, filter::kGovHero, 0, 0, filter::kAll, 0, 0);
}

int32_t supplies_init(Game& g, int32_t who, int32_t o) {
	auto& v = g.supplies[size_t(who)];
	int32_t& mark = LD(g, who).supply_mark;
	int32_t slot = -1;
	for (int32_t i = 0; i < mark; i++)
		if (!(v[size_t(i)].flags & 1)) {
			slot = i;
			break;
		}
	if (slot < 0) {
		if (mark < int32_t(v.size())) {
			slot = mark;
			mark++;
		} else {
			v.emplace_back();
			slot = int32_t(v.size()) - 1;
		}
	}
	mark = std::max(mark, slot + 1);
	SupplyRec& s = v[size_t(slot)];
	s.slot = int16_t(slot);
	s.o = int16_t(o);
	s.who = int8_t(who);
	s.flags = 1;
	return slot;
}

void supplies_close(Game& g, int32_t who, int32_t slot) {
	auto& v = g.supplies[size_t(who)];
	if (slot < 0 || size_t(slot) >= v.size()) return;
	SupplyRec& s = v[size_t(slot)];
	s.flags &= uint8_t(~1);
	s.who = -1;
	s.o = -1;
	int32_t& mark = LD(g, who).supply_mark;
	while (mark > 0 && !(v[size_t(mark - 1)].flags & 1)) mark--;
}

// SUPPLY_WAGONS_1..3 (763..765); the BUY_SELL tribe-bonus branch of the loop is out of its range.
int32_t supply_upgrade(const Game& g, int32_t who) {
	int32_t n = 0;
	for (int32_t t = 763; t <= 765; t++) n += has_preq(g, who, t) ? 1 : 0;
	return n;
}

int32_t supply_radius(const Game& g, int32_t who) {
	int32_t r = konst(g, "supply_radius") + konst(g, "supply_radius_upgrade") * supply_upgrade(g, who);
	if (has_wonder(g, who, 0x211)) r += konst(g, "terra_cotta_range");  // TERRA_COTTA_ARMY
	return r;
}

int32_t find_supply(const Game& g, int32_t x, int32_t y, int32_t who) {
	if (who < 0 || who >= 8) return -1;
	const auto& v = g.supplies[size_t(who)];
	const int32_t mark = LD(g, who).supply_mark;
	for (int32_t i = 0; i < mark && size_t(i) < v.size(); i++) {
		if (!(v[size_t(i)].flags & 1)) continue;
		const Unit* u = hero_unit(g, who, v[size_t(i)].o);
		if (!u || !u->on_map()) continue;
		if (vector_dist(u->x - x, u->y - y) <= supply_radius(g, who) * 0xc0) return i;
	}
	return -1;
}

int32_t leader_has_general(const Game& g, int32_t who, int32_t x, int32_t y, uint32_t mask, int32_t type,
                           int32_t slack) {
	if (type >= kUnits && type < kEndUnits && LD(g, who).num_units[size_t(type - kUnits)] == 0) return -1;
	return find_hero(g, x, y, who, mask, type, slack);
}

// ---------------------------------------------------------------- specials

int32_t specials_init(Game& g, int32_t who, int32_t o) {
	auto& v = g.specials[size_t(who)];
	if (v.size() < 40) v.resize(40);  // Specials::init: 40 records per leader
	int32_t& mark = LD(g, who).special_mark;
	int32_t slot = -1;
	for (int32_t i = 0; i < mark; i++)
		if (!(v[size_t(i)].flags & 1)) {
			slot = i;
			break;
		}
	if (slot < 0) {
		if (mark < int32_t(v.size())) {
			slot = mark;
			mark++;
		} else {
			v.emplace_back();
			slot = int32_t(v.size()) - 1;
		}
	}
	mark = std::max(mark, slot + 1);
	HeroRec& s = v[size_t(slot)];
	s.hero = int16_t(slot);
	s.o = int16_t(o);
	s.who = int8_t(who);
	s.spells.clear();
	s.flags = 1;
	return slot;
}

void specials_close(Game& g, int32_t who, int32_t slot) {
	// (Caster::process_spells of the special's running spells: specials cast none that persist here.)
	auto& v = g.specials[size_t(who)];
	if (slot < 0 || size_t(slot) >= v.size()) return;
	HeroRec& s = v[size_t(slot)];
	s.flags &= uint8_t(~1);
	s.who = -1;
	s.o = -1;
	s.hero = -1;
	s.spells.clear();
	int32_t& mark = LD(g, who).special_mark;
	while (mark > 0 && !(v[size_t(mark - 1)].flags & 1)) mark--;
}

int32_t find_special(const Game& g, int32_t x, int32_t y, int32_t who) {
	const auto& v = g.specials[size_t(who)];
	const int32_t mark = std::min<int32_t>(LD(g, who).special_mark, int32_t(v.size()));
	const int32_t r = konst(g, "general_radius") * 0x180;
	for (int32_t i = 0; i < mark; i++) {
		if (!(v[size_t(i)].flags & 1)) continue;
		const Unit* u = g.unit(who, v[size_t(i)].o);
		if (!u || !u->on_map()) continue;
		if (vector_dist(u->x - x, u->y - y) > r) continue;
		if (u->ptype && type_is(*u->ptype, 0x4b)) return i;
	}
	return -1;
}

int32_t is_jammed(const Game& g, const Object& ob, int32_t* jammer) {
	if (ob.who >= 8 || !(LD(g, ob.who).flags & 0x40000u) || !ob.ptype || ob.ptype->domain == 2 ||
	    !(uint32_t(ob.ptype->obj_masks) & 0x80000000u))
		return -1;
	for (int32_t j = 0; j < 8; j++) {
		const Leader& L = LD(g, j);
		if (!(L.flags & leaderflag::kValid) || j == ob.who || is_ally(g, j, ob.who) || !(L.flags & 0x20000u)) continue;
		const int32_t k = find_special(g, ob.x, ob.y, j);
		if (k >= 0) {
			if (jammer) *jammer = j;
			return g.specials[size_t(j)][size_t(k)].o;
		}
	}
	return -1;
}

}  // namespace ron::sim
