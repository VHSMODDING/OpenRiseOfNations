// Conquer the World: the campaign's layer on a battle's tactical game and the reading of its outcome
// (docs/ctw-spec.md sections 4.5, 4.6).
#include "sim/ctw_tactical.hpp"

#include <algorithm>
#include <string>

#include "script/bhs_vm.hpp"
#include "sim/ai.hpp"
#include "sim/game.hpp"
#include "sim/production.hpp"
#include "sim/script_host.hpp"
#include "sim/territory.hpp"

namespace ron::sim {

namespace {

// ".\conquest\scripts\battlebonus.bhs" -> "conquest/scripts/battlebonus.bhs".
std::string install_path(std::string p) {
	std::replace(p.begin(), p.end(), '\\', '/');
	while (p.rfind("./", 0) == 0) p.erase(0, 2);
	return p;
}

// String::get_file then the extension cut: the name of the script a file defines.
std::string script_name(const std::string& path) {
	std::string f = install_path(path);
	const size_t slash = f.find_last_of('/');
	if (slash != std::string::npos) f = f.substr(slash + 1);
	const size_t dot = f.find_last_of('.');
	if (dot != std::string::npos) f.resize(dot);
	return f;
}

bool valid(const Game& game, int32_t who) {
	return (game.leaders[size_t(who)].flags & leaderflag::kValid) != 0;
}

bool mutual_allies(const Game& game, int32_t a, int32_t b) {
	return game.leaders[size_t(a)].diplos(b) == 2 && game.leaders[size_t(b)].diplos(a) == 2;
}

}  // namespace

void ctw_begin_battle(Game& game, CtwGame& g) {
	game.ctw = true;
	game.ctw_campaign = &g;
}

void ctw_build_battle(Game& game, CtwGame& g) {
	ctw_begin_battle(game, g);
	const CtwBattle& b = g.battle;
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (b.time_limit == 8 && b.custom_time_limit > 0) game.scen.custom_time_limit = b.custom_time_limit;

	// build_conquest_game: a leader holding card 0x1b makes every leader not allied with it both ways lose the WMD
	// techs 0x26f..0x274 (and sets their flags2 0x800). LeaderData +8 is the leader's own index.
	for (int32_t u = 0; u < 8; ++u) {
		if (!game.ctw || game.leaders[size_t(u)].num_bonus_cards[0x1b] == 0) continue;
		for (int32_t k = 0; k < 8; ++k) {
			if (k == u || mutual_allies(game, k, u)) continue;
			game.leaders[size_t(k)].flags2 |= 0x800;
			for (int32_t t = 0x26f; t < 0x275; ++t) lose_tech(game, k, t);
		}
	}
	// (Card 0x19 then shows each non-allied leader's buildings that its spell 0x9fc can target: not ported.)

	if (st && st->reveal_buildings)
		for (int32_t who = 0; who < 8; ++who)
			if (valid(game, who)) explored_show_buildings(game, who);

	if (!game.scripts) return;
	ScriptHost& h = *game.scripts;
	ctw_install_battle_natives(h.rt, g);
	// setup_scenario_rules: the style's runtime script is the game's scenario script (GameInfo.scenario_script).
	if (st && !st->runtime_script.empty()) {
		std::string err;
		if (h.compile(install_path(st->runtime_script), &err)) h.scenario_script = bhs::to_u16(script_name(st->runtime_script));
		else g.warnings.push_back("ctw: runtime script " + st->runtime_script + ": " + err);
	}
	// Setup::build_game: get_setup_script compiled and run once, then World::compute_all_territory.
	if (st && !st->setup_script.empty()) {
		std::string err;
		if (h.compile(install_path(st->setup_script), &err)) {
			h.run(bhs::to_u16(script_name(st->setup_script)), {});
			compute_all_territory(game);
		} else {
			g.warnings.push_back("ctw: setup script " + st->setup_script + ": " + err);
		}
	}
}

CtwBattleResult ctw_read_battle(Game& game, const CtwGame& g) {
	CtwBattleResult r;
	const Leader& p = game.leaders[0];
	r.victory = (p.flags & leaderflag::kVictory) != 0 || (p.flags2 & leaderflag2::kVictoryFlag) != 0;
	r.ticks = game.tick;
	r.armageddon = get_armageddon(game) <= game.armageddon;
	r.player_defeat_type = p.defeat_type;
	// ConquestStyle::get_bonus_amt @7a9240: the bonus script's `int name(ref string text)`, -1 without one.
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (st && !st->bonus_script.empty() && game.scripts) {
		ScriptHost& h = *game.scripts;
		std::string err;
		if (h.compile(install_path(st->bonus_script), &err)) {
			bhs::VP text = bhs::make_string(bhs::U16(), bhs::SC_VAR);
			if (h.run(bhs::to_u16(script_name(st->bonus_script)), {text}) == bhs::Runtime::kOk) {
				r.bonus_amt = h.rt.ret_int();
				r.bonus_text = bhs::to_utf8(bhs::value_string(text.get()));
			}
		}
	}
	return r;
}

}  // namespace ron::sim
