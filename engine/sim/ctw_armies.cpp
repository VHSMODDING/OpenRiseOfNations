// Conquer the World: the campaign's armies on a battle map (docs/ctw-spec.md section 4.6): the start armies
// (ConquestGame::build_units), the reinforcements' entry points (setup_reinforcements, find_reinforcement_loc on the
// campaign map's geometry) and their arrival during the battle (place_reinforcements, ReinforcementArmy::place_army),
// all through ScenarioEditor::add_unit.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "sim/ai.hpp"
#include "sim/air.hpp"
#include "sim/combat.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/ctw_tactical.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/objects.hpp"
#include "sim/orders.hpp"
#include "sim/production.hpp"
#include "sim/rules_xml.hpp"
#include "sim/script_funcs_internal.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

using sf::group_dbg_jump_to_action;
using sf::type_index;

namespace {

// The battle style's map style (game_style->map_style), -1 without a style.
int32_t battle_map_style(const CtwGame& g) {
	const CtwBattleStyle* st = ctw_battle_style(g);
	return st ? st->map_style : -1;
}

// CVTTSS2SI: truncation, 0x80000000 for NaN and out of range.
int32_t cvt(float f) {
	if (!(f > -2147483904.0f && f < 2147483648.0f)) return std::numeric_limits<int32_t>::min();
	return int32_t(f);
}

// angle_to_degrees @a28e00: a binary angle in whole degrees, rounded to the nearest (integer steps of 90, 45, 30,
// 15 and 5 degrees, then the remainder rounded).
int32_t angle_to_degrees(uint32_t a) {
	const uint32_t q90 = a >> 30;
	uint32_t r = a - (q90 << 30);
	const uint32_t q45 = r >> 29;
	r -= q45 * 0x20000000u;
	const uint32_t q30 = r / 0x15555555u;
	r %= 0x15555555u;
	const uint32_t q15 = r / 0xaaaaaaau;
	r %= 0xaaaaaaau;
	const uint32_t q5 = r / 0x38e38e3u;
	r %= 0x38e38e3u;
	return int32_t((q5 + ((q45 + q90 * 2) * 3 + q15 + q30 * 2) * 3) * 5 + (r + 0x5b05b0u) / 0xb60b60u);
}

struct RectF {
	float left = 0, right = 0, top = 0, bottom = 0;
};

// ConquestCountries::get_scenario_map_rect @75c3b0, its world-space form (map_to_wcoord passes 1): the square of
// the campaign map the battle map stands for. `a` and `b` are distinct nodes. The horizontal distance may go round
// the map (its world width); the square is centred on the middle of the two (styles 0..3 and 8, 1.3 times their
// distance), on b (4, 6, 7) or on a (5).
RectF scenario_map_rect(const CtwGame& g, int32_t a, int32_t b, int32_t style) {
	const auto& ws = g.coords_ws;
	const float ax = ws[size_t(a)][0], bx = ws[size_t(b)][0];
	float dx = ax - bx;
	const float lo = bx > ax ? ax : bx, hi = ax > bx ? ax : bx;
	float wrap = g.map_width - hi + lo;
	const float dy = ws[size_t(a)][1] - ws[size_t(b)][1];
	if (dx > 0.0f) wrap = -wrap;
	float x = 0, y = 0, size = 0;
	switch (style) {
	case 0: case 1: case 2: case 3: case 8: {
		x = ax - dx * 0.5f;
		y = ws[size_t(a)][1] - dy * 0.5f;
		if (std::fabs(dx) > std::fabs(wrap)) {
			x = ax - wrap * 0.5f;
			if (ax > bx) x -= g.map_width;
			dx = wrap;
		}
		const float m = std::fabs(dx), n = std::fabs(dy);
		size = (m > n ? m : n) * 1.3f;
		break;
	}
	case 4: case 5: case 6: case 7: {
		const int32_t c = style == 5 ? a : b;
		x = ws[size_t(c)][0];
		y = ws[size_t(c)][1];
		if (std::fabs(dx) > std::fabs(wrap)) dx = wrap;
		const float m = std::fabs(dx), n = std::fabs(dy);
		size = m > n ? m : n;
		break;
	}
	default:
		break;
	}
	RectF r;
	r.left = x - size * 0.5f;
	r.right = r.left + size;
	r.top = y - size * 0.5f;
	r.bottom = r.top + size;
	return r;
}

// ConquestGame::map_to_wcoord @789c90: a campaign map point in the battle map's wcoords (`size` across). A point left
// of the square goes round the map once.
void map_to_wcoord(const CtwGame& g, int32_t a, int32_t b, int32_t size, float px, float py, int32_t* ox, int32_t* oy) {
	const RectF r = scenario_map_rect(g, a, b, battle_map_style(g));
	if (px < r.left || r.right <= px || py < r.top || r.bottom <= py) px = px - ((g.map_width + 0.0f) - 0.0f);
	*ox = cvt(((px - r.left) / (r.right - r.left)) * float(size));
	*oy = cvt(((py - r.top) / (r.bottom - r.top)) * float(size));
}

// ConquestGame::find_reinforcement_loc @78a3d0 (read from its disassembly). `to` / `from` the battle's link, `c` the
// army's node; `own_side` (styles 0..3, 8) measures from the attacker's country, else from the target. The army
// marches to its country's point on the battle map (dest) and enters where the line from there, at the angle from
// the reference country to c, meets the map's edge. c == from: it starts on that point. The edges use the width for
// both sides (the original's).
void find_reinforcement_loc(const Game& game, const CtwGame& g, int32_t to, int32_t from, int32_t c, int32_t style,
                            bool own_side, CtwReinforcement& r) {
	if (style < 0 || style > 8) return;  // the original reports "bad map style"
	int32_t ref = to;
	if (style <= 3 || style == 8) ref = own_side ? from : to;
	else if (style == 5) ref = from;
	const auto& ws = g.coords_ws;
	const int32_t dx = cvt((ws[size_t(c)][0] - ws[size_t(ref)][0]) * 100.0f);
	const int32_t dy = cvt((ws[size_t(c)][1] - ws[size_t(ref)][1]) * 100.0f);
	int32_t deg = angle_to_degrees(find_angle(dx, dy));
	if (deg == 0 || deg == 90 || deg == 180 || deg == 270) ++deg;
	const int32_t W = game.world.xs, H = game.world.ys;
	const int32_t diag = cvt(std::sqrt(float(W * W + H * H)));
	int32_t mx = 0, my = 0;
	map_to_wcoord(g, from, to, W, ws[size_t(ref)][0], ws[size_t(ref)][1], &mx, &my);
	if (c == from) {
		r.loc_x = r.dest_x = mx;
		r.loc_y = r.dest_y = my;
		return;
	}
	const int32_t hy = H - my;
	const float rad = float(deg) * 0.017453292f;
	const int32_t cs = cvt(std::cos(rad) * float(diag));
	const int32_t sn = cvt(std::sin(rad) * float(diag));
	const float slope = float(cs) / float(sn);
	const int32_t b = hy - cvt(float(mx) * slope);
	r.dest_x = mx;
	r.dest_y = H - hy;
	if (deg < 90) {
		r.loc_y = 0, r.loc_x = W - 1;
		const int32_t t1 = cvt(float(W - b) / slope), t2 = cvt(float(W) * slope + float(b));
		if (t1 < W) r.loc_x = t1;
		else if (t2 < W) r.loc_y = W - t2;
	} else if (deg < 180) {
		r.loc_x = W - 1, r.loc_y = W - 1;
		const int32_t t1 = cvt(float(-b) / slope), t2 = cvt(float(W) * slope + float(b));
		if (t1 < W) r.loc_x = t1;
		else if (t2 > 0) r.loc_y = W - t2;
	} else if (deg < 270) {
		r.loc_x = 0, r.loc_y = W - 1;
		const int32_t t = cvt(float(-b) / slope);
		if (t > 0) r.loc_x = W - t;
		else if (b > 0) r.loc_y = W - b;
	} else {
		r.loc_x = 0, r.loc_y = 0;
		const int32_t t = cvt(float(W - b) / slope);
		if (t > 0) r.loc_x = t;
		else if (b < W) r.loc_y = W - b;
	}
	// (The original reports a place off the map and keeps it.)
}

bool mutual_allies(const Game& game, int32_t a, int32_t b) {
	return game.leaders[size_t(a)].diplos(b) == 2 && game.leaders[size_t(b)].diplos(a) == 2;
}

// The leader's start point: the original's Setup start position (World +0x90 / +0xac), here its capital's wcoord.
bool start_point(const Game& game, int32_t who, int32_t* wx, int32_t* wy) {
	int32_t c = -1, w = -1;
	find_capital(game, who, &c, &w, -1, -1);
	if (c < 0 || w != who) return false;
	const City& ct = game.cities[size_t(who)][size_t(c)];
	*wx = (ct.x >> 8) / 3, *wy = (ct.y >> 8) / 3;
	return game.world.in_w(*wx, *wy);
}

// LeaderData +0x9c8, set by ConquestGame::build_cities: the land region of the leader's start (-1 none).
int32_t start_region(const Game& game, int32_t who) {
	int32_t x = 0, y = 0;
	if (who < 0 || who > 7 || !start_point(game, who, &x, &y)) return -1;
	return game.world.w(x, y).region;
}

// WorldData::is_enemy_territory @6b2490: the wcoord's territory belongs to a leader who is not `who` nor allied with
// it both ways.
bool is_enemy_territory(const Game& game, int32_t wx, int32_t wy, int32_t who) {
	const int32_t t = game.world.w(wx, wy).who;
	return t >= 0 && t != who && !mutual_allies(game, who, t);
}

// ReinforcementArmy::check_edge @7aa400: the first wcoord of a map edge (1 top, 2 right, 3 bottom, 4 left; x then
// y) in the start region of leader 0 or 1 and not in enemy territory.
bool check_edge(const Game& game, int32_t who, int32_t side, int32_t r0, int32_t r1, int32_t* ox, int32_t* oy) {
	const int32_t W = game.world.xs, H = game.world.ys;
	int32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
	switch (side) {
	case 1: x0 = 0, x1 = W, y0 = 0, y1 = 1; break;
	case 2: x0 = W - 1, x1 = W, y0 = 0, y1 = H; break;
	case 3: x0 = 0, x1 = W, y0 = H - 1, y1 = H; break;
	case 4: x0 = 0, x1 = 1, y0 = 0, y1 = H; break;
	default: return false;
	}
	for (int32_t x = x0; x < x1; ++x)
		for (int32_t y = y0; y < y1; ++y) {
			const WData& d = game.world.w(x, y);
			const bool other_region = d.region != r0 && d.region != r1;
			if (!other_region && !is_enemy_territory(game, x, y, who)) {
				*ox = x, *oy = y;
				return true;
			}
		}
	return false;
}

// The unit an army entry gives a leader: its current upgrade (grafted), stepped back past the gunpowder units for a
// tribe without gunpowder (ConquestLeader +0x340), grafted again.
int32_t army_unit_type(const Game& game, const CtwGame& g, int32_t who, int32_t t) {
	t = get_graft(game, who, current_upgrade(game, who, t));
	const int32_t tribe = game.leaders[size_t(who)].tribe;
	if (tribe >= 0 && tribe < kCtwTribes && g.leaders[size_t(tribe)].no_gunpowder && t >= 0)
		while ((game.type(t).obj_masks & 0x40) && game.type(t).from >= 0) t = game.type(t).from;
	return get_graft(game, who, t);
}

int32_t army_type_index(const Game& game, const std::string& name) {
	return type_index(game, bhs::to_u16(name));
}

}  // namespace

