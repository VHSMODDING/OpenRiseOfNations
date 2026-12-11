// Combat stat getters and damage (docs/combat-spec.md sections 5.1-5.5, 6.4): ObjectData::get_damage,
// Object::do_damage (scaling, leader statistics, building collateral), Object::take_damage (accumulation, uber
// thresholds, kill credit, death dispatch), kill and score values.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "sim/animals.hpp"

#include "sim/ai.hpp"
#include "sim/air.hpp"
#include "sim/alarm.hpp"
#include "sim/garrison.hpp"
#include "sim/groups.hpp"
#include "sim/combat_internal.hpp"
#include "sim/ctw_game.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/guys.hpp"
#include "sim/heroes.hpp"
#include "sim/plunder.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

using namespace combat_detail;

namespace {

int32_t trunc256(int32_t x) { return x / 256; }  // (x + ((x >> 31) & 0xff)) >> 8

// BuildTypeData::basic_type: the root of the type's `from` chain (TypeData +0x3c).
int32_t basic_build_type(const Game& g, int32_t t) {
	for (int guard = 0; guard < 64; guard++) {
		const Type& ty = g.type(t);
		if (ty.from < kBuilds || ty.from >= kEndBuilds || ty.from == t) return t;
		t = ty.from;
	}
	return t;
}

}  // namespace

// ---------------------------------------------------------------- type predicates

bool type_is_siege(const Type& t) { return t.type >= kUnits && t.type < kEndGaia && (t.unit_flags & utflag::kSiege); }
bool type_is_tank(const Type& t) { return t.type >= kUnits && t.type < kEndGaia && (t.unit_flags & utflag::kTank); }
bool unit_is_plane(const Unit& u) {
	return u.ptype && u.ptype->domain == kDomainAir && !(u.ptype->unit_flags & utflag::kHelicopter);
}
bool obj_is_wonder(const Object& ob) { return !ob.is_unit && ob.type > 0x20d && ob.type < 0x21f; }
bool is_build_active(const Object& ob) { return !ob.is_unit && (ob.flags & objflag::kActive); }
bool unit_is_moving(const Unit& u) { return order_is_move(u.order_type()); }

// BuildTypeData::is_training_building @639de0 / is_military_trainer @63bcf0: build_flags bits of the basic type.
bool build_is_training(const Game& g, int32_t t) {
	return (g.type(basic_build_type(g, t)).build_flags & 0x80000000u) != 0;
}
bool build_is_military_trainer(const Game& g, int32_t t) {
	return (g.type(basic_build_type(g, t)).build_flags & 0x40000000u) != 0;
}

// ---------------------------------------------------------------- stat getters

int32_t raw_max_range(const Game& g, const Type& t) {
	if (t.type == g.range_swap_type) return g.range_swap_value;
	return t.max_range;
}

namespace {
bool near_general(const Game& g, const Unit& u, int32_t type) { return has_general(g, u, 0, type) >= 0; }
// Obsidian (rare bit 26, leader bytes +0x6da7 / +0x6dcf bit 4), owned or conquered.
bool has_obsidian(const Game& g, int32_t who) {
	const Leader& L = g.leaders[size_t(who)];
	return ((L.rare[3] | L.rare_conquest[3]) & 4) != 0;
}
constexpr int32_t kStable = 0x1ac;  // TypeData::where of cavalry

// UnitData::attack @6103c0: ObjectData::attack plus wonder, rare and hero aura terms (x10).
int32_t unit_attack(const Game& g, const Unit& u) {
	int32_t a = object_base_attack(g, u);
	if (a == 0) return 0;
	const int32_t who = u.who;
	if (who < 0 || who >= 8) return a;
	const Type& t = *u.ptype;
	if (has_wonder(g, who, 0x211)) a += RON_K(g, "terra_cotta_attack") * 10;  // Terra Cotta Army
	if (near_general(g, u, 0x164)) a += RON_K(g, "thecitizen_attack_bonus") * 10;
	if ((t.obj_masks & 0x4000) && has_obsidian(g, who)) a += RON_K(g, "obsidian_archers_attack") * 10;
	if ((t.obj_masks & 0x400) && has_obsidian(g, who)) a += RON_K(g, "obsidian_archers_attack") * 10;
	if (t.domain == 2 && has_wonder(g, who, 0x21e)) a = ((RON_K(g, "space_air_attack") + 100) * a) / 100;
	if (near_general(g, u, 0x166)) {  // ALEXANDER
		a += RON_K(g, "alexander_attack") * 10;
		if (unit_is(g, u, 0x84)) a += RON_K(g, "alexander_heavy_inf_attack") * 10;
	}
	if (type_is_siege(t) && near_general(g, u, 0x167)) a += RON_K(g, "napoleon_siege_attack") * 10;
	if (unit_is(g, u, 0xe3) && near_general(g, u, 0x168)) a += RON_K(g, "parmenio_heavy_cav_attack") * 10;
	if (unit_is(g, u, 0x109) && near_general(g, u, 0x16a)) a += RON_K(g, "ptolemy_siege_attack") * 10;
	if (unit_is(g, u, 0xbb) && near_general(g, u, 0x16d)) a += RON_K(g, "spitamenes_horse_archer_attack") * 10;
	if (t.where == kStable && near_general(g, u, 0x175)) a += RON_K(g, "blucher_cav_attack") * 10;
	if (near_general(g, u, 0x172)) a += RON_K(g, "djezzar_attack") * 10;
	if (near_general(g, u, 0x16c) && unit_is(g, u, 0x18a)) a += RON_K(g, "memnon_merc_attack") * 10;
	if (t.where == kStable && near_general(g, u, 0x162)) a += RON_K(g, "themonarch_cav_attack") * 10;
	return a;
}

// UnitData::armor @610160: myarmor, plus the rally terms when a hero of the leader covers the unit (or the unit is
// a hero): general_rally_armor x (general upgrade + 1) and the named heroes' bonuses.
int32_t unit_armor(const Game& g, const Unit& u) {
	int32_t a = u.myarmor;
	const int32_t who = u.who;
	if (who < 0 || who >= 8) return a;
	const bool self = u.alive() && (u.ptype->unit_flags2 & utflag2::kHero);
	if (!self && find_hero(g, u.x, u.y, who, 0, -1, 0) < 0) return a;
	a += RON_K(g, "general_rally_armor") * (general_upgrade(g, who) + 1);
	if (near_general(g, u, 0x16a)) a += RON_K(g, "ptolemy_armor");
	if (near_general(g, u, 0x16b)) a += RON_K(g, "darius_armor");
	if (near_general(g, u, 0x170)) a += RON_K(g, "wellington_defense");
	if (u.ptype->where == kStable && near_general(g, u, 0x175)) a += RON_K(g, "blucher_cav_armor");
	if (unit_is(g, u, 0x18a) && near_general(g, u, 0x16c)) a += RON_K(g, "memnon_merc_armor");
	if (near_general(g, u, 0x164)) a += RON_K(g, "thecitizen_armor_bonus");
	if (u.ptype->where == kStable && near_general(g, u, 0x162)) a += RON_K(g, "themonarch_cav_armor");
	return a;
}
}  // namespace

