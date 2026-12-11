// The tactical game of a Conquer the World battle (ConquestGame::build_conquest_game, docs/ctw-spec.md section 4.5):
// the battle that ctw_setup_battle described (CtwGame::battle) as a skirmish setup, so that every front end loads
// it like any other game (apply_setup, apply_game_options, Game::load), then sim::ctw_build_battle adds the
// campaign's layer.
#pragma once

#include <cstdint>
#include <vector>

#include "assets/scenario.hpp"
#include "net/lan.hpp"

namespace ron::sim {
class CtwGame;
}

namespace ron::net {

// The scenario and players of g.battle. The map is the style's custom map (map_style 8, an install .scx), else one
// of ours from mapstyles CONQUESTMAP (CONQUESTMAPSEA across the sea) with the territory's tileset: the game builds it
// with Map::new_map, which is not ported (a documented approximation). Slot k of the battle is scenario player k;
// peer 0 plays slot 0.
Setup ctw_battle_setup(const sim::CtwGame& g);

// The header settings a Setup does not carry (setup_scenario_rules / set_game_rules): team style, game rules, score
// goal, time limit, economic victory. Call after apply_setup, before Game::load.
void ctw_apply_battle_header(ron::Scenario& sc, const sim::CtwGame& g);

}  // namespace ron::net
