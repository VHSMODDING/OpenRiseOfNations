// The skirmish setup applied to a scenario before Game::load. Shared by every front end so that all LAN peers (macOS
// Metal, SDL2 / OpenGL on Windows, Linux or macOS) turn the same file into the same game.
#pragma once

#include <cstdint>
#include <vector>

#include "assets/scenario.hpp"
#include "net/lan.hpp"
#include "sim/view.hpp"

namespace ron::sim {
class Game;
}

namespace ron::net {

// Applies `st` to the scenario players (human / computer, nation, difficulty, teams as diplomacy) and returns the seat of
// each peer. Without per-player settings: peer 0 takes the first human seat, peer i the i-th computer seat.
std::vector<int32_t> apply_setup(ron::Scenario& sc, const Setup& st, int peers);

// The options that live in GameInfo rather than in the scenario (technology cost, resource setting): call on the new
// Game before Game::load.
void apply_game_options(sim::Game& g, const Setup& st);

// The state checksum LAN peers compare every turn: the frame, the random seed, every live unit's slot, type and place
// (`v` = sim::make_view(g) of the current frame).
uint32_t state_checksum(const sim::Game& g, const sim::GameView& v);

}  // namespace ron::net