int32_t obj_attack(const Game& g, const Object& ob) {
	if (ob.is_unit && ob.ptype) return unit_attack(g, static_cast<const Unit&>(ob));
	// ObjectData::attack @6469f0 (caravan tech, Dutch trade units: units only).
	int32_t a = ob.ptype ? object_base_attack(g, ob) : 0;
	if (ob.is_unit || !ob.ptype) return a;
	// BuildData::attack @62e610: towers, forts and cities get +general_building_attack with a general (the tribe's
	// GENERAL or its graft) inside, Obsidian, and +antipater_garrison_attack_bonus with ANTIPATER (0x169) inside.
	const Build& b = static_cast<const Build&>(ob);
	if (!type_is(*b.ptype, 0x1b7) && !type_is(*b.ptype, 0x1bb) && !((b.flags & objflag::kCity) && b.city >= 0)) return a;
	const int32_t who = b.who;
	if (who < 0 || who >= 8) return a;
	const int32_t gen = tribe_can_type(g, who, 54) ? 54 : get_graft(g, who, 54);
	auto inside = [&](int32_t t, bool strict) {  // ObjectData::count_inside(COUNT_TYPE / COUNT_STRICT_TYPE, t)
		int32_t o = b.inside_down, w = b.inside_down_who;
		for (int guard = 0; o >= 0 && guard < 2000; guard++) {
			const Object* c = g.object(w, o);
			if (!c) break;
			if (c->is_unit && c->ptype && (strict ? c->type == t : type_is(*c->ptype, t))) return true;
			o = c->inside_down, w = c->inside_down_who;
		}
		return false;
	};
	if (gen >= 0 && inside(gen, false)) a += RON_K(g, "general_building_attack") * 10;
	if (has_obsidian(g, who)) a += RON_K(g, "obsidian_archers_attack") * 10;
	if (g.leaders[size_t(who)].num_units[0x169 - kUnits] != 0 && inside(0x169, true))
		a += RON_K(g, "antipater_garrison_attack_bonus") * 10;
	return a;
}

int32_t obj_armor(const Game& g, const Object& ob) {
	if (ob.is_unit) return unit_armor(g, static_cast<const Unit&>(ob));
	return ob.ptype ? build_armor(g, static_cast<const Build&>(ob)) : 0;  // WallData::armor @63fa60
}

int32_t obj_hits(const Game& g, const Object& ob) {
	// UnitData::hits @610890 = myhits (Unit::update_hits). BuildData::hits(0) @62e740 = construct_hits (Wall::update_hits:
	// growing with construction progress, = myhits once active; production-spec 4.5); an active building whose
	// queue starts with DISBAND (666) or DEPOPULATE (646) shrinks with that job's progress:
	// (train_time - job_counter) x hits / train_time in float, at least 1.
	if (ob.is_unit) return ob.myhits;
	const Build& b = static_cast<const Build&>(ob);
	int32_t h = b.construct_hits;
	if (!(b.flags & objflag::kActive) || b.queued == 0 || b.build_queue.queue_size < 1) return h;
	const int32_t t = b.build_queue.queue[0].type;
	if (t != ptype::kDisband && t != ptype::kDepopulate) return h;
	const int32_t jc = b.build_queue.queue[0].job_counter;
	const int32_t tt = train_time(g, b.o, b.who, t);
	if (tt == 0) return h;
	h = int32_t((float(tt - jc) * float(h)) / float(tt));
	return h < 1 ? 1 : h;
}

int32_t obj_max_range(const Game& g, const Object& ob) {
	if (!ob.ptype) return 0;
	if (ob.is_unit) return unit_max_range(g, static_cast<const Unit&>(ob));
	return build_max_range(g, static_cast<const Build&>(ob));
}

int32_t obj_min_range(const Game& g, const Object& ob) {
	(void)g;
	return ob.ptype ? ob.ptype->min_range : 0;  // ObjectData::min_range @646c20 = UnitData @6100b0 (type value)
}

int32_t obj_hits_left(const Game& g, const Object& ob) {
	// ObjectData::hits_left @6535c0: hits - damage, not below 0.
	const int32_t h = obj_hits(g, ob) - ob.damage;
	return h > 0 ? h : 0;
}

int32_t unit_recharge(const Game& g, const Unit& u, int32_t* sup) {
	// @60fdf0; UnitData::in_supply @609ef0: not ground, or its own W cell, or a supply wagon in range.
	if (sup) *sup = -1;
	const int32_t r = u.ptype->recharge;
	if (!type_is_siege(*u.ptype)) return r;
	bool supplied = u.ptype->domain != kDomainGround;
	if (!supplied) {
		const int32_t wx = wcoord_of(u.x), wy = wcoord_of(u.y);
		supplied = g.world.in_w(wx, wy) && g.world.w(wx, wy).who == u.who;
		if (!supplied) {
			const int32_t s = find_supply(g, u.x, u.y, u.who);
			supplied = s >= 0;
			if (sup) *sup = s;
		}
	}
	if ((!RON_K(g, "artillery_under_attack_fires_slowly") || !(u.unit_masks2 & umask2::kUnderAttack)) && supplied)
		return r;
	if (type_is(*u.ptype, 267)) return r * 2;
	return r * 3 / 2;
}

int32_t unit_stance_type(const Type& t) {
	// UnitTypeData::get_stance_type @61d350
	if (t.role & role::kCombat) return (t.unit_flags2 & utflag2::kPacker) ? kStancePacker : kStanceCombat;
	if (t.type >= 50 && t.type <= 53) return kStanceWorker;
	return (t.unit_flags2 & 6) == 2 ? kStanceCaster : kStanceNone;
}

int32_t get_combat_stance(const Game& g, const Object& ob) {
	if (ob.is_unit) {
		const Unit& u = static_cast<const Unit&>(ob);
		return unit_stance_type(*u.ptype) == kStanceCombat ? u.stance : kStandGround;
	}
	// BuildTypeData::get_stance_type @6396c0: training buildings other than cities, forts, 430/431 (packer), 436,
	// 420, 447 and 520 have the COMBAT stance type.
	const Build& b = static_cast<const Build&>(ob);
	const Type& t = *b.ptype;
	bool combat = false;
	if (build_is_training(g, t.type) && !type_is(t, kVillage) && !type_is(t, 0x1bb)) {
		const int32_t i = t.type;
		combat = i != 0x1ae && i != 0x1af && i != 0x1b4 && i != 0x1a4 && i != 0x1bf && i != 0x208;
	}
	return combat ? b.stance : kStandGround;
}

int32_t obj_captain(const Game& g, const Object& ob) {
	if (!ob.is_unit) return ob.o;
	const Unit* p = static_cast<const Unit*>(&ob);
	for (int guard = 0; p->o_up >= 0 && guard < kUnitLimit; guard++) {
		const Unit* q = g.unit(p->who, p->o_up);
		if (!q) break;
		p = q;
	}
	return p->o;
}

int32_t unit_curr_uber_size(const Game& g, const Unit& u, bool from_here) {
	// @60a760: from the captain (unless from_here), 1 + the living members down the o_down chain.
	const Unit* p = &u;
	if (!from_here) p = g.unit(u.who, obj_captain(g, u));
	int32_t n = 1;
	for (int guard = 0; p && p->o_down >= 0 && guard < kUnitLimit; guard++) {
		const Unit* d = g.unit(p->who, p->o_down);
		if (!d || !d->alive()) break;
		n++;
		p = d;
	}
	return n;
}

// ---------------------------------------------------------------- values

int32_t get_score_value(const Game& g, int32_t type) {
	int32_t t = type;
	if (t == 66 || t == 67 || t == 68) t = 50;  // militia line priced as the citizen (score value 0)
	const Type& ty = g.type(t);
	int32_t v = 0;
	for (int32_t c : ty.costs) v += c;
	if (type >= kUnits && type < kEndGaia) return RON_K(g, "unit_cost_factor") * v;
	if (type >= kBuilds && type < kEndBuilds) return RON_K(g, "build_cost_factor") * v;
	if (type >= kSpells && type < kEndSpells) return RON_K(g, "spell_cost_factor") * v;
	return RON_K(g, "tech_cost_factor") * v;
}

