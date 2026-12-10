// Gaia animals: port of re/decomp/herd and re/decomp/flock (Animal, Herd, Herds, Objects::add_flock). Every draw is
// game_random in the original's order.
#include "sim/animals.hpp"

#include <algorithm>

#include "sim/air.hpp"
#include "sim/compass.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/game.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/pathfinder.hpp"
#include "sim/rules.hpp"
#include "sim/rules_xml.hpp"
#include "sim/search.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

bool build_covers_tile(const Build& b, int32_t tx, int32_t ty);  // WallData::covers_tile (construct.cpp)

namespace {

// Gaia TypeIndex values (re/types/typeindex.tsv).
constexpr int32_t kBird = 402, kFlockBird = 403, kHerdHorse = 407, kHerdSheep = 408, kHerdBison = 409,
                  kHerdBear = 410, kHerdFish = 411, kHerdWhale = 412, kHerdPeacock = 413;

// corner_x / corner_y @adc3e0 / @adc3c0: self and the four diagonals (a farm animal's corner of its tile).
constexpr int8_t kCornerX[5] = {0, -1, 1, 1, -1};
constexpr int8_t kCornerY[5] = {0, -1, -1, 1, 1};

int32_t draw(Game& g) { return int32_t(g.rng.get(0, 0xffff)); }

// The C remainder of a draw by a power of two (the compiler's `& 0x8000000m` sequence; draws are never negative).
int32_t draw_mod(Game& g, int32_t n) { return draw(g) % n; }

// Unit::update_z @606590: the unit's tile height, each guy's height at its own spot (0 for ships).
void unit_update_z(Game& g, Unit& u) {
	const int32_t tx = tcoord_of(u.x), ty = tcoord_of(u.y);
	u.z = g.world.in_t(tx, ty) ? find_tcoord_z(g, tx, ty, 1) : 0;
	for (Guy& gy : u.guys) guy_update_z(g, u, gy);
}

// Herds::init_herd @741bb0: the first invalid slot, else a new one.
void init_herd(Game& g, int32_t wx, int32_t wy, int32_t type, int32_t good) {
	size_t i = 0;
	while (i < g.herds.size() && (g.herds[i].flags & 1)) i++;
	if (i == g.herds.size()) g.herds.emplace_back();
	HerdRec& h = g.herds[i];
	h.index = int16_t(i);
	h.x = h.dest_x = wx;
	h.y = h.dest_y = wy;
	h.type = type;
	h.good = good;
	h.flags = 1;
}

// Herd::create_units @7417f0: 1 whale, 3 fish, 4 of the others, on free spots around the herd's wcoord.
void create_units(Game& g, const HerdRec& h) {
	const int32_t n = h.type == kHerdWhale ? 1 : h.type == kHerdFish ? 3 : 4;
	const int32_t cx = h.x * 0x300 + 0x180, cy = h.y * 0x300 + 0x180;
	for (int32_t k = 0; k < n; k++) {
		const int32_t o = init_unit(g, kHerdWho, h.type, cx, cy, -1, -1, -1);
		if (o < 0) return;
		Unit& u = *g.unit(kHerdWho, o);
		int32_t sx = cx, sy = cy;
		find_nearby_spot(g, *u.ptype, cx, cy, &sx, &sy, 0xc0, -1, 0, 0x55555555, kFilterNotMe, u.o, u.who, 0, 0, -1, 0,
		                 -1);
		uint32_t a;
		if (unit_is(g, u, kHerdFish)) a = 0;
		else if (unit_is(g, u, kHerdWhale)) a = 0x80000000u;
		else a = uint32_t(degrees_to_angle(draw(g) % 360));
		unit_set_angle(g, u, a, true);
		unit_set_new_location(g, u, sx, sy, true, true);
		u.doober = h.index;  // +0x86: the herd
	}
}

// Herd::process @741760: the herd's destination steps to a random neighbour wcoord that is open land (no flags
// 0x70, fewer than 8 blocked tcoords).
void herd_process(Game& g, HerdRec& h) {
	const int32_t nx = h.x - 1 + draw(g) % 3;
	const int32_t ny = h.y - 1 + draw(g) % 3;
	const World& w = g.world;
	if (nx < 0 || ny < 0 || nx >= w.xs || ny >= w.ys) return;
	const WData& c = w.w(nx, ny);
	if ((c.flags & 0x70) == 0 && c.blocked < 8) {
		h.dest_x = nx;
		h.dest_y = ny;
	}
}

// Animal::work @5d7330: the current order's job, then (every 16 frames) a herd animal tells its good it was seen.
void animal_work(Game& g, Unit& u) {
	Order* cur = u.front();
	do_job(g, u, cur ? cur->type : kOrderNone, cur);
	if (!u.alive() || u.doober == -1) return;
	if (((int32_t(u.o) + g.frame) & 15) != 0) return;
	if (u.doober < 0 || size_t(u.doober) >= g.herds.size()) return;
	const int32_t good = g.herds[size_t(u.doober)].good;
	if (good == -1 || good < 0 || size_t(good) >= g.goods.size()) return;
	for (int32_t p = 0; p < 8; p++) {
		// The original tests the animal's own leader here (each pass), not p.
		if (!(g.leaders[size_t(u.who)].flags & leaderflag::kValid)) continue;
		if (is_seen(g, floor_div3(u.x >> 7), floor_div3(u.y >> 7), p))
			g.goods[size_t(good)].ever_seen = uint8_t(g.goods[size_t(good)].ever_seen | (1u << p));
	}
}

// Animal::think_farm_animal @5d7700: every 128 frames (staggered by slot and aid) a pen animal steps next to the first
// farmer of its pen (the pen itself when nobody works it), when that spot lies inside the pen.
void think_farm_animal(Game& g, Unit& u) {
	const int32_t aid = u.animal_aid;
	if (((int32_t(u.o) * (aid + 1) + g.frame) & 0x7f) != 0) return;
	if (u.animal_ox < 0 || u.animal_whom < 0) return;  // not attached (the original would read slot -1)
	const Build* pen = g.build(u.animal_whom, u.animal_ox);
	if (!pen) return;
	const int32_t at = build_num_gatherers(g, *pen, true, false) == 0 ? pen->o : pen->gather_down;
	const Object* t = g.object(u.animal_whom, at);
	if (!t) return;
	const int32_t tx = floor_div3(t->x >> 6), ty = floor_div3(t->y >> 6);
	if (!build_covers_tile(*pen, tx, ty)) return;
	const int32_t d = draw(g) & 7;
	const int32_t c = aid >= 0 && aid < 5 ? aid : 0;
	const int32_t px = ((move_x[d + 1] + tx) * 3 + kCornerX[c]) * 0x40 + 0x60;
	const int32_t py = ((move_y[d + 1] + ty) * 3 + kCornerY[c]) * 0x40 + 0x60;
	add_move_order(g, u, px, py, 1, false, kQueueNew, false, -1, -1);
}

}  // namespace

