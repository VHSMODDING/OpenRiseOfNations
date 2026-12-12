// The last ScenarioFuncSet builtins (docs/script-spec.md 7.2): none of the shipped scripts calls them, but user
// scenarios may. Threshold tests (at_least_* / less_than_*), leader and object queries, the market and diplomacy
// offers, the find_* searches over idle and garrisoned units, cities, scenario groups, extra start locations, the
// campaign queries, the interface state (messages, arrows, locks, mouse, warnings) and the profile XML files. Each
// body follows the decompiled ScenarioFuncSet method named in its comment.
#include <cmath>

#include "script/bhs_stdlib.hpp"
#include "sim/ai.hpp"
#include "sim/capture.hpp"
#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/garrison.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/orders.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/script_funcs_internal.hpp"
#include "sim/spells.hpp"
#include "sim/trig.hpp"

namespace ron::sim {
namespace sf {

namespace {

U16 unnamed(int32_t who) { return U16(u"_Unnamed") + bhs::itow_text(who); }
std::string u8s(const U16& s) { return bhs::to_utf8(s); }

void set_ref(NativeCall& c, size_t k, int32_t v) {
	if (k < c.args.size() && c.args[k]) c.args[k]->i = v;
}

// The (who, ids) of a UnitGroup argument (validate_param: struct {int who; int ids[]}).
bool unit_group_arg(NativeCall& c, size_t k, int32_t* who, std::vector<int32_t>* ids) {
	bhs::Value* s = k < c.args.size() ? c.args[k].get() : nullptr;
	if (!s || s->elems.size() < 2 || !s->elems[0] || !s->elems[1]) return false;
	*who = bhs::value_int(s->elems[0].get()) - 1;
	ids->clear();
	for (const VP& v : s->elems[1]->elems) ids->push_back(v ? bhs::value_int(v.get()) : -1);
	return true;
}

// get_color_by_name @8c2470: the int_str names (internal_strings.xml 560..579) of the basecolors.obj constants
// (RGBA); anything else gives the default.
uint32_t color_by_name(const U16& name, uint32_t dflt) {
	static const std::pair<const char16_t*, uint32_t> kColors[] = {
	    {u"white", 0xffffffffu},      {u"black", 0x000000ffu},     {u"cyan", 0x00ffffffu},
	    {u"pink", 0xff00ffffu},       {u"blue", 0x0000ffffu},      {u"yellow", 0xffff00ffu},
	    {u"green", 0x00ff00ffu},      {u"red", 0xff0000ffu},       {u"orange", 0xffa000ffu},
	    {u"light blue", 0x6464ffffu}, {u"brown", 0x4f2929ffu},     {u"light grey", 0xb4b4b4ffu},
	    {u"grey", 0x808080ffu},       {u"dark grey", 0x404040ffu}, {u"dark pink", 0x800080ffu},
	    {u"dark red", 0x800000ffu},   {u"dark cyan", 0x008080ffu}, {u"dark blue", 0x000080ffu},
	    {u"dark green", 0x008000ffu}, {u"dark orange", 0x805000ffu}};
	for (const auto& c : kColors)
		if (bhs::ieq(name, U16(c.first))) return c.second;
	return dflt;
}

int32_t type_age(const Game& g, int32_t t) { return g.type(t).age; }

// LeaderData::counter_unit @6d4cb0: the unit type (current upgrade of the leader) that counters type t, and in
// `second` a second counter (-1 none). U(x) = current_upgrade(get_graft(x)).
int32_t counter_unit(const Game& g, int32_t who, int32_t t, int32_t* second) {
	const Type& T = g.type(t);
	auto A = [&](int32_t k) { return type_is(T, k); };
	auto U = [&](int32_t k) { return current_upgrade(g, who, get_graft(g, who, k)); };
	int32_t& p2 = *second;
	p2 = -1;
	if (A(0xef)) { p2 = U(0x136); return U(0x89); }
	if (A(0xe3)) return U(0x84);
	if (A(0x84)) {
		if (!A(0x89)) p2 = U(0xbb);
		return g.leaders[size_t(who)].has_tech_bit(get_graft(g, who, 0x62)) ? U(0x62) : U(0xaa);
	}
	if (A(0x64)) { p2 = U(0xef); return U(0x7b); }
	if (A(0x62)) { p2 = U(0xd1); return U(0xe3); }
	if (A(0x52)) { p2 = U(0xe3); return U(0xd1); }
	if (A(0xaa)) { p2 = U(0x52); return U(0xe3); }
	if (A(0xd8)) { p2 = U(0xe3); return U(0x52); }
	if (A(0xd1)) { p2 = U(0xe3); return U(0x84); }
	if (A(0xbb) || A(0xbf)) { p2 = U(0xaa); return U(0xd1); }
	if (A(0x10d) || A(0x116)) { p2 = U(0x11f); return U(0xd1); }
	if (A(0x109) || A(0x117)) { p2 = U(0xe3); return U(0xd1); }
	if (A(0x7b)) { p2 = U(0xd8); return U(0xe3); }
	if (A(0x15c)) { p2 = U(0x11f); return U(0x152); }
	if (A(0x154)) return U(0x14e);
	if (A(0x14e)) {
		if (A(0x152)) { p2 = U(0x148); return U(0x136); }
		return U(0x143);
	}
	if (A(0x15f)) { p2 = U(0x139); return U(0x14e); }
	if (A(0x140) || A(0x13e) || A(0x13d)) return U(0x143);
	if (T.domain == 1) return U(0x154);
	if (T.domain == 2) {
		if (!A(0x132) && !A(0x12d)) p2 = U(0x119);
		return U(0x121);
	}
	if (A(0x3a)) { p2 = U(0x3a); return U(0x45); }
	if (A(0x49)) { p2 = U(0xd1); return U(0x136); }
	if (A(0x45) || A(0x42)) return U(0xd1);
	return U(0xbb);
}

// The find_* unit searches: from counter + 1 (0 when out of range), wrapping at unit_mark, the next captain passing
// `pred`; the counter is reset to 0 on a miss.
template <class P>
int32_t find_unit_from(Game& g, int32_t w, int32_t& counter, P pred) {
	const int32_t mark = g.objects[size_t(w)].unit_mark;
	if (counter < 0 || mark <= counter) counter = 0;
	if (mark <= 0) return -1;
	const int32_t start = counter;
	int32_t i = start + 1;
	for (;;) {
		const int32_t k = i < mark ? i : 0;
		const Unit* u = unit_at(g, w, k);
		if (u && (u->flags & objflag::kValid) && pred(*u) && u->o_up < 0) {
			counter = k;
			return k;
		}
		i = k + 1;
		if (i == start + 1) {
			counter = 0;
			return -1;
		}
	}
}

bool is_military(const Unit& u) { return (u.ptype->role & role::kCombat) != 0; }  // UnitTypeData +0x2c8 & 0x10000

// The was_attacked family: the stamp of `by` (a live leader), or of any other live leader when `by` is not one.
int32_t stamp_test(const Game& g, int32_t w, int32_t by, int32_t secs, const std::array<int32_t, 8> Leader::*arr) {
	if (!live_leader(g, w)) return -1;
	const auto& a = g.leaders[size_t(w)].*arr;
	if (live_leader(g, by)) {
		const int32_t s = a[size_t(by)];
		if (s == 0) return 0;
		if (secs < 1) return 1;
		return (g.frame - s) / 15 <= secs ? 1 : 0;
	}
	for (int32_t k = 0; k < 8; k++) {
		if (!live_leader(g, k) || k == w || a[size_t(k)] == 0) continue;
		if (secs == 0 || (g.frame - a[size_t(k)]) / 15 <= secs) return 1;
	}
	return 0;
}

// MapConquest::check_starting_loc @68d7e0 (min_dist, radius in wcoords; `who` the player number as passed).
bool check_starting_loc(const Game& g, int32_t x, int32_t y, int32_t min_dist, int32_t radius, int32_t num_sea,
                        int32_t who, const std::vector<std::array<int32_t, 2>>& extra) {
	const World& w = g.world;
	if (!w.in_w(x, y)) return false;
	radius = std::min(radius, 64);
	const Circles& C = circles();
	auto water = [&](const WData& d) { return !(d.flags & wflag::kHalfLand) && (d.land == land::kOcean || d.land == land::kSandy); };
	if (num_sea != 0) {
		for (int32_t i = 1; i < C.radius[size_t(radius)]; i++) {
			const int32_t cx = x + C.x[size_t(i)], cy = y + C.y[size_t(i)];
			if (w.in_w(cx, cy) && water(w.w(cx, cy))) return false;
		}
	}
	if (x < radius || y < radius || x >= w.xs - radius || y >= w.ys - radius) return false;
	const int32_t nlocs = int32_t(g.start_locs.size());
	auto near = [&](int32_t ax, int32_t ay) { return vector_dist(std::abs(ax - x), std::abs(ay - y)) < min_dist; };
	if (who < 0) {
		for (const auto& s : g.start_locs)
			if (near(s[0], s[1])) return false;
	} else if (who < nlocs) {
		if (near(g.start_locs[size_t(who)][0], g.start_locs[size_t(who)][1])) return false;
	}
	for (const auto& e : extra)
		if (near(e[0], e[1])) return false;
	for (int32_t i = 1; i < C.radius[size_t(radius)]; i++) {
		const int32_t cx = x + C.x[size_t(i)], cy = y + C.y[size_t(i)];
		const WData& d = w.w(cx, cy);
		if (d.flags & (wflag::kMountain | wflag::kForest | wflag::kRock | wflag::kCliff)) return false;
		if (water(d)) return false;
	}
	return true;
}

// Group dist helpers: the captain of (w, id), its tile.
const Unit* group_captain(Game& g, int32_t w, int32_t id) {
	if (!active_unit_slot(g, w, id)) return nullptr;
	return unit_at(g, w, get_captain(g, w, id));
}

}  // namespace

void install_more_funcs(ScriptHost& h) {
	Game& g = h.game;
	bhs::Runtime& rt = h.rt;
	auto& fc = h.find_counters;
	auto def = [&rt](const char* name, Fn f, int overload = 0) { rt.set_native(name, std::move(f), overload); };
	auto I = [](int32_t v) { return make_int(v); };
	auto L = [&g](NativeCall& c) -> Leader* {
		const int32_t w = c.arg_int(0) - 1;
		return live_leader(g, w) ? &g.leaders[size_t(w)] : nullptr;
	};

	// ---- at_least_* (@9ed0xx..9ed9c0): value >= n; less_than_* (@9eda..9edc70): value < n; -1 without a live leader
	using Val = std::function<int32_t(NativeCall&, const Leader&, int32_t w)>;  // -1: invalid argument
	auto threshold = [&g, def](const char* at_least, const char* less_than, Val v) {
		auto body = [&g, v](bool less) {
			return [&g, v, less](NativeCall& c) {
				const int32_t w = c.arg_int(0) - 1;
				if (!live_leader(g, w)) return make_int(-1);
				const int32_t x = v(c, g.leaders[size_t(w)], w);
				if (x == INT32_MIN) return make_int(-1);
				const int32_t n = c.arg_int(1);
				return make_int(less ? (x < n ? 1 : 0) : (n <= x ? 1 : 0));
			};
		};
		if (at_least) def(at_least, body(false));
		if (less_than) def(less_than, body(true));
	};
	auto builds_of = [&g](const Leader& l, int cat) {
		int32_t n = 0;
		for (int32_t k = 0; k < 129; k++)
			if (cat < 0 || g.type(kBuilds + k).cat == cat) n += uint16_t(l.num_buildings[size_t(k)]);
		return n;
	};
	auto units_of = [&g](const Leader& l, bool civilian) {
		int32_t n = 0;
		for (int32_t t = kUnits; t < kUnits + 0x160; t++)
			if ((g.type(t).cat == 5) == civilian) n += uint16_t(l.num_units[size_t(t - kUnits)]);
		return n;
	};
	threshold("at_least_age", "less_than_age", [](NativeCall&, const Leader& l, int32_t) { return l.age; });
	threshold("at_least_cities", nullptr, [](NativeCall&, const Leader& l, int32_t) { return l.city_num; });
	threshold("at_least_settlements", "less_than_settlements", [](NativeCall&, const Leader& l, int32_t) { return l.city_num; });
	threshold("at_least_villages", nullptr, [](NativeCall&, const Leader& l, int32_t) { return l.village_num; });
	threshold("at_least_points", "less_than_points", [](NativeCall&, const Leader& l, int32_t) { return l.score; });
	threshold("at_least_pop", "less_than_pop", [](NativeCall&, const Leader& l, int32_t) { return l.control; });
	threshold("at_least_buildings", "less_than_buildings", [builds_of](NativeCall&, const Leader& l, int32_t) { return builds_of(l, -1); });
	threshold("at_least_military_buildings", "less_than_military_buildings",
	          [builds_of](NativeCall&, const Leader& l, int32_t) { return builds_of(l, 1); });
	threshold("at_least_civilian_buildings", "less_than_civilian_buildings",
	          [builds_of](NativeCall&, const Leader& l, int32_t) { return builds_of(l, 0); });
	threshold("at_least_civilian_units", "less_than_civilian_units", [units_of](NativeCall&, const Leader& l, int32_t) { return units_of(l, true); });
	threshold("at_least_military_units", "less_than_military_units", [units_of](NativeCall&, const Leader& l, int32_t) { return units_of(l, false); });
	threshold("at_least_gather_rate", "less_than_gather_rate", [&g](NativeCall& c, const Leader& l, int32_t) {
		const int32_t t = type_index(g, c.arg_str(2));  // income x16, good types only
		if (t < 0 || !is_good_type(t) || t >= 6) return INT32_MIN;
		return l.income[size_t(t)] / 16;
	});
	threshold("at_least_unit_category", "less_than_unit_category", [&g](NativeCall& c, const Leader& l, int32_t) {
		const int32_t cat = unit_cat_index(g, c.arg_str(2));
		if (cat < 0) return INT32_MIN;
		int32_t n = 0;
		for (int32_t t = kUnits; t < kUnits + 0x160; t++)
			if (g.type(t).cat == cat) n += uint16_t(l.num_units[size_t(t - kUnits)]);
		return n;
	});
	threshold(nullptr, "less_than_type", [&g](NativeCall& c, const Leader& l, int32_t) {  // @9edc70 (no grafting)
		const int32_t t = type_index(g, c.arg_str(2));
		if (t < 0) return INT32_MIN;
		if (t >= kUnits && t < kEndUnits) return int32_t(uint16_t(l.num_units[size_t(t - kUnits)]));
		if (is_build_type(t)) return int32_t(uint16_t(l.num_buildings[size_t(t - kBuilds)]));
		if (is_good_type(t)) return t < 6 ? l.bucket[size_t(t)] : 0;
		return INT32_MIN;
	});

	// ---- leader queries
	def("get_current_age", [L](NativeCall& c) { Leader* l = L(c); return make_int(l ? l->age + 1 : -1); });  // @9ee920
	def("get_leader_difficulty", [L](NativeCall& c) { Leader* l = L(c); return make_int(l ? l->difficulty : -1); });
	def("get_neutral_attrition", [L](NativeCall& c) { Leader* l = L(c); return make_int(l ? l->neutral_attrition : -1); });
	def("get_wonder_points", [&g](NativeCall& c) {  // @9e9030: LeaderData::get_wonder_net
		const int32_t w = c.arg_int(0) - 1;
		return make_int(live_leader(g, w) ? wonder_net(g, w) : -1);
	});
	def("max_caravan_routes", [&g](NativeCall& c) {  // @9f32b0: get_caravan_limit(0)
		const int32_t w = c.arg_int(0) - 1;
		return make_int(live_leader(g, w) ? get_caravan_limit(g, w, 0) : -1);
	});
	def("has_rare_resource", [&g](NativeCall& c) {  // @9ea050: the six basic goods always count
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = type_index(g, c.arg_str(1));
		if (!live_leader(g, w) || t < 0) return make_int(-1);
		if (t < 6) return make_int(1);
		return make_int(has_rare(g, w, t) ? 1 : 0);
	});
	def("get_bonus_cap", [&g](NativeCall& c) {  // @9fbdf0: LeaderData +0x918 per good
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = type_index(g, c.arg_str(1));
		if (!live_leader(g, w) || uint32_t(t) >= 50) return make_int(-1);
		return make_int(t < 7 ? g.leaders[size_t(w)].bonus_cap[size_t(t)] : 0);
	});
	def("get_last_building_built", [&g](NativeCall& c) {  // @9e9ab0
		const int32_t w = c.arg_int(0) - 1;
		return make_int(valid_leader(g, w) ? g.scen.last_build_built_o[size_t(w)] : -1);
	});
	def("is_human", [&g](NativeCall& c) {  // @9e5dc0: the raw HUMAN bit (4)
		const int32_t w = c.arg_int(0) - 1;
		return make_int(valid_leader(g, w) ? int32_t(g.leaders[size_t(w)].flags & leaderflag::kHuman) : -1);
	});
	auto count_players = [&g](bool human) {
		int32_t n = 0;
		for (int32_t w = 0; w < 8; w++)
			if (valid_leader(g, w) && ((g.leaders[size_t(w)].flags & leaderflag::kHuman) != 0) == human) n++;
		return n;
	};
	def("num_human_players", [count_players](NativeCall&) { return make_int(count_players(true)); });  // @9e5e70
	def("num_ai_players", [count_players](NativeCall&) { return make_int(count_players(false)); });    // @9e5eb0
	def("get_percent_explored", [&g](NativeCall& c) {  // @9e4af0: was_seen over the fog grid
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		const World& wd = g.world;
		int32_t n = 0;
		for (int32_t x = 0; x < wd.fog_xs; x++)
			for (int32_t y = 0; y < wd.fog_ys; y++)
				if (was_seen(g, x, y, w)) n++;
		const int32_t total = wd.fog_xs * wd.fog_ys;
		if (total <= 0) return make_int(0);
		return make_int(int32_t(float(n) / float(total) * 100.0f));
	});
	def("max_military_unit_type", [&g](NativeCall& c) {  // @9e9af0: the land combat type the leader has most of
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w)) return make_string(U16());
		int32_t best = -1, most = -1;
		for (int32_t t = kUnits; t < 0x192; t++) {
			const Type& T = g.type(t);
			if (!(T.role & role::kCombat) || T.domain != 0) continue;
			const int32_t n = uint16_t(g.leaders[size_t(w)].num_units[size_t(t - kUnits)]);
			if (most < n) most = n, best = t;
		}
		return make_string(best < 0 ? U16() : g.type(best).name);
	});
	def("was_attacked", [&g](NativeCall& c) {  // @9fd290: Leader +0xf4 attack stamps
		return make_int(stamp_test(g, c.arg_int(0) - 1, c.arg_int(1) - 1, c.arg_int(2), &Leader::attack_stamp));
	});
	def("was_raided", [&g](NativeCall& c) {  // @9fd140: +0x114
		return make_int(stamp_test(g, c.arg_int(0) - 1, c.arg_int(1) - 1, c.arg_int(2), &Leader::raid_stamp));
	});
	def("was_capital_attacked", [&g](NativeCall& c) {  // @9fd640: +0x134
		return make_int(stamp_test(g, c.arg_int(0) - 1, c.arg_int(1) - 1, c.arg_int(2), &Leader::capital_stamp));
	});
	def("get_console_player", [&g](NativeCall&) { return make_int(mp(g) ? -1 : g.local_play + 1); });  // @9ea0b0
	def("load_production_script", [&g](NativeCall& c) {  // @9ff7e0: LeaderData +0x6ea4 (read by Leader::init)
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w)) return make_int(-1);
		g.leaders[size_t(w)].prod_script = u8s(c.arg_str(1));
		return make_int(1);
	});
	def("change_to_ai", [&g](NativeCall& c) {  // @9e5d20: HUMAN cleared, AI_CONTROL on every unit
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w)) return make_int(-1);
		Leader& l = g.leaders[size_t(w)];
		if (!(l.flags & leaderflag::kHuman)) return make_int(0);
		l.flags &= ~leaderflag::kHuman;
		for (int32_t o = 0; o < g.objects[size_t(w)].unit_mark; o++) {
			Unit* u = unit_at(g, w, o);
			if (u && (u->flags & objflag::kValid)) u->unit_masks |= umask::kAiControl;
		}
		return make_int(1);
	});
	def("enable_city_ai", [&g](NativeCall& c) {  // @9ffba0: live, not human
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w) || (g.leaders[size_t(w)].flags & leaderflag::kHuman)) return make_int(-1);
		g.leaders[size_t(w)].flags2 &= ~0x10u;
		return make_int(1);
	});

	// ---- market and diplomacy
	auto good_of = [&g](NativeCall& c, size_t k) {
		const int32_t t = type_index(g, c.arg_str(k));
		return uint32_t(t) < 6 ? t : -1;
	};
	auto trade = [&g, good_of](bool buy) {  // buy_good @9fb790 / sell_good @9fb880: one lot
		return [&g, good_of, buy](NativeCall& c) {
			const int32_t w = c.arg_int(0) - 1;
			const int32_t t = good_of(c, 1);
			if (!live_leader(g, w) || t < 0) return make_int(-1);
			if (!has_tribe_bonus(g, w, 4) && !has_preq(g, w, etype::kBuySell)) return make_int(1);
			if (!ai_has_market(g, w)) return make_int(-1);
			if (buy) do_buy(g, w, t);
			else do_sell(g, w, t);
			return make_int(1);
		};
	};
	def("buy_good", trade(true));
	def("sell_good", trade(false));
	def("can_buy_sell", [&g](NativeCall& c) {  // @9fb970
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(can_buy_sell(g, w) ? 1 : 0);
	});
	def("find_buy_price", [&g, good_of](NativeCall& c) {  // @9fbab0
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = good_of(c, 1);
		if (!live_leader(g, w) || t < 0) return make_int(-1);
		if (!has_tribe_bonus(g, w, 4) && !has_preq(g, w, etype::kBuySell)) return make_int(-1);
		if (!ai_has_market(g, w)) return make_int(-1);
		int32_t buy = -1, sell = -1;
		calc_market_prices(g, w, t, &buy, &sell);
		return make_int(buy);
	});
	auto tribute = [&g, good_of](bool demand) {  // offer_tribute @9fc030 / demand_tribute @9fc110
		return [&g, good_of, demand](NativeCall& c) {
			const int32_t w = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
			const int32_t t = good_of(c, 2), n = c.arg_int(3);
			if (!live_leader(g, w) || !live_leader(g, b) || t < 0 || n <= 0) return make_int(-1);
			action_offer(g, w, b, t, demand ? -n : n);
			return make_int(1);
		};
	};
	def("offer_tribute", tribute(false));
	def("demand_tribute", tribute(true));
	def("offer_mutual_attack", [&g](NativeCall& c) {  // @9fc2f0: Leader::action_attack(b, k, 1)
		const int32_t w = c.arg_int(0) - 1, b = c.arg_int(1) - 1, k = c.arg_int(2) - 1;
		if (!live_leader(g, w) || !live_leader(g, b) || !live_leader(g, k) || w == b) return make_int(-1);
		leader_action_attack(g, w, b, k, 1);
		return make_int(1);
	});
	def("offer_rejected", [&g](NativeCall& c) {  // @9fcb20: Diplomacy[b].agree == 2
		const int32_t a = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, a) || !live_leader(g, b)) return make_int(-1);
		return make_int(g.leaders[size_t(a)].dip[size_t(b)].agree == 2 ? 1 : 0);
	});
	def("revoke_offer", [&g](NativeCall& c) {  // @9fc390: Leader::action_clear_all
		const int32_t w = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, w) || !live_leader(g, b) || w == b) return make_int(-1);
		leader_action_clear_all(g, w, b);
		return make_int(1);
	});
	def("diplomacy_enable_war", [&g](NativeCall& c) {  // @9fc6a0
		const int32_t w = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, w) || !live_leader(g, b)) return make_int(-1);
		g.scen.war_blocked[size_t(w)][size_t(b)] = 0;
		return make_int(1);
	});
	def("diplomacy_set_accept", [&g](NativeCall& c) {  // @9fc5b0: diplomacy_setting 2
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		g.scen_diplomacy_setting[size_t(w)] = 2;
		return make_int(1);
	});
	def("remove_visibility", [&g](NativeCall& c) {  // @9fc7b0: the reverse of add_visibility
		const int32_t w = c.arg_int(0) - 1, t = c.arg_int(1) - 1;
		if (!live_leader(g, w) || !live_leader(g, t)) return make_int(-1);
		g.scen_ally_mask[size_t(w)] = uint8_t(g.scen_ally_mask[size_t(w)] & ~(1u << t));
		g.leaders[size_t(w)].ally_mask = uint8_t(g.leaders[size_t(w)].ally_mask & ~(1u << t));
		update_all_seen(g);
		return make_int(1);
	});

	// ---- objects
	def("add_infiltrated", [&g](NativeCall& c) {  // @a01950: object +0x3a bit of the infiltrating leader
		const int32_t w = c.arg_int(0) - 1, t = c.arg_int(2) - 1;
		if (!live_leader(g, w) || !live_leader(g, t)) return make_int(-1);
		Object* ob = valid_object(g, w, c.arg_int(1));
		if (!ob) return make_int(-1);
		ob->infiltrated = uint8_t(ob->infiltrated | (1u << t));
		return make_int(1);
	});
	def("any_object_at", [&g, &h](NativeCall& c) {  // @9f1140: find_objects(any type, dist -1)
		const int32_t w = c.arg_int(0) - 1;
		g.scen.involved_objects.clear();
		if (!live_leader(g, w)) return make_int(-1);
		g.scen.involved_who = w;
		h.involved_cursor = 0;
		return make_int(find_objects(g, w, c.arg_int(1) * 192, c.arg_int(2) * 192, -1, -1, g.scen.involved_objects));
	});
	def("object_type_at", [&g, &h](NativeCall& c) {  // @9f0e50: find_objects(type, dist 0)
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = type_index(g, c.arg_str(1));
		g.scen.involved_objects.clear();
		if (t < 0 || !live_leader(g, w)) return make_int(-1);
		g.scen.involved_who = w;
		h.involved_cursor = 0;
		return make_int(find_objects(g, w, c.arg_int(2) * 192, c.arg_int(3) * 192, t, 0, g.scen.involved_objects));
	});
	def("involved_id", [&g, &h](NativeCall&) {  // @9ea0e0: the involved list's cursor, advancing
		auto& v = g.scen.involved_objects;
		if (v.empty()) return make_int(-1);
		int32_t& cur = h.involved_cursor;
		if (cur < 0 || cur >= int32_t(v.size())) cur = 0;
		return make_int(v[size_t(cur++)]);
	});
	def("involved_nation", [&g](NativeCall&) { return make_int(g.scen.involved_who + 1); });  // @9ea120
	def("num_involved", [&g](NativeCall&) { return make_int(int32_t(g.scen.involved_objects.size())); });
	def("build_queue_percent_done", [&g](NativeCall& c) {  // @9f2840: the first queue item's progress
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		Build* b = valid_build(g, w, o);
		if (!b) return make_int(-1);
		if (!(b->flags & objflag::kActive) || b->queued == 0) return make_int(0);
		const int32_t t = b->queued > 0 ? b->build_queue.get_queue(0) : -1;
		if (t == 0x29b) return make_int(0);
		const int32_t tt = train_time(g, o, w, t);
		if (tt <= 0) return make_int(0);
		return make_int(b->build_queue.get_job_counter(0) * 100 / tt);
	});
	def("researching_tech_at", [&g](NativeCall& c) {  // @9eeae0: LeaderData::researching(t, bld)
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		const int32_t t = type_index(g, c.arg_str(2));
		if (!valid_build(g, w, o) || t < 0 || !is_tech_type(t)) return make_int(-1);
		return make_int(researching(g, w, t, o, false, false) ? 1 : 0);
	});
	auto build_kind = [&g](NativeCall& c) -> int {  // 0 invalid, 1 city, 2 military, 3 civilian
		Build* b = valid_build(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!b) return 0;
		const Type& T = *b->ptype;
		if (type_is(T, 0x19e)) return 1;
		if ((uint32_t(T.obj_masks) & 0x2010u) && !(T.build_flags & 0x40u)) return 2;
		return 3;
	};
	def("is_city", [build_kind](NativeCall& c) {  // @9f1cf0: 1 / -1
		const int k = build_kind(c);
		return make_int(k == 0 ? -1 : (k == 1 ? 1 : -1));
	});
	def("is_military_building", [build_kind](NativeCall& c) { return make_int(build_kind(c) == 2 ? 1 : -1); });  // @9f1b70
	def("is_civilian_building", [build_kind](NativeCall& c) {  // @9f1c30
		const int k = build_kind(c);
		return make_int(k == 0 || k == 2 ? -1 : 1);
	});
	def("has_follow_order", [&g](NativeCall& c) {  // @9f97c0: the current order is FOLLOW
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_object(g, w, c.arg_int(1))) return make_int(-1);
		const Unit* u = unit_at(g, w, c.arg_int(1));
		return make_int(u && u->order_type() == kFollow ? 1 : 0);
	});
	constexpr uint32_t kUnitRepeatAir = 0x200000u;  // Unit +0x68 (carriers)
	def("has_repeat_orders", [&g](NativeCall& c) {  // @9f9970
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		if (!valid_object(g, w, o)) return make_int(-1);
		if (Build* b = build_at(g, w, o)) return make_int(b->build_masks & bmask::kRepeatAir ? 1 : 0);
		const Unit* u = unit_at(g, w, o);
		return make_int(u && (u->unit_masks & kUnitRepeatAir) ? 1 : 0);
	});
	auto repeat = [&g](bool on) {  // repeat_orders_enable @9f99e0 / repeat_orders_disable @9f9ad0 (air carriers)
		return [&g, on](NativeCall& c) {
			const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
			Object* ob = valid_object(g, w, o);
			if (!ob || !carries_air(g, *ob)) return make_int(-1);
			Build* b = build_at(g, w, o);
			const bool has = b ? (b->build_masks & bmask::kRepeatAir) != 0 : (static_cast<Unit*>(ob)->unit_masks & kUnitRepeatAir) != 0;
			if (has == on) return make_int(-1);
			if (b) b->build_masks = on ? (b->build_masks | bmask::kRepeatAir) : (b->build_masks & ~bmask::kRepeatAir);
			else {
				Unit* u = static_cast<Unit*>(ob);
				u->unit_masks = on ? (u->unit_masks | kUnitRepeatAir) : (u->unit_masks & ~kUnitRepeatAir);
			}
			return make_int(1);
		};
	};
	def("repeat_orders_enable", repeat(true));
	def("repeat_orders_disable", repeat(false));
	def("home_base", [&g](NativeCall& c) {  // @9f32f0: planes and missiles, UnitData::home_base
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		const Unit* u = valid_unit(g, w, o);
		if (!u) return make_int(-1);
		const bool plane = u->ptype->domain == kDomainAir && !(u->ptype->unit_flags & utflag::kHelicopter);
		if (!plane && !(uint32_t(u->ptype->obj_masks) & objmask::kMissile)) return make_int(-1);
		if (!u->on_map() && u->inside_up_who == w) return make_int(u->inside_up);
		if (!u->orders.empty() && u->orders.front().whose == w) return make_int(u->orders.front().oxx);
		return make_int(-1);
	});
	auto target = [&g](bool who) {  // find_target_id @9f9db0 / find_target_who @9f9d00: the action's target
		return [&g, who](NativeCall& c) {
			const int32_t w = c.arg_int(0) - 1;
			const Unit* u = valid_unit(g, w, c.arg_int(1));
			if (!u) return make_int(-1);
			const Order* a = get_action(*u);
			if (a && a->ox >= 0 && a->whom >= 0 && object_at(g, a->whom, a->ox) &&
			    (object_at(g, a->whom, a->ox)->flags & objflag::kValid))
				return make_int(who ? a->whom + 1 : a->ox);
			return make_int(who ? 0 : -1);
		};
	};
	def("find_target_id", target(false));
	def("find_target_who", target(true));
	def("enable_unit_transport", [&g](NativeCall& c) {  // @9f3140: unit_masks2 &= ~DISABLE_TRANSPORT
		Unit* u = valid_unit(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!u) return make_int(-1);
		u->unit_masks2 &= ~umask2::kDisableTransport;
		return make_int(1);
	});
	def("switch_unit_type", [&g](NativeCall& c) {  // @9f4890: from's captains (of type t, "" any) change hands
		const int32_t w = c.arg_int(0) - 1, from = c.arg_int(1) - 1;
		if (!live_leader(g, w) || !valid_leader(g, from) || w == from) return make_int(-1);
		int32_t t = -1;
		if (!c.arg_str(2).empty()) {
			t = type_index(g, c.arg_str(2));
			if (t < 0) return make_int(-1);
		}
		int32_t n = 0;
		for (int32_t o = 0; o < g.objects[size_t(from)].unit_mark; o++) {
			Unit* u = unit_at(g, from, o);
			if (!u || !(u->flags & objflag::kValid) || u->o_up >= 0) continue;
			if (t > 0 && !unit_is(g, *u, t)) continue;
			unit_swap_team(g, *u, w);
			n++;
		}
		return make_int(n);
	});
	def("object_obey_orders", [&g](NativeCall& c) {  // @a018d0: the id's entries become -1
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		if (!live_leader(g, w)) return make_int(-1);
		for (int32_t& e : g.scen.objects_ignoring_orders[size_t(w)])
			if (e == o) e = -1;
		return make_int(1);
	});
	def("set_object_type_min_range", [&g](NativeCall& c) {  // @9f64f0: min_range of the types that are(t)
		const int32_t t = type_index(g, c.arg_str(0));
		const int32_t n = c.arg_int(1);
		if (t < 0 || n < 1) return make_int(-1);
		const bool unit = t >= kUnits && t < 0x19e;
		if (!unit && !is_build_type(t)) return make_int(-1);
		Rules& R = g.mut_rules();
		for (int32_t k = unit ? kUnits : kBuilds; k < (unit ? 0x192 : 0x21f); k++) {
			if (!type_is(R.types[size_t(k)], t)) continue;
			R.types[size_t(k)].min_range = n;
			R.types[size_t(k)].modified = 1;
		}
		for (int32_t w = 0; w < 8; w++) {
			if (!live_leader(g, w)) continue;
			calc_wall_stats(g, w);
			calc_unit_stats(g, w);
		}
		return make_int(t);
	});
	def("find_counter_unit", [&g](NativeCall& c) {  // @9ea930: counter_unit, then up its upgrades to t's age
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w) || c.arg_str(1).empty()) return make_string(U16());
		const int32_t t = type_index(g, c.arg_str(1));
		if (t < kUnits || t >= 0x19e) return make_string(U16());
		int32_t second = -1;
		int32_t cur = counter_unit(g, w, t, &second);
		for (int guard = 0; guard < kNumTypes && cur >= 0; guard++) {
			const int32_t up = g.type(cur).upgrade;
			if (type_age(g, t) <= type_age(g, cur) || up < 0) break;
			cur = up;
		}
		return make_string(cur < 0 ? U16() : g.type(cur).name);
	});

	// ---- find_* searches (ScenarioData::find_counters slots 2, 5, 7, 8, 10)
	auto idle = [](const Unit& u) { return u.orders.empty(); };
	def("find_idle_all_military", [&g, &fc, idle](NativeCall& c) {  // @9eb440 (slot 8)
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(find_unit_from(g, w, fc[8], [&](const Unit& u) { return is_military(u) && idle(u); }));
	});
	def("find_idle_caravan", [&g, &fc, idle](NativeCall& c) {  // @9eaf70 (slot 5): on the map, the current caravan
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		const int32_t cara = current_upgrade(g, w, ptype::kCara);
		return make_int(find_unit_from(g, w, fc[5], [&](const Unit& u) { return u.on_map() && unit_is(g, u, cara) && idle(u); }));
	});
	def("find_idle_inside_military", [&g, &fc](NativeCall& c) {  // @9eb2e0 (slot 7)
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(find_unit_from(g, w, fc[7], [&](const Unit& u) {
			return !u.on_map() && is_military(u) && u.order_type() == kOrderNone;
		}));
	});
	def("find_inside_military", [&g, &fc](NativeCall& c) {  // @9eb720 (slot 10)
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(find_unit_from(g, w, fc[10], [&](const Unit& u) { return !u.on_map() && is_military(u); }));
	});
	def("find_inside_military_category", [&g, &fc](NativeCall& c) {  // @9ebb20 (slot 2)
		const int32_t w = c.arg_int(0) - 1;
		const int32_t cat = unit_cat_index(g, c.arg_str(1));
		if (!live_leader(g, w) || cat < 0) return make_int(-1);
		return make_int(find_unit_from(g, w, fc[2], [&](const Unit& u) {
			return !u.on_map() && is_military(u) && u.ptype->cat == cat;
		}));
	});

	// ---- cities
	auto city_of = [&g](const U16& name, int32_t* who) {  // the first valid city with that name, any leader
		for (int32_t w = 0; w < 8; w++) {
			if (!valid_leader(g, w)) continue;
			const auto& list = g.cities[size_t(w)];
			const int32_t n = std::min<int32_t>(g.leaders[size_t(w)].city_mark, int32_t(list.size()));
			for (int32_t k = 0; k < n; k++) {
				if (list[size_t(k)].valid() && bhs::ieq(bhs::to_u16(list[size_t(k)].name), name)) {
					*who = w;
					return k;
				}
			}
		}
		return -1;
	};
	def("city_exists", [city_of](NativeCall& c) {  // @9ef4e0
		int32_t w = -1;
		return make_int(city_of(c.arg_str(0), &w) >= 0 ? 1 : 0);
	});
	def("get_city_level", [&g, city_of](NativeCall& c) {  // @9ef9a0: 1 town, 2 city (0x19f), 3 metropolis
		int32_t w = -1;
		const int32_t k = city_of(c.arg_str(0), &w);
		if (k < 0) return make_int(-1);
		const City& ci = g.cities[size_t(w)][size_t(k)];
		const Object* ob = object_at(g, ci.who, ci.o);
		const int32_t t = ob ? ob->type : -1;
		if (t == 0x19f) return make_int(2);
		if (t == 0x1a0 || t == 0x213) return make_int(3);
		return make_int(1);
	});
	def("get_city_display_name", [&g](NativeCall& c) {  // @9efe00: the city of a city building
		const int32_t w = c.arg_int(0) - 1;
		const Build* b = valid_build(g, w, c.arg_int(1));
		if (!b || !(b->flags & objflag::kCity) || b->city < 0) return make_string(U16());
		const auto& cl = g.cities[size_t(w)];
		return make_string(size_t(b->city) < cl.size() ? bhs::to_u16(cl[size_t(b->city)].name) : U16());
	});

	// ---- scenario groups: group_id, num_in_group, select_group, unit_group_near, unit_group_near_build
	auto group_id = [&g](int32_t gi) {  // @9fa090: the group's own cursor
		if (gi < 0) return -1;
		ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
		if (sg.counter < 0) sg.counter = 0;
		if (!valid_leader(g, sg.who) || sg.ids.empty()) return -1;
		if (int32_t(sg.ids.size()) <= sg.counter) sg.counter = 0;
		return sg.ids[size_t(sg.counter++)];
	};
	def("group_id", [&g, group_id](NativeCall& c) { return make_int(group_id(g.scen.find_group(unnamed(c.arg_int(0))))); }, 0);
	def("group_id", [&g, group_id](NativeCall& c) { return make_int(group_id(g.scen.find_group(c.arg_str(0)))); }, 1);
	auto group_size = [&g](int32_t gi) { return gi < 0 ? 0 : int32_t(g.scen.groups[size_t(gi)].ids.size()); };
	def("num_in_group", [&g, group_size](NativeCall& c) { return make_int(group_size(g.scen.find_group(unnamed(c.arg_int(0))))); }, 0);
	def("num_in_group", [&g, group_size](NativeCall& c) { return make_int(group_size(g.scen.find_group(c.arg_str(0)))); }, 1);
	def("num_in_group", [](NativeCall& c) {
		int32_t who;
		std::vector<int32_t> ids;
		return make_int(unit_group_arg(c, 0, &who, &ids) ? int32_t(ids.size()) : 0);
	}, 2);
	auto select = [&g](int32_t who, const std::vector<int32_t>& ids) {  // select_group @9f0840 / @9fa910
		if (mp(g)) return make_int(-1);
		ScriptInput& in = input(g);
		in.selected = ids;
		in.select_who = who;
		ScriptEvent& e = push_event(g, ScriptEvent::kCamera);
		e.a = CameraRequest::kNone;
		e.text = "select_group";
		e.who = who;
		for (size_t k = 0; k < ids.size(); k++) e.text2 += (k ? "," : "") + std::to_string(ids[k]);
		return make_int(1);
	};
	auto select_named = [&g, select](int32_t gi) {
		if (gi < 0) return make_int(-1);
		const ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
		return select(sg.who, sg.ids);
	};
	def("select_group", [&g, select_named](NativeCall& c) { return select_named(g.scen.find_group(unnamed(c.arg_int(0)))); }, 0);
	def("select_group", [&g, select_named](NativeCall& c) { return select_named(g.scen.find_group(c.arg_str(0))); }, 1);
	def("select_group", [select](NativeCall& c) {
		int32_t who;
		std::vector<int32_t> ids;
		if (!unit_group_arg(c, 0, &who, &ids)) return make_int(-1);
		return select(who, ids);
	}, 2);
	// unit_group_near @9f2b50 / @9fac20: at least n captains within dist tiles of (x, y). near_build @9f2cd0 /
	// @9fadc0: within dist of the building's edge (tile distance minus (x_size + y_size) / 2).
	auto near_body = [&g](int32_t who, const std::vector<int32_t>& ids, NativeCall& c, bool build) {
		const int32_t need = c.arg_int(1), dist = c.arg_int(4);
		int32_t bx = c.arg_int(2), by = c.arg_int(3), half = 0;
		if (build) {
			const Build* b = valid_build(g, c.arg_int(2) - 1, c.arg_int(3));
			if (!b || dist < 1) return make_int(-1);
			bx = tile_of(b->x), by = tile_of(b->y);
			half = (b->ptype->x_size + b->ptype->y_size) >> 1;
		} else if (!live_leader(g, who) || dist < 1) {
			return make_int(-1);
		}
		int32_t n = 0;
		for (int32_t id : ids) {
			const Unit* u = group_captain(g, who, id);
			if (!u) continue;
			if (vector_dist(std::abs(tile_of(u->x) - bx), std::abs(tile_of(u->y) - by)) - half < dist) n++;
			if (need <= n) return make_int(1);
		}
		return make_int(0);
	};
	for (int bld = 0; bld < 2; bld++) {
		const char* name = bld ? "unit_group_near_build" : "unit_group_near";
		def(name, [&g, near_body, bld](NativeCall& c) {
			const int32_t gi = g.scen.find_group(unnamed(c.arg_int(0)));
			if (gi < 0) return make_int(-1);
			const ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
			return near_body(sg.who, sg.ids, c, bld != 0);
		}, 0);
		def(name, [&g, near_body, bld](NativeCall& c) {
			const int32_t gi = g.scen.find_group(c.arg_str(0));
			if (gi < 0) return make_int(-1);
			const ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
			return near_body(sg.who, sg.ids, c, bld != 0);
		}, 1);
		def(name, [near_body, bld](NativeCall& c) {
			int32_t who;
			std::vector<int32_t> ids;
			if (!unit_group_arg(c, 0, &who, &ids)) return make_int(-1);
			return near_body(who, ids, c, bld != 0);
		}, 2);
	}

	// ---- start locations and attrition points
	def("clear_attrition_free_points", [&g](NativeCall& c) {  // @a02b60
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		g.scen.attrition_free_points[size_t(w)].clear();
		return make_int(1);
	});
	def("clear_extra_starting_locs", [&g](NativeCall&) {  // @9e5220
		g.scen.extra_starting_locs.clear();
		return VP();
	});
	def("find_extra_starting_loc", [&g](NativeCall& c) {  // @9e5070: region 0's wcoords from a random start
		const int32_t min_dist = c.arg_int(0) >> 2, radius = c.arg_int(1) >> 2, who = c.arg_int(2);
		if (g.regions.r.empty()) return make_int(0);
		const auto& coords = g.regions.r[0].coords;
		const int32_t n = int32_t(coords.size());
		if (n == 0 || c.arg_int(1) < 0) return make_int(0);
		const int32_t start = n - 1 < 1 ? 0 : g.rng.get(0, 0xffff) % n;
		const int32_t num_sea = g.regions.get_num_sea();
		const int32_t k = who >= 0 ? who - 1 : who;
		if (uint32_t(k) >= 8 || !(g.leaders[size_t(k)].flags & leaderflag::kValid)) return make_int(0);
		for (int32_t i = start; i < n; i++) {  // the original walks to start + count, reading past the list end
			const WCoord wc = coords[size_t(i)];
			if (check_starting_loc(g, wc.x, wc.y, min_dist, radius, num_sea, who, g.scen.extra_starting_locs)) {
				g.scen.extra_starting_locs.push_back({wc.x, wc.y});
				return make_int(1);
			}
		}
		return make_int(0);
	});
	auto extra_loc = [&g](size_t k) {  // get_extra_starting_loc_x @9e51e0 / _y @9e5200: the last one, in tiles
		return [&g, k](NativeCall&) {
			const auto& v = g.scen.extra_starting_locs;
			return make_int(v.empty() ? -1 : v.back()[k] * 4 + 2);
		};
	};
	def("get_extra_starting_loc_x", extra_loc(0));
	def("get_extra_starting_loc_y", extra_loc(1));

	// ---- conquest (ConquestGame) queries
	auto cg = [&g]() -> const CtwGame* { return g.ctw_campaign && g.ctw_campaign->initialized ? g.ctw_campaign : nullptr; };
	def("get_attack_age", [&g](NativeCall&) { return make_int(g.ctw && g.ctw_campaign ? g.ctw_campaign->cur_age : -1); });
	def("get_attack_turn", [&g](NativeCall&) { return make_int(g.ctw && g.ctw_campaign ? g.ctw_campaign->cur_round : -1); });
	auto tribe_count = [cg](bool war) {  // get_num_peace @9e6830 / get_num_war @9e6880
		return [cg, war](NativeCall& c) {
			const CtwGame* G = cg();
			if (!G) return make_int(-1);
			const int32_t t = ctw_find_tribe(*G, u8s(c.arg_str(0)));
			if (t < 0) return make_int(-1);
			return make_int(war ? ctw::get_num_wars(*G, t) : ctw::get_num_peace(*G, t));
		};
	};
	def("get_num_peace", tribe_count(false));
	def("get_num_war", tribe_count(true));
	def("get_territory_income", [cg](NativeCall& c) {  // @9e7d20
		const CtwGame* G = cg();
		const int32_t n = G ? G->find_node(u8s(c.arg_str(0))) : -1;
		if (n < 0) return make_int(-1);
		return make_int(G->territory_income ? ctw::node_income(*G, n) : 0);
	});
	def("get_territory_turns_held", [cg](NativeCall& c) {  // @9e7e50
		const CtwGame* G = cg();
		const int32_t n = G ? G->find_node(u8s(c.arg_str(0))) : -1;
		return make_int(n < 0 ? -1 : G->nodes[size_t(n)].turns_held);
	});
	def("ctw_territory_sea_link", [cg](NativeCall& c) {  // @9e8260: ConquestNode::has_sea_link_to
		const CtwGame* G = cg();
		if (!G) return make_int(-1);
		const int32_t a = G->find_node(u8s(c.arg_str(0))), b = G->find_node(u8s(c.arg_str(1)));
		if (a < 0 || b < 0) return make_int(-1);
		for (const CtwNodeLink& l : G->nodes[size_t(a)].links)
			if (l.to == b && l.sea) return make_int(1);
		return make_int(0);
	});
	def("field_battle_disable", [&g](NativeCall&) {  // @9e66e0: semaphore byte2 &= ~0x10
		g.field_battle = false;
		return VP();
	});
	// The CTW objectives share the scenario objective list (see ctw_add_objective in script_funcs_ui.cpp).
	def("ctw_clear_objectives", [&g](NativeCall&) {  // @a01b40
		pres(g).objectives.clear();
		return VP();
	});
	def("ctw_set_objective_sound", [&g](NativeCall& c) {  // @a01a80
		const U16 id = c.arg_str(0);
		for (ScriptObjective& o : pres(g).objectives)
			if (id.empty() || bhs::ieq(bhs::to_u16(o.id), id)) o.sound = u8s(c.arg_str(1));
		return VP();
	});
	def("ctw_set_objective_loc", [&g](NativeCall& c) {  // @a01aa0
		const U16 id = c.arg_str(0);
		for (ScriptObjective& o : pres(g).objectives)
			if (id.empty() || bhs::ieq(bhs::to_u16(o.id), id)) o.x = tile_centre(c.arg_int(1)), o.y = tile_centre(c.arg_int(2));
		return VP();
	});
	def("ctw_play_objective_sound", [&g, &h](NativeCall& c) {  // @a01ae0
		const U16 id = c.arg_str(0);
		for (const ScriptObjective& o : pres(g).objectives) {
			if (id.empty() || bhs::ieq(bhs::to_u16(o.id), id)) {
				h.play_sound(bhs::to_u16(o.sound));
				break;
			}
		}
		return VP();
	});

	// ---- arrows (ScenarioData::curr_arrow_state, ScreenArrowSpline / PingSplineGenerator)
	def("start_screen_arrow", [&g](NativeCall& c) {  // @9ffd40: a screen spline from (x, y)
		ScriptPresentation& p = pres(g);
		p.arrow_state = 2;
		p.arrow_pts.assign(1, {c.arg_int(0), c.arg_int(1)});
		return VP();
	});
	def("start_ping_arrow", [&g](NativeCall& c) {  // @9ffd70: a world spline from tile (x, y) (x * 192)
		ScriptPresentation& p = pres(g);
		p.arrow_state = 1;
		p.arrow_pts.assign(1, {c.arg_int(0) * 192, c.arg_int(1) * 192});
		return VP();
	});
	def("add_arrow_point", [&g](NativeCall& c) {  // @9ffe00: at most 100 points
		ScriptPresentation& p = pres(g);
		if (p.arrow_state == 0 || p.arrow_pts.size() >= 100) return make_int(-1);
		const int32_t k = p.arrow_state == 1 ? 192 : 1;
		p.arrow_pts.push_back({c.arg_int(0) * k, c.arg_int(1) * k});
		return make_int(0);
	});
	def("cancel_arrow", [&g](NativeCall&) {  // @9ffd20
		pres(g).arrow_state = 0;
		return VP();
	});
	def("draw_arrow_curve", [&g](NativeCall& c) {  // @9ffe90: the spline becomes an arrow (seconds, 0 = forever)
		ScriptPresentation& p = pres(g);
		if (p.arrow_state == 0 || p.arrow_pts.empty()) return make_int(-1);
		ScriptArrow a;
		a.pts = p.arrow_pts;
		a.world = a.world_units = p.arrow_state == 1;
		a.x1 = a.pts.front()[0], a.y1 = a.pts.front()[1];
		a.x2 = a.pts.back()[0], a.y2 = a.pts.back()[1];
		a.seconds = c.arg_int(0);
		a.frame = g.frame;
		a.color = p.arrow_color;
		a.width_pct = p.arrow_width_pct;
		p.arrows.push_back(std::move(a));
		return make_int(0);
	});
	def("set_arrow_color", [&g](NativeCall& c) {  // @9fff30
		pres(g).arrow_color = color_by_name(c.arg_str(0), scriptcolor::kWhite);
		return VP();
	});
	def("set_arrow_thick", [&g](NativeCall& c) {  // @9fff80: 0..100 percent of diag * 0.03
		const float f = c.arg_float(0);
		pres(g).arrow_width_pct = f < 0.f ? 0 : int32_t(std::min(f, 100.f));
		return VP();
	});

	// ---- messages
	def("clear_msg", [&g](NativeCall&) {  // @9fec70: the scenario message, colour RED
		ScriptPresentation& p = pres(g);
		p.scenario_message.clear();
		p.scenario_message_ms = 0;
		p.scenario_message_color = scriptcolor::kRed;
		return VP();
	});
	def("set_game_msg_color", [&g](NativeCall& c) {  // @9fed40
		g.scen.game_msg_color = color_by_name(c.arg_str(0), scriptcolor::kWhite);
		return VP();
	});
	def("set_game_msg_time", [&g](NativeCall& c) {  // @9fed90: seconds (< 0: 6 s, at most 60)
		const int32_t s = c.arg_int(0);
		g.scen.game_msg_time = s < 0 ? 6000 : std::min(s, 60) * 1000;
		return VP();
	});
	def("set_msg_color", [&g](NativeCall& c) {  // @9febe0
		g.scen.msg_color = color_by_name(c.arg_str(0), scriptcolor::kWhite);
		return VP();
	});
	def("set_msg_time", [&g](NativeCall& c) {  // @9fec30: seconds x 20 (< 1: -1 forever, at most 1200)
		const int32_t s = c.arg_int(0);
		g.scen.msg_time = s < 1 ? -1 : (s < 0x4b0 ? s * 20 : 0x4b0);
		return VP();
	});
	def("set_msg_align", [](NativeCall&) { return VP(); });  // @9fecc0: empty in the original
	def("bubble_text_show", [&g](NativeCall&) {  // @9ff4d0
		pres(g).display_bubble_text = true;
		return VP();
	});

	// ---- user warnings (ScenarioData::user_warnings bits, read and cleared)
	auto warning = [&g](uint32_t bit) {
		return [&g, bit](NativeCall&) {
			if (mp(g)) return make_int(-1);
			ScriptInput& in = input(g);
			if (!(in.user_warnings & bit)) return make_int(0);
			in.user_warnings &= ~bit;
			return make_int(1);
		};
	};
	def("tech_warning", warning(2));               // @9f35a0
	def("city_cap_warning", warning(4));           // @9f3670
	def("researching_warning", warning(0x10));     // @9f35e0
	def("build_placement_warning", warning(0x20)); // @9f37c0

	// ---- interface state
	def("build_wonder_menu_active", [&g](NativeCall&) {  // @9f3a60: BUILD_OPTIONS mode_data 2
		if (mp(g)) return make_int(-1);
		const ScriptInput& in = input(g);
		return make_int(in.build_options && in.mode_data == 2 ? 1 : 0);
	});
	def("get_button_rect", [&g](NativeCall& c) {  // @9f3db0: the IFace rectangle into the ref arguments
		std::string key = u8s(c.arg_str(0));
		for (char& ch : key) ch = char(std::tolower(uint8_t(ch)));
		const auto& rects = input(g).iface_rects;
		auto it = rects.find(key);
		if (it == rects.end() || !it->second.valid()) return make_int(-1);
		set_ref(c, 1, it->second.left);
		set_ref(c, 2, it->second.top);
		set_ref(c, 3, it->second.right);
		set_ref(c, 4, it->second.bottom);
		return make_int(1);
	});
	auto console_int = [&g](int32_t ScriptInput::*f) {
		return [&g, f](NativeCall&) { return make_int(mp(g) ? -1 : input(g).*f); };
	};
	def("get_mouse_game_x", console_int(&ScriptInput::cursor_tx));       // @9f3880
	def("get_mouse_game_y", console_int(&ScriptInput::cursor_ty));       // @9f38a0
	def("get_mouse_screen_x", console_int(&ScriptInput::mouse_screen_x));  // @9f3840
	def("get_mouse_screen_y", console_int(&ScriptInput::mouse_screen_y));  // @9f3860
	def("mouse_down", [&g](NativeCall&) { return make_int(mp(g) ? -1 : (input(g).mouse_down ? 1 : 0)); });  // @9f3800
	def("is_right_click_action", [&g](NativeCall&) {  // @9ff5c0: player_profile prefs bit 5
		return make_int(mp(g) ? -1 : (input(g).right_click_action ? 1 : 0));
	});
	// is_mouseover_forest @9f1870 / mountain @9f1900 / oil @9f1990 / river @9f1a30: the tile under the cursor (0 over
	// the interface, -1 off the map).
	auto mouseover = [&g](int kind) {
		return [&g, kind](NativeCall&) {
			const ScriptInput& in = input(g);
			if (in.cursor_over_iface) return make_int(0);
			const int32_t x = in.cursor_tx, y = in.cursor_ty;
			if (!tile_ok(g, x, y)) return make_int(-1);
			const uint16_t t = g.world.t(x, y);
			switch (kind) {
				case 0: return make_int((t & 0x30) == 0x30 ? 1 : 0);
				case 1: return make_int((t & 3) == 2 ? 1 : 0);
				case 2: return make_int(int32_t(g.world.w(x >> 2, y >> 2).flags & wflag::kOil));
				default: return make_int(int32_t(t & 0x800));
			}
		};
	};
	def("is_mouseover_forest", mouseover(0));
	def("is_mouseover_mountain", mouseover(1));
	def("is_mouseover_oil", mouseover(2));
	def("is_mouseover_river", mouseover(3));
	def("is_paused", [&g](NativeCall&) { return make_int(pres(g).paused ? 1 : 0); });  // @9e5be0
	auto victory_is = [&g](int v) { return [&g, v](NativeCall&) { return make_int(g.info.victory == v ? 1 : 0); }; };
	def("is_victory_standard", victory_is(0));     // @9e5250
	def("is_victory_sudden_death", victory_is(1)); // @9e52a0
	def("is_victory_conquest", victory_is(2));     // @9e5260
	def("is_victory_time_limit", victory_is(4));   // @9e52d0
	def("is_zoomed_in", [&g](NativeCall&) { return make_int(mp(g) ? -1 : (input(g).zoom_level > 5 ? 1 : 0)); });  // @9f3af0
	def("pause_enable", [&g](NativeCall&) {  // @9e5b50
		pres(g).pause_disabled = false;
		return VP();
	});
	def("speed_control_enable", [&g](NativeCall&) {  // @9e5b30
		pres(g).speed_control_disabled = false;
		return VP();
	});
	// Camera lock bits: scroll 1 manual, 2 shortcuts, 4 minimap; zoom 1 manual, 2 shortcuts (@9fd800..9fd8c0).
	auto lock = [&g](uint32_t ScriptPresentation::*f, uint32_t bit, bool on) {
		return [&g, f, bit, on](NativeCall&) {
			uint32_t& v = pres(g).*f;
			v = on ? (v | bit) : (v & ~bit);
			return VP();
		};
	};
	def("scrolling_lock_manual", lock(&ScriptPresentation::scroll_lock_flags, 1, true));
	def("scrolling_lock_shortcuts", lock(&ScriptPresentation::scroll_lock_flags, 2, true));
	def("scrolling_lock_minimap", lock(&ScriptPresentation::scroll_lock_flags, 4, true));
	def("scrolling_unlock_manual", lock(&ScriptPresentation::scroll_lock_flags, 1, false));
	def("scrolling_unlock_shortcuts", lock(&ScriptPresentation::scroll_lock_flags, 2, false));
	def("zooming_lock_manual", lock(&ScriptPresentation::zoom_lock_flags, 1, true));
	def("zooming_lock_shortcuts", lock(&ScriptPresentation::zoom_lock_flags, 2, true));
	def("zooming_unlock_manual", lock(&ScriptPresentation::zoom_lock_flags, 1, false));
	def("zooming_unlock_shortcuts", lock(&ScriptPresentation::zoom_lock_flags, 2, false));
	def("zoom_out_on", [&g](NativeCall& c) {  // @9fde70: zoom level 4 and a pan to the object
		const int32_t w = c.arg_int(0) - 1;
		int32_t o = c.arg_int(1);
		if (mp(g)) return make_int(-1);
		if (active_unit_slot(g, w, o)) o = get_captain(g, w, o);
		const Object* ob = valid_object(g, w, o);
		if (!ob) return make_int(-1);
		ScriptPresentation& p = pres(g);
		const int32_t zoom = input(g).zoom_level != 4 ? 4 : -1;
		const bool pan = !(p.scroll_lock_flags & 8);
		if (zoom < 0 && !pan) return make_int(1);
		ScriptEvent& e = push_event(g, ScriptEvent::kCamera);
		e.a = pan ? CameraRequest::kPanZoom : CameraRequest::kZoom;
		e.x = pan ? ob->x : -1;
		e.y = pan ? ob->y : -1;
		e.who = zoom;
		p.camera.seq = e.seq;
		p.camera.kind = e.a;
		if (pan) p.camera.x = ob->x, p.camera.y = ob->y;
		if (zoom >= 0) p.camera.zoom = zoom;
		return make_int(1);
	});
	def("ui_show_score", [&g](NativeCall&) {  // @9ff4a0: Window::show(stat_win)
		pres(g).score_hidden = false;
		ScriptEvent& e = push_event(g, ScriptEvent::kCamera);
		e.a = CameraRequest::kNone;
		e.text = "ui_show_score";
		return VP();
	});
	def("get_curr_filename", [&rt](NativeCall&) {  // @9fe570: the running script's source file
		const int k = rt.current_file();
		return make_string(k < 0 ? U16() : bhs::to_u16(rt.files[size_t(k)]->source_file));
	});

	// ---- player-profile XML files (file_exists @9fe7f0 .. file_up_category @9feaa0)
	auto xml_valid = [&h]() { return h.xml_root && h.xml_curr; };
	auto children_named = [](const ScriptHost::XmlNode& n, const U16& name) {
		std::vector<std::shared_ptr<ScriptHost::XmlNode>> v;
		for (const auto& ch : n.children)
			if (bhs::ieq(bhs::to_u16(ch->name), name)) v.push_back(ch);
		return v;
	};
	def("file_exists", [&h](NativeCall& c) {  // a profile file (opened this session or on disk), or a game file
		const U16 name = c.arg_str(0);
		if (name.empty()) return make_int(-1);
		std::string key = u8s(name);
		std::string low = key;
		for (char& ch : low) ch = char(std::tolower(uint8_t(ch)));
		if (h.xml_files.count(low)) return make_int(1);
		if (!h.game.multiplayer && read_profile_xml(low)) return make_int(1);
		return make_int(h.files && !h.files->resolve(key).empty() ? 1 : 0);
	});
	def("file_entry_exists", [&h, xml_valid, children_named](NativeCall& c) {  // @9fe810: 1 / -1
		if (!xml_valid()) return make_int(-1);
		return make_int(children_named(*h.xml_curr, c.arg_str(0)).empty() ? -1 : 1);
	});
	def("file_get_category", [&h, xml_valid](NativeCall&) {  // @9fea10
		return make_string(xml_valid() ? bhs::to_u16(h.xml_curr->name) : U16());
	});
	def("file_traverse_entries", [&h, xml_valid, children_named](NativeCall& c) {  // @9fe6d0: the element list
		if (!xml_valid()) return make_int(-1);
		h.xml_curr_entry = c.arg_str(0);
		h.xml_curr_index = 0;
		h.xml_elements = children_named(*h.xml_curr, h.xml_curr_entry);
		return make_int(int32_t(h.xml_elements.size()));
	});
	def("file_read_text", [&h, xml_valid, children_named](NativeCall& c) {  // @9fe360: the next entry's text
		if (!xml_valid()) return make_string(U16());
		const U16 name = c.arg_str(0);
		if (name != h.xml_curr_entry) {
			h.xml_curr_entry = name;
			h.xml_curr_index = 0;
			h.xml_elements = children_named(*h.xml_curr, name);
		}
		if (h.xml_curr_index < int32_t(h.xml_elements.size()))
			return make_string(h.xml_elements[size_t(h.xml_curr_index++)]->text);
		return make_string(U16());
	});
	def("file_write_text", [&h, xml_valid](NativeCall& c) {  // @9fe5f0: a new child element with text
		if (!xml_valid()) return make_int(-1);
		auto e = std::make_shared<ScriptHost::XmlNode>();
		e->name = u8s(c.arg_str(0));
		e->text = c.arg_str(1);
		h.xml_curr->children.push_back(e);
		return make_int(1);
	});
	def("file_remove", [&h, xml_valid](NativeCall& c) {  // @9fe720: the first child of that name
		if (!xml_valid()) return make_int(-1);
		auto& ch = h.xml_curr->children;
		const U16 name = c.arg_str(0);
		for (auto it = ch.begin(); it != ch.end(); ++it) {
			if (bhs::ieq(bhs::to_u16((*it)->name), name)) {
				ch.erase(it);
				if (!h.xml_open_file.empty() && h.xml_root) write_profile_xml(h.xml_open_file, *h.xml_root);  // XML::save
				return make_int(1);
			}
		}
		return make_int(-1);
	});
	def("file_up_category", [&h, xml_valid](NativeCall&) {  // @9feaa0: back to the parent (not above the root)
		if (!xml_valid() || h.xml_curr == h.xml_root) return make_int(-1);
		h.xml_curr = h.xml_parent;
		// XMLElement::get_parent_element: the node whose children hold the new current one.
		std::function<std::shared_ptr<ScriptHost::XmlNode>(const std::shared_ptr<ScriptHost::XmlNode>&)> find =
		    [&](const std::shared_ptr<ScriptHost::XmlNode>& n) -> std::shared_ptr<ScriptHost::XmlNode> {
			for (const auto& ch : n->children) {
				if (ch == h.xml_curr) return n;
				if (auto r = find(ch)) return r;
			}
			return nullptr;
		};
		auto parent = find(h.xml_root);
		h.xml_parent = parent ? parent : h.xml_root;
		h.xml_elements.clear();
		h.xml_curr_entry.clear();
		h.xml_curr_index = 0;
		return make_int(1);
	});
	(void)I;
}

}  // namespace sf
}  // namespace ron::sim
