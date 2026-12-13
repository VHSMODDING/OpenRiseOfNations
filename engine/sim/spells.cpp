// Spells (docs/heroes-spec.md section 2); see sim/spells.hpp. Every function names the original it ports.
#include "sim/spells.hpp"

#include "sim/transport.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/plunder.hpp"
#include "sim/compass.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/heroes.hpp"
#include "sim/orders.hpp"
#include "sim/air.hpp"
#include "sim/production.hpp"
#include "sim/rules.hpp"
#include "sim/attrition.hpp"
#include "sim/capture.hpp"
#include "sim/combat_internal.hpp"
#include "sim/economy.hpp"
#include "sim/guard.hpp"
#include "sim/placement.hpp"
#include "sim/movement.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

namespace {

int32_t konst(const Game& g, const char* name) {
	const int off = constant_offset(name);
	return off < 0 ? 0 : g.rules->constants.at(uint32_t(off));
}
const Type& T(const Game& g, int32_t t) { return g.rules->types[size_t(t)]; }
bool in_spells(int32_t t) { return t >= 0x275 && t <= 0x2ab; }  // TypeData::is_spell_type as these callers test it
bool is_hero(const Unit& u) { return u.ptype && (u.ptype->unit_flags2 & 0x20); }

HeroRec* hero_rec(Game& g, const Unit& u) {
	if (!is_hero(u) || u.hero < 0 || u.who < 0 || u.who >= 8) return nullptr;
	auto& v = g.heroes[size_t(u.who)];
	return size_t(u.hero) < v.size() ? &v[size_t(u.hero)] : nullptr;
}

// SpellType vslot 0x84 (can_pay_cost on the casting cost COST2): 0 cannot pay, 10 free, else payable.
// Approximation: the casting cost is compared with the stockpile as is (no price modifiers).
int32_t can_pay_cast(const Game& g, int32_t t, int32_t who) {
	const Type& st = T(g, t);
	bool any = false;
	for (int k = 0; k < 6; k++) {
		if (st.use[size_t(k)] <= 0) continue;
		any = true;
		if (g.leaders[size_t(who)].bucket[size_t(k)] < st.use[size_t(k)]) return 0;
	}
	return any ? 1 : 10;
}
void pay_cast(Game& g, int32_t t, int32_t who) {  // vslot 0xd4 on COST2
	const Type& st = T(g, t);
	for (int k = 0; k < 6; k++) g.leaders[size_t(who)].bucket[size_t(k)] -= std::max(0, st.use[size_t(k)]);
}

// SpellType::pay_cast_costs @676c40: 1 when the leader cannot pay. Free casts with cheat bit 8 skip the payment.
int32_t pay_cast_costs(Game& g, int32_t t, int32_t o, int32_t who) {
	const int32_t r = can_pay_cast(g, t, who);
	if (r == 0) return 1;
	pay_cast(g, t, who);
	if (Unit* u = g.unit(who, o)) {
		const int32_t m = u->mana_burn + T(g, t).mana;
		u->mana_burn = int16_t(m);
	}
	return 0;
}

// ActiveSpell bookkeeping of cast_ambush / cast_march: duration + upgrades x duration_upgrade frames.
void add_active(Game& g, Unit& u, int32_t t, int32_t len) {
	HeroRec* h = hero_rec(g, u);
	if (!h) return;
	h->spells.push_back(ActiveSpell{t, g.frame, g.frame + len});
}

// SpellType::cast_ambush @671610.
void cast_ambush(Game& g, int32_t t, Unit& u) {
	const Type& st = T(g, t);
	int32_t len = st.duration + general_upgrade(g, u.who) * st.duration_upgrade;
	if (unit_is(g, u, 0x168)) len = (konst(g, "parmenio_ambush_time") * len) / 256;  // PARMENIO
	add_active(g, u, t, len);
	u.unit_masks |= umask::kUnderCover | umask::kCloakRunning;  // 0x2800
	g.leaders[size_t(u.who)].flags |= 0x4000;
}
// SpellType::cast_march @671500.
void cast_march(Game& g, int32_t t, Unit& u) {
	const Type& st = T(g, t);
	add_active(g, u, t, st.duration + general_upgrade(g, u.who) * st.duration_upgrade);
	u.unit_masks |= umask::kMarchRunning;
	g.leaders[size_t(u.who)].flags |= 0x8000;
}

// SpellType::cast_entrench @672820: the general's own idle military units (obj mask 0x20, attack != 0, role 0x10000)
// within its radius, with no enemy combat unit within 0x600 and (unless the general is ANTIPATER 0x169) standing on
// allied territory, dig in: each member of the uber chain keeps its attack target, clears its orders, re-adds the
// attack, gets unit_masks 0x2000000 (ANTIPATER: unit_masks2 0x1000) and trench_angle = angle.
// The candidates come from a slot-order scan of the leader's captains instead of Objects::find_units (radius r * 192,
// same region flag 0x200): each one is handled on its own, so the order does not matter. Semaphore byte2 bit 0x10
// (balance-test mode) is never set.
void cast_entrench(Game& g, Unit& gen) {
	if (gen.hero < 0) return;
	const int32_t who = gen.who;
	const int32_t r = hero_radius(g, who, gen.hero) * 0xc0;
	const bool antipater = unit_is(g, gen, 0x169);
	auto region_of = [&](int32_t x, int32_t y) {
		const int32_t wx = wcoord_of(x), wy = wcoord_of(y);
		return g.world.in_w(wx, wy) ? g.world.w(wx, wy).region : int16_t(-1);
	};
	const int16_t reg = region_of(gen.x, gen.y);
	const int32_t mark = g.objects[size_t(who)].unit_mark;
	for (int32_t o = 0; o < mark; o++) {
		Unit* c = g.unit(who, o);
		if (!c || !c->alive() || !c->on_map() || c->o_up >= 0) continue;
		const Type& t = *c->ptype;
		if (!(t.obj_masks & 0x20) || t.attack == 0 || !(t.role & 0x10000)) continue;
		if (attack_dist(g, gen, o, who, gen.x, gen.y) > r) continue;
		if (region_of(c->x, c->y) != reg) continue;  // find_units flag 0x200
		if (!c->orders.empty()) continue;  // UnitData::is_idle
		if (objects_find_unit(g, c->x, c->y, search::kEnemy, who, 0x600, 0x2000, filter::kCombat, 0, 0, filter::kAll, 0,
		                      0) >= 0)
			continue;
		if (!antipater) {
			const int32_t wx = wcoord_of(c->x), wy = wcoord_of(c->y);
			const int32_t terr = g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
			if (terr < 0 || !is_ally(g, who, terr)) continue;
		}
		for (int32_t m = o; m >= 0;) {
			Unit* u = g.unit(who, m);
			if (!u || !u->alive() || !u->on_map()) break;
			int32_t tox = -1, twho = -1;
			if (const Order* act = get_action(*u); act && act->type == kAttack) tox = act->ox, twho = act->whom;
			u->unit_masks &= ~umask::kMultimove;
			close_orders(g, *u, false);
			clear_partial_path(*u);
			update_action(g, *u);
			if (tox >= 0) add_attack_order(g, *u, tox, twho, kQueueNew, 0, false);
			u->unit_masks |= umask::kEntrenched;  // (GraphicEvents::add_entrench: presentation)
			if (antipater) u->unit_masks2 |= umask2::kAntipaterEntr;
			u->trench_angle = u->angle;
			m = u->o_down;
		}
	}
}


// SpellType::cast_create_decoy @674370: up to (general_upgrade + 2) x 5 decoys per leader (PORUS 0x16f
// * porus_decoys / 256, KUTUZOV 0x176 * kutosov_decoys / 100), counting the decoys already alive. Candidates, last
// slot first: live land captains of the leader, not decoys, with an attack, not types 50..53, not caravans, not
// supply wagons (0x3d), not the general, strictly within its radius. Each gets a copy of its type on a free spot near
// the general (find_nearby_spot, 0x180, FILTER_NOT_ME; no spot ends the search), in the general's army; the copy does
// not count (control / active / units_built / track_unit_type taken back) and every member of its chain becomes a
// decoy (unit_masks 1, mana_burn 0 as its age, stats refreshed). Nothing made: the casting cost and mana come back.
void refund_cast(Game& g, int32_t t, int32_t who) {  // vslot 0xd8 on COST2 (the refund of pay_cast)
	const Type& st = T(g, t);
	for (int k = 0; k < 6; k++) g.leaders[size_t(who)].bucket[size_t(k)] += std::max(0, st.use[size_t(k)]);
}
void cast_decoy(Game& g, int32_t t, Unit& gen) {
	const int32_t who = gen.who;
	int32_t max = (general_upgrade(g, who) + 2) * 5;
	if (unit_is(g, gen, 0x16f)) max = (konst(g, "porus_decoys") * max) / 256;  // PORUS
	if (unit_is(g, gen, 0x176)) max = (konst(g, "kutosov_decoys") * max) / 100;  // KUTUZOV
	const int32_t mark = g.objects[size_t(who)].unit_mark;
	int32_t count = 0;
	for (int32_t o = 0; o < mark; o++) {
		const Unit* u = g.unit(who, o);
		if (u && u->alive() && u->o_up < 0 && (u->unit_masks & umask::kDecoy)) count++;
	}
	const int32_t army = (gen.unit_masks & umask::kAiControl) ? object_get_army(g, gen) : -1;
	const int32_t r = gen.hero >= 0 ? hero_radius(g, who, gen.hero) * 0xc0 : 0;
	bool made = false;
	for (int32_t o = mark - 1; o >= 0; o--) {
		const Unit* c = g.unit(who, o);
		if (!c || !c->alive() || c->o_up >= 0) continue;
		if ((c->unit_masks & umask::kDecoy) || c->ptype->domain != 0) continue;
		if (obj_attack(g, *c) == 0) continue;
		if (c->type >= 0x32 && c->type <= 0x35) continue;
		if (c->ptype->unit_flags2 & utflag2::kCaravan) continue;  // UnitData::is_caravan
		if (unit_is(g, *c, 0x3d) || o == gen.o) continue;
		if (vector_dist(gen.x - c->x, gen.y - c->y) >= r) continue;
		int32_t sx = 0, sy = 0;
		if (find_nearby_spot(g, *gen.ptype, gen.x, gen.y, &sx, &sy, 0x180, -1, 0, 0, filter::kNotMe, gen.o, who, 0, 0, -1,
		                     0, -1) != 0)
			break;
		const int32_t ct = c->type;
		const int32_t d = init_unit(g, who, ct, sx, sy);
		if (d < 0) break;
		if (army >= 0) army_add_unit(g, who, army, d);
		made = true;
		Unit* du = g.unit(who, d);
		if (du && du->ptype->control_cost != 0) {
			track_unit_type(g, who, ct, -1, d);
			Leader& L = g.leaders[size_t(who)];
			L.control -= (du->unit_masks & umask::kDecoy) ? 0 : du->ptype->control_cost;
			L.active--;
			L.units_built--;
		}
		for (int32_t m = d; m >= 0;) {
			Unit* u = g.unit(who, m);
			if (!u) break;
			u->unit_masks |= umask::kDecoy;
			u->mana_burn = 0;
			unit_update_hits(g, *u);  // update_hits(0), as at Unit::init
			unit_update_los(g, *u);   // decoys see 1 tile
			update_speed(g, *u);
			unit_update_armor(g, *u);
			m = u->o_down;
		}
		if (++count >= max) return;  // (S_DECOY sound for the local player: presentation)
	}
	if (made) return;
	refund_cast(g, t, who);
	gen.mana_burn = int16_t(gen.mana_burn - std::min<int32_t>(gen.mana_burn, T(g, t).mana));
}
}  // namespace

