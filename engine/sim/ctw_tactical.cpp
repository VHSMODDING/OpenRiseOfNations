// Conquer the World: the campaign's layer on a battle's tactical game and the reading of its outcome
// (docs/ctw-spec.md sections 4.5, 4.6).
#include "sim/ctw_tactical.hpp"

#include <algorithm>
#include <string>

#include "script/bhs_vm.hpp"
#include "sim/ai.hpp"
#include "sim/ctw_internal.hpp"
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

// setup_scenario_bonuses @78be90, the cards part. Every computer leader's campaign tribe picks its tactical cards
// (select_tactical_cards, campaign Random): the battle's parties select them for a default style (but against the
// player on the easy levels), the others clear them. The player's cards are those of the card window
// (bonus_cards_selected). Each selected card whose type has data[1] counts in num_bonus_cards; its effect (the 38
// cases: Eureka techs, rate bonuses, units...) is not ported yet.
void scenario_bonuses(Game& game, CtwGame& g, int32_t who) {
	if (g.link < 0) return;
	const int32_t t = game.leaders[size_t(who)].tribe;  // LeaderData +0xc
	if (t < 0 || t >= kCtwTribes) return;
	const CtwNodeLink lk = g.alink(g.link);
	const int32_t to_m = ctw::master(g, lk.to), from_m = ctw::master(g, lk.from);
	const int32_t opponent = t == to_m ? from_m : to_m;
	if (t != g.player_tribe) {
		const CtwBattleStyle* st = ctw_battle_style(g);
		bool select = false;
		if (t == to_m || t == from_m)
			select = st && st->default_style != 0 && !(g.difficulty < 2 && opponent == g.player_tribe);
		ctw::select_tactical_cards(g, t, select, lk.to, false, g.link);
		if (!select) return;
	}
	const CtwLeader& L = g.leaders[size_t(t)];
	for (size_t i = 0; i < L.bonus_cards.size(); ++i) {
		if (i >= L.bonus_cards_selected.size() || !L.bonus_cards_selected[i]) continue;
		const int32_t type = L.bonus_cards[i].type;
		if (type < 0 || type >= int32_t(game.leaders[size_t(who)].num_bonus_cards.size())) continue;
		if (ctw::card_data(g, type, 1) != 0) game.leaders[size_t(who)].num_bonus_cards[size_t(type)]++;
	}
}

// setup_scenario_rares @78ca60: a default style (on a custom map, leaders 0..5 only) gives each leader the rare
// resources of its campaign tribe, and of its colonies unless blockaded, unless an enemy holds card 4.
void scenario_rares(Game& game, const CtwGame& g, int32_t who) {
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (!st || st->default_style == 0 || (st->map_style == 8 && who >= 6)) return;
	const int32_t t = game.leaders[size_t(who)].tribe;
	if (t < 0 || t >= kCtwTribes) return;
	const CtwLeader& L = g.leaders[size_t(t)];
	if (L.no_strat_resources) return;
	for (int32_t k = 0; k < 8; ++k)
		if (valid(game, k) && game.ctw && game.leaders[size_t(k)].num_bonus_cards[4] != 0 && k != who &&
		    !mutual_allies(game, k, who))
			return;
	auto give = [&](int32_t r) {
		if (type_avail(game, who, r, 1) == 0) return;
		const int32_t bit = r - 6;
		if (bit >= 0 && bit < 64) game.leaders[size_t(who)].rare_conquest[size_t(bit >> 3)] |= uint8_t(1u << (bit & 7));
	};
	for (int32_t r : L.rare_resources) give(r);
	if (L.colony_blockade == 0)
		for (const CtwColonyState& c : g.colonies)
			if (c.owner == t)
				for (int32_t r : c.rares) give(r);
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
	// (setup_scenario_diplo is the Setup's teams: net::ctw_battle_setup.)
	for (int32_t who = 0; who < 8; ++who)
		if (valid(game, who)) scenario_bonuses(game, g, who);
	for (int32_t who = 0; who < 8; ++who)
		if (valid(game, who)) scenario_rares(game, g, who);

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
	ctw_setup_reinforcements(g);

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
