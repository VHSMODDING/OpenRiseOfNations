// Attrition (combat-spec 7.4), ported from the decompiled originals (re/decomp/heal): Leader::calc_attrition @6cdea0,
// Leader::calc_anti_attrition @6cdcc0, UnitData::get_attrition @608fd0, Unit::process_attrition @5e11a0,
// Unit::process_supply @5e0560, Unit::suffer_attrition @5e1a10.
//
// The leader values are recomputed from the leader's state when needed (the original caches them in LeaderData
// +0x7f0 att / +0x7f4 anti_att, refreshed by Leader::calc_*). Not ported yet: scenario attrition-free circles,
// supply wagons and the generals that supply (Supplies::find_supply, has_general), the CTW conquest bonus, and the
// "attrition" messages / sound (UI only).
#include <cstdlib>

#include "sim/attrition.hpp"
#include "sim/trig.hpp"

#include <algorithm>

#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/combat_internal.hpp"
#include "sim/compass.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/heroes.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"

namespace ron::sim {

namespace {

constexpr int32_t kAttrition1 = 733, kAttrition4 = 736, kForaging1 = 766, kForaging2 = 767, kForaging3 = 768;
constexpr int32_t kColosseum = 530, kStatueOfLiberty = 537, kKremlin = 538, kTitanium = 36, kMilitia = 66, kSpy = 58;
constexpr int32_t kTribeMongol = 0x11, kTribeRussian = 0xd;

int32_t constant_at(const Game& g, const char* name, int index = 0) {
	const int off = constant_offset(name);
	return off < 0 ? 0 : g.rules->constants.at(uint32_t(off) + 4 * uint32_t(index));
}

int32_t territory_owner(const Game& g, const Unit& u) {
	const int32_t wx = wcoord_of(u.x), wy = wcoord_of(u.y);
	if (wx < 0 || wy < 0 || wx >= g.world.xs || wy >= g.world.ys) return -1;
	return g.world.w(wx, wy).who;
}

}  // namespace

// Leader::calc_attrition: the attrition this leader's territory inflicts (0: none).
int32_t leader_attrition(const Game& g, int32_t who) {
	const Leader& L = g.leaders[size_t(who)];
	if (L.give_att_disabled) return 0;
	int32_t n = 0;
	for (int32_t t = kAttrition1; t <= kAttrition4 && has_preq(g, who, t); t++) n++;
	int32_t a = n ? constant_at(g, "attrition_upgrade", n + 3) : 0;  // attrition_improved[n - 1]
	if (has_wonder(g, who, kColosseum) && (a = (constant_at(g, "colosseum_attrition") + 100) * a / 100) == 0) a = 1;
	if (has_tribe_bonus(g, who, kTribeRussian) && (a = (constant_at(g, "russian_attrition") + 100) * a / 100) == 0) a = 1;
	if (g.ctw && L.num_bonus_cards[10] && (a = (constant_at(g, "ctw_attrition") + 100) * a / 100) == 0) a = 1;  // card +0x6900
	if (has_wonder(g, who, kKremlin) && (a = (constant_at(g, "kremlin_attrition") + 100) * a / 100) == 0) a = 1;
	return a;
}

// Leader::calc_anti_attrition: 256 / (resistance), single precision as the original.
float leader_anti_attrition(const Game& g, int32_t who) {
	const Leader& L = g.leaders[size_t(who)];
	if (L.take_att_disabled) return 0.0f;
	float v = 256.0f;
	const int lvl = has_preq(g, who, kForaging3) ? 2 : has_preq(g, who, kForaging2) ? 1 : has_preq(g, who, kForaging1) ? 0 : -1;
	auto reduce = [&](int32_t pct) {
		if (pct > 99) return false;
		v = (v * 100.0f) / float(100 - pct);
		return true;
	};
	if (lvl >= 0 && !reduce(constant_at(g, "attrition_upgrade", lvl))) return 0.0f;
	if (has_wonder(g, who, kStatueOfLiberty) && !reduce(constant_at(g, "liberty_attrition"))) return 0.0f;
	if (has_tribe_bonus(g, who, kTribeMongol) && !reduce(constant_at(g, "mongol_attrition"))) return 0.0f;
	if (has_rare(g, who, kTitanium) && !reduce(constant_at(g, "titanium_attrition"))) return 0.0f;
	return v;
}

// UnitData::get_attrition(owner): the unit's attrition period in owner's territory (0: none).
int32_t unit_get_attrition(const Game& g, const Unit& u, int32_t owner) {
	const int32_t att = leader_attrition(g, owner);
	const int32_t base_att = constant_at(g, "attrition");
	if (att == 0 || base_att == 0) return 0;
	int32_t base = 0x100;
	if (type_is_siege(*u.ptype)) {
		const int32_t s = constant_at(g, "siege_attrition");
		if (s > 99) return 0;
		base = 0x6400 / (100 - s);
	}
	int32_t a;
	if (u.type != kMilitia) {
		a = int32_t(float(base) * leader_anti_attrition(g, u.who) * 0.00390625f);
		if (has_preq(g, u.who, kForaging1) && action_type(u) == 0) return 0;  // UnitData::is_idle: no current order
	} else {
		a = base * 100 / (constant_at(g, "militia_attrition") + 100);
	}
	if (u.type == ptype::kMerchant || u.type == ptype::kMerchantDutch || u.type == ptype::kFurTrapper) a /= 2;
	if (u.ptype->domain == 2) a /= 2;
	int32_t div = att;
	const int32_t gap = g.leaders[size_t(owner)].age - g.leaders[size_t(u.who)].age;
	if (gap >= 0) div = ((constant_at(g, "attrition_aged_up") * gap + 100) * att + 99) / 100;
	return div ? a / div : 0;
}

// Unit::process_supply: supplied units take no attrition this tick.
bool unit_process_supply(const Game& g, const Unit& u) {
	if (u.unit_masks & umask::kSevereAttrition) return false;
	if (u.ptype->unit_flags2 & 0x40) return false;  // is_supply
	if (u.type == kMilitia) return false;
	if (find_supply(g, u.x, u.y, u.who) >= 0) return true;
	// Supplying generals: DARIUS 0x16b, KUTUZOV 0x176, 0x16e (has_general carries the num_units gate).
	return has_general(g, u, 0, 0x16b) >= 0 || has_general(g, u, 0, 0x176) >= 0 || has_general(g, u, 0, 0x16e) >= 0;
}

// Unit::process_attrition (every 32 frames): sets `attrition` (the period) and the attrition masks.
void unit_process_attrition(Game& g, Unit& u) {
	u.unit_masks &= ~(umask::kAttrition | umask::kSevereAttrition);
	u.attrition = 0;
	const int32_t who = u.who, t = territory_owner(g, u);
	const Leader& me = g.leaders[size_t(who)];
	// ScenarioData::attrition_free_points[who] (set_attrition_free_point): no attrition within a circle (tiles).
	for (const auto& pt : g.scen.attrition_free_points[size_t(who)]) {
		const int32_t tx = (u.x >> 6) / 3, ty = (u.y >> 6) / 3;
		if (vector_dist(std::abs(tx - pt[0]), std::abs(ty - pt[1])) <= pt[2]) return;
	}
	if (t < 0) {
		if (me.neutral_attrition == 0) return;
		if (u.ptype->domain != 1) u.attrition = int16_t(me.neutral_attrition);
	}
	if (t == who) return;
	if (t >= 0) {
		const Leader& owner = g.leaders[size_t(t)];
		if (!(owner.flags & leaderflag::kValid) || !(owner.flags & leaderflag::kActive)) return;
		if (me.diplos(t) == 2 && owner.diplos(who) == 2) return;  // allied both ways
		if (me.take_att_disabled || owner.give_att_disabled) return;
	}
	// Units that never suffer it.
	const int32_t ty = u.type;
	if (combat_detail::is_worker_type(ty)) {
		// A worker gathering at a woodcutter / mine / oil (GatherOrder non_flat_gather +0x25) is exempt.
		if (unit_is_gathering(g, u)) {
			const Order* a = get_action(u);
			if (a && a->type == kGather && a->non_flat) return;
		}
	} else if (!unit_is_merchant(u) && !(u.ptype->unit_flags2 & 0x20) && !(u.ptype->unit_flags2 & 0x40)) {
		if (u.ptype->attack == 0) return;             // unarmed
		if (u.ptype->unit_flags2 & 0x10) return;      // is_special
		if (ty == kSpy) return;
		if (ty == ptype::kCara) return;
	}
	if (u.ptype->domain == 1) return;  // ships
	if (me.neutral_attrition != 0) return;
	if (t < 0) return;
	// Conquer the World (not team_style 2): conquest bonus card 9 spares the leader's units.
	if (g.ctw && g.info.team_style != 2 && me.num_bonus_cards[9] != 0) return;
	const bool ctw_war = g.ctw;
	int16_t period;
	if (!is_enemy(g, who, t) || (ctw_war && !war_allowed(g))) {
		// Peace (or a fresh alliance / peace still in its grace delay).
		const int32_t delay = constant_at(g, "ally_to_war_delay"), grace = constant_at(g, "ally_to_war_grace");
		auto recent = [&](int32_t stamp) { return stamp != 0 && g.frame - stamp < delay; };
		bool grace_on = false, broke_recent = false, peace_recent = false;
		const int32_t broke = me.broke_alliance[size_t(t)], broke2 = g.leaders[size_t(t)].broke_alliance[size_t(who)];
		if (recent(broke) || recent(broke2)) {
			const int32_t since = g.frame - (recent(broke) ? broke : broke2);
			broke_recent = true;
			grace_on = since < grace;
		}
		if (!grace_on && (recent(me.made_peace[size_t(t)]) || recent(g.leaders[size_t(t)].made_peace[size_t(who)])))
			grace_on = peace_recent = true;
		// The territory warning (Leader +0x1f4, presentation only: at most every 900 frames), WHITE, located,
		// S_ATTRITION_WARNING: 3700 / 3701 "Military units have thirty seconds to leave former ally's / enemy's
		// territory." during the grace, else 3702 former ally / 3703 former enemy / 3704 enemy (rush rules before war
		// is allowed, after say_no_war the first time) / 3705 neutral.
		int32_t& stamp = g.attrition_warn_frame[size_t(who)];
		if (stamp == 0 || g.frame - stamp > 900) {
			const bool no_war = g.info.rush_rules != 0 && !war_allowed(g);
			if (no_war && stamp == 0) game_message(g, who, kMsgSayNoWar, kMsgWhite, "", u.x, u.y);
			const int32_t m = grace_on ? (broke_recent ? 0x12110 : 0x12124)
			                           : broke_recent ? 0x12138 : peace_recent ? 0x1214c : no_war ? 0x12160 : 0x12174;
			game_message(g, who, m, kMsgWhite, "ATTRITION_WARNING", u.x, u.y);
			stamp = broke_recent && grace_on ? std::max(1, grace + g.frame - 900) : g.frame;
		}
		if (!(me.treaty(t) & 1)) leader_meet(g, who, t);
		u.unit_masks |= umask::kAttrition | umask::kSevereAttrition;
		if (grace_on) return;
		period = int16_t(constant_at(g, "peace_attrition"));
	} else if (g.info.team_style == 2 && get_target(g, who) != t) {
		// Assassin games: an enemy that is not the leader's target. Warning 3706 (0x12188, same stamp), meet, and the
		// attrition masks, then assassin_attrition.
		int32_t& stamp = g.attrition_warn_frame[size_t(who)];
		if (stamp == 0 || g.frame - stamp > 900) {
			game_message(g, who, 0x12188, kMsgWhite, "ATTRITION_WARNING", u.x, u.y);
			stamp = g.frame;
		}
		if (!(me.treaty(t) & 1)) leader_meet(g, who, t);
		u.unit_masks |= umask::kAttrition | umask::kSevereAttrition;
		period = int16_t(constant_at(g, "assassin_attrition"));
	} else {
		period = -1;  // war: the territory's own attrition below
	}
	if (period >= 0) {
		u.attrition = period;
		if (u.ptype->domain == 2) u.attrition = int16_t(period / 2);
	}
	if (u.ptype->domain == 0) {
		if (!(u.unit_masks & umask::kSevereAttrition) && (u.ptype->unit_flags2 & 0x40)) return;
		int32_t a = unit_get_attrition(g, u, t);
		if (a != 0) {
			a = std::max(1, (constant_at(g, "attrition") * a) / 256);
			if (u.attrition == 0 || a < u.attrition) u.attrition = int16_t(a);
			u.unit_masks |= umask::kAttrition;
			if (!(me.treaty(t) & 1)) leader_meet(g, who, t);
		}
	}
}

// Unit::suffer_attrition: 1 hp for single units, 6/16 or 16/n sixteenths of a hit point per chain member.
void unit_suffer_attrition(Game& g, Unit& u) {
	u.attrition_hit_frame = g.frame;  // also for fractional squad damage, after the supply check
	// The once-a-game warning (Leader +0x1f8, presentation): in non-allied territory, other = the owner, o = 1 when
	// the owner is Russian (tribe 13), o2 = 1 when a Factory is available (supply wagons from it).
	if (u.who >= 0 && u.who < 8 && !(g.attrition_warned & (1u << u.who))) {
		const int32_t wx = wcoord_of(u.x), wy = wcoord_of(u.y);
		const int32_t owner = g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
		if (owner >= 0 && owner < 8 && !is_ally(g, u.who, owner)) {
			g.attrition_warned = uint8_t(g.attrition_warned | (1u << u.who));
			GameEvent e;
			e.frame = g.frame, e.kind = 14, e.who = u.who, e.other = owner, e.x = u.x, e.y = u.y;
			e.o = g.leaders[size_t(owner)].tribe == 13 ? 1 : 0;
			e.o2 = type_avail(g, u.who, ptype::kFactory, 1) != 0 ? 1 : 0;
			g.events.push_back(e);
		}
	}
	int32_t hp = 0, frac = 0;
	if (u.ptype->uber_size == 1) {
		hp = 1;
	} else {
		const int32_t n = std::max(1, unit_curr_uber_size(g, u));
		frac = n == 3 ? 6 : 16 / n;
	}
	take_damage(g, u, hp, frac, 1, -1, true, 0x55555555u, -1, -1, false);
}

}  // namespace ron::sim