// ---------------------------------------------------------------- mana

int32_t unit_mana(const Game& g, const Unit& u) {
	const Type& t = *u.ptype;
	int32_t m = t.mana;
	if (m == 0) return 0;
	int32_t pct;
	if (t.domain == 2) {
		if (!has_wonder(g, u.who, 0x21e)) return m;  // SPACE_PROGRAM
		pct = konst(g, "space_air_range");
	} else {
		// Supply wagons (UnitData::is_supply, unit_flags2 0x40): x (supply upgrade + 1).
		if (t.unit_flags2 & 0x40) m *= supply_upgrade(g, u.who) + 1;
		if (!has_tribe_bonus(g, u.who, 10) || !unit_is(g, u, 0x36, true)) return m;  // French GENERAL
		pct = konst(g, "french_special_craft");
	}
	return ((pct + 100) * m) / 100;
}

int32_t unit_mana_left(const Game& g, const Unit& u) { return std::max(0, unit_mana(g, u) - u.mana_burn); }

bool unit_is_casting(const Unit& u, int32_t t) {
	if (t == spell::kMarch) return (u.unit_masks & umask::kMarchRunning) != 0;
	if (t == spell::kAmbush) return (u.unit_masks & umask::kCloakRunning) != 0;
	return false;
}

bool leader_has_spell(const Game& g, int32_t who, int32_t t) {
	if (in_spells(t) && (T(g, t).spell_flags & spell::kResearched))
		return g.leaders[size_t(who)].has_tech_bit(t) && type_avail(g, who, t, 1) != 0;
	return type_avail(g, who, t, 1) != 0;
}

int32_t spell_is_castable(const Game& g, int32_t t, int32_t o, int32_t who, bool queued) {
	(void)queued;
	const Unit* u = g.unit(who, o);
	if (!u || !u->alive()) return 0;
	if (spell_is_pack(t) || spell_is_unpack(t)) {
		// SpellTypeData::is_castable @675bc0: a map unit, PACK* while unpacked, UNPACK* while packed.
		if (!u->on_map() || !(u->ptype->unit_flags2 & 4)) return 0;
		const bool packed = (u->unit_masks & umask::kPacked) != 0;
		return spell_is_pack(t) == !packed ? 3 : 0;
	}
	const Type& st = T(g, t);
	// The caster must be FROM, FROM2, the tribe's version of FROM (itself when tribe_can_type, else its graft) or
	// the graft of FROM2.
	auto is_t = [&](int32_t ty) { return ty >= 0 && unit_is(g, *u, ty); };
	if (!is_t(st.from) && !is_t(st.from2)) {
		const int32_t f1 = st.from < 0 ? st.from : tribe_can_type(g, who, st.from) ? st.from : get_graft(g, who, st.from);
		if (!is_t(f1) && !is_t(st.from2 >= 0 ? get_graft(g, who, st.from2) : -1) && t != 0x29a && t != 0x28a) return 0;
	}
	if (u->unit_masks & umask::kDecoy) return 0;  // decoys cast nothing
	switch (t) {
	case 0x294: {  // TOARMSSPELL: a map unit, the leader holds (its version of) MILITIA, MINUTEMAN or PARTISAN, and
		// stands on unowned, own or allied land.
		if (!u->on_map()) return 0;
		auto ver = [&](int32_t ty) { return tribe_can_type(g, who, ty) ? ty : get_graft(g, who, ty); };
		if (!has_tech(g, who, ver(0x42)) && !has_tech(g, who, ver(0x43)) && !has_tech(g, who, ver(0x44))) return 0;
		const int32_t wx = wcoord_of(u->x), wy = wcoord_of(u->y);
		const int32_t own = g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
		if (own >= 0 && own != who && !is_ally(g, who, own)) return 0;
		break;
	}
	case 0x297: case 0x298:  // IMMORTAL_ARCH / IMMORTAL_HINF
		if (!u->on_map()) return 0;
		break;
	case spell::kSupplies: {
		// On own territory inside one of the leader's own (assimilated) cities: a city tile (T flag 0x100) of a W
		// cell the leader owns, and find_city_at with race == who; else 2 (not here).
		if (!u->on_map()) return 0;
		const int32_t tx = tcoord_of(u->x), ty = tcoord_of(u->y), wx = wcoord_of(u->x), wy = wcoord_of(u->y);
		if (!g.world.in_t(tx, ty) || !(g.world.t(tx, ty) & tmask::kCity) || !g.world.in_w(wx, wy) ||
		    g.world.w(wx, wy).who != who)
			return 2;
		const int32_t c = find_city_at(g, u->x, u->y, who, -1, 0);
		if (c < 0 || size_t(c) >= g.cities[size_t(who)].size() || g.cities[size_t(who)][size_t(c)].race != who) return 2;
		break;
	}
	default:
		break;
	}
	return 3;
}