int32_t angle_degrees(uint32_t a) { return angle_to_degrees(a); }

// fast_angle_to_degrees @a28f70: the 256-entry table of angle_to_degrees(i << 24), indexed by the top byte.
int32_t fast_angle_degrees(uint32_t a) { return angle_to_degrees((a >> 24) << 24); }

// ScenarioEditor::add_unit @99c750 without the selection: `num` units of `type` for `who` near (x, y) (units,
// 0x300 a wcoord) within `radius` (<= 0: 0xc00), into `grp` (null: a group of its own). Land units on water come
// in transport barges (the barges join `grp`); aircraft need an airfield or a carrier (not ported).
// Returns the last unit made, -1 when none or when no spot is left.
int32_t ctw_editor_add_unit(Game& game, int32_t who, int32_t type, int32_t x, int32_t y, int32_t num, Group* grp,
                            int32_t radius) {
	if (x < 0 || y < 0 || x >= game.world.tile_xs * 0xc0 || y >= game.world.tile_ys * 0xc0 || num < 0 || type < 0)
		return -1;
	if (!is_unit_type(type)) return -1;
	const int32_t wx = (x >> 8) / 3, wy = (y >> 8) / 3;
	if (!game.world.in_w(wx, wy)) return -1;
	Group local;
	group_clear(local, -1);
	local.id = -1;
	Group& gr = grp ? *grp : local;
	const Type& T = game.type(type);
	if (type_is(T, ptype::kTransportBarge)) return -1;
	if (T.domain == 2 && !(T.unit_flags & utflag::kHelicopter)) {
		// An aircraft: one only (`num` is not read), made at the point and put inside the leader's own nearest base.
		// A missile needs a Missile Silo, a fighter-bomber (TypeData::is 0x134) a Carrier (a unit), the others an
		// Airbase; the base must be active and below its aircraft limit. The plane is in the group, with no push_group
		// and no move. (The original reports a missing or full base as feedback: 0xf4d8 / 0xf4ec / 0xf500 / 0xf514 /
		// 0xf528.)
		const bool missile = (T.obj_masks & 0x8000000) != 0;
		const bool carrier = !missile && type_is(T, ptype::kFighterBomber, false);
		const int32_t base_t = missile ? ptype::kMissileSilo : carrier ? ptype::kCarrier : ptype::kAirbase;
		const int32_t b = carrier ? objects_find_unit(game, x, y, search::kFriendly, who, -1, 0, filter::kBaseType,
		                                              base_t, 0, filter::kAll, 0, 0)
		                          : objects_find_building(game, x, y, search::kFriendly, who, -1, 0, filter::kBaseType,
		                                                  base_t, 0);
		const int32_t bw = game.find_who;
		if (b < 0 || bw != who) return -1;
		const Object* base = game.object(bw, b);
		if (!base) return -1;
		if (!base->is_unit && !(static_cast<const Build*>(base)->flags & objflag::kActive)) return -1;
		if (num_aircraft_here(game, *base) >= num_aircraft_limit(game, *base)) return -1;
		const int32_t o = init_unit(game, who, type, x, y);
		if (o < 0) return o;
		group_add(game, gr, o, who, 0, 0);
		if (Unit* u = game.unit(who, o)) unit_go_inside(game, *u, b, bw);
		return o;
	}
	const WData& d = game.world.w(wx, wy);
	const bool water = (d.flags & wflag::kCoast) || d.land == land::kOcean;
	const bool fits = water ? (T.domain == 1 || T.domain == 2) : (T.domain == 0 || T.domain == 2);
	if (!fits) {
		// A land unit on water, for a leader that can transport (or the editor's semaphore bit 2, never set here):
		// each one comes in its own barge (the current TRANSPORTBARGE, or MERCHANTFLEET for a caravan) placed within
		// 0xc00, the unit inside it. The barges join the group; no push_group, no move (the caller orders them).
		if (T.domain != 0 || leader_can_transport(game, who) == 0) return -1;
		int32_t bt = current_upgrade(game, who, type_is(T, ptype::kCara, false) ? 0x13e : ptype::kTransportBarge);
		if (bt < 0) bt = type_is(T, ptype::kCara, false) ? 0x13e : ptype::kTransportBarge;
		int32_t last = -1;
		for (int32_t k = 0; k < num; ++k) {
			int32_t ox = x, oy = y;
			if (find_nearby_spot(game, game.type(bt), x, y, &ox, &oy, 0, 0xc00, 0, 0x55555555u, kFilterNotMe, -1, -1, 1,
			                     0, -1, 0, -1))
				return -1;
			const int32_t bo = init_unit(game, who, bt, ox, oy);
			if (bo >= 0) group_add(game, gr, bo, who, 0, 0);
			last = init_unit(game, who, type, ox, oy);
			if (last < 0 || bo < 0) continue;
			Unit& u = *game.unit(who, last);
			unit_go_inside(game, u, bo, who);
			if (type_is(*u.ptype, ptype::kCara, false)) {
				Unit& boat = *game.unit(who, bo);
				boat.cara = u.cara;
				if (u.cara >= 0 && size_t(u.cara) < game.caravans[size_t(who)].size())
					game.caravans[size_t(who)][size_t(u.cara)].o = int16_t(bo);
			}
		}
		return last;
	}
	if (radius < 1) radius = 0xc00;
	int32_t last = -1;
	for (int32_t k = 0; k < num; ++k) {
		int32_t ox = x, oy = y;
		if (find_nearby_spot(game, T, x, y, &ox, &oy, 0, radius, 0, 0x55555555u, kFilterNotMe, -1, -1, 1, 0, -1, 0, -1))
			return -1;
		last = init_unit(game, who, type, ox, oy);
		if (last < 0) continue;
		group_add(game, gr, last, who, 0, 0);
		// Domain 2 here is a helicopter (other aircraft took the base path above): clear_orders, a STRAFE with no
		// target nor base (clear_on_land 1, QUEUE_NEW, not explicit), and its first guy 1000 above the ground
		// (TerrainOut::find_tcoord_z @866710 at its point; Guy +0x14 and +0x70).
		if (T.domain == 2) {
			Unit& u = *game.unit(who, last);
			clear_orders(game, u);
			add_strafe_order(game, u, -1, -1, kQueueNew, -1, -1, true, false);
			if (!u.guys.empty()) {
				const int32_t z = find_tcoord_z_at(game, u.x, u.y, 0) + 1000;
				u.guys[0].last_z = z, u.guys[0].z = z;
			}
		}
	}
	if (group_get_num(game, gr) == 0 || last < 0) return last;
	groups_push_group(game, who, local, 0);
	if (const Unit* u = game.unit(who, last))
		group_action_move_to(game, gr, u->x, u->y, kQueueNew, false, 0, 1, 0, -1, -1, 0);
	group_dbg_jump_to_action(game, gr);
	return last;
}