bool is_animal(const Object& ob) { return ob.is_unit && ob.type >= kGaia && ob.type < kEndGaia; }

void herd_init_good(Game& g, int32_t good) {
	// Objects::init_good @653f30: GoodTypeData::is_herd_type, then the herd animal of the good.
	const GoodObj& gd = g.goods[size_t(good)];
	int32_t type;
	switch (gd.type) {
	case 6: type = kHerdFish; break;
	case 0xe: type = kHerdHorse; break;
	case 0x15: type = kHerdBear; break;
	case 0x17: type = kHerdBison; break;
	case 0x19: type = kHerdPeacock; break;
	case 0x1f: type = kHerdWhale; break;
	case 0x21: type = kHerdSheep; break;
	default: return;
	}
	init_herd(g, wcoord_of(gd.x), wcoord_of(gd.y), type, good);
}

void herds_start(Game& g) {
	const size_t n = g.herds.size();
	for (size_t i = 0; i < n && i < g.herds.size(); i++)
		if (g.herds[i].flags & 1) create_units(g, g.herds[i]);
}

void herds_process(Game& g) {
	if ((g.frame & 0x3f) != 0) return;
	const int32_t len = int32_t(g.herds.size());
	const int32_t h = (g.frame >> 6) % std::max(5, len);
	if (h < len && (g.herds[size_t(h)].flags & 1)) herd_process(g, g.herds[size_t(h)]);
}

void animal_process(Game& g, Unit& u) {
	animal_work(g, u);
	if (!u.alive()) return;
	const int32_t squad = u.ptype->squad_size;
	for (int32_t i = 0; i < u.guy_mark && size_t(i) < u.guys.size(); i++) guy_process(g, u, u.guys[size_t(i)]);
	for (int32_t i = squad; size_t(i) < u.guys.size(); i++) guy_process(g, u, u.guys[size_t(i)]);
}