int32_t unit_packer_stance(const Unit& u) {
	return unit_stance_type(*u.ptype) == kStancePacker ? u.stance : 1;  // PACKER_NEVER
}

// LeaderData::get_spy_upgrade @6e1090: SPIES_UPGRADE_1..3 (776..778) held.
int32_t spy_upgrade(const Game& g, int32_t who) {
	int32_t n = 0;
	for (int32_t t = 776; t <= 778; t++) n += has_preq(g, who, t) ? 1 : 0;
	return n;
}

// ---------------------------------------------------------------- targets (spies, commandos)

namespace {

using combat_detail::has_objmask;
using combat_detail::is_worker_type;
// Game::teams_locked (costs.cpp): locked unless team_style 0, 8 or 11.
bool teams_locked(const Game& g) { return g.info.team_style != 0 && g.info.team_style != 8 && g.info.team_style != 11; }

// ObjectData::is_infiltrated @653750: a spy of `p` (p < 0: anyone but the owner) is planted in the object.
bool is_infiltrated(const Object& ob, int32_t p) {
	if (p == ob.who || ob.infiltrated == 0) return false;
	return p < 0 || (int32_t(ob.infiltrated) & (1 << p)) != 0;
}
bool obj_unit(const Object& ob) { return ob.is_unit; }  // vslot 0x18 (0x1c / 0x20: a building, walls included)
bool is_merchant_obj(const Object& ob) { return ob.is_unit && unit_is_merchant(static_cast<const Unit&>(ob)); }
bool is_caravan_obj(const Object& ob) { return ob.is_unit && (ob.ptype->unit_flags2 & 8); }
bool is_supply_obj(const Object& ob) { return ob.is_unit && (ob.ptype->unit_flags2 & 0x40); }
bool is_hero_obj(const Object& ob) { return ob.is_unit && (ob.ptype->unit_flags2 & 0x20); }
bool is_gov_hero_obj(const Object& ob) { return ob.is_unit && (ob.ptype->unit_flags & 0x4000000); }
int32_t obj_attack(const Object& ob) { return ob.ptype->attack; }  // vslot 0x120 tested against 0 only
bool obj_is(const Game& g, const Object& ob, int32_t t) { return ob.is_unit ? unit_is(g, static_cast<const Unit&>(ob), t) : type_is(*ob.ptype, t); }

}  // namespace

int32_t spell_get_range(const Game& g, int32_t t, int32_t who, int32_t ox, int32_t whom) {
	int32_t r = T(g, t).spell_range;
	if (r == 0) return 0;
	const Object* tg = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	if (t == spell::kBribe || t == spell::kCounterintel) {
		r += spy_upgrade(g, who) * konst(g, "spy_bribe_upgrade_range") * 0xc0;
		if (has_wonder(g, who, 0x211)) r += konst(g, "terra_cotta_range") * 0xc0;
		// Siege, supply wagons and buildings are bribed / checked from point blank.
		if (tg && (type_is_siege(*tg->ptype) || is_supply_obj(*tg) || !obj_unit(*tg))) r = 0xc0;
	}
	if (t == spell::kInformer) {
		r += spy_upgrade(g, who) * konst(g, "spy_informer_upgrade_range") * 0xc0;
		if (tg && !obj_unit(*tg)) r = (r + 1) / 2;
	}
	if (t == spell::kSniper && tg && obj_unit(*tg) && has_objmask(*tg, 0x200000)) r = 0xc0;
	return r;
}

bool spell_is_valid_target(const Game& g, int32_t t, int32_t who, int32_t ox, int32_t whom, int32_t* why) {
	if (why) *why = 0;
	const uint32_t f = T(g, t).spell_flags;
	if ((f & 0xe) == 0 || (f & 8)) return true;
	const Object* tg = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	if (!tg) return false;
	auto no = [&](int32_t w) {
		if (why) *why = w;
		return false;
	};
	if (obj_unit(*tg) && !(f & 2) && t == spell::kSabotage && !has_objmask(*tg, 0x200000)) return no(1);
	if (!obj_unit(*tg) && !(f & 4)) return no(2);
	if (who == whom) {
		if (!(f & 0x10)) return no(3);
	} else if (is_enemy(g, who, whom)) {
		if (!(f & 0x20)) return no(6);
	} else if (is_ally(g, who, whom)) {
		if (!(f & 0x80)) return no(4);
	} else if (is_peace(g, who, whom) && !(f & 0x400)) {
		return no(5);
	}
	if (why) *why = 8;
	if (obj_unit(*tg)) {
		if ((f & 0x100) && !has_objmask(*tg, 0x200000)) return false;
		if ((f & 0x200) && has_objmask(*tg, 0x200000)) return false;
	}
	if (t == spell::kPilfer && (!(tg->alive() && (tg->flags & objflag::kActive)) || !(tg->flags & objflag::kCity)))
		return false;
	if (t == spell::kInformer && is_infiltrated(*tg, who)) return false;
	if (t == spell::kBribe) {
		if (has_general(g, *tg, 0, 0x165) >= 0) return false;  // THECEO nearby: no bribes
		if (is_gov_hero_obj(*tg) || whom == who) return false;
		if (!is_ally(g, who, whom)) {
			if (!is_enemy(g, who, whom)) return false;
			if (obj_unit(*tg)) {
				if (obj_is(g, *tg, 0x3a)) return false;  // spies
				if (obj_attack(*tg) == 0 && !is_hero_obj(*tg)) return false;
				if (is_caravan_obj(*tg) || is_worker_type(tg->type) || is_supply_obj(*tg) || is_merchant_obj(*tg)) return false;
				if (tg->ptype->domain != 0) return false;
			} else {
				// A building: only on the caster's own territory.
				const int32_t wx = wcoord_of(tg->x), wy = wcoord_of(tg->y);
				if (!g.world.in_w(wx, wy) || g.world.w(wx, wy).who != who) return false;
			}
		} else if (!teams_locked(g) || (g.leaders[size_t(whom)].flags & leaderflag::kActive)) {
			return false;  // an ally's things: only a departed ally's, with locked teams
		}
	}
	if (t == spell::kSniper) {
		if (has_general(g, *tg, 0, 0x165) >= 0 || is_gov_hero_obj(*tg) || tg->ptype->domain != 0) return false;
		if (obj_attack(*tg) == 0 && !is_hero_obj(*tg) && !is_supply_obj(*tg) && !obj_is(g, *tg, 0x45)) return false;
		if (is_caravan_obj(*tg) || is_worker_type(tg->type) || is_merchant_obj(*tg)) return false;
	}
	if (t != spell::kCounterintel) {
		if (why) *why = 0;
		return true;
	}
	// Counterintelligence: a seen target; own: infiltrated by anyone; ally: infiltrated, not by us; enemy: a spy.
	if (!obj_is_seen(g, *tg, who, 0)) return false;
	bool ok = false;
	if (whom == who) ok = is_infiltrated(*tg, -1);
	else if (is_ally(g, who, whom)) ok = is_infiltrated(*tg, -1) && !is_infiltrated(*tg, who);
	else if (is_enemy(g, who, whom)) ok = obj_is(g, *tg, 0x3a);
	if (ok && why) *why = 0;
	return ok;
}