// ConquestGame::setup_reinforcements @789d70.
void ctw_setup_reinforcements(Game& game, CtwGame& g) {
	g.reinforcements.clear();
	g.reinforce_mark = 0;
	if (g.link < 0) return;
	int32_t lo = g.crules->min_arrival_time, hi = g.crules->max_arrival_time;
	std::array<int32_t, 10> times{};
	for (int32_t& t : times) {
		t = g.random.get(lo, hi);
		lo += t, hi += t;
	}
	const CtwNodeLink lk = g.alink(g.link);
	const int32_t att = ctw::master(g, lk.from), def = ctw::master(g, lk.to);
	const int32_t style = battle_map_style(g);
	const bool geometry = g.coords_ws.size() == g.nodes.size();
	std::array<int32_t, 2> used{};
	for (const CtwNodeLink& l : g.nodes[size_t(lk.to)].links) {
		const int32_t j = l.to;
		if (j < 0 || j == lk.from) continue;
		const int32_t m = ctw::master(g, j);
		bool joins = false;
		if (m == att) joins = ctw::has_available_armies(g, j, true);
		else if (m == def) joins = ctw::has_army(g, j) != 0;
		if (!joins) continue;
		CtwReinforcement r;
		r.who = m != g.player_tribe;
		r.time = times[size_t(std::min<int32_t>(used[size_t(r.who)]++, 9))] * 60;
		r.node = j;
		if (geometry) find_reinforcement_loc(game, g, lk.to, lk.from, j, style, m == att, r);
		g.reinforcements.push_back(r);
	}
	// Default styles: wonder 0x211's armies for each battle party holding it (not a barbarian), from the territory
	// that has it (none from the target). From the attacker's own territory they start on the nearest map edge.
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (!st || !st->default_style || !geometry) return;
	for (int32_t k = 0; k < 8; ++k) {
		const Leader& L = game.leaders[size_t(k)];
		if (!(L.flags & leaderflag::kValid)) continue;
		const int32_t t = L.tribe;
		if (t < 0 || t >= kCtwTribes || size_t(t) >= game.rules->tribes.size() || game.rules->tribes[size_t(t)].barbarian)
			continue;
		if (t != def && t != att) continue;
		const auto& wonders = g.leaders[size_t(t)].wonders;
		if (std::find(wonders.begin(), wonders.end(), 0x211) == wonders.end()) continue;
		int32_t n = 0;
		while (n < int32_t(g.nodes.size()) && g.nodes[size_t(n)].wonder != 0x211) ++n;
		if (n >= int32_t(g.nodes.size()) || n == lk.to) continue;  // (the original reads past the nodes when none)
		CtwReinforcement r;
		r.who = k;
		r.time = -1;
		r.node = -1;
		find_reinforcement_loc(game, g, lk.to, lk.from, n, style, t == att, r);
		if (n == lk.from) {
			const int32_t W = game.world.xs, H = game.world.ys;
			const int32_t ex = W - r.loc_x, ey = H - r.loc_y;
			if (r.loc_x < ex && r.loc_x < r.loc_y && r.loc_x < ey) r.loc_x = 0;
			else if (ex < r.loc_x && ex < r.loc_y && ex < ey) r.loc_x = W - 1;
			else if (r.loc_y < r.loc_x && r.loc_y < ex && r.loc_y < ey) r.loc_y = 0;
			else r.loc_y = H - 1;
		}
		g.reinforcements.push_back(r);
	}
}