int32_t get_kill_value(const Game& g, int32_t type, int32_t who) {
	// UnitTypeData::get_kill_value @61d3d0: + (support costs) x (num_units + num_queued) of the victim's owner.
	const int32_t sv = get_score_value(g, type);
	if (who < 0 || who >= kNumLeaders || type < kUnits || type >= kEndUnits) return sv;
	const Type& t = g.type(type);
	const Leader& L = g.leaders[size_t(who)];
	return (t.support_cost[0] + t.support_cost[1]) *
	           (int32_t(L.num_queued[size_t(type)]) + int32_t(L.num_units[size_t(type - kUnits)])) + sv;
}

int32_t sum_rules_cost(const Game& g, int32_t type) {
	const Type& ty = g.type(type);
	int32_t v = 0;
	for (int32_t c : ty.costs) v += c;
	if (type >= kUnits && type < kEndGaia) return v * RON_K(g, "unit_cost_factor");
	if (type >= kBuilds && type < kEndBuilds) return v * RON_K(g, "build_cost_factor");
	return v;
}

// ---------------------------------------------------------------- get_damage

int32_t flank_level(uint32_t target_angle, uint32_t attack_angle) {
	const uint32_t d = target_angle - attack_angle - 0x80000000u;
	if (d < 0x2aaaaaaau || d > 0xd5555555u) return 0;
	return ((d + 0xa0000000u) > 0x40000000u ? 1 : 0) + 1;
}

int32_t entrench_sector(uint32_t trench_angle, uint32_t attack_angle) {
	const uint32_t x = trench_angle - attack_angle;
	if (x + 0x55555556u < 0xaaaaaaacu) return ((x + 0x20000000u) > 0x40000000u ? 1 : 0) + 1;
	return 0;
}

int32_t get_damage_core(const Rules& r, const Type& att, const Type& def, const DamageSituation& s, int32_t* death) {
	// @644130 (the order of the tests is the binary's; see combat-spec 5.2).
	const int32_t C_flank = r.constants.at(uint32_t(constant_offset("flank_bonus")));
	auto K = [&](const char* n) {
		const int off = constant_offset(n);
		return off >= 0 ? r.constants.at(uint32_t(off)) : 0;
	};
	(void)C_flank;
	const bool att_unit = att.type >= kUnits && att.type < kBuilds, def_unit = def.type >= kUnits && def.type < kBuilds;
	const bool att_build = att.type >= kBuilds && att.type < kEndBuilds;
	const bool def_build = def.type >= kBuilds && def.type < kEndBuilds;
	const int32_t bal = r.balance_at(att.type, def.type);
	int32_t dt = kDeathShot;
	int32_t armor = s.armor;
	const int32_t attack = s.attack;
	const uint32_t amask = uint32_t(att.obj_masks), dmask = uint32_t(def.obj_masks);
	// (Forts/castles and city buildings with GUNPOWDER_AGE turn ARCHERY into GUN on a local copy of the mask: no
	// reader below, so nothing to do.)
	int32_t d = attack * bal / 100;
	if (amask & objmask::kMusketInf) armor = armor * 133 / 100;
	if (att_build && (dmask & objmask::kSiege) && def_unit && (def.unit_flags2 & utflag2::kPacker) && !s.target_packed)
		d /= 3;
	if (att_build && def_unit && def.attack != 0 && s.target_moving) {
		if (!(dmask & objmask::kFoot)) {
			if (type_is_siege(def) || (def.unit_flags2 & utflag2::kSupply) || (def.unit_flags2 & utflag2::kCaravan)) d /= 2;
		} else {
			d = d * 3 / 4;
		}
	}
	if (att_build && def_build && !s.target_active) d *= 4;
	if (def_build && ((att.type >= 50 && att.type <= 53) || type_is(att, 66)) && !s.target_in_attacker_territory) d /= 2;
	if (type_is(att, 313) && def_build && !s.target_active) d /= 2;
	if (att_unit && att.domain == kDomainAir && !(amask & objmask::kMissile) && type_is(def, 534, true))
		d = (100 - K("red_fort_air_defense")) * d / 100;
	if (def_unit) {
		if (s.target_packed) d *= 2;
		if ((def.unit_flags2 & utflag2::kPacker) && !s.target_packed) armor += 1;
	}
	if (amask & objmask::kExplosive) dt = kDeathSploded;
	if (amask & objmask::kBombard) dt = kDeathSploded;
	if (att_build) dt = s.building_shot == 4 ? kDeathSploded : kDeathShot;
	if (s.wellington) d += K("wellington_siege_attack");
	if (s.japanese_ages >= 0) {
		int32_t k = K("japanese_damage");
		if (k < 0) k = -(k * s.japanese_ages);
		d = (k + 100) * d / 100;
	}
	if ((att_build || (att.domain == kDomainGround && def.domain != kDomainGround)) && def_unit &&
	    (s.target_severe_attrition || (def.domain == kDomainSea && s.team_style2_not_target)))
		d *= 2;
	if (s.splash) {
		if (def_unit) d /= def.uber_size;
		d = att.splash_percent * d / 100;
		if (def_unit) {
			if (type_is_siege(def) && (def.unit_flags2 & utflag2::kPacker) && !s.target_packed) d *= 3;
			if (type_is(def, 323)) d = d * 25 / 100;
		}
	}
	if (def_unit && s.target_in_river) d = trunc256(K("river_modifier") * d);
	if (def_unit && s.target_decoy) {
		armor = 0;
		d = std::max(attack, d) * 1000;
	}
	if (def_build && s.target_in_unfriendly_territory && !s.scenario_no_border_penalty) {
		armor = 0;
		if (def.attack == 0) d *= 4;  // (!w.is_build || type attack == 0)
	}
	if (att_unit && def_unit && s.has_angles && !(amask & objmask::kCivilian) && !(dmask & objmask::kCivilian) &&
	    !(amask & objmask::kAir) && !(dmask & objmask::kAir) && !(amask & objmask::kNaval) && !(dmask & objmask::kNaval)) {
		const int32_t f = flank_level(s.target_angle, s.attack_angle);
		if (f) {
			int32_t b = K("flank_bonus");
			if (dmask & objmask::kVehicle) b = trunc256(K("vehicle_flank_bonus") * b);
			else if (dmask & objmask::kMounted) b = trunc256(K("cavalry_flank_bonus") * b);
			d = (b * f + 100) * d / 100;
		}
	}
	int32_t hp = (d + 5) / 10 - armor;
	if (s.overkill && att.max_range != 0 && att_unit && def_unit) {
		hp = trunc256(K("overkill_damage") * hp);
		if (type_is(def, 265) && !type_is_siege(att)) hp /= 2;
	}
	if ((dmask & (objmask::kLightInf | objmask::kModernInf | objmask::kMusketInf)) && s.target_on_rocky)
		hp = trunc256(K("rocky_modifier") * hp);
	if (def.domain != kDomainAir && att.domain != kDomainAir && !type_is_siege(att) && s.height_diff > 0)
		hp += (s.height_diff * K("height_bonus") * hp) / (K("height_increment") * 100);
	if (def_unit && s.target_entrenched && !type_is(att, 131)) {
		if (s.splash || entrench_sector(s.trench_angle, s.attack_angle) == 0) {
			hp = trunc256(K("entrenchment_modifier") * hp);
			if (s.antipater) hp = trunc256(K("antipater_entrench_bonus") * hp);
		}
	}
	if (s.cossack && K("russian_cossack_damage") != 0 &&
	    ((def.unit_flags2 & utflag2::kSupply) || type_is_siege(def)))
		hp = (K("russian_cossack_damage") + 100) * hp / 100;
	if (hp < 1 && !(att.domain == kDomainGround && def.domain == kDomainSea) &&
	    (dmask & objmask::kAir) == ((amask >> 3) & objmask::kAir) && !s.splash)
		hp = 1;
	if (def.type == 541 && att.domain == kDomainAir && K("super_immune")) hp = 0;
	if (def_build && s.recapture_own_city) hp = trunc256(K("recapture_city_modifier") * hp);
	if (death) *death = dt;
	return hp;
}