int32_t spell_job_time(const Game& g, int32_t t, int32_t o, int32_t who) {
	int32_t jt = int32_t(T(g, t).job_time);
	if (t == spell::kEntrench && who >= 0) {
		if (has_tribe_bonus(g, who, 10)) jt = (konst(g, "french_entrench") * jt) / 100;
		const Unit* u = o >= 0 ? g.unit(who, o) : nullptr;
		if (u && u->alive() && unit_is(g, *u, 0x169)) jt = (konst(g, "antipater_entrench_rate") * jt) / 256;
	}
	if ((t == spell::kBribe || t == 0x27f) && who >= 0 && has_preq(g, who, 0x304)) jt /= 2;  // SPIES_CRAFT_FASTER
	if ((t == spell::kPack || t == spell::kUnpack) && who >= 0) {
		if (has_tribe_bonus(g, who, 8)) jt = (konst(g, "turk_pack") * jt) / 100;  // Turks
		const Unit* u = o >= 0 ? g.unit(who, o) : nullptr;
		// Napoleon (0x167) in range of a packer with the general bonus (vslot 0x10c).
		if (u && u->alive() && (u->ptype->unit_flags2 & 4) && has_general(g, *u, 0, 0x167) >= 0)
			jt = (konst(g, "napoleon_pack") * jt) / 100;
	}
	if ((t == spell::kSniper || t == spell::kSabotage) && who >= 0) {
		if (has_tribe_bonus(g, who, 9)) jt /= 2;
		const Unit* u = o >= 0 ? g.unit(who, o) : nullptr;
		if (u && u->alive() && unit_is(g, *u, 0x177, true)) jt = 10;
	}
	return jt;
}

// ---------------------------------------------------------------- orders

Order* add_cast_order(Game& g, Unit& u, int32_t ox, int32_t whom, int32_t x, int32_t y, int32_t t, QueuePos q,
                      bool expl) {
	// (QUEUE_NEW clears the orders in add_order.) Unit::add_cast_order @5e4a60 remaps PACK / UNPACK by caster:
	// type 0x7b -> PACK2 / UNPACK2, merchants (0x3d, 0x3e, 400) -> PACK3 / UNPACK3, 0x13d -> PACK4 / UNPACK4.
	if (t == spell::kPack || t == spell::kUnpack) {
		const int32_t k = t - spell::kPack;
		const int32_t ty = u.ptype->type;
		if (unit_is(g, u, 0x7b)) t = 0x28d + k;
		else if (ty == 0x3d || ty == 0x3e || ty == 400) t = 0x28f + k;
		else if (unit_is(g, u, 0x13d)) t = 0x291 + k;
	}
	Order o;
	o.type = kCastSpell;
	o.x = x;
	o.y = y;
	o.ox = ox;
	o.whom = whom;
	const Object* tg = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	o.uid = tg ? tg->uid : 0xffff;
	o.spell = t;
	o.paid = 0;
	if (expl) o.flags |= 4;
	if (q == kQueueNew) u.unit_masks &= ~umask::kMultimove;
	return add_order(g, u, o, q);
}

// Unit::do_cast @5ebfe0, the targeted branch: follow the target (its captain, the object holding it), check it, walk
// into range (find_nearby_spot + a QUEUE_FIRST move), face it and reveal the caster to its owner, then cast after
// get_job_time frames. Presentation (sounds, the target owner's notice, feedback lines) is left out.
int32_t do_cast_targeted(Game& g, Unit& u, Order& o, int32_t st) {
	const Type& S = T(g, st);
	const uint32_t f = S.spell_flags;
	int32_t ox = o.ox, whom = o.whom;
	auto stop = [&]() {
		kill_current_order(g, u, false);
		return 0;
	};
	const Object* tg = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
	if (tg && !tg->alive()) {  // a dead follower: its captain
		ox = obj_captain(g, *tg);
		tg = ox >= 0 ? g.object(whom, ox) : nullptr;
		o.ox = ox;
		if (tg) o.uid = tg->uid;
	}
	if (tg && tg->is_unit && !static_cast<const Unit*>(tg)->on_map()) {  // inside something: the outermost holder
		const Unit* tu = static_cast<const Unit*>(tg);
		ox = tu->inside_up, whom = tu->inside_up_who;
		tg = (ox >= 0 && whom >= 0) ? g.object(whom, ox) : nullptr;
		if (!tg) return stop();
		o.ox = ox, o.whom = whom, o.uid = tg->uid;
	}
	if (!spell_is_valid_target(g, st, u.who, ox, whom)) return stop();
	if (st == spell::kBribe && unit_is(g, u, 0x161, true)) {
		// The government hero 0x161 bribes only what stands on allied territory ("must be in your territory").
		const int32_t wx = wcoord_of(tg->x), wy = wcoord_of(tg->y);
		const int32_t ow = g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
		if (ow < 0 || !is_ally(g, u.who, ow)) {
			order_feedback(g, u.who, 0x11fe4);
			return stop();
		}
	}
	u.spell_o = int16_t(ox);
	u.spell_who = int8_t(whom);
	u.spell_uid = tg ? tg->uid : uint16_t(0xffff);
	int32_t tx, ty, slack = 0;
	if (!(f & 8)) {
		if (!tg || !tg->alive()) return stop();
		tx = tg->x, ty = tg->y;
		slack = tg->is_unit ? tg->ptype->big_radius : (tg->ptype->x_size + tg->ptype->y_size) * 0x30;
	} else {
		tx = o.x, ty = o.y;
	}
	const int32_t r = spell_get_range(g, st, u.who, ox, whom);
	if (r != 0 && vector_dist(u.x - tx, u.y - ty) > r + slack) {
		int32_t sx = tx, sy = ty;
		if (find_nearby_spot(g, *u.ptype, tx, ty, &sx, &sy, slack - 0xc0 + r, slack - 0x30 + r, 0,
		                     find_angle(u.x - tx, u.y - ty), kFilterNotMe, u.o, u.who, 0, 0, -1, 0, -1) != 0)
			return 0;
		if (vector_dist(sx - tx, sy - ty) > r + slack) return 0;  // the spot found is still out of range
		add_move_order(g, u, sx, sy, 1, false, kQueueFirst, false, -1, -1);
		return 0;
	}
	if (whom != u.who && ox >= 0 && tg) {
		// Face the target; its owner sees the caster (Unit +0x40), like an attacker.
		if (!obj_is_seen(g, *tg, u.who, 0)) return stop();
		u.flags |= objflag::kAttacking;
		if (whom >= 0 && whom < 8 && !(u.visible & (1 << whom))) {
			u.visible = int8_t(u.visible | (1 << whom));
			if (!is_seen(g, floor_div3(u.x >> 7), floor_div3(u.y >> 7), whom)) object_update_local_seen(g, u);
		}
		unit_set_angle(g, u, find_angle(tx - u.x, ty - u.y), true);
	}
	if (u.spell_time == 0) {
		// The animation: spies and commandos ATTACK3 (bribe / sniper), ATTACKWALK (informer / sabotage), else ATTACK2
		// on a scout and ATTACK1; other casters ATTACK1 (decompile of the 0x3a / 0x45 tests; presentation only).
		const bool agent = unit_is(g, u, 0x3a) || unit_is(g, u, 0x49);  // SPY / COMMANDO
		int32_t anim = kCharAttack1, p3 = 1;
		if (agent) {
			p3 = 0;
			if (st == spell::kBribe || st == spell::kSniper) anim = kCharAttack3;
			else if (st == spell::kInformer || st == spell::kSabotage) anim = kCharAttackWalk;
			else if (tg && obj_is(g, *tg, 0x45)) anim = kCharAttack2;
		}
		unit_set_anim(g, u, anim, 0, p3);
	}
	u.unit_masks |= umask::kCasting;  // (the target owner's notice is given once)
	if (unit_is_cloaked(u) && !(f & 0x800) && st != spell::kSniper) u.unit_masks |= 0x11000;
	if (st == spell::kBribe) u.unit_masks2 |= 0x60;
	u.spell_time++;
	if (u.spell_time < spell_job_time(g, st, u.o, u.who)) return 0;
	if (unit_is_cloaked(u) && !(f & 0x800)) u.unit_masks |= 0x11000;
	u.spell_time = 0;
	if (!(f & 8)) spell_cast(g, st, u.o, u.who, ox, whom);
	else spell_cast(g, st, u.o, u.who, tx, ty);
	o.paid = 0;
	return stop();
}