void animal_do_idle(Game& g, Unit& u) {
	unit_set_anim(g, u, kCharDefault, 0, 1);
	u.collide = 0;  // +0x88
	if (u.ptype->domain != 0) return;  // land animals only
	if (u.doober < 0) {
		think_farm_animal(g, u);
		return;
	}
	if (u.guys.empty()) return;
	const Guy& g0 = u.guys[0];
	// At the last frame of its idle animation (the original's cur_anim test that follows is always true).
	if (int32_t(g0.cur_time) != int32_t(g0.end_time) - 1) return;
	if (draw(g) % 10 >= 3) return;
	if (size_t(u.doober) >= g.herds.size()) return;
	const HerdRec& h = g.herds[size_t(u.doober)];
	// A third of the way from the herd's wcoord to its destination.
	const int32_t cx = ((h.dest_x + h.x * 2) * 0x300 + 0x480) / 3;
	const int32_t cy = ((h.dest_y + h.y * 2) * 0x300 + 0x480) / 3;
	if (vector_dist(u.x - cx, u.y - cy) > 0x180) {
		int32_t sx = cx, sy = cy;
		if (find_nearby_spot(g, *u.ptype, cx, cy, &sx, &sy, 0xc0, -1, 0, 0x55555555, kFilterNotMe, u.o, u.who, 0, 0,
		                     -1, 0, -1) == 0)
			add_move_order(g, u, sx, sy, 1, false, kQueueNew, false, -1, -1);
		return;
	}
	// Close enough: graze 1..4 ucoords in a random direction.
	const int32_t d = draw_mod(g, 8);
	const int32_t nx = (draw_mod(g, 4) + 1) * move_x[d + 1] * 0x30 + u.x;
	const int32_t ny = (draw_mod(g, 4) + 1) * move_y[d + 1] * 0x30 + u.y;
	const World& w = g.world;
	if (nx < 0 || ny < 0 || nx >= w.tile_xs * 0xc0 || ny >= w.tile_ys * 0xc0) return;  // WorldData::is_valid
	if (detect_unit_collision(g, u, nx, ny, true, true, 0, false, false) != 0) return;
	add_move_order(g, u, nx, ny, 1, false, kQueueNew, false, -1, -1);
}

void animal_think_bird(Game& g, Unit& u, Order& o, int32_t p2) {
	(void)p2;
	if (u.spell_time >= 0) {
		u.spell_time++;
		if ((g.frame & 7) != 0) return;
	}
	u.mana_burn = 0;
	if (u.type != kBird) return;  // 0x194's branch only reads the order type
	if (o.type != kAirPatrol || o.wp_x.empty()) return;  // UnitOrder +0x8c: the patrol part
	int32_t& px = o.wp_x[0];
	int32_t& py = o.wp_y[0];
	int32_t nx, ny;
	if (u.spell_time < 1) {
		nx = draw(g) % 0x51 - 0x28 + px;
		ny = py - 0x28 + draw(g) % 0x51;
	} else {
		nx = draw(g) % 0xf - 7 + px;
		ny = py - 7 + draw(g) % 0xf;
	}
	if (u.spell_time >= 0) o.oxx = -1, o.whose = -1;  // AirOrder +0x44 / +0x48: no home base (oxx, whose)
	const World& w = g.world;
	auto region_at = [&](int32_t x, int32_t y) { return w.w(floor_div3(x >> 8), floor_div3(y >> 8)).region; };
	if (nx >= 0 && ny >= 0 && nx < w.tile_xs * 0xc0 && ny < w.tile_ys * 0xc0 && region_at(nx, ny) == region_at(px, py)) {
		px = nx;
		py = ny;
	}
	if (u.spell_time <= 0) return;
	const int16_t s = int16_t(u.spell_time + 1);
	u.spell_time = s;
	if (s - 1 <= 0) return;
	const int32_t k = draw(g) % int32_t(s);
	if (k != 100 && k <= 799) return;
	// Time to fly elsewhere: the last of 30 random wcoords of the current region.
	u.spell_time = 0;
	const int32_t reg = region_at(px, py);
	int32_t bx = floor_div3(px >> 8), by = floor_div3(py >> 8);
	const Region& R = g.regions.r[size_t(reg) & 0x7f];
	for (int32_t i = 0; i < 30; i++) {
		const int32_t cnt = R.size;
		const int32_t j = cnt - 1 < 1 ? 0 : draw(g) % cnt;
		const WCoord wc = size_t(j) < R.coords.size() ? R.coords[size_t(j)] : WCoord{bx, by};
		int32_t weight = draw(g) % 0x32 + 1;
		const uint16_t f = w.w(wc.x, wc.y).flags;
		if (f & 0x20) weight *= 3;
		if (f & 0x10) weight *= 2;
		if (weight > -1) bx = wc.x, by = wc.y;  // always: the weight is never used
	}
	px = bx * 0x300 + 0x180;
	py = by * 0x300 + 0x180;
}