namespace {

// ReinforcementArmy::place_army @7aa560: the army enters at its place, or on the first map edge (from its own) that
// is in a start region and not enemy territory. Each ARMIES unit (all for a human, else down to the difficulty) is
// made there (radius 0x1800) and the army attacks-to its destination. On the New World and Napoleon maps leaders 0
// and 1 of some tribes get their own units. The player hears of it.
void place_army(Game& game, CtwGame& g, CtwReinforcement& r) {
	const int32_t W = game.world.xs, H = game.world.ys;
	const int32_t who = r.who;
	if (who < 0 || who > 7 || W <= 0 || H <= 0) return;
	int32_t x = std::clamp(r.loc_x, 0, W - 1), y = std::clamp(r.loc_y, 0, H - 1);
	const int32_t r0 = start_region(game, 0), r1 = start_region(game, 1);
	const int32_t reg = game.world.w(x, y).region;
	const bool off_region = reg < 0x40 && reg != r0 && reg != r1;
	if (is_enemy_territory(game, x, y, who) || off_region) {
		int32_t side = 0;
		if (y == 0) side = 1;
		else if (x == 0) side = 4;
		else if (x == W - 1) side = 2;
		else if (y == H - 1) side = 3;
		bool found = false;
		for (int32_t k = 1; k < 5 && !found; ++k) {
			found = check_edge(game, who, side, r0, r1, &x, &y);
			if (!found) side = side + 1 == 5 ? 1 : side + 1;
		}
		if (!found) x = std::clamp(r.loc_x, 0, W - 1), y = std::clamp(r.loc_y, 0, H - 1);
	}
	const Leader& L = game.leaders[size_t(who)];
	const int32_t tribe = L.tribe;
	Group grp;
	group_clear(grp, -1);
	grp.id = -1;
	bool placed = false;
	for (const CtwRules::ArmyUnit& a : g.crules->army_comp) {
		const int32_t base = army_type_index(game, a.type);
		if (base < 0) continue;
		if (!(L.flags & leaderflag::kHuman) && a.min_diff > int32_t(game.info.difficulty)) continue;
		int32_t t = army_unit_type(game, g, who, base);
		if (who < 2) {
			const bool new_world = g.map_id == "The New World", napoleon = g.map_id == "Napoleon";
			int32_t age = -1;  // Game::current_age: the highest age of the valid leaders
			for (const Leader& l : game.leaders)
				if ((l.flags & leaderflag::kValid) && l.age > age) age = l.age;
			const bool third = age == 3;
			if (tribe == 4 && new_world && t == 0x86) t = third ? 0x180 : 0x181;
			else if (tribe == 9 && new_world && t == 0xbc) t = third ? 0xc9 : 0xca;
			else if (tribe == 0xc && napoleon && (t == 0x62 || t == 0xac)) t = 0x17a;
			else if (tribe == 4 && new_world && (t == 0xbf || t == 0xc1)) t = third ? 0xbd : 0xbe;
			else if (tribe == 4 && new_world && t == 0xaa) t = third ? 0xac : 0x63;
		}
		const int32_t o = ctw_editor_add_unit(game, who, t, x * 0x300 + 0x180, y * 0x300 + 0x180, a.num, &grp, 0x1800);
		if (o < 0) continue;  // (the original reports it)
		group_action_move_to(game, grp, r.dest_x * 0x300 + 0x180, r.dest_y * 0x300 + 0x180, kQueueLast, false, 0,
		                     kAttackTo, 0, -1, -1, 0);
		placed = true;
	}
	if (!placed) return;
	game.scen.reinforcements_arrived[size_t(who)] = 1;
	if (L.flags & leaderflag::kHuman) {
		// 0x1331c "Reinforcements from %s have arrived" with the node's name (0xf168 when none), at the place, in the
		// leader's colour, with S_REINFORCEMENTS and the notice when the profile asks.
		GameEvent& e = game_message(game, who, 0x1331c, kMsgNeon, "REINFORCEMENTS", x * 0x300 + 0x180, y * 0x300 + 0x180);
		e.arg = r.node >= 0 && size_t(r.node) < g.nodes.size() ? g.nodes[size_t(r.node)].name : std::string();
	}
}

}  // namespace