int32_t do_cast(Game& g, Unit& u, Order& o) {
	const int32_t t = o.spell;
	if (t < 0) {
		kill_current_order(g, u, false);
		return 0;
	}
	const int32_t st = in_spells(t) ? t : 0x296;
	if (o.paid == 0) {
		if (pay_cast_costs(g, t, u.o, u.who) != 0) {  // (S_INVALID_ORDER feedback for the console)
			kill_current_order(g, u, false);
			return 0;
		}
		o.paid = 1;
	}
	if (st != 0x296 && (T(g, st).spell_flags & spell::kTargetMask) != 0) return do_cast_targeted(g, u, o, st);
	if (u.spell_time == 0 && t == kSpellTransport && !transport_can_start(g, u)) {
		kill_current_order(g, u, false);  // no barge spot near the unit
		return 0;
	}
	const bool packing = spell_is_pack(t), unpacking = spell_is_unpack(t);
	if (u.spell_time == 0 && (packing || unpacking)) {
		// Unit::do_cast: already in the wanted state -> done; else CHAR_PACK / CHAR_UNPACK (the original also
		// moves an unpacking rare collector onto a merchant spot: merchants keep their own path, econ_trade.cpp).
		if (((u.unit_masks & umask::kPacked) != 0) == packing) {
			kill_current_order(g, u, false);
			return 0;
		}
		unit_set_anim(g, u, packing ? kCharPack : kCharUnpack, 0, 1);
	} else if (u.spell_time == 0) {
		// The cast animation: heroes play ATTACK1 (ambush), ATTACK2 (march), ATTACK3 (0x279), else DEFAULT.
		int32_t anim = kCharDefault, p3 = 1;
		if (is_hero(u)) {
			if (st == spell::kAmbush) anim = kCharAttack1, p3 = 0;
			else if (st == spell::kMarch) anim = kCharAttack2, p3 = 0;
			else if (st == 0x279) anim = kCharAttack3, p3 = 0;
		}
		unit_set_anim(g, u, anim, 0, p3);
	}
	// A packer with a general (0x162) in range packs / unpacks twice as fast (and its crews' clocks advance too).
	if ((packing || unpacking) && (u.ptype->unit_flags2 & 4) && has_general(g, u, 0, 0x162) >= 0) u.spell_time++;
	u.spell_time++;
	if (u.spell_time < spell_job_time(g, (packing || unpacking) ? (packing ? spell::kPack : spell::kUnpack) : st, u.o, u.who))
		return 0;
	if (t == kSpellTransport && u.o_up >= 0) {
		// A follower waits while its captain is still boarding.
		const Unit* c = g.unit(u.who, obj_captain(g, u));
		if (c && c->order_type() == kCastSpell) {
			u.spell_time--;
			return 0;
		}
	}
	u.spell_time = 0;
	o.paid = 0;  // cast: no refund when the order goes (set before the cast, which may drop the order list)
	if (in_spells(t)) spell_cast(g, t, u.o, u.who, 0, 0);
	if (t == kSpellTransport) return 0;  // the unit is now inside its barge (its orders went with it)
	if (!u.alive()) return 0;
	kill_current_order(g, u, false);
	return 0;
}

// ---------------------------------------------------------------- spy and commando casts

namespace {

using combat_detail::has_objmask;

}  // namespace

// SpellType::unpay_cast_costs @676ff0: the casting cost back, and the mana (mana_burn -= min(mana_burn, mana)).
void unpay_cast_costs(Game& g, int32_t t, int32_t o, int32_t who) {
	refund_cast(g, t, who);
	if (Unit* u = g.unit(who, o)) u->mana_burn = int16_t(u->mana_burn - std::min<int32_t>(u->mana_burn, T(g, t).mana));
}

namespace {

// The kill credit of cast_counterintel / cast_sabotage on a lone, real captain: units_killed, score_combat += kv / 5.
void credit_kill(Game& g, int32_t who, const Object& tg) {
	if (!tg.is_unit) return;
	const Unit& tu = static_cast<const Unit&>(tg);
	if (tu.o_up >= 0 || unit_curr_uber_size(g, tu) != 1 || (tu.unit_masks & umask::kDecoy)) return;
	Leader& L = g.leaders[size_t(who)];
	L.units_killed++;
	L.score_combat += get_kill_value(g, tg.type, tg.who) / 5;
}

// SpellType::cast_counterintel @673740: on an enemy spy, kill it (die 2); on an own or allied object, every planted
// spy is removed (infiltrated = 0).
void cast_counterintel(Game& g, int32_t who, int32_t ox, int32_t whom) {
	Object* tg = g.object(whom, ox);
	if (!tg) return;
	if (tg->is_unit && static_cast<Unit*>(tg)->o_up >= 0) {
		ox = obj_captain(g, *tg);
		tg = g.object(whom, ox);
		if (!tg) return;
	}
	if (whom != who && !is_ally(g, who, whom)) {
		credit_kill(g, who, *tg);
		object_die(g, *tg, 2, -1, 0.0f);
		return;
	}
	tg->infiltrated = 0;  // (the infiltrators are told: presentation)
}

// SpellType::cast_double_agent @673a80 (INFORMER): the target is infiltrated by `who` and re-stamps its sight.
void cast_informer(Game& g, int32_t who, int32_t ox, int32_t whom) {
	Object* tg = g.object(whom, ox);
	if (!tg) return;
	if (tg->is_unit && static_cast<Unit*>(tg)->o_up >= 0) {
		ox = obj_captain(g, *tg);
		tg = g.object(whom, ox);
		if (!tg) return;
	}
	tg->infiltrated = int8_t(tg->infiltrated | (1 << who));
	object_update_seen(g, *tg, false);
}

// SpellType::cast_sabotage @6720e0 (SABOTAGE and SNIPER): a building loses half its hit points left, at least
// commando_min_damage (special forces 0x4b special_min_damage, elite 0x4d elite_min_damage), quietly with death 3; a
// unit dies (die 3 with obj mask 0x200000, else the sniper's die 2). A dead target refunds the cast.
void cast_sabotage(Game& g, int32_t t, int32_t o, int32_t who, int32_t ox, int32_t whom) {
	Object* tg = g.object(whom, ox);
	if (!tg || !tg->alive()) {
		unpay_cast_costs(g, t, o, who);
		return;
	}
	const int32_t ttype = tg->type;
	if (!tg->is_unit) {
		int32_t dmg = obj_hits_left(g, *tg) / 2;
		const Unit* c = g.unit(who, o);
		const char* k = "commando_min_damage";
		if (c && unit_is(g, *c, 0x4d, true)) k = "elite_min_damage";
		else if (c && unit_is(g, *c, 0x4b, true)) k = "special_min_damage";
		dmg = std::max(dmg, konst(g, k));
		if (take_damage(g, *tg, dmg, 0, 3, -1, true, 0x55555555u, -1, -1, false) != 0) {
			Leader& L = g.leaders[size_t(who)];
			L.buildings_razed++;
			L.score_combat += get_kill_value(g, ttype, whom) / 5;
		}
		return;
	}
	const Unit& tu = static_cast<const Unit&>(*tg);
	if (tu.o_up < 0 && unit_curr_uber_size(g, tu) == 1 && !(tu.unit_masks & umask::kDecoy)) {
		g.leaders[size_t(whom)].deaths_current_frame++;
		g.leaders[size_t(who)].kills_current_frame++;
		credit_kill(g, who, *tg);
	}
	object_die(g, *tg, has_objmask(*tg, 0x200000) ? 3 : 2, -1, 0.0f);
}

// SpellType::cast_bribe @672d00. Own targets refund. Allied targets (and units covered by THECEO 0x165) refund unless
// the ally has left with locked teams. A unit changes sides (Unit::swap_team; bribes counted); a city is captured
// (Cities::capture_city) when it belongs to such an ally; another building must stand on the caster's territory and
// is copied to the caster (Build::swap_team), the original closed, then activated (or, unfinished, re-masked).
void cast_bribe(Game& g, int32_t t, int32_t o, int32_t who, int32_t ox, int32_t whom) {
	Object* tg = g.object(whom, ox);
	if (!tg || whom == who) {
		unpay_cast_costs(g, t, o, who);
		return;
	}
	const bool departed_ally = is_ally(g, who, whom) && teams_locked(g) && !(g.leaders[size_t(whom)].flags & leaderflag::kActive);
	if ((is_ally(g, who, whom) && !departed_ally) || (tg->is_unit && has_general(g, *tg, 0, 0x165) >= 0)) {
		unpay_cast_costs(g, t, o, who);
		return;
	}
	if (tg->is_unit) {
		g.leaders[size_t(who)].bribes++;
		unit_swap_team(g, *static_cast<Unit*>(tg), who);
		return;
	}
	Build& b = *static_cast<Build*>(tg);
	if (b.flags & objflag::kCity) {
		if (!departed_ally || b.city < 0) {
			unpay_cast_costs(g, t, o, who);
			order_feedback(g, who, 0x10a68);
			return;
		}
		cities_capture_city(g, who, b.city, whom);
		return;
	}
	const int32_t wx = wcoord_of(b.x), wy = wcoord_of(b.y);
	if (!g.world.in_w(wx, wy) || g.world.w(wx, wy).who != who) {
		unpay_cast_costs(g, t, o, who);
		order_feedback(g, who, 0x10a18);
		return;
	}
	if (!is_enemy(g, who, whom) && !departed_ally) {
		unpay_cast_costs(g, t, o, who);
		order_feedback(g, who, 0x10a2c);
		return;
	}
	const bool active = (b.flags & objflag::kActive) != 0;
	const int32_t n = build_swap_team(g, b, who);
	build_close(g, b, 0);
	if (n < 0) return;
	Build& nb = *g.build(who, n);
	if (!active) {
		// (patch > 3) an unfinished site: mask_me(REGEN_FORCE) and mark_behind_tiles(1).
		wall_mask_me(g, nb, true, Regen::Force);
		mark_behind_tiles(g.world, *nb.ptype, nb.x, nb.y, true);
		return;
	}
	build_activate_full(g, nb, false, true, false);
	wall_mask_me(g, nb, true, Regen::Total);
}

}  // namespace