bool animal_is_seen(const Game& g, const Unit& u, int32_t who) {
	if (g.info.reveal_map == 3) return true;
	const int32_t fx = floor_div3(u.x >> 7), fy = floor_div3(u.y >> 7);
	if (u.doober == -1) {
		if (who < 0 || u.animal_ox < 0) return was_seen(g, fx, fy, who);
		const Object* pen = g.object(u.animal_whom, u.animal_ox);
		return pen ? object_is_seen(g, *pen, who, false) : false;
	}
	if (u.doober >= 0 && size_t(u.doober) < g.herds.size()) {
		const int32_t good = g.herds[size_t(u.doober)].good;
		if (good >= 0 && size_t(good) < g.goods.size()) {
			const GoodObj& gd = g.goods[size_t(good)];
			if (who >= 0 && (gd.ever_seen & (1u << (uint32_t(who) & 31)))) return true;
			if (gd.type == 6 || gd.type == 0x1f || who < 0) return was_really_seen(g, fx, fy, who);
		}
	}
	if (has_tribe_bonus(g, who, 9) || has_tribe_bonus(g, who, 4)) return was_seen(g, fx, fy, who);
	return was_really_seen(g, fx, fy, who);
}

void add_flock(Game& g, int32_t tx, int32_t ty, int32_t who, int32_t n) {
	if (who >= 0 && (g.leaders[size_t(who)].flags & leaderflag::kValid)) {
		Leader& l = g.leaders[size_t(who)];
		if (g.frame < l.flock_frame + 0xe1) return;
		l.flock_frame = g.frame;
	}
	const World& w = g.world;
	auto clampx = [&](int32_t v) { return std::min(std::max(v, 0), w.xs - 1); };
	auto clampy = [&](int32_t v) { return std::min(std::max(v, 0), w.ys - 1); };
	// The flight path (wcoords): the start, a neighbour, a wcoord near that, and a land wcoord around it.
	std::vector<WCoord> pts;
	const int32_t x0 = tx >> 2, y0 = ty >> 2;
	pts.push_back({x0, y0});
	int32_t x1 = x0 - 1 + draw(g) % 3;
	const int32_t y1r = draw(g);
	x1 = std::max(x1, 0);
	int32_t y1 = std::max(y0 + y1r % 3 - 1, 0);
	x1 = std::min(x1, w.xs - 1);
	y1 = std::min(y1, w.ys - 1);
	pts.push_back({x1, y1});
	int32_t x2 = x1 + draw(g) % 5 - 2;
	int32_t y2 = y1 + draw(g) % 5 - 2;
	x2 = clampx(x2), y2 = clampy(y2);
	pts.push_back({x2, y2});
	const Circles& C = circles();
	const int32_t r3 = C.radius[3];
	int32_t i = r3 - 1 < 1 ? 0 : draw(g) % r3;
	WCoord last{x0, y0};
	for (; i < C.radius[8]; i++) {
		const int32_t cx = C.x[size_t(i)] + x2, cy = C.y[size_t(i)] + y2;
		if (cx >= 0 && cy >= 0 && cx < w.xs && cy < w.ys && (w.w(cx, cy).flags & 0x20)) {
			last = {cx, cy};
			break;
		}
	}
	pts.push_back(last);
	uint32_t a = uint32_t(draw(g) % 12) * 0x15555555u;
	for (int32_t k = 0; k < n; k++) {
		const int32_t o = init_unit(g, kGaiaWho, kFlockBird, tx * 0xc0 + 0x60, ty * 0xc0 + 0x60, -1, -1, -1);
		if (o < 0) continue;
		Unit& u = *g.unit(kGaiaWho, o);
		unit_set_angle(g, u, a, true);
		a += uint32_t(draw(g) % 5 + 3) * 0xb60b60u;
		unit_update_z(g, u);
		if (!u.guys.empty()) {
			Guy& g0 = u.guys[0];
			g0.last_z = g0.z;
			g0.z += 200;
		}
		// One AIR_ATTACK_GROUND per point, each put in front: the birds fly the path backwards.
		for (const WCoord& p : pts) {
			const int32_t ry = draw(g) & 0x1ff;
			const int32_t rx = draw(g) & 0x1ff;
			Order ord;
			ord.type = kAirAttackGround;
			ord.x = p.x * 0x300 + 0x80 + rx;
			ord.y = p.y * 0x300 + 0x80 + ry;
			ord.ox = ord.whom = -1;
			ord.oxx = ord.whose = -1;  // no home base
			ord.timer = 0x640;         // cruising altitude
			ord.loaded = 0;
			u.orders.push_front(ord);
			update_action(g, u);
		}
	}
}

}  // namespace ron::sim