// ConquestGame::place_reinforcements @798880 (Game::do_frame, after the scripts): each army not yet placed arrives
// once the tick passes its time; wonder 0x211's armies (time -1) when their leader's civic epoch is
// ctw_wonder_min_civics.
void ctw_place_reinforcements(Game& game, CtwGame& g) {
	if (g.reinforcements.empty() || g.reinforce_mark == int32_t(g.reinforcements.size())) return;
	const int32_t min_civics = constant_offset("ctw_wonder_min_civics") < 0
	                               ? -1
	                               : game.rules->constants.at(uint32_t(constant_offset("ctw_wonder_min_civics")));
	for (CtwReinforcement& r : g.reinforcements) {
		if (r.placed) continue;
		if (r.time < 0) {
			if (r.who < 0 || r.who > 7 || game.leaders[size_t(r.who)].epoch[1] != min_civics) continue;
		} else if (game.tick <= r.time) {
			continue;
		}
		place_army(game, g, r);
		r.placed = 1;
		g.reinforce_mark++;
	}
}

// ConquestGame::build_units @797200, the campaign's part (Setup::build_units, the standard start units, are the
// map's): for leader `who` at its start point (its capital here), the battle parties' start armies (one for the
// attacker, one for a defender with an army there, more with card 5; on a custom map the parties' first comes with
// the map), each the ARMIES units one by one, grouped and formed; the units of its selected bonus cards; the hero
// for the player.
void ctw_build_units(Game& game, CtwGame& g, int32_t who) {
	int32_t sx = 0, sy = 0;
	if (!start_point(game, who, &sx, &sy)) return;  // (start_capital: a start with a capital)
	const int32_t px = sx * 0x300 + 0x180, py = sy * 0x300 + 0x180;
	const Leader& L = game.leaders[size_t(who)];
	const int32_t tribe = L.tribe;
	if (tribe < 0 || tribe >= kCtwTribes) return;
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (g.link >= 0) {
		const CtwNodeLink lk = g.alink(g.link);
		const int32_t att = ctw::master(g, lk.from), def = ctw::master(g, lk.to);
		int32_t& armies = g.battle.start_add_armies[size_t(who & 7)];
		if (tribe == att || (tribe == def && ctw::has_army(g, lk.to))) armies++;
		if (st && st->default_style && def >= 0) {
			for (int32_t k = 0; k < armies; ++k) {
				if ((tribe == att || tribe == def) && st->map_style == 8 && k == 0) continue;
				Group grp;
				group_clear(grp, -1);
				grp.id = -1;
				for (const CtwRules::ArmyUnit& a : g.crules->army_comp) {
					const int32_t base = army_type_index(game, a.type);
					if (base < 0) continue;
					if (!(L.flags & leaderflag::kHuman) && a.min_diff > int32_t(game.info.difficulty)) continue;
					for (int32_t n = 0; n < a.num; ++n) {
						const int32_t t = army_unit_type(game, g, who, base);
						ctw_editor_add_unit(game, who, t, px, py, 1, &grp, -1);
						groups_push_group(game, who, grp, 0);
						group_action_form(game, grp, 0, 0, kQueueNew, 0);
						group_dbg_jump_to_action(game, grp);
					}
				}
			}
		}
	}
	// The selected bonus cards' units (types 0x12..0x25).
	const CtwLeader& CL = g.leaders[size_t(tribe)];
	auto konst = [&game](const char* name) {
		const int off = constant_offset(name);
		return off < 0 ? 0 : game.rules->constants.at(uint32_t(off));
	};
	auto add = [&](int32_t t, int32_t n) { ctw_editor_add_unit(game, who, t, px, py, n, nullptr, -1); };
	for (size_t i = 0; i < CL.bonus_cards.size(); ++i) {
		if (i >= CL.bonus_cards_selected.size() || !CL.bonus_cards_selected[i]) continue;
		const CtwCard& c = CL.bonus_cards[i];
		switch (c.type) {
		case 0x12: add(current_upgrade(game, who, c.tribe), konst("ctw_num_bonus_elephants")); break;
		case 0x13: add(0x168, 1); add(0xe7, konst("ctw_parmenio_cav")); break;
		case 0x14: add(0x169, 1); break;
		case 0x15: add(0x16a, 1); break;
		case 0x16: add(0x16c, 1); break;
		case 0x17:
			add(0x16d, 1);
			add(get_graft(game, who, current_upgrade(game, who, 0xbb)), konst("ctw_spitamenes_archers"));
			break;
		case 0x18: add(0x16f, 1); break;
		case 0x1c: add(current_upgrade(game, who, 0x3a), konst("ctw_num_bonus_spies")); break;
		case 0x21: add(0x32, c.tribe); break;
		case 0x22: add(0x173, 1); break;
		case 0x24: add(0x174, 1); add(0x49, konst("schwarzenberg_commandos")); break;
		case 0x25: add(0x177, 1); break;
		default: break;
		}
	}
	if (g.link >= 0 && st && st->default_style && !st->no_hero && g.hero_type >= 0 && tribe == g.player_tribe)
		add(g.hero_type, 1);
}

}  // namespace ron::sim
