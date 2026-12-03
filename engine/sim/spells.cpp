// Spells (docs/heroes-spec.md section 2); see sim/spells.hpp. Every function names the original it ports.
#include "sim/spells.hpp"

#include "sim/transport.hpp"

#include <algorithm>
#include <cstdio>

#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/heroes.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/rules.hpp"
#include "sim/attrition.hpp"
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
// Approximations: the candidates come from a slot-order scan of the leader's captains instead of Objects::find_units
// (radius r * 192, same region flag 0x200: the region test is TODO); semaphore byte2 bit 0x10 is taken as clear.
void cast_entrench(Game& g, Unit& gen) {
	if (gen.hero < 0) return;
	const int32_t who = gen.who;
	const int32_t r = hero_radius(g, who, gen.hero) * 0xc0;
	const bool antipater = unit_is(g, gen, 0x169);
	const int32_t mark = g.objects[size_t(who)].unit_mark;
	for (int32_t o = 0; o < mark; o++) {
		Unit* c = g.unit(who, o);
		if (!c || !c->alive() || !c->on_map() || c->o_up >= 0) continue;
		const Type& t = *c->ptype;
		if (!(t.obj_masks & 0x20) || t.attack == 0 || !(t.role & 0x10000)) continue;
		if (attack_dist(g, gen, o, who, gen.x, gen.y) > r) continue;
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
			u->myhits = u->ptype->hits;  // update_hits(0) (leader bonuses TODO, as at Unit::init)
			unit_update_los(g, *u);      // decoys see 1 tile
			update_speed(g, *u);
			u->myarmor = int16_t(u->ptype->armor);  // update_armor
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
		// Supply wagons: x (supply upgrade + 1). TODO(supplies): LeaderData::get_supply_upgrade.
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
	// The caster must be (a graft of) FROM or FROM2. TODO(tribes): tribe_can_type / get_graft substitutions.
	if (!(st.from >= 0 && unit_is(g, *u, st.from)) && !(st.from2 >= 0 && unit_is(g, *u, st.from2)) &&
	    t != 0x29a && t != 0x28a)
		return 0;
	if (u->unit_masks & umask::kDecoy) return 0;  // decoys cast nothing
	switch (t) {
	case spell::kSupplies: {
		// On own territory inside one of the leader's cities (World territory + find_city_at).
		if (!u->on_map()) return 0;
		// TODO(supplies): the territory / city test; taken as castable.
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
	// TODO(spies): sabotage times.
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
	if (st != 0x296 && (T(g, st).spell_flags & spell::kTargetMask) != 0) {
		// TODO(spells): targeted casts (move into get_range, is_valid_target, face the target).
		kill_current_order(g, u, false);
		return 0;
	}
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
	if (in_spells(t)) spell_cast(g, t, u.o, u.who, 0, 0);
	if (t == kSpellTransport) return 0;  // the unit is now inside its barge (its orders went with it)
	// (Upgrade "spells" outside the spell range: TODO.)
	kill_current_order(g, u, false);
	return 0;
}

void spell_cast(Game& g, int32_t t, int32_t o, int32_t who, int32_t x, int32_t y) {
	(void)x, (void)y;
	if (spell_is_castable(g, t, o, who, true) != 3) return;
	Unit* u = g.unit(who, o);
	if (!u) return;
	switch (t) {
	case spell::kAmbush: cast_ambush(g, t, *u); return;
	case spell::kMarch: cast_march(g, t, *u); return;
	case spell::kSupplies: u->mana_burn = 0; return;  // SpellType::cast_supplies @6714c0
	case spell::kEntrench: cast_entrench(g, *u); return;
	case spell::kDecoy: cast_decoy(g, t, *u); return;
	case kSpellTransport: cast_transport(g, o, who); return;  // SpellType::cast_transport @670db0
	case 0x28b: case 0x28d: case 0x28f: case 0x291:
	case 0x28c: case 0x28e: case 0x290: case 0x292: {
		// SpellType::cast_pack @670be0 / cast_unpack @6709c0 (non-merchant packers): the PACKED mask, the graphic
		// piece (packed art), and set_new_location to refresh the guys. TODO(merchants): the 2x2 market block.
		if (spell_is_pack(t)) u->unit_masks |= umask::kPacked;
		else u->unit_masks &= ~umask::kPacked;
		u->cavarch_o = -1;  // +0x14c
		unit_update_gpiece(g, *u);
		unit_set_new_location(g, *u, u->x, u->y, true, true);
		return;
	}
	default:
		// TODO(spells): bribe, pilfer, counterintel, assimilate, decoy, entrench, double agent, sabotage, paradrop,
		// research project, depopulate, move capital, gates, civilian, to arms, immortals,
		// air defence, disband.
		return;
	}
}

// Group::action_spell @6fe1a0, the self-targeted path: pick the casters, check mana and costs, add CAST_SPELL.
void group_action_spell(Game& g, Group& gr, int32_t t, int32_t ox, int32_t whom, int32_t x, int32_t y) {
	if (t < 0 || !in_spells(t)) return;  // (unit-type "spells" (aircraft, transport): TODO)
	const int32_t who = gr.who;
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
	for (int32_t i = 0; i < gr.num; i++) {
		Unit* u = g.unit(who, gr.list[size_t(i)]);
		if (!u || !u->alive() || !u->on_map()) continue;
		if (t != 0x29a && t != 0x286 && spell_is_castable(g, t, u->o, who, false) == 0) continue;
		if (pick >= 0 && pick != i) continue;
		// Mana: what is left plus what a CAST_SPELL in progress already paid must cover the spell's mana.
		int32_t pending = 0;
		const Order* act = get_action(*u);
		if (act && act->type == kCastSpell && act->spell >= 0) pending = T(g, act->spell).mana;
		const int32_t have = std::min(unit_mana(g, *u), pending + unit_mana_left(g, *u));
		if (st.mana != 0 && have < st.mana) continue;  // (no mana feedback)
		if (can_pay_cast(g, t, who) == 0) continue;
		// TODO(spells): SpellTypeData::is_valid_target for targeted spells (self spells accept no target).
		if ((st.spell_flags & spell::kTargetMask) != 0) continue;
		if (unit_is_casting(*u, t)) continue;
		// (UnitData::is_busy: pack / unpack casts and building entry are not simulated: never busy.)
		u->spell_time = 0;
		QueuePos q = kQueueNew;
		if (st.spell_flags & spell::kNoCancel) {
			while (!u->orders.empty() && u->orders.front().type == kCastSpell) kill_current_order(g, *u, false);
			q = kQueueFirst;
		}
		add_cast_order(g, *u, ox, whom, x, y, t, q, true);
	}
}

// Group::action_stop_spell @6fd7a0: every live, on-map unit whose action is CAST_SPELL drops all its orders and its
// cast progress (the original then rebuilds wall / gate pieces for types 0x3d / 0x3e / 400: presentation).
// TODO(scenarios): the ScenarioData::ignore_orders prelude.
void group_action_stop_spell(Game& g, Group& gr) {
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
	// TODO(spells): Unit::think_spellcaster every 32 frames (AI casts).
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