HitScale scale_damage(const Type& att, bool att_is_unit, int32_t hp, int32_t mult, bool ammo, bool zoc) {
	int32_t v = hp;
	if (zoc) v *= 2;
	if (att_is_unit) {
		v *= mult;
		if (v <= 256) v = 256;
		if (ammo) v /= att.ammo_per_att;
		v /= att.uber_size;
	} else {
		v = v * mult / att.ammo_per_att;
	}
	const int32_t q = v / 16;
	return {q / 16, q % 16};
}

int32_t get_damage(Game& g, const Object& att, int32_t ox, int32_t whom, uint32_t angle, bool splash, bool overkill,
                   int32_t* death) {
	const Object* tp = obj_at(g, ox, whom);
	if (!tp || !att.ptype || !tp->ptype) {
		if (death) *death = kDeathShot;
		return 0;
	}
	const Object& t = *tp;
	const Unit* tu = as_unit(&t);
	const Unit* au = as_unit(&att);
	const World& w = g.world;
	DamageSituation s;
	s.armor = obj_armor(g, t);
	s.attack = obj_attack(g, att);
	if (tu) {
		s.target_packed = (tu->unit_masks & umask::kPacked) != 0;
		s.target_moving = unit_is_moving(*tu);
		s.target_severe_attrition = (tu->unit_masks & umask::kSevereAttrition) != 0;
		s.target_in_river = tu->z < 0;
		s.target_decoy = (tu->unit_masks & umask::kDecoy) != 0;
		s.target_entrenched = (tu->unit_masks & umask::kEntrenched) != 0;
		s.antipater = (tu->unit_masks2 & umask2::kAntipaterEntr) != 0;
		s.trench_angle = tu->trench_angle;
	} else {
		s.target_active = (t.flags & objflag::kActive) != 0;
		const int32_t wx = wcoord_of(t.x), wy = wcoord_of(t.y);
		const int32_t owner = w.in_w(wx, wy) ? w.w(wx, wy).who : -1;
		s.target_in_attacker_territory = owner == att.who;
		// WallData::in_unfriendly_territory @63eca0: owned, not the building's owner, not mutually allied.
		s.target_in_unfriendly_territory = owner >= 0 && owner != t.who && !is_ally(g, owner, t.who);
		// A finished city whose race (+0x5f, the leader it is assimilated to) is the attacker: recapture modifier.
		if ((t.flags & objflag::kActive) && (t.flags & objflag::kCity) && t.who >= 0 && t.who < 8) {
			const Build& tb2 = static_cast<const Build&>(t);
			if (tb2.city >= 0 && size_t(tb2.city) < g.cities[size_t(t.who)].size())
				s.recapture_own_city = g.cities[size_t(t.who)][size_t(tb2.city)].race == att.who;
		}
	}
	if (au && att.who >= 0 && att.who < 8) {
		const Leader& AL = g.leaders[size_t(att.who)];
		// Wellington (368) covering the attacker, against a factory unit (type where is a FACTORY 431).
		if (AL.num_units[368 - kUnits] != 0 && has_general(g, att, 0, 368) >= 0 && t.ptype->where >= 0 &&
		    type_is(g.type(t.ptype->where), 431))
			s.wellington = true;
		// Japanese (tribe bonus 15) barracks units: min(ages, military epoch).
		if (att.ptype->where == 0x1ab && has_tribe_bonus(g, att.who, 15)) s.japanese_ages = std::min(AL.age, AL.epoch[0]);
		// Russian (13) stable units (the core tests the target: supply wagon or siege).
		if (att.ptype->where == 0x1ac && has_tribe_bonus(g, att.who, 13)) s.cossack = true;
	}
	// Assassin games (team style 2): a ship of a player whose target is not the attacker takes double damage.
	if (tu && g.info.team_style == 2 && whom >= 0 && whom < 8) s.team_style2_not_target = get_target(g, whom) != att.who;
	if (!att.is_unit) s.building_shot = get_shot(g, att);
	if (tu && au) {
		s.has_angles = true;
		s.target_angle = tu->angle;
		s.attack_angle = angle;
	}
	s.attack_angle = angle;
	if (overkill && obj_max_range(g, att) != 0 && au && tu && tu->damage_frame != 0 &&
	    g.frame - tu->damage_frame < RON_K(g, "overkill_frames") && obj_captain(g, att) != tu->damage_o)
		s.overkill = true;
	{
		const int32_t wx = wcoord_of(t.x), wy = wcoord_of(t.y);
		s.target_on_rocky = w.in_w(wx, wy) && (w.w(wx, wy).flags & wflag::kRock);
	}
	if (t.ptype->domain != kDomainAir && att.ptype->domain != kDomainAir && !type_is_siege(*att.ptype) && t.z < att.z)
		s.height_diff = att.z - t.z;
	s.splash = splash;
	return get_damage_core(*g.rules, *att.ptype, *t.ptype, s, death);
}

// ---------------------------------------------------------------- do_damage

