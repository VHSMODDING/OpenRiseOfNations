// Conquer the World: the campaign's layer on the tactical game of a battle (ConquestGame::build_conquest_game after
// the map, Setup::build_game's CtW steps) and the reading of its outcome (docs/ctw-spec.md sections 4.5, 4.6).
// The front end builds the game from net::ctw_battle_setup, then:
//   ctw_battle_rules + start_game -> ctw_begin_battle (before Game::load) -> Game::load -> script_host_load -> ctw_build_battle -> frames ...
//   -> ctw_read_battle -> ctw_battle_finished (sim/ctw_game.hpp).
#pragma once

#include "sim/ctw_game.hpp"

namespace ron::bhs {
class Runtime;
}

namespace ron::sim {

class Game;

// Tribe::set_barbarian for the battle's barbarian slots (ConquestGame::setup_scenario), on the rules the front end
// passes to Game::load, before sim::start_game grafts them: the tribe becomes a barbarian, with the continent's
// nation file (TRIBES/<barbarian_file>, else TRIBES/BARBARIANS.xml): its art continents and its name. The original
// changes the global tribes list and never restores it; here each battle starts from its own copy.
void ctw_battle_rules(Rules& rules, const CtwGame& g);

// The semaphore's CtW bit and GameAccess::conquest_game (script_host_load compiles general_powers.bhs for CtW).
void ctw_begin_battle(Game& game, CtwGame& g);

// After Game::load and script_host_load:
// - the custom time limit;
// - the leaders' cards that act on their enemies: the WMD techs 0x26f..0x274 lost (card 0x1b) and the enemy
//   buildings infiltrated (card 0x19), after setup_scenario_bonuses (the cards' effects) and the campaign rares;
// - reveal_buildings;
// - the battle host's ctw_* natives on the campaign;
// - the style's runtime script as the scenario script, its setup script run once, then compute_all_territory.
void ctw_build_battle(Game& game, CtwGame& g);

// ScenarioFuncSet's functions on ConquestGame in another script host (ctw_script.cpp): the host's own builtins
// stay, but for its campaign stubs.
void ctw_install_battle_natives(ron::bhs::Runtime& rt, CtwGame& g);

// What process_results reads from the game (player 0 is the campaign's player):
// - victory: info.player[0].flags & 0x100, here the leader's victory flags;
// - ticks;
// - armageddon (Game::get_armageddon <= Game::armageddon);
// - leader 0's defeat_type;
// - the style's bonus script (get_bonus_amt), run in the battle's host.
// Not read yet: the wonders destroyed and the cities tied to territories.
CtwBattleResult ctw_read_battle(Game& game, const CtwGame& g);

}  // namespace ron::sim
