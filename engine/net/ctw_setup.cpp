#include "net/ctw_setup.hpp"

#include <algorithm>
#include <string>

#include "mapgen/mapgen.hpp"
#include "sim/ctw_game.hpp"
#include "sim/rules.hpp"

namespace ron::net {

namespace {

// ".\conquest\Alexander\granicus.scx" -> "conquest/Alexander/granicus.scx" (install-relative).
std::string install_path(std::string p) {
	std::replace(p.begin(), p.end(), '\\', '/');
	while (p.rfind("./", 0) == 0) p.erase(0, 2);
	return p;
}

// rules.xml mapsizes: the side in wcoords of setting `i` (Small when the battle keeps the game's setting).
int map_side(const sim::CtwGame& g, int32_t i) {
	if (i < 0) i = 2;
	const sim::CategoryList* cl = g.rules ? g.rules->category_list("map_sizes") : nullptr;
	if (cl && size_t(i) < cl->items.size() && cl->items[size_t(i)].data[0] > 0) return cl->items[size_t(i)].data[0];
	const std::vector<mapgen::Size> s = mapgen::sizes();
	return s[size_t(std::min<int32_t>(i, int32_t(s.size()) - 1))].wcoords;
}

}  // namespace

Setup ctw_battle_setup(const sim::CtwGame& g) {
	const sim::CtwBattle& b = g.battle;
	const sim::CtwBattleStyle* st = sim::ctw_battle_style(g);
	Setup s;
	s.seed = g.seed;
	s.difficulty = b.difficulty;
	// build_conquest_game runs setup_scenario_diplo unless the style is a custom map of its own (map_style 8, not
	// default): such a scenario keeps its diplomacy.
	const bool custom = st && st->map_style == 8 && !st->custom_map.empty();
	const bool diplo = !custom || st->default_style != 0;
	if (custom) {
		s.scenario = install_path(st->custom_map);
	} else {
		mapgen::Params p;
		const bool sea = b.link >= 0 && g.alink(b.link).sea != 0;
		p.style = sea ? "CONQUESTMAPSEA" : "CONQUESTMAP";
		p.size = map_side(g, b.map_size);
		p.seed = g.seed;  // Map::new_map(seed): the campaign's
		p.players = std::clamp(int(b.players.size()), 1, 8);
		for (const sim::CtwBattlePlayer& q : b.players) p.teams.push_back(q.team);
		p.start_town = b.starting_town >= 0 ? b.starting_town : 2;
		if (b.tileset >= 0 && size_t(b.tileset) < g.tileset_names.size()) p.tileset = g.tileset_names[size_t(b.tileset)];
		s.scenario = mapgen::encode(p);
	}
	for (size_t k = 0; k < b.players.size(); ++k) {
		const sim::CtwBattlePlayer& q = b.players[k];
		Setup::Player pl;
		pl.who = int32_t(k);
		pl.peer = k == 0 ? 0 : -1;
		pl.tribe = q.barbarian ? b.barbarian_tribe : q.tribe;
		pl.team = diplo ? q.team : -1;
		pl.difficulty = k == 0 ? -1 : b.difficulty;
		s.players.push_back(pl);
	}
	Setup::Options& o = s.options;
	o.resources = b.starting_resources;
	o.reveal = b.reveal_map;
	o.rush = b.rush_rules;
	o.start_age = b.starting_technology;
	o.end_age = b.ending_technology > 0 ? b.ending_technology - 1 : 0;  // apply_options: end_tech = end_age + 1
	o.elimination = b.elimination;
	o.victory = b.victory;
	o.wonderwin = b.wonderwin;
	o.popwin = b.popwin;
	return s;
}

void ctw_apply_battle_header(ron::Scenario& sc, const sim::CtwGame& g) {
	const sim::CtwBattle& b = g.battle;
	sc.has_settings = true;
	sc.team_style = b.team_style;
	sc.game_rules = b.game_rules;
	sc.start_tech = b.starting_technology;
	sc.end_tech = b.ending_technology;
	sc.early_info = false;
	if (b.score_goal >= 0) sc.score_goal = b.score_goal;
	if (b.time_limit >= 0) sc.time_limit = b.time_limit;
	if (b.econwin >= 0) sc.econwin = b.econwin;
	// setup_scenario_rules: the style's runtime script takes GameInfo.scenario_script, so a custom map's own script
	// is not loaded.
	const sim::CtwBattleStyle* st = sim::ctw_battle_style(g);
	if (st && !st->runtime_script.empty()) sc.scenario_flags &= ~1u;
}

}  // namespace ron::net
