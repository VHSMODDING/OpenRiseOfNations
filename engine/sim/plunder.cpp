// Plunder (combat-spec 5.4, heroes-spec 4): the resources a kill or a razed building brings. Unit::plunder @605b00
// (Aztec slay bonus, THEDESPOT / SPITAMENES, generals / caravans / supply wagons, Inca refund) and Build::plunder
// @623660 (TypeData plunder value / good, damage ratio of sites, despot share, Russian steal), with the
// ScenarioData::plunder switch and the leaders' plunder scale (LeaderData +0x914) of the scripts.
#include "sim/plunder.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "sim/combat.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/heroes.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/rules.hpp"

namespace ron::sim {

namespace {

int32_t konst(const Game& g, const char* name) {
	const int off = constant_offset(name);
	return off < 0 ? 0 : g.rules->constants.at(uint32_t(off));
}

constexpr int32_t kTheDespot = 0x160, kSpitamenes = 0x16d;
constexpr int32_t kGeneral = 54, kCaravan = 59, kSupplyWagon = 63, kMilitia = 66, kCitizen = 50;
constexpr int32_t kWealth = 2, kKnowledge = 3;

// HeroesData::find_hero gated on the leader owning a unit of that type (LeaderData num_units, +0x59be / +0x59d8).
bool despot_near(const Game& g, int32_t who, int32_t x, int32_t y, int32_t type, int32_t slack) {
	if (who < 0 || who >= 8 || g.leaders[size_t(who)].num_units[size_t(type - kUnits)] == 0) return false;
	return find_hero(g, x, y, who, 0, type, slack) >= 0;
}

// Game::is_scenario with ScenarioData::plunder clear: no plunder at all.
bool plunder_off(const Game& g) { return g.scenario_mode && !g.scen_plunder; }

// LeaderData +0x914: < 0 = not set (-1.0, Leader::init), else a multiplier (set_plunder_scale).
int32_t scaled(const Game& g, int32_t who, int32_t v) {
	const float s = g.leaders[size_t(who)].plunder_scale;
	return s >= 0.0f ? int32_t(float(v) * s) : v;
}

void notice(Game& g, int32_t kind, int32_t who, int32_t value, int32_t good, int32_t x, int32_t y, int32_t other = -1) {
	static const bool trace = std::getenv("RON_PLUNDER_TRACE") != nullptr;  // developer trace (stderr), never sim state
	if (trace) std::fprintf(stderr, "f%d plunder kind %d who %d +%d good %d at %d,%d\n", g.frame, kind, who, value, good, x, y);
	GameEvent e;
	e.frame = g.frame, e.kind = kind, e.who = who, e.value = value, e.o = good, e.x = x, e.y = y, e.other = other;
	g.events.push_back(e);
}

}  // namespace

// Unit::plunder(o, who, aztec, despot) @605b00 on the dying unit `u`: leader `who` (the killer, object o) gains.
// With o / who the unit itself it is the Inca refund of its own cost to its owner.
void unit_plunder(Game& g, Unit& u, int32_t att_o, int32_t att_who, bool aztec, bool despot) {
	if (att_who < 0 || att_who >= 8) return;
	if (att_who != u.who && konst(g, "thedespot_unit_plunder") != 0 && !despot) {
		despot = despot_near(g, att_who, u.x, u.y, kTheDespot, 0) || despot_near(g, att_who, u.x, u.y, kSpitamenes, 0);
	}
	// The victim: a transport stands for its first passenger.
	int32_t vwho = u.who, vo = u.o;
	if (u.ptype->unit_flags & utflag::kTransport) vwho = u.inside_down_who, vo = u.inside_down;
	if (vo < 0) vwho = u.who, vo = u.o;
	Leader& L = g.leaders[size_t(att_who)];
	if (att_o == u.o && att_who == u.who) {
		// Inca: a refund of inca_refund % of the unit's cost (a militia counts as the citizen it was).
		const Object* v = g.object(vwho, vo);
		if (!v || !v->ptype) return;
		int32_t t = v->type;
		if (type_is(*v->ptype, kMilitia) && v->is_unit) {
			Unit& vu = *static_cast<Unit*>(g.object(vwho, vo));
			if (vu.rare == 0) vu.rare = tribe_can_type(g, u.who, kCitizen) ? kCitizen : get_graft(g, u.who, kCitizen);
			t = vu.rare;
		}
		int32_t first = -1;
		std::array<int32_t, 6> got{};
		for (int32_t k = 0; k < 6; k++) {
			if (!type_avail(g, att_who, k, 1)) continue;
			const int32_t c = get_cost(g, t, k, u.who, -1, -1, 1, 1, -1);
			const int32_t r = konst(g, "inca_refund") * c / 100;
			if (r == 0) continue;
			L.bucket[size_t(k)] += r;
			got[size_t(k)] = r;
			if (first < 0) first = k;
		}
		if (first >= 0) {  // "X Food, Y Wealth" (presentation: text bubble, MessageWin, S_CARAVAN_PLUNDERED)
			GameEvent e;
			e.frame = g.frame, e.kind = 26, e.who = att_who, e.value = -1, e.x = u.x, e.y = u.y, e.goods = got;
			g.events.push_back(e);
		}
		return;
	}
	// Patch version >= 9 (the Extended Edition): generals bring general_plunder, caravans and supply wagons
	// caravan_plunder, in wealth; the Aztec slay bonus / the despot's share go to the scarcest good when larger.
	const Object* v = g.object(vwho, vo);
	if (!v || !v->ptype) return;
	const uint32_t f2 = v->ptype->unit_flags2;
	int32_t base = 0;
	if (f2 & utflag2::kHero) base = konst(g, "general_plunder");
	else if ((f2 & utflag2::kSupply) || (f2 & utflag2::kCaravan)) base = konst(g, "caravan_plunder");
	int32_t good = kWealth, amt = base;
	if (aztec || despot) {
		int32_t pick = 2, best = 99999999;
		for (int32_t k = 0; k < 6; k++) {
			if (!type_avail(g, att_who, k, 1) || k == kKnowledge) continue;
			const int32_t s = L.bucket[size_t(k)] + int32_t(g.rng.get(0, 0xffff) % 25);  // @606159
			if (s < best) pick = k, best = s;
		}
		int32_t a = 0;
		if (aztec) a = std::min((L.age + 1) * konst(g, "aztec_slay_bonus"), konst(g, "aztec_slay_cap"));
		if (despot) a += konst(g, "thedespot_unit_plunder");
		if (base < a) good = pick, amt = a;
	}
	if (!aztec) {
		const int32_t ap = konst(g, "aztec_plunder");
		if (ap != 0 && has_tribe_bonus(g, att_who, 0)) amt = ap * amt / 100;
	}
	if (plunder_off(g)) return;
	amt = scaled(g, att_who, amt);
	L.bucket[size_t(good)] += amt;
	// "Plundered N <good>" (0x11ea4, or 0x11e90 for a hero; text bubble, MessageWin, S_CARAVAN_PLUNDERED).
	notice(g, 26, att_who, amt, good, u.x, u.y, (f2 & utflag2::kHero) ? 1 : 0);
	(void)att_o;
}

// Build::plunder(who) @623660: leader `who` razes or damages building `b` (its owner disbanding it, or an enemy).
void build_plunder(Game& g, Build& b, int32_t who) {
	if (who < 0 || who >= 8) return;
	const int32_t owner = b.who;
	if (who == owner && has_tribe_bonus(g, owner, 0x13) && konst(g, "lakota_raze_price") != 0) return;
	int32_t amt = b.ptype->plunder_value;
	const int32_t good = b.ptype->plunder_good;
	if (amt == 0 || good < 0 || !type_avail(g, who, good, 1)) return;
	if (has_tribe_bonus(g, owner, 0xc) && b.type == 0x1a3) {  // German mines
		amt = (100 - konst(g, "german_mine_cost")) * amt / 100;
		if (amt == 0) return;
	}
	const bool activated = (b.build_masks & bmask::kActivated) != 0;
	if (who == owner) {
		if (!activated) return;
		if (b.type == 0x1b5 && has_wonder_prod(g, owner, 0x214))  // Tikal: cheaper temples
			amt = (100 - konst(g, "tikal_temple_cost")) * amt / 100;
	}
	bool pct = true;
	if (!activated) {  // a site: the share already built (job_counter_2 / construct_time, at most 1)
		const float done = float(double(uint32_t(b.job_counter_2)));
		const float all = float(double(uint32_t(construct_time(g, b, 0))));
		amt = int32_t(float(amt) * std::min(1.0f, done / all));
		pct = false;
	} else if (who == owner) {
		// Razing one's own building in a city assimilated to oneself gives it all back.
		const int32_t town = get_town(g, b.type, b.x / 192, b.y / 192, who);
		if (town >= 0) {
			const Build* tb = g.build(who, town);
			if (tb && tb->city >= 0 && size_t(tb->city) < g.cities[size_t(who)].size() &&
			    g.cities[size_t(who)][size_t(tb->city)].race == owner)
				pct = false;
		}
	}
	if (pct) amt = konst(g, "plunder") * amt / 100;
	if (amt == 0) return;
	const int32_t ap = konst(g, "aztec_plunder");
	if (ap != 0 && who != owner && has_tribe_bonus(g, who, 0)) amt = (ap + 100) * amt / 100;
	int32_t despot = 0;
	if (who != owner) {
		const int32_t slack = (b.ptype->y_size / 2 + b.ptype->x_size) * 192;
		if (despot_near(g, who, b.x, b.y, kTheDespot, slack)) despot = konst(g, "thedespot_plunder") * amt / 100;
		if (despot_near(g, who, b.x, b.y, kSpitamenes, slack)) despot = konst(g, "thedespot_plunder") * amt / 100;
	}
	if (plunder_off(g)) return;
	const float s = g.leaders[size_t(who)].plunder_scale;
	if (s >= 0.0f) amt = int32_t(float(amt) * s), despot = int32_t(float(despot) * s);
	int32_t to_who, to_owner = 0;
	if (has_tribe_bonus(g, owner, 0xd) && konst(g, "russian_plunder_steal") != 0 && who != owner) {
		bucket_add(g, owner, good, amt);  // the Russians keep it; the despot's share still goes to the raider
		bucket_add(g, who, good, despot);
		to_who = despot, to_owner = amt;
	} else {
		to_who = amt + despot;
		bucket_add(g, who, good, to_who);
	}
	// Messages (0x898 own / 0x8ac other, bubble 0x8c0; S_BUILDING_PLUNDERED): presentation.
	if (to_who) notice(g, 27, who, to_who, good, b.x, b.y, who == owner ? 1 : 0);
	if (to_owner) notice(g, 27, owner, to_owner, good, b.x, b.y, 1);
}

}  // namespace ron::sim