namespace {

// The warning stamps of Object::do_damage @64a480 (combat-spec 5.3) for a hit by `att` (another player) on `t` of
// `whom`; q = the damage in hit points * 16 (local_28). Every stamp is walked LeaderData / CityData; the messages and
// sounds they gate are presentation, logged as GameEvent kind 9 (value = translated string index) for the front end.
// Returns local_30: a city (2686) or capital (2684) attack warning fired, which calls Armies::emergency for a computer
// owner once the hit is taken (do_damage). In CtW, the campaign's hero (ConquestGame::hero_type) hit below 70% of its
// hit points warns its owner (2683 "$GENERAL0 is in danger of being killed!") at most every 120 frames (Leader +0x200;
// the original tests and stamps it for the console leader only, the only one that reads it).
bool attack_stamps(Game& g, const Object& att, const Object& t, int32_t whom, int32_t q) {
	bool emergency = false;
	const int32_t a = att.who;
	Leader& V = g.leaders[size_t(whom)];
	const int32_t f = g.frame;
	// `notice`: the do_notice throttle of the line (o = 1), read before the stamps move: city / capital / allied city
	// notices only when their stamp is 0 or more than 400 frames old (the raid line: city attack stamp set and raid
	// stamp older than 400); the allied capital's 300-frame test always passes.
	auto stale = [&](int32_t stamp) { return stamp == 0 || f - stamp > 400; };
	auto warn = [&](int32_t msg, int32_t city, bool notice = false) {
		GameEvent e;
		e.frame = f, e.kind = 9, e.who = whom, e.other = a, e.value = msg, e.x = t.x, e.y = t.y, e.city = city;
		e.o = notice ? 1 : 0;
		g.events.push_back(e);
	};
	const bool siege_vs_build = att.ptype && type_is_siege(*att.ptype) && !t.is_unit;  // local_14
	bool capital = false;                                                                 // local_34
	const Build* city_b = nullptr;  // the building whose city is hit (LAB_0064ab2c)
	if ((t.flags & objflag::kValid) && !t.is_unit && (t.flags & objflag::kActive)) {
		if (!siege_vs_build) {
			// ObjectTypeData::is_defense (fort or tower) or a city centre: hits / 10, else hits / 4.
			const bool defense = t.ptype && (type_is(*t.ptype, ptype::kFortX) || type_is(*t.ptype, ptype::kTower));
			const int32_t thr = (!defense && !(t.flags & objflag::kCity)) ? obj_hits(g, t) / 4 : obj_hits(g, t) / 10;
			if (t.damage + q >= thr) capital = true;
		} else {
			capital = true;
		}
		city_b = as_build(&t);
	} else if (const Unit* tu = as_unit(&t)) {
		if (is_worker_type(tu->type)) {
			// A citizen working on (TargetOrder) an active building of its owner in a city.
			if (const Order* o = get_action(*tu); o && o->ox >= 0 && o->whom == whom) {
				const Object* b = obj_at(g, o->ox, o->whom);
				if (b && is_build_active(*b) && as_build(b)->city >= 0) city_b = as_build(b);
			}
		} else if (g.ctw && g.ctw_campaign && tu->type == g.ctw_campaign->hero_type && f - V.ctw_hero_stamp > 0x78) {
			const int32_t hp = obj_hits(g, *tu);
			if (hp != 0 && ((hp - tu->damage) * 100) / hp < 0x46) {
				// The message at the hero (WHITE, ping -10), do_notice(capital_under_attack_notice, RED) and
				// S_YOUR_CAPITAL_ATTACKED: event 9 with o2 = the hero.
				GameEvent e;
				e.frame = f, e.kind = 9, e.who = whom, e.other = a, e.value = 2683, e.x = t.x, e.y = t.y;
				e.o = 1, e.o2 = tu->o;
				g.events.push_back(e);
				V.ctw_hero_stamp = f;
			}
		}
	}
	if (city_b && city_b->city >= 0 && size_t(city_b->city) < g.cities[size_t(whom)].size()) {
		City& C = g.cities[size_t(whom)][size_t(city_b->city)];
		const int32_t ci = city_b->city;
		if (!(C.city_flags & cityflag::kCapital)) {
			if (!capital) goto raid;
			if (f - C.attack_stamp > 300) {
				warn(2686, ci, stale(C.attack_stamp));
				emergency = true;
				V.raid_stamp[size_t(a)] = V.attack_stamp[size_t(a)] = f;
			}
			C.attack_stamp = C.raid_stamp = f;
			if (f - V.ally_stamp[size_t(a)] > 300) {
				warn(2687, ci, stale(V.ally_stamp[size_t(a)]));
				V.ally_stamp[size_t(a)] = f;
			}
		} else if (!capital) {
		raid:
			if (f - C.raid_stamp > 300) {
				warn(2688, ci, C.attack_stamp != 0 && f - C.raid_stamp > 400);
				V.raid_stamp[size_t(a)] = V.attack_stamp[size_t(a)] = f;
			}
			C.raid_stamp = f;
		} else {
			if (f - V.capital_stamp[size_t(a)] > 300) {
				warn(2684, ci, stale(V.capital_stamp[size_t(a)]));
				emergency = true;
				V.attack_stamp[size_t(a)] = V.raid_stamp[size_t(a)] = V.capital_stamp[size_t(a)] = f;
			}
			if (f - V.ally_stamp[size_t(a)] > 300) {
				warn(2685, ci, true);
				V.ally_stamp[size_t(a)] = f;
			}
		}
	}
	// The territory owner of the target's W cell.
	const World& w = g.world;
	const int32_t wx = wcoord_of(t.x), wy = wcoord_of(t.y);
	const int32_t owner = w.in_w(wx, wy) ? w.w(wx, wy).who : -1;
	if (owner == whom) {
		const Unit* tu = as_unit(&t);
		const bool raidish = !((t.is_unit || capital) && !(tu && is_worker_type(tu->type)) &&
		                       !(tu && tu->ptype && (tu->ptype->unit_flags2 & utflag2::kCaravan)) && !(tu && unit_is_merchant(*tu)));
		if (raidish) {
			if (f - V.raid_stamp[size_t(a)] > 300) {
				warn(2689, -1);
				V.raid_stamp[size_t(a)] = f;
			}
			return emergency;
		}
	}
	if (f - V.attack_stamp[size_t(a)] > 300) {
		// A scout (types[0x45], or the owner's tribe replacement of it) hit outside its owner's territory: 2690, else
		// 2691.
		const int32_t scout = tribe_can_type(g, whom, 0x45) ? 0x45 : get_graft(g, whom, 0x45);
		warn((scout >= 0 && t.ptype && type_is(*t.ptype, scout, false) && owner != whom) ? 2690 : 2691, -1);
		V.attack_stamp[size_t(a)] = f;
	}
	return emergency;
}

}  // namespace

