// Leader-dependent object stats (combat-spec 5.1): the cached hits / armor of units (Unit::update_hits,
// Unit::update_armor), the base attack / armor of every object (ObjectData::attack / armor), building armor
// (WallData::armor) and the range getters (UnitData::max_range, BuildData::max_range, get_building_range).
// Nation powers (has_tribe_bonus), rare goods (LeaderData +0x6da4 rare / +0x6dcc rare_conquest), wonders, techs and
// heroes, in the order the original applies them. The game's patch version is taken as >= 9 (Extended Edition).

#include <algorithm>

#include "sim/combat_internal.hpp"
#include "sim/fog.hpp"
#include "sim/heroes.hpp"
#include "sim/production.hpp"
#include "sim/spells.hpp"

namespace ron::sim {

namespace {

// Element i of an array constant (rules-spec: 4-byte entries).
#define RON_KA(g, name, i)                                                                            \
	([&]() -> int32_t {                                                                               \
		static const int ron_ka_off_ = constant_offset(name);                                         \
		return ron_ka_off_ >= 0 ? (g).rules->constants.at(uint32_t(ron_ka_off_ + 4 * (i))) : 0;       \
	}())

// Rare goods by TypeIndex (bit = good - 6 of rare / rare_conquest).
constexpr int32_t kObsidian = 32, kCopper = 24, kCattle = 37, kRum = 43, kBananas = 45;
constexpr int32_t kBarracks = 0x1ab;

bool valid(int32_t who) { return who >= 0 && who < 8; }
bool is_caravan_type(const Type& t) { return (t.unit_flags2 & 8) != 0; }   // UnitTypeData::is_caravan @+0x130
bool is_supply_type(const Type& t) { return (t.unit_flags2 & 0x40) != 0; }  // UnitData::is_supply
bool is_hero_type(const Type& t) { return (t.unit_flags2 & 0x20) != 0; }    // UnitData::is_hero
bool is_gov_hero(const Type& t) { return (t.unit_flags & 0x4000000) != 0; } // UnitData::is_gov_hero

// The Dutch / Nubian trade units: merchants 61 / 62, fur trader 400, caravans and (Dutch only) supply wagons.
bool dutch_unit(const Object& ob) {
	const Type& t = *ob.ptype;
	return t.type == 0x3d || t.type == 0x3e || t.type == 400 || (ob.is_unit && (is_caravan_type(t) || is_supply_type(t)));
}

// The captain of a unit (UnitData::is_captain: o_up < 0).
Unit& captain_of(Game& g, Unit& u) {
	Unit* p = &u;
	for (int guard = 0; p->o_up >= 0 && guard < kUnitLimit; guard++) {
		Unit* n = g.unit(p->who, p->o_up);
		if (!n) break;
		p = n;
	}
	return *p;
}

// The tribe's GENERAL (54) or its graft inside the building (ObjectData::count_inside(COUNT_TYPE, ...)).
bool general_inside(const Game& g, const Build& b) {
	const int32_t who = b.who;
	const int32_t gen = tribe_can_type(g, who, 54) ? 54 : get_graft(g, who, 54);
	if (gen < 0) return false;
	int32_t o = b.inside_down, w = b.inside_down_who;
	for (int guard = 0; o >= 0 && guard < 2000; guard++) {
		const Object* c = g.object(w, o);
		if (!c) break;
		if (c->is_unit && c->ptype && type_is(*c->ptype, gen)) return true;
		o = c->inside_down, w = c->inside_down_who;
	}
	return false;
}

}  // namespace

// ObjectData::attack @6469f0: the type attack (x10); caravans with CARAVAN_ATTACK_BONUS (698) use
// caravan_attack_bonus; Dutch trade units (not gov heroes) add ages x dutch_attack_bonus x 10.
int32_t object_base_attack(const Game& g, const Object& ob) {
	if (!ob.ptype) return 0;
	const Type& t = *ob.ptype;
	int32_t a = t.attack;
	const int32_t who = ob.who;
	if (!valid(who)) return a;
	if (ob.is_unit && is_caravan_type(t) && has_preq(g, who, 698)) a = RON_K(g, "caravan_attack_bonus");
	const int32_t k = RON_K(g, "dutch_attack_bonus");
	if (has_tribe_bonus(g, who, 0x16) && k != 0 && ob.is_unit && dutch_unit(ob) && !is_gov_hero(t))
		a += g.leaders[size_t(who)].age * k * 10;
	return a;
}

// ObjectData::armor @647db0: the type armor; Dutch trade units add ages x dutch_attack_bonus (gov heroes excluded
// from patch version 9).
int32_t object_base_armor(const Game& g, const Object& ob) {
	if (!ob.ptype) return 0;
	const Type& t = *ob.ptype;
	const int32_t a = t.armor;
	const int32_t who = ob.who;
	if (!valid(who)) return a;
	const int32_t k = RON_K(g, "dutch_attack_bonus");
	if (!has_tribe_bonus(g, who, 0x16) || k == 0 || !ob.is_unit || !dutch_unit(ob) || is_gov_hero(t)) return a;
	return g.leaders[size_t(who)].age * k + a;
}

// WallData::armor @63fa60 (vslot 0x124 of walls and buildings): the base armor, + thesenator_build_armor with
// THESENATOR (0x161) within (x_size + y_size) x 96, halved while the building is not active.
int32_t build_armor(const Game& g, const Build& b) {
	int32_t a = object_base_armor(g, b);
	if (valid(b.who) && has_general(g, b, 0, 0x161) >= 0) a += RON_K(g, "thesenator_build_armor");
	if (!(b.flags & objflag::kActive)) a /= 2;
	return a;
}

// Object::update_hits @647010 + Unit::update_hits @60e930 (vslot 0x15c): computed on the captain, copied down the
// o_down chain into myhits.
int32_t unit_update_hits(Game& g, Unit& u0) {
	Unit& u = captain_of(g, u0);
	const Type& t = *u.ptype;
	const int32_t who = u.who;
	// Object::update_hits: citizens take the hits of the militia line they can arm into (tech bits 66..68).
	int32_t ht = t.type;
	if ((ht == 50 || ht == 51) && valid(who)) {
		const Leader& L = g.leaders[size_t(who)];
		if (L.has_tech_bit(0x44)) ht = 0x44;
		else if (L.has_tech_bit(0x43)) ht = 0x43;
		else if (L.has_tech_bit(0x42)) ht = 0x42;
	}
	int32_t h = g.type(ht).hits;
	if (valid(who)) {
		const Leader& L = g.leaders[size_t(who)];
		if (u.unit_masks2 & umask2::kMarineBarge) h += RON_K(g, "americans_marine_hp_bonus");
		if (has_rare(g, who, kCopper) && (t.domain == kDomainSea || t.where == 0x1ae || t.where == 0x1af))
			h = ((RON_K(g, "copper_factory_hp") + 100) * h) / 100;
		if (has_rare(g, who, kBananas)) h = ((RON_K(g, "bananas_hp_bonus") + 100) * h) / 100;
		const int32_t iro = RON_K(g, "iroquois_extra_hits");
		if (has_tribe_bonus(g, who, 0x12) && iro != 0 && t.where == kBarracks && (t.attack != 0 || unit_is(g, u, 0x45)))
			h = ((iro + 100) * h) / 100;
		const int32_t dutch = RON_K(g, "dutch_hp_bonus");
		if (has_tribe_bonus(g, who, 0x16) && dutch != 0 && dutch_unit(u) && !is_gov_hero(t)) h += L.age * dutch;
		if (unit_is(g, u, 0x3a)) h = RON_KA(g, "spy_upgrade_hp", std::clamp(spy_upgrade(g, who), 0, 3));
		if (is_hero_type(t)) {
			const int32_t gu = general_upgrade(g, who);
			h += (gu * gu * h) / 2;
		}
		const int32_t nub = RON_K(g, "nubian_hit_points");
		if ((t.type == 0x3d || t.type == 0x3e || t.type == 400 || is_caravan_type(t)) && has_tribe_bonus(g, who, 4) &&
		    nub != 0)
			h = ((nub + 100) * h) / 100;
		if (is_supply_type(t)) h += RON_KA(g, "supply_hp_upgrade", supply_upgrade(g, who));
	}
	u.myhits = h;
	for (int32_t d = u.o_down; d >= 0;) {
		Unit* f = g.unit(u.who, d);
		if (!f) break;
		f->myhits = h;
		d = f->o_down;
	}
	return h;
}

// Unit::update_armor @6054c0: ObjectData::armor + cattle_citizen_armor for citizens with Cattle, on the captain,
// copied down the o_down chain into myarmor.
int32_t unit_update_armor(Game& g, Unit& u0) {
	Unit& u = captain_of(g, u0);
	int16_t a = int16_t(object_base_armor(g, u));
	if ((u.ptype->type == 50 || u.ptype->type == 51) && valid(u.who) && has_rare(g, u.who, kCattle))
		a = int16_t(a + RON_K(g, "cattle_citizen_armor"));
	u.myarmor = a;
	for (int32_t d = u.o_down; d >= 0;) {
		Unit* f = g.unit(u.who, d);
		if (!f) break;
		f->myarmor = a;
		d = f->o_down;
	}
	return a;
}

// UnitData::max_range @60fe90 (tiles; 0 for melee).
int32_t unit_max_range(const Game& g, const Unit& u) {
	const Type& t = *u.ptype;
	int32_t r = raw_max_range(g, t);
	if (r == 0) return 0;
	const int32_t who = u.who;
	if (!valid(who)) return r;
	if (!type_is_siege(t)) {
		if (has_general(g, u, 0, 0x165) >= 0) r += RON_K(g, "theceo_unit_range");  // THECEO
	} else {
		if (has_tribe_bonus(g, who, 8)) r += RON_K(g, "turk_siege_range");
		if (has_wonder(g, who, 0x219)) r += RON_K(g, "liberty_siege_range");  // Statue of Liberty
		if (has_wonder(g, who, 0x21c)) r += RON_K(g, "eiffel_siege_range");   // Eiffel Tower
	}
	if (has_general(g, u, 0, 0x16a) >= 0) r += RON_K(g, "ptolemy_range_bonus");  // PTOLEMY
	if (type_is_siege(t) && has_general(g, u, 0, 0x167) >= 0) r += RON_K(g, "napoleon_siege_range");
	if (t.domain == kDomainSea && has_rare(g, who, kRum)) r += RON_K(g, "rum_naval_range");
	if ((t.obj_masks & (0x400 | 0x4000)) && has_rare(g, who, kObsidian)) r += RON_K(g, "obsidian_archers_range");
	return r;
}

// BuildTypeData::get_building_range @639990: the type range plus, for towers (0x1b7) and forts (0x1bb), the
// Colosseum (0x212) and British (tribe bonus 11) terms; forts: Roman (6) + fort_upgrade_range[FORTRANGE2..4 held];
// towers: Roman + tower_fort_range[militia line techs 66..68 held].
int32_t get_building_range(const Game& g, const Type& t, int32_t who) {
	int32_t r = t.max_range;
	const bool tower = type_is(t, 0x1b7), fort = type_is(t, 0x1bb);
	if (who >= 0 && (tower || fort)) {
		if (has_wonder(g, who, 0x212)) r += RON_K(g, "colosseum_fort_range");
		if (has_tribe_bonus(g, who, 0xb)) r += RON_K(g, "british_tower_range");
	}
	if (!valid(who)) {
		if (fort) r += RON_KA(g, "fort_upgrade_range", 0);
		else if (tower) r += RON_KA(g, "tower_fort_range", 0);
		return r;
	}
	if (fort) {
		if (has_tribe_bonus(g, who, 6)) r += RON_K(g, "roman_fort_range");
		if (has_preq(g, who, 726)) return r + RON_KA(g, "fort_upgrade_range", 3);
		if (has_preq(g, who, 725)) return r + RON_KA(g, "fort_upgrade_range", 2);
		return r + RON_KA(g, "fort_upgrade_range", has_preq(g, who, 724) ? 1 : 0);
	}
	if (tower) {
		if (has_tribe_bonus(g, who, 6)) r += RON_K(g, "roman_fort_range");
		const Leader& L = g.leaders[size_t(who)];
		if (L.has_tech_bit(0x44)) return r + RON_KA(g, "tower_fort_range", 3);
		if (L.has_tech_bit(0x43)) return r + RON_KA(g, "tower_fort_range", 2);
		r += RON_KA(g, "tower_fort_range", L.has_tech_bit(0x42) ? 1 : 0);
	}
	return r;
}

// LeaderData::get_temple_range @6db4a0: temple_upgrade_range[TEMPLERANGE2..4 held].
int32_t get_temple_range(const Game& g, int32_t who) {
	if (has_preq(g, who, 720)) return RON_KA(g, "temple_upgrade_range", 3);
	if (has_preq(g, who, 719)) return RON_KA(g, "temple_upgrade_range", 2);
	return RON_KA(g, "temple_upgrade_range", has_preq(g, who, 718) ? 1 : 0);
}

// BuildData::max_range @62e470: get_building_range, + general_building_range with a general inside a tower or
// fort; city buildings: + the temple range (x (tikal_temple_hp + 100) / 100 with Tikal, 0x214) when the city has
// a temple, and the general term again.
int32_t build_max_range(const Game& g, const Build& b) {
	const Type& t = *b.ptype;
	const int32_t who = b.who;
	int32_t r = get_building_range(g, t, who);
	if (!valid(who)) return r;
	if ((type_is(t, 0x1b7) || type_is(t, 0x1bb)) && general_inside(g, b)) r += RON_K(g, "general_building_range");
	if ((b.flags & objflag::kCity) && b.city >= 0) {
		const auto& cs = g.cities[size_t(who)];
		if (size_t(b.city) < cs.size() && (cs[size_t(b.city)].city_flags & cityflag::kHasTemple)) {
			int32_t tr = get_temple_range(g, who);
			if (has_wonder(g, who, 0x214)) tr = ((RON_K(g, "tikal_temple_hp") + 100) * tr + 99) / 100;
			r += tr;
		}
		if (general_inside(g, b)) r += RON_K(g, "general_building_range");
	}
	return r;
}

}  // namespace ron::sim