// SpellType::cast_pack @670be0 / cast_unpack @6709c0 on a valid map unit: the PACKED mask, the graphic piece (packed
// art), and set_new_location to refresh the guys. A merchant unpacks onto a good spot (else the cast does nothing)
// snapped to a tile corner and blocks the 2x2 tiles around it (its stall); packing frees them.
void cast_pack_unpack(Game& g, Unit& unit, bool pack) {
	if (!unit.alive() || !unit.on_map()) return;
	Unit* u = &unit;
	const int32_t who = u->who, o = u->o;
	if (unit_is_merchant(*u)) {
		int32_t tx = tcoord_of(u->x), ty = tcoord_of(u->y);
		if (!pack) {
			if (!good_merchant_spot(g, *u, tx, ty)) return;
			u->cavarch_o = -1;
			unit_set_new_location(g, *u, tx * 0xc0, ty * 0xc0, true, true);
		}
		for (int32_t k = 0; k < 4; k++) g.world.set_blocked_at(tx - (k & 1), ty - (k >> 1), !pack);
		g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
		static const bool trace = std::getenv("RON_MERCHANT_TRACE") != nullptr;
		if (trace) std::printf("f%d MERCHANT %d:%d %s at tile %d,%d\n", g.frame, who, o, pack ? "packs" : "unpacks", tx, ty);
	}
	if (pack) u->unit_masks |= umask::kPacked;
	else u->unit_masks &= ~umask::kPacked;
	u->cavarch_o = -1;  // +0x14c
	unit_update_gpiece(g, *u);
	unit_set_new_location(g, *u, u->x, u->y, true, true);
}

void spell_cast(Game& g, int32_t t, int32_t o, int32_t who, int32_t x, int32_t y) {
	if (spell_is_castable(g, t, o, who, true) != 3) return;
	Unit* u = g.unit(who, o);
	if (!u) return;
	switch (t) {
	case spell::kBribe: cast_bribe(g, t, o, who, x, y); return;
	case spell::kCounterintel:
		if (spell_is_valid_target(g, t, who, x, y)) cast_counterintel(g, who, x, y);
		return;
	case spell::kInformer: cast_informer(g, who, x, y); return;
	case spell::kSabotage: case spell::kSniper: cast_sabotage(g, t, o, who, x, y); return;
	case spell::kAmbush: cast_ambush(g, t, *u); return;
	case spell::kMarch: cast_march(g, t, *u); return;
	case spell::kSupplies: u->mana_burn = 0; return;  // SpellType::cast_supplies @6714c0
	case spell::kEntrench: cast_entrench(g, *u); return;
	case spell::kDecoy: cast_decoy(g, t, *u); return;
	case kSpellTransport: cast_transport(g, o, who); return;  // SpellType::cast_transport @670db0
	case 0x28b: case 0x28d: case 0x28f: case 0x291:
	case 0x28c: case 0x28e: case 0x290: case 0x292:
		cast_pack_unpack(g, *u, spell_is_pack(t));
		return;
	case 659: cast_civilian(g, o, who); return;  // etype::kCivilianSpell
	case 0x294: cast_retype(g, *u, ptype::kMilitia, 0); return;  // SpellType::cast_to_arms @670880
	case 0x297:  // cast_immortal_arch @670740: IMMORTALS (162) take up bows (184)
		if (unit_is(g, *u, 0xa2)) cast_retype(g, *u, 184, -1);
		return;
	case 0x298:  // cast_immortal_hinf @670600: back to IMMORTALS
		if (unit_is(g, *u, 0xb8)) cast_retype(g, *u, 162, -1);
		return;
	case 0x282: {  // SpellType::cast_blow_tread @672cb0: the target unit (x = o, y = who) takes 1 damage if unhurt
		Unit* tg = (y >= 0 && y < 8) ? g.unit(y, x) : nullptr;
		if (tg && tg->damage == 0) tg->damage = 1;
		return;
	}
	case 0x284: {  // SpellType::cast_paradrop @671f80: jump to a free spot near (x, y), else refund and give the mana
		int32_t sx = 0, sy = 0;
		if (find_nearby_spot(g, *u->ptype, x, y, &sx, &sy, 0, 0x600, 0xc0, 0x55555555u, filter::kNotMe, u->o, who, 0, 0,
		                     -1, 0, -1) == 0) {
			unit_set_new_location(g, *u, sx, sy, true, true);
			return;
		}
		game_message(g, who, 0x10ab8, kMsgRed, "UNIT_PLACEMENT_BLOCKED");
		refund_cast(g, t, who);
		u->mana_burn = int16_t(u->mana_burn - std::min<int32_t>(u->mana_burn, T(g, t).mana));
		return;
	}
	case 0x285:  // SpellType::cast_research_project @670990: +50 knowledge
		g.leaders[size_t(who)].bucket[3] += 50;
		return;
	default:
		// Pilfer and assimilate have no caster in the stock rules (FROM None); RALLY does nothing (@671600);
		// LOCK / UNLOCK_GATE write a gate byte of a wall object, which this game has none of.
		return;
	}
}