void do_damage(Game& g, Object& att, int32_t ox, int32_t whom, uint32_t angle, int32_t guys, int32_t ammo,
               int32_t mult, bool splash, bool no_react) {
	// @64a480
	if (mult < 1) return;
	Unit* au = as_unit(&att);
	if (au && (au->unit_masks & umask::kDecoy)) return;
	Object* tp = obj_at(g, ox, whom);
	if (!tp) return;
	Object& t = *tp;
	int32_t dt = kDeathShot;
	int32_t hp = get_damage(g, att, ox, whom, angle, splash, true, &dt);
	int32_t death = dt;
	if (ammo >= 0 && size_t(ammo) < g.ammo.size() && g.anims &&
	    (g.anims->ammo_flags(g.ammo[size_t(ammo)].gpiece) & ammoflag::kFlame))
		death = kDeathScorch;
	if (Unit* tu = as_unit(&t); tu && !no_react) {
		if (Unit* cap = g.unit(tu->who, obj_captain(g, *tu))) target_opportunity(g, *cap, att.o, att.who, false);
		if (tu->unit_masks & umask::kZoc) hp *= 2;
		if (tu->damage_frame == 0 || g.frame - tu->damage_frame >= RON_K(g, "overkill_frames")) {
			tu->damage_frame = g.frame;
			tu->damage_o = int16_t(obj_captain(g, att));
			tu->damage_who = att.who;
		}
	}
	// Object::do_damage @64a6b6: a hit base scrambles a fighter over a (non-missile) attacker, before the damage
	// (so also when the hit kills it).
	if (!has_objmask(att, objmask::kMissile) && att.alive()) attempt_launch(g, t, att.x, att.y);
	int32_t v;
	if (au) {
		v = hp * mult;
		if (v <= 256) v = 256;
		if (ammo >= 0) v /= att.ptype->ammo_per_att;
		v /= att.ptype->uber_size;
	} else {
		v = hp * mult / att.ptype->ammo_per_att;
	}
	const int32_t q = v / 16;
	const int32_t hp_int = q / 16, frac = q % 16;
	// Leader bookkeeping (walked LeaderData).
	const int32_t add = (au && type_is_siege(*att.ptype) && !t.is_unit) ? 5 : 1;
	if (att.who >= 0 && att.who < 8) g.leaders[size_t(att.who)].hits_current_frame = int16_t(g.leaders[size_t(att.who)].hits_current_frame + add);
	// (+0xa5e of the target's owner: hits taken.)
	if (t.who >= 0 && t.who < 8) g.leaders[size_t(t.who)].hits_taken_current_frame = int16_t(g.leaders[size_t(t.who)].hits_taken_current_frame + add);
	bool emergency = false;  // local_30
	if (att.who != t.who && att.who >= 0 && att.who < 8 && t.who >= 0 && t.who < 8) {
		g.leaders[size_t(att.who)].treaty(t.who) |= 2;
		g.leaders[size_t(t.who)].treaty(att.who) |= 2;
		emergency = attack_stamps(g, att, t, whom, q);
	}
	const bool tgt_was_active_build = is_build_active(t);
	// local_70: an active city not yet reduced before this hit (the "last reduced" stamp is not throttled then).
	const bool city_was_standing = !t.is_unit && (t.flags & objflag::kCity) && is_build_active(t) && obj_hits(g, t) > t.damage;
	static const bool trace = std::getenv("RON_COMBAT_TRACE") != nullptr;  // developer trace (stderr), never sim state
	if (trace)
		std::fprintf(stderr, "f%d dmg %d:%d -> %d:%d hp %d frac %d (get_damage %d) ammo %d mult %d\n", g.frame, att.who, att.o, whom, ox,
		             hp_int, frac, hp, ammo, mult);
	const int32_t killed = take_damage(g, t, hp_int, frac, death, ammo, false, angle, att.o, att.who, splash);
	if (killed) {
		if (!is_wall(t)) return;
		if (att.who >= 0 && att.who < 8) {
			Leader& L = g.leaders[size_t(att.who)];
			L.buildings_razed++;
			const int32_t kv = get_kill_value(g, t.type, whom);
			if (!is_ally(g, att.who, whom)) {
				L.score_combat += kv / 5;
			} else {
				L.score_combat -= kv / 5;
				if (L.score_combat < 0) L.score_combat = 0;
			}
			// Build::plunder by the attacker: not an aircraft, not a splash hit, not an ally (Object::do_damage @64a6..).
			if (att.ptype->domain != kDomainAir && !splash && !is_ally(g, att.who, whom) && !t.is_unit)
				build_plunder(g, static_cast<Build&>(t), att.who);
			const int16_t k = tgt_was_active_build ? 5 : 2;
			L.kills_current_frame = int16_t(L.kills_current_frame + k);
		}
		if (whom >= 0 && whom < 8) {
			const int16_t k = tgt_was_active_build ? 5 : 2;
			g.leaders[size_t(whom)].kills_current_frame = int16_t(g.leaders[size_t(whom)].kills_current_frame + k);
		}
		return;
	}
	// A computer owner warned of an attack on a city calls its armies home (Armies::emergency, after the kill test).
	if (emergency && whom >= 0 && whom < 8 && !(g.leaders[size_t(whom)].flags & leaderflag::kHuman)) armies_emergency(g, whom);
	if (type_is(*att.ptype, 131, false)) {  // FLAMETHROWER (combat-spec 5.3)
		if (!t.is_unit) {
			if (!carries_air(g, t)) {
				// The garrison is thrown out (killed); a garrisoned building also lets up to x_size / 2 burning
				// citizens run out and die (close 4), unless as many corpses already lie on pieces past the units'.
				const int32_t n = object_num_inside(g, t, true);
				object_eject_contents(g, t, 1, -1, 1);
				if (n != 0) {
					const int32_t want = t.ptype->x_size >> 1;
					int32_t lying = 0;
					for (const DeathObj& d : g.deaths)
						if (d.valid != 0 && d.gpiece > gpiece::kFirstBuild) lying++;
					if (lying < want) {
						std::vector<int32_t> burned(size_t(want), -1);
						const int32_t ct = tribe_can_type(g, whom, 50) ? 50 : get_graft(g, whom, 50);
						for (int32_t i = 0; i < want; i++) {
							const int32_t o = init_unit(g, whom, ct, t.x, t.y, -1, -1, -1);
							if (o < 0) continue;
							burned[size_t(i)] = o;
							Unit& c = *g.unit(whom, o);
							unit_go_inside(g, c, ox, whom);
							unit_come_out(g, c, 0);
						}
						for (int32_t o : burned)
							if (o >= 0)
								if (Unit* c = g.unit(whom, o)) object_close(g, *c, 4);
					}
				}
			}
		} else if (Unit* tu = as_unit(&t); tu && (tu->unit_masks & umask::kEntrenched)) {
			tu->unit_masks &= ~umask::kEntrenched;
			tu->unit_masks2 &= ~(umask2::kAntipaterEntr | umask2::kMarineEntrench);  // (remove_entrench: render)
		}
	}
	if (t.is_unit) return;
	if (type_is(*att.ptype, 205, false)) {
		// SUNKAWAKAN: a hit on a food / timber / metal gatherer or enhancer pays its owner lakota_cav_dmg_bonus of
		// the damage in that good (leftover x gather_rate*16, whole units into the stockpile).
		int32_t good = -1;
		if (is_gather_type(*t.ptype)) good = building_good(t.type);
		else if (type_is(*t.ptype, ptype::kGranary)) good = 0;
		else if (type_is(*t.ptype, ptype::kLumberMill)) good = 1;
		else if (type_is(*t.ptype, ptype::kSmelter)) good = 4;
		else if (type_is(*t.ptype, ptype::kRefinery)) good = 5;
		if ((good == 0 || good == 1 || good == 4) && att.who >= 0 && att.who < 8) {
			Leader& L = g.leaders[size_t(att.who)];
			const int32_t D = RON_K(g, "gather_rate") * 16;
			const int32_t v2 = RON_K(g, "lakota_cav_dmg_bonus") * D * hp_int;
			L.leftover[size_t(good)] += v2 / 256;
			int32_t whole = 0;
			while (L.leftover[size_t(good)] >= D) L.leftover[size_t(good)] -= D, whole++;
			L.bucket[size_t(good)] += whole;
			// (GraphicPieces::emit_gold_coin_particles: render)
		}
	}
	// A dock hit by a fire raft (334 / 335) or an aircraft throws its ships out.
	if (type_is(*t.ptype, ptype::kDock, false) &&
	    (att.type == 0x14e || att.type == 0x14f || att.ptype->domain == kDomainAir))
		object_eject_contents(g, t, 1, -1, 1);
	// ---- building collateral (combat-spec 5.5): units next to a damaged building.
	if (au && au->ptype->domain != kDomainAir && !(type_is_siege(*att.ptype) && att.ptype->domain == kDomainSea)) {
		const Circles& C = circles();
		const int32_t cx = wcoord_of(t.x), cy = wcoord_of(t.y);
		const int32_t reach = 192 * std::max(t.ptype->x_size, t.ptype->y_size);
		const bool ground_siege = type_is_siege(*att.ptype) && att.ptype->domain == kDomainGround;
		for (int32_t k = 0; k < C.radius[1]; k++) {
			const int32_t wx = cx + C.x[size_t(k)], wy = cy + C.y[size_t(k)];
			if (!g.world.in_w(wx, wy)) continue;
			int32_t o = g.world.w(wx, wy).down, w2 = g.world.w(wx, wy).down_who;
			while (o >= 0) {
				Object* ob = g.object(w2, o);
				if (!ob) break;
				const int32_t no = ob->down, nw = ob->down_who;
				// valid_search(ENEMY of the attacker), alive, on the map, not the target itself.
				// The Korean "build under fire" bonus (tribe bonus 16) spares the owner's objects.
				if (is_enemy(g, ob->who, att.who) && ob->alive() && on_map(*ob) && !(ob->o == ox && ob->who == whom) &&
				    !(has_tribe_bonus(g, ob->who, 16) && RON_K(g, "korean_build_under_fire") != 0) &&
				    vector_dist(ob->x - t.x, ob->y - t.y) <= reach) {
					int32_t m = -1;
					if (!ground_siege) {
						const int32_t rr = std::max(obj_max_range(g, att) * 192, 0x180);
						if (vector_dist(ob->x - att.x, ob->y - att.y) <= rr) m = mult / 8;
					} else {
						m = mult / 4;
					}
					if (m >= 0) do_damage(g, att, ob->o, ob->who, angle, guys, ammo, m, false, true);
				}
				o = no;
				w2 = nw;
			}
		}
	}
	// ---- cities (combat-spec 5.3 tail, capture-spec 2.4): an enemy hit on a city tries Build::check_capture; a
	// fully reduced city makes a computer leader's siege attacker charge with its army, and stamps the city's
	// reduce_stamp (+0x1c; 300-frame throttle once it was already reduced; the UI event is presentation).
	if (!is_city_type(*t.ptype) || whom == att.who) return;
	if (check_capture(g, t, att.o, att.who)) return;
	Object* tq = obj_at(g, ox, whom);
	if (!tq || !(tq->flags & objflag::kCity) || !is_build_active(*tq)) return;
	if (tq->damage < obj_hits(g, *tq)) return;
	const int32_t city = static_cast<Build*>(tq)->city;
	if (att.o >= 0 && att.who >= 0 && att.who < 8 && !(g.leaders[size_t(att.who)].flags & leaderflag::kHuman) && au &&
	    type_is_siege(*att.ptype) && (au->unit_masks & umask::kAiControl)) {
		const int32_t a = object_get_army(g, *au);
		if (a >= 0) army_charge(g, g.armies[size_t(att.who)][size_t(a)], ox, whom);
	}
	if (city < 0 || whom < 0 || whom >= 8 || size_t(city) >= g.cities[size_t(whom)].size()) return;
	City& C = g.cities[size_t(whom)][size_t(city)];
	if (!city_was_standing && g.frame - C.reduce_stamp < 300) return;
	C.reduce_stamp = g.frame;
}

