// Nuclear strikes: see nuke.hpp.
#include "sim/nuke.hpp"

#include <algorithm>

#include "sim/ai.hpp"
#include "sim/combat.hpp"
#include "sim/compass.hpp"
#include "sim/game.hpp"
#include "sim/trig.hpp"

namespace ron::sim {

namespace {

bool damaged_before(const NukeBlast& n, int32_t who, int32_t o) {
	for (const auto& [w, x] : n.damaged)
		if (w == who && x == o) return true;
	return false;
}

// The owner of the blast centre's W-cell (-1 none).
int32_t ground_owner(const Game& g, const NukeBlast& n) {
	const int32_t wx = wcoord_of(n.x), wy = wcoord_of(n.y);
	return g.world.in_w(wx, wy) ? g.world.w(wx, wy).who : -1;
}

// A computer leader whose land was hit and is not yet at war with the shooter declares war.
void provoke(Game& g, const NukeBlast& n, int32_t victim) {
	if (!war_allowed(g) || victim == n.who || victim < 0 || victim >= kNumLeaders) return;
	const Leader& L = g.leaders[size_t(victim)];
	if ((L.flags & leaderflag::kHuman) || ground_owner(g, n) != victim || is_enemy(g, victim, n.who)) return;
	leader_action_declare(g, victim, n.who, 0, 1, 0);
}

// The octagonal distance of Nuke::do_damage (max + min^2 / (2 max)).
int32_t oct_dist(int32_t a, int32_t b) {
	if (b < a) std::swap(a, b);
	if (b == 0) return 0;
	return b < 60000 ? (a * a) / (b * 2) + b : (a + b * 2) >> 1;
}

}  // namespace

void nuke_add(Game& g, int32_t x, int32_t y, int32_t r0, int32_t r1, int32_t who, int32_t o) {
	NukeBlast n;
	n.x = x, n.y = y, n.r0 = r0, n.r1 = std::max(1, r1), n.start = g.frame, n.who = who, n.o = o;
	g.nukes.push_back(std::move(n));
	GameEvent e;  // event 21: the impact, for NukeOut (mushroom cloud, rings, scorched earth)
	e.frame = g.frame, e.kind = 21, e.who = who, e.value = std::max(1, r1), e.x = x, e.y = y;
	g.events.push_back(e);
}

void nuke_do_damage(Game& g) {
	auto& v = g.nukes;
	for (size_t i = 0; i < v.size();) {
		if (g.frame < v[i].start || v[i].start + kNukeFrames + 0x140 <= g.frame) {
			v[i] = std::move(v.back());  // swap-remove, as the original
			v.pop_back();
		} else {
			i++;
		}
	}
	for (size_t i = 0; i < v.size(); i++) {
		NukeBlast& n = v[i];
		const int32_t el = g.frame - n.start;
		if (el == kNukeFrames && g.info.starting_resources != 8 && g.info.num_nations > 1) g.armageddon++;
		if (el < 0 || el >= kNukeSpreadDelay + kNukeSpreadTime) continue;
		const float f = el < kNukeSpreadDelay ? 0.0f : float(el - kNukeSpreadDelay) / float(kNukeSpreadTime);
		const int32_t R = int32_t(float(n.r1) * f + (1.0f - f) * float(n.r0));
		Object* att = n.who >= 0 && n.o >= 0 ? g.object(n.who, n.o) : nullptr;
		if (!att) continue;
		// Units within R (not other nukes).
		for (int32_t w = 0; w < kNumLeaders; w++) {
			for (const auto& c : g.objects[size_t(w)].units) {
				if (!c || !c->alive() || !c->on_map() || c->type == 0x13b) continue;
				if (damaged_before(n, w, c->o)) continue;
				const int32_t d = std::max(0, vector_dist(c->x - n.x, c->y - n.y));
				if (d > R) continue;
				const int32_t pct = 0x100 - (d << 8) / n.r1;
				if (pct <= 0) continue;
				do_damage(g, *att, c->o, w, find_angle(1, -1), 1, -1, pct, true, false);
				n.damaged.emplace_back(w, c->o);
				provoke(g, n, w);
			}
		}
		// Buildings on the W-cells around the centre (box distance to the footprint).
		const int32_t rr = std::min(R / 8 + 1, 10);
		const int32_t cells = std::min(kMoveRadius[rr], kNumMoves - 1);
		const int32_t wcx = wcoord_of(n.x), wcy = wcoord_of(n.y);
		for (int32_t k = 0; k <= cells; k++) {
			const int32_t wx = wcx + move_x[k], wy = wcy + move_y[k];
			if (!g.world.in_w(wx, wy)) continue;
			int32_t o = g.world.w(wx, wy).down, ow = g.world.w(wx, wy).down_who;
			for (int guard = 0; o >= 0 && guard < 4096; guard++) {
				Object* X = g.object(ow, o);
				if (!X) break;
				const int32_t xo = o, xw = ow;
				o = X->down, ow = X->down_who;
				if (X->is_unit || !X->alive() || xw >= kNumLeaders || damaged_before(n, xw, xo)) continue;
				const int32_t dx = std::max(0, iabs(n.x - X->x) - X->ptype->x_size * 0x60);
				const int32_t dy = std::max(0, iabs(n.y - X->y) - X->ptype->y_size * 0x60);
				const int32_t d = oct_dist(dx, dy);
				if (d >= R) continue;
				const int32_t pct = 0x100 - (d << 8) / n.r1;
				if (pct < 0) continue;
				do_damage(g, *att, xo, xw, find_angle(0, -1), 0, -1, pct, true, false);
				n.damaged.emplace_back(xw, xo);
				provoke(g, n, xw);  // TODO(rush rules): no war declaration before the rush-rules age
			}
		}
	}
}

}  // namespace ron::sim