// The building-cast spells (Build::finished -> SpellType::cast(o, who, 0, 0) with LeaderData::has_spell): FROM /
// FROM2 or their tribe versions must match the building, then DEPOPULATE (cast_depopulate @671e50: an active city
// is disbanded with the owner's plunder, else the cost comes back), MOVE_CAPITAL_HERE (@671760), RADARSPELL (the
// building turns into the leader's AIRDEFENSE upgrade) and DISBAND (cast_disband @671ed0).
void build_spell_cast(Game& g, Build& b, int32_t t) {
	const int32_t who = b.who;
	const Type& st = T(g, t);
	auto is_t = [&](int32_t ty) { return ty >= 0 && type_is(*b.ptype, ty); };
	if (!is_t(st.from) && !is_t(st.from2)) {
		const int32_t f1 = st.from < 0 ? st.from : tribe_can_type(g, who, st.from) ? st.from : get_graft(g, who, st.from);
		if (!is_t(f1) && !is_t(st.from2 >= 0 ? get_graft(g, who, st.from2) : -1) && t != 0x29a && t != 0x28a) return;
	}
	switch (t) {
	case 0x286:
		if ((b.flags & objflag::kActive) && (b.flags & objflag::kCity)) {
			build_plunder(g, b, who);
			build_disband(g, b, false);
		} else {
			refund_cast(g, t, who);
		}
		return;
	case 0x287:
		if (b.city >= 0) {
			auto& cs = g.cities[size_t(who)];
			for (int32_t i = 0; i < g.leaders[size_t(who)].city_mark && size_t(i) < cs.size(); i++)
				if (cs[size_t(i)].city_flags & cityflag::kValid) cs[size_t(i)].city_flags &= ~cityflag::kCapital;
			if (size_t(b.city) < cs.size()) {
				cs[size_t(b.city)].city_flags |= cityflag::kCapital;
				cs[size_t(b.city)].founder = int8_t(who);
			}
		}
		return;
	case 0x299: wall_set_type(g, b, current_upgrade(g, who, ptype::kAirDefense), 0); return;
	case 0x29a:
		if (b.alive() && (b.flags & objflag::kActive)) build_plunder(g, b, who);
		build_disband(g, b, false);
		return;
	default: return;
	}
}

// cast_to_arms / cast_immortal_*: the unit becomes the leader's current upgrade of `base` (remembering its type in
// +0x54 `rare`), keeping its damage ratio; form = `form` when >= 0.
void cast_retype(Game& g, Unit& u, int32_t base, int32_t form) {
	const int32_t h0 = obj_hits(g, u), d0 = u.damage;
	u.rare = u.ptype->type;
	unit_set_type(g, u, current_upgrade(g, u.who, base), 0);
	const int32_t v = obj_hits(g, u) * ((d0 << 8) / std::max(1, h0));
	u.damage = (v + ((v >> 31) & 0xff)) >> 8;
	if (form >= 0) u.form = int8_t(form);
}

// SpellType::cast_civilian @6704a0: a militia turns back into the citizen it was armed from (rare: its former type,
// the tribe's citizen when unknown), keeping its damage ratio; formation 9.
void cast_civilian(Game& g, int32_t o, int32_t who) {
	Unit* u = g.unit(who, o);
	if (!u) return;
	const int32_t h0 = u->myhits, d0 = u->damage;
	if (u->rare == 0) u->rare = tribe_can_type(g, who, ptype::kPeasants) ? ptype::kPeasants : get_graft(g, who, ptype::kPeasants);
	unit_set_type(g, *u, current_upgrade(g, who, u->rare), 0);
	const int32_t v = u->myhits * ((d0 << 8) / std::max(1, h0));
	u->damage = (v + ((v >> 31) & 0xff)) >> 8;
	u->form = 9;
}

// Group::action_spell @6fe1a0, the TRANSPORT branch: ground units (not ships or aircraft) that are not busy, may
// cast the boat transform and have its mana cast it QUEUE_NEW when a transport barge (type 0x140) fits within
// unit_board_distance; one already casting it keeps its cast. Feedback for the console player when nobody casts:
// no shore spot 0x85c0 (S_UNIT_PLACEMENT_BLOCKED), then LeaderOut::warn_resources, then 0x85e8 (NOT_ENOUGH_CRAFT).
static void group_action_transport_spell(Game& g, Group& gr, int32_t ox, int32_t whom, int32_t x, int32_t y) {
	const int32_t who = gr.who, t = kSpellTransport;
	const Type& st = T(g, t);
	int32_t tried = 0, cast = 0, no_spot = 0, cant_pay = 0, no_mana = 0;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		if (u->ptype->domain == 1 || u->ptype->domain == 2 || unit_is_busy(*u)) continue;
		if (spell_is_castable(g, t, u->o, who, false) != 3 || !leader_has_spell(g, who, t)) continue;
		tried++;
		if (st.mana != 0 && unit_mana_left(g, *u) < st.mana) {
			no_mana++;
			continue;
		}
		if (can_pay_cast(g, t, who) == 0) {
			cant_pay++;
			continue;
		}
		int32_t sx = 0, sy = 0;
		if (find_nearby_spot(g, g.type(ptype::kTransportBarge), u->x, u->y, &sx, &sy, 0, RON_K(g, "unit_board_distance"), 0,
		                     0x55555555u, kFilterNotMe, -1, -1, 0, 0, -1, 0, -1) != 0) {
			no_spot++;
			continue;
		}
		const Order* act = get_action(*u);
		if (u->order_type() == kCastSpell && act && act->spell == t) continue;
		cast++;
		u->spell_time = 0;
		add_cast_order(g, *u, ox, whom, x, y, t, kQueueNew, true);
	}
	if (tried == 0 || cast != 0) return;
	if (no_spot) game_message(g, who, 0x85c0, kMsgFeedback, "UNIT_PLACEMENT_BLOCKED");
	else if (cant_pay) game_message(g, who, -2, kMsgFeedback, "", -1, -1, t);
	else if (no_mana) game_message(g, who, 0x85e8, kMsgFeedback, "NOT_ENOUGH_CRAFT");
}

