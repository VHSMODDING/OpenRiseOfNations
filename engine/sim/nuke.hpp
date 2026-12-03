// Nuclear strikes (re/decomp/nuke, local): Nuke::add_nuke @92ba30, Nuke::do_damage @92bc80, called from
// Ammo::do_damage @678060 when a nuke's warhead lands and every frame from Objects::inc_time. The blast front grows
// from 100 to the nuke's SPLASH * 0xc0 over NukeOut's spread time (delay 10, 30 frames); each object takes damage once,
// scaled 0x100 - 256 * dist / end radius. Armageddon counts the blast 110 frames ("Nuke Frames") after impact.
// The mushroom cloud, scorch and terraforming (NukeOut, TerrainOut::terraform_for_nuke) are presentation.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace ron::sim {

class Game;

struct NukeBlast {
	int32_t x = 0, y = 0, r0 = 0, r1 = 0, start = 0, who = -1, o = -1;
	std::vector<std::pair<int32_t, int32_t>> damaged;  // (who, o): Nuke::been_damaged_before
};

constexpr int32_t kNukeSpreadDelay = 10, kNukeSpreadTime = 30, kNukeFrames = 0x6e;

void nuke_add(Game& g, int32_t x, int32_t y, int32_t r0, int32_t r1, int32_t who, int32_t o);
void nuke_do_damage(Game& g);

}  // namespace ron::sim