// ---------------------------------------------------------------- take_damage

int32_t take_damage(Game& g, Object& tgt, int32_t hp, int32_t frac, int32_t death, int32_t ammo, bool quiet,
                    uint32_t angle, int32_t att_o, int32_t att_who, bool splash) {
	// @652020
	if (!tgt.alive()) return 0;
	if (hp < 1 && frac < 1) frac = 1;
	const Object* att = obj_at(g, att_o, att_who);
	if (!quiet) {
		if (!g.multiplayer && g.info.difficulty < 2 && tgt.who < 8) g.leaders[size_t(tgt.who)].frame_attacked = g.frame;
		if (tgt.damage == 0 && is_wall(tgt) && g.rnd_draw(100) < 5) {  // @6520ef
			const bool fortlike = type_is(*tgt.ptype, 0x1bb) || type_is(*tgt.ptype, 437) || type_is(*tgt.ptype, 415);
			if (fortlike && att && att->ptype && type_is_siege(*att->ptype)) {
				const int32_t n = g.rnd_draw(2) + 3;  // @652199
				add_flock(g, tcoord_of(tgt.x), tcoord_of(tgt.y), -1, n);  // Objects::add_flock
			}
		}
		// A missile (not a nuke) landing on a computer leader's own territory from a non-enemy declares war on its
		// owner (Leader::action_declare(att_who, war, free)).
		if (att && has_objmask(*att, objmask::kMissile) && !type_is(*att->ptype, ptype::kNuke, false) && war_allowed(g) &&
		    tgt.who != att_who && tgt.who >= 0 && tgt.who < 8 && att_who >= 0 && att_who < 8 &&
		    !(g.leaders[size_t(tgt.who)].flags & leaderflag::kHuman)) {
			const int32_t wx = wcoord_of(tgt.x), wy = wcoord_of(tgt.y);
			if (g.world.in_w(wx, wy) && g.world.w(wx, wy).who == tgt.who && !is_enemy(g, tgt.who, att_who))
				leader_action_declare(g, tgt.who, att_who, 0, 1, 0);
		}
	}
	const int32_t t = int8_t(tgt.damage_frac + frac);
	const int32_t before = tgt.damage;
	tgt.damage += hp + t / 16;
	tgt.damage_frac = int8_t(t % 16);
	if (!tgt.is_unit) {
		Build& b = static_cast<Build&>(tgt);
		if (!quiet && !(b.flags & objflag::kActive) && tgt.damage > 0 && !(att && att->ptype && att->ptype->domain == kDomainAir)) {
			b.job_counter -= 50 * (tgt.damage - before);
			if (b.job_counter < 0) b.job_counter = 0;
		}
		if (!quiet && att_who != tgt.who) {
			// UNDER_ATTACK | ATTACKING, except for a citizen or militia attacker standing off its own territory.
			bool mark = true;
			if (att_o >= 0 && att_who >= 0 && att) {
				const bool civ = att->type == ptype::kPeasants || att->type == ptype::kPeasantsKorean ||
				                 type_is(*att->ptype, ptype::kMilitia);
				if (civ) {
					const int32_t wx = wcoord_of(b.x), wy = wcoord_of(b.y);
					mark = g.world.in_w(wx, wy) && g.world.w(wx, wy).who == att_who;
				}
			}
			if (mark) b.build_masks |= 0x30;
			// The building's city: UNDER_ATTACK | ATTACKING | EVER_ATTACKED (stops the city's healing, capture-spec 2.5).
			if (b.city >= 0 && tgt.who >= 0 && tgt.who < 8 && size_t(b.city) < g.cities[size_t(tgt.who)].size()) {
				City& c = g.cities[size_t(tgt.who)][size_t(b.city)];
				c.city_flags |= 0xe;
				// The AI alarm (@6523..): a computer owner above the easiest levels sounds the city's alarm when a
				// gather building (BuildType vslot 0x90) or the city itself is hit, unless it is already sounding.
				const Leader& L = g.leaders[size_t(tgt.who)];
				if (!(L.flags & leaderflag::kHuman) && !(L.flags2 & 8) && get_diff(g, tgt.who) > 1 &&
				    (is_gather_type(*b.ptype) || (b.flags & objflag::kCity)) && !(c.city_flags & cityflag::kAlarm)) {
					Group tmp;
					group_clear(tmp, -1);
					group_add(g, tmp, c.o, c.who, 0, 0);
					const int32_t gi = groups_push_group(g, tgt.who, tmp, 1);
					if (gi >= 0) group_action_alarm(g, g.groups.g[size_t(gi)]);
				}
			}
		}
		// Destroyed: the occupants come out (deferred: Build::process_ejection, one a frame, also after death).
		if (obj_hits(g, b) <= b.damage && !carries_air(g, b)) object_eject_contents(g, b, 1, -1, 1);
		if ((b.flags & objflag::kCity) && (b.flags & objflag::kActive)) {
			if (b.damage >= obj_hits(g, b)) {
				b.flags |= objflag::kNewThink;
				b.damage = obj_hits(g, b);
			}
			return 0;
		}
	}
	if (tgt.is_unit && tgt.who >= 0 && tgt.who < 8) {
		// The AI peasant alarm (@6523..; also for quiet damage): a citizen of a computer owner above the easiest
		// levels hit inside one of its cities sounds that city's alarm, if the city object is active and not already
		// sounding.
		const Leader& L = g.leaders[size_t(tgt.who)];
		if (!(L.flags & leaderflag::kHuman) && !(L.flags2 & 8) && get_diff(g, tgt.who) > 1 &&
		    (tgt.type == ptype::kPeasants || tgt.type == ptype::kPeasantsKorean)) {
			const int32_t ci = find_city_at(g, tgt.x, tgt.y, tgt.who, -1, 0);
			if (ci >= 0 && size_t(ci) < g.cities[size_t(tgt.who)].size()) {
				const City& c = g.cities[size_t(tgt.who)][size_t(ci)];
				const Object* co = g.object(c.who, c.o);
				if (co && (co->flags & objflag::kActive) && !(c.city_flags & cityflag::kAlarm)) {
					Group tmp;
					group_clear(tmp, -1);
					group_add(g, tmp, c.o, c.who, 0, 0);
					const int32_t gi = groups_push_group(g, tgt.who, tmp, 1);
					if (gi >= 0) group_action_alarm(g, g.groups.g[size_t(gi)]);
				}
			}
		}
	}
	int32_t thr = obj_hits(g, tgt);
	Unit* tu = as_unit(&tgt);
	if (tu) {
		if (!quiet) set_in_danger(g, *tu, false);
		const int32_t u = tu->ptype->uber_size;
		if (u > 1) thr = (tu->o_up < 0 && unit_curr_uber_size(g, *tu) == 1) ? thr - (u - 1) * thr / u : thr / u;
		// Aztec damage mask (@6532d..): an Aztec foot / mounted attacker marks the captain, so a disband still
		// pays the slay bonus (Object::disband).
		if (att && att->is_unit && att_who >= 0 && has_tribe_bonus(g, att_who, 0)) {
			const int32_t w = att->ptype->where;
			if (w == 0x1ab || w == 0x1ac || w == 0x1b0)
				if (Unit* c = g.unit(tu->who, obj_captain(g, *tu))) c->unit_masks |= umask::kAztecDamage;
		}
	}
	if (tgt.damage < thr) {
		if (Object* cap = g.object(tgt.who, obj_captain(g, tgt))) cap->flags |= objflag::kNewThink;
		// A computer leader's unfinished site (build_masks 0x2000) damaged to half its hits is given up
		// (Object::disband(0)).
		if (!tgt.is_unit && is_wall(tgt) && !is_build_active(tgt) && tgt.who >= 0 && tgt.who < 8 &&
		    !(g.leaders[size_t(tgt.who)].flags & leaderflag::kHuman) && tgt.damage * 2 >= obj_hits(g, tgt) &&
		    (static_cast<Build&>(tgt).build_masks & 0x2000)) {
			build_disband(g, static_cast<Build&>(tgt), false);
			return 1;
		}
		return 0;
	}
	// ---- death
	const Ammo* am = ammo >= 0 && size_t(ammo) < g.ammo.size() ? &g.ammo[size_t(ammo)] : nullptr;
	if (tu && !(tu->unit_masks & umask::kDecoy) && death == kDeathSploded &&
	    (has_objmask(tgt, objmask::kFoot) || has_objmask(tgt, objmask::kMounted))) {
		// Exploded figures turn (@652b16): with a shell, each towards its impact point (find_angle(ammo end - guy),
		// @652b89); otherwise away from the hit (angle + 180 degrees).
		auto face = [&](Guy& gy) {
			const uint32_t a = am ? find_angle(am->ex - gy.x, am->ey - gy.y) : angle + 0x80000000u;
			guy_set_angle(g, *tu, gy, a, true);
		};
		for (int32_t i = 0; i < tu->guy_mark && size_t(i) < tu->guys.size(); i++) face(tu->guys[size_t(i)]);
		for (size_t i = size_t(tu->ptype->squad_size); i < tu->guys.size(); i++) face(tu->guys[i]);
	}
	int32_t gpiece = -1;
	float deg = 0.0f;
	if (am) {
		gpiece = am->gpiece;
		deg = float(int32_t((uint64_t(find_angle(am->ex - am->sx, am->ey - am->sy)) * 360u) >> 32));  // presentation
	}
	const bool decoy = tu && (tu->unit_masks & umask::kDecoy);
	// A land caravan captain killed outside allied territory, or by a building, flags its route as threatened
	// (Caravans::new_danger @652464..): every caravan whose road passes nearby restarts its trade route.
	if (tu && tu->o_up < 0 && (tu->ptype->unit_flags2 & 8) && tu->ptype->domain == kDomainGround) {
		const int32_t tw = g.world.w(wcoord_of(tgt.x), wcoord_of(tgt.y)).who;
		const Object* ao = (att_o >= 0 && att_who >= 0) ? g.object(att_who, att_o) : nullptr;
		if (tw < 0 || !is_ally(g, tgt.who, tw) || (ao && is_wall(*ao))) {
			if (tu->cara >= 0 && tgt.who >= 0 && tgt.who < 8 && size_t(tu->cara) < g.caravans[size_t(tgt.who)].size() &&
			    (g.caravans[size_t(tgt.who)][size_t(tu->cara)].caravan_flags & 3) == 3)
				caravans_new_danger(g, tgt.x, tgt.y, tgt.who);
		}
	}
	if (is_wall(tgt)) {
		if (tgt.who < 8) {
			g.leaders[size_t(tgt.who)].buildings_lost++;
			g.scen.last_razed[size_t(tgt.who)] = tgt.o;  // ScenarioData::last_razed
		}
	} else if (tu->o_up < 0 && unit_curr_uber_size(g, *tu) == 1 && !decoy) {
		if (tgt.who < 8) g.leaders[size_t(tgt.who)].units_lost++;
		if (att_o >= 0) {
			if (tgt.who < 8) g.leaders[size_t(tgt.who)].deaths_current_frame++;
			if (att_who >= 0 && att_who < 8) {
				Leader& L = g.leaders[size_t(att_who)];
				L.kills_current_frame++;
				L.units_killed++;
				// The victim: the unit itself, or the first passenger of a transport.
				const Object* victim = &tgt;
				if (tu->ptype->unit_flags & utflag::kTransport) victim = g.object(tu->inside_down_who, tu->inside_down);
				if (victim && victim->is_unit) {
					const int32_t kv = get_kill_value(g, victim->type, victim->who);
					if (!is_ally(g, att_who, victim->who)) {
						L.score_combat += kv / 5;
					} else {
						L.score_combat -= kv / 5;
						if (L.score_combat < 0) L.score_combat = 0;
					}
					// Object::take_damage @6532..: Unit::plunder for the killer (not a splash kill, not an ally): Aztec
					// melee / mounted / ... attackers (where 0x1ab / 0x1ac / 0x1b0) always; else caravans, generals
					// and supply wagons, or a kill near the killer's THEDESPOT / SPITAMENES.
					const Object* ka = obj_at(g, att_o, att_who);
					if (ka && ka->alive() && !splash && !is_ally(g, victim->who, att_who)) {
						const int32_t w = ka->ptype ? ka->ptype->where : -1;
						const bool az = has_tribe_bonus(g, att_who, 0) && (w == 0x1ab || w == 0x1ac || w == 0x1b0);
						if (az) {
							unit_plunder(g, *tu, att_o, att_who, true, false);
						} else if (type_is(*victim->ptype, 0x3b) || type_is(*victim->ptype, 0x36) || type_is(*victim->ptype, 0x3f)) {
							unit_plunder(g, *tu, att_o, att_who, false, false);
						} else if (RON_K(g, "thedespot_unit_plunder") != 0 &&
						           ((L.num_units[0x160 - kUnits] && find_hero(g, tgt.x, tgt.y, att_who, 0, 0x160, 0) >= 0) ||
						            (L.num_units[0x16d - kUnits] && find_hero(g, tgt.x, tgt.y, att_who, 0, 0x16d, 0) >= 0))) {
							unit_plunder(g, *tu, att_o, att_who, false, true);
						}
					}
					// Inca: the victim's owner gets part of its cost back.
					if (!is_ally(g, victim->who, att_who) && RON_K(g, "inca_refund") != 0 && has_tribe_bonus(g, victim->who, 2))
						unit_plunder(g, *tu, tu->o, tu->who, false, false);
				}
			}
		}
	}
	(void)splash;
	const int32_t overflow = tgt.damage - thr;
	object_die(g, tgt, death, gpiece, deg);
	if (!decoy) return 1;
	if (overflow > 0) {
		const int32_t cap = obj_captain(g, tgt);
		if (cap >= 0 && cap != tgt.o) {
			if (Object* c = g.object(tgt.who, cap)) take_damage(g, *c, overflow, 0, death, ammo, quiet, angle, cap, tgt.who, false);
		}
	}
	return 2;
}

}  // namespace ron::sim