// Group::action_spell @6fe1a0, the self-targeted path: pick the casters, check mana and costs, add CAST_SPELL.
void group_action_spell(Game& g, Group& gr, int32_t t, int32_t ox, int32_t whom, int32_t x, int32_t y) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // action_begin
	if (t < 0) return;
	// A unit type of domain 2 (an aircraft): the carriers queue a fighter-bomber (air.cpp).
	if (!in_spells(t)) {
		if (is_unit_type(t) && T(g, t).domain == 2) carrier_queue_aircraft(g, gr);
		return;
	}
	if (t == kSpellTransport) return group_action_transport_spell(g, gr, ox, whom, x, y);
	const int32_t who = gr.who;
	// GroupOut::validate_spell @7095e0, its BRIBE / DOUBLE_AGENT prelude: the order is refused with a RED feedback +
	// S_INVALID_ORDER for the issuer. Bribe: own targets (city 0x8110, building 0x814c, unit 0x8188); an ally's only
	// when that ally has left the game and teams are locked (0x8124 / 0x8160 / 0x819c); an enemy town never (0x8138);
	// an enemy building only on the caster's territory (0x8174). Informer: "Informer already planted." (0x81b0).
	if ((t == spell::kBribe || t == spell::kInformer) && ox >= 0 && whom >= 0 && whom < kNumLeaders) {
		const Object* tg = g.object(whom, ox);
		if (tg) {
			auto refuse = [&](int32_t off) { game_message(g, who, off, kMsgFeedback, "INVALID_ORDER"); };
			const bool ally = is_ally(g, whom, who);
			const bool kept = (g.leaders[size_t(whom)].flags & leaderflag::kActive) || !teams_locked(g);
			if (t == spell::kInformer) {
				if (is_infiltrated(*tg, who)) return refuse(0x81b0);
			} else if (tg->flags & objflag::kCity) {
				if (whom == who) return refuse(0x8110);
				if (!ally) return refuse(0x8138);
				if (kept) return refuse(0x8124);
			} else if (obj_unit(*tg)) {
				if (whom == who) return refuse(0x8188);
				if (is_ally(g, who, whom) && kept) return refuse(0x819c);
			} else {
				if (whom == who) return refuse(0x814c);
				if (!ally) {
					const int32_t wx = wcoord_of(tg->x), wy = wcoord_of(tg->y);
					if (!g.world.in_w(wx, wy) || g.world.w(wx, wy).who != who) return refuse(0x8174);
				} else if (kept) {
					return refuse(0x8160);
				}
			}
		}
	}
	const Type& st = T(g, t);
	// "Use craft as group" (flag m) unless the leader option says otherwise: only the member with the most mana left.
	int32_t pick = -1;
	if (!(g.leaders[size_t(who)].options_flags & 1) && (st.spell_flags & spell::kAsGroup)) {
		int32_t best = 0;
		for (int32_t i = 0; i < gr.num; i++) {
			const Unit* u = g.unit(who, gr.list[size_t(i)]);
			if (!u || !u->alive() || !u->on_map() || unit_is_casting(*u, t)) continue;
			if (spell_is_castable(g, t, u->o, who, false) != 3) continue;
			const int32_t ml = unit_mana_left(g, *u);
			if (best < ml) best = ml, pick = i;
		}
	}
	// The caster's feedback when nobody casts (Group::action_spell's tail, console player): 1713 "Invalid target."
	// first, then LeaderOut::warn_resources (event value -2), then 1714 "Not enough craft for special ability."
	// (S_NOT_ENOUGH_CRAFT).
	int32_t eligible = 0, cast = 0;
	bool bad_target = false, cant_pay = false, no_mana = false;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		if (t != 0x29a && t != 0x286 && spell_is_castable(g, t, u->o, who, false) == 0) continue;
		if (pick >= 0 && pick != i) continue;
		eligible++;
		// Mana: what is left plus what a CAST_SPELL in progress already paid must cover the spell's mana.
		int32_t pending = 0;
		const Order* act = get_action(*u);
		if (act && act->type == kCastSpell && act->spell >= 0) pending = T(g, act->spell).mana;
		const int32_t have = std::min(unit_mana(g, *u), pending + unit_mana_left(g, *u));
		if (st.mana != 0 && have < st.mana) {
			no_mana = true;
			continue;
		}
		if (can_pay_cast(g, t, who) == 0) {
			cant_pay = true;
			continue;
		}
		if (!spell_is_valid_target(g, t, who, ox, whom)) {
			bad_target = true;
			continue;
		}
		if (unit_is_casting(*u, t)) continue;
		// (UnitData::is_busy: pack / unpack casts and building entry are not simulated: never busy.)
		// A new target restarts the cast; the target is remembered with its uid (Unit +0xa2 / +0xa8 / +0xa6).
		if (ox != u->spell_o || whom != u->spell_who) {
			u->spell_time = 0;
			u->spell_o = int16_t(ox);
			u->spell_who = int8_t(whom);
			if (ox >= 0) {
				const Object* tg = g.object(whom, ox);
				u->spell_uid = tg ? tg->uid : uint16_t(0xffff);
			}
		}
		QueuePos q = kQueueNew;
		if (st.spell_flags & spell::kNoCancel) {
			while (!u->orders.empty() && u->orders.front().type == kCastSpell) kill_current_order(g, *u, false);
			q = kQueueFirst;
		}
		add_cast_order(g, *u, ox, whom, x, y, t, q, true);
		cast++;
	}
	if (eligible != 0 && cast == 0) {
		if (bad_target) game_message(g, who, 0x85d4, kMsgFeedback, "");
		else if (cant_pay) game_message(g, who, -2, kMsgFeedback, "", -1, -1, t);
		else if (no_mana) game_message(g, who, 0x85e8, kMsgFeedback, "NOT_ENOUGH_CRAFT");
	}
}

// Group::action_stop_spell @6fd7a0: every live, on-map unit whose action is CAST_SPELL drops all its orders and its
// cast progress (the original then rebuilds wall / gate pieces for types 0x3d / 0x3e / 400: presentation).
void group_action_stop_spell(Game& g, Group& gr) {
	group_drop_ignoring(g, gr);
	gr.disband = 0;  // action_begin (vslot 0x14)
	if (gr.buildings) return;
	const int32_t who = gr.who;
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		const Order* act = get_action(*u);
		if (!act || act->type != kCastSpell) continue;
		u->unit_masks &= ~umask::kMultimove;
		close_orders(g, *u, false);
		clear_partial_path(*u);
		update_action(g, *u);
		u->spell_time = 0;
	}
}

// ---------------------------------------------------------------- running spells and mana

void leader_verify_spell_flags(Game& g, int32_t who) {
	Leader& L = g.leaders[size_t(who)];
	auto any = [&](uint32_t mask) {
		const auto& v = g.heroes[size_t(who)];
		for (int32_t i = 0; i < L.hero_mark && size_t(i) < v.size(); i++) {
			if (!(v[size_t(i)].flags & 1)) continue;
			const Unit* u = g.unit(who, v[size_t(i)].o);
			if (u && (u->unit_masks & mask)) return true;
		}
		return false;
	};
	if ((L.flags & 0x4000) && !any(umask::kCloakRunning)) L.flags &= ~0x4000u;
	if ((L.flags & 0x8000) && !any(umask::kMarchRunning)) L.flags &= ~0x8000u;
}

void caster_process_spells(Game& g, int32_t who, int32_t slot, bool all) {
	auto& v = g.heroes[size_t(who)];
	if (slot < 0 || size_t(slot) >= v.size()) return;
	HeroRec& h = v[size_t(slot)];
	Unit* u = g.unit(who, h.o);
	bool changed = false;
	for (int32_t i = int32_t(h.spells.size()) - 1; i >= 0; i--) {
		const ActiveSpell s = h.spells[size_t(i)];
		if (!all && s.frame >= g.frame) continue;  // still running (0x283's shockwave visuals: presentation)
		if (s.type == spell::kAmbush) {
			if (u) u->unit_masks &= ~(umask::kUnderCover | umask::kCloakRunning);
			changed = true;
			continue;  // (the original leaves the ambush record in place; it never expires twice: masks only)
		}
		if (s.type == spell::kMarch) {
			if (u) u->unit_masks &= ~umask::kMarchRunning;
			changed = true;
			continue;
		}
		h.spells.erase(h.spells.begin() + i);  // Array<ActiveSpell>::remove
	}
	if (changed) leader_verify_spell_flags(g, who);
}

void unit_process_caster(Game& g, Unit& u) {
	if (u.unit_masks & umask::kDecoy) {
		// Unit::process, decoys: mana_burn is the age; at decoy_time x (general upgrade + 2) / 2 the decoy closes
		// itself (vslot 0x150). On the map in a fog cell an enemy detects, attrition (suffer_attrition(frame % 7 == 0):
		// the flag only adds the attrition graphic).
		u.mana_burn = int16_t(u.mana_burn + 1);
		if (((general_upgrade(g, u.who) + 2) * konst(g, "decoy_time")) / 2 <= u.mana_burn) {
			unit_close(g, u, 0, -1, 0.0f);
			return;
		}
		if (u.on_map() && is_detected_by_enemy(g, fcoord_of(u.x), fcoord_of(u.y), u.who)) unit_suffer_attrition(g, u);
		return;
	}
	if (!(u.ptype->unit_flags2 & 2)) return;    // not a spellcaster (aircraft fuel: air.cpp)
	if (is_hero(u) && u.hero >= 0) caster_process_spells(g, u.who, u.hero, false);
	// (Unit::think_spellcaster runs from Unit::think: econ_gather.cpp for humans, ai_unit.cpp for the AI.)
	if (u.mana_burn == 0) return;
	const bool supply = (u.ptype->unit_flags2 & 0x40) != 0;
	if (supply && !(u.ptype->unit_flags & 0x4000000)) return;  // supply wagons regenerate elsewhere
	if (u.unit_masks & 0x2a000) return;  // a spell is running (cloak / march / casting)
	int32_t rate = 2;
	if (has_tribe_bonus(g, u.who, 10) && unit_is(g, u, 0x36, true)) rate = 4;  // French generals
	if (has_preq(g, u.who, 0x301) && (unit_is(g, u, 0x36, true) || unit_is(g, u, 0x3a, true))) rate *= 2;
	if (unit_is(g, u, 0x16c)) rate = (konst(g, "memnon_regen_rate") * rate) / 256;  // MEMNON
	const int32_t d = std::min<int32_t>(u.mana_burn, ((g.frame & 1) + rate) / 2);
	u.mana_burn = int16_t(u.mana_burn - d);
}

}  // namespace ron::sim
