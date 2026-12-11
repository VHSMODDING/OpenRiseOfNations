// Conquer the World battles, the strategic side (docs/ctw-spec.md section 4): the battle styles (ConquestStyles),
// the pick of a style for an attack and the GameInfo of the tactical game (ConquestGame::setup_scenario).
#include <algorithm>
#include <array>
#include <cctype>

#include "sim/ctw_internal.hpp"

namespace ron::sim {
namespace ctw {
namespace {

std::string lower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}
ustr W(const std::string& s) { return decode_utf8(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

// XMLElement::get_attrib on a style (names are case-insensitive).
const std::string* attr(const CtwStyle& s, const std::string& name) {
	for (const auto& [k, v] : s.attrs)
		if (lower(k) == name) return &v;
	return nullptr;
}
std::string attr_str(const CtwStyle& s, const std::string& name) {
	const std::string* v = attr(s, name);
	return v ? *v : std::string();
}
int32_t attr_num(const CtwStyle& s, const std::string& name, int32_t def) {
	const std::string* v = attr(s, name);
	if (!v || v->empty()) return def;
	return int32_t(std::strtol(v->c_str(), nullptr, 10));
}
// A rules.xml list named by its id (the attribute is the list's name, lower case, '_' for ' ').
int32_t list_key(const CtwGame& g, const char* var, const std::string& value) {
	const CategoryList* l = g.rules->category_list(var);
	return l ? l->find_key(W(value)) : -1;
}
std::string replace_num0(std::string s, int32_t v) {
	const std::string key = "$NUM0";
	for (size_t p; (p = s.find(key)) != std::string::npos;) s.replace(p, key.size(), std::to_string(v));
	return s;
}

CtwBattleStyle make_style(const CtwGame& g, const CtwStyle& x) {
	CtwBattleStyle s;
	auto cat = [&](const char* var, const char* name, int32_t& out, int32_t unset) {
		const std::string v = attr_str(x, name);
		out = v.empty() ? unset : list_key(g, var, v);
	};
	cat("eliminations", "eliminations", s.elimination, -1);
	cat("victories", "victories", s.victory, -1);
	cat("team_styles", "gamestyles", s.team_style, 1);
	{
		const std::string v = attr_str(x, "rushrules");
		if (v.empty()) s.rush_rule = -1;
		else if (v.find('?') != std::string::npos) s.rush_rule = const_cast<CtwGame&>(g).random.get(0xb, 0xd);
		else s.rush_rule = list_key(g, "rush_rules", v);
	}
	cat("starting_resources", "startingresources", s.starting_resource, -1);
	cat("game_rules", "gamerules", s.game_rule, -1);
	cat("reveal_maps", "revealmaps", s.reveal_map, -1);
	s.reveal_buildings = attr_num(x, "reveal_buildings", 0);
	cat("map_sizes", "mapsizes", s.map_size, -1);
	const int32_t add = attr_num(x, "add_opponents", 0);
	for (int k = 0; k < 6; ++k)
		s.additional_opponents[size_t(k)] = add != 0 ? add : attr_num(x, "add_opponents_diff" + std::to_string(k), 0);
	{
		const std::string v = attr_str(x, "map_style");
		s.map_style = v.empty() ? 0 : g.crules->map_styles.find_key(W(v));
	}
	s.probability = attr_num(x, "probability", 100);
	s.min_players = attr_num(x, "min_players", 2);
	s.min_victory = attr_num(x, "min_victory", -1);
	s.max_victory = attr_num(x, "max_victory", -1);
	s.land_only = attr_num(x, "land_only", 0);
	s.water_only = attr_num(x, "water_only", 0);
	s.min_age = attr_num(x, "min_age", 0);
	s.opp_team_together = attr_num(x, "opp_team_together", 0);
	s.default_style = attr_num(x, "default", 0);
	s.setup_script = attr_str(x, "setup");
	s.runtime_script = attr_str(x, "runtime");
	s.bonus_script = attr_str(x, "bonus");
	s.no_rare = attr_num(x, "no_rare", 0);
	s.no_hero = attr_num(x, "no_hero", 0);
	s.not_first_time = attr_num(x, "not_first_time", 0);
	s.custom_map = attr_str(x, "custom_map");
	s.enemy_override = attr_num(x, "enemy_override", -1);
	{
		const std::string v = attr_str(x, "enemy_override_tribe");
		s.enemy_override_tribe = v.empty() ? -1 : ctw_find_tribe(g, v);
	}
	s.player_start_x = attr_num(x, "player_start_x", -1);
	s.player_start_y = attr_num(x, "player_start_y", -1);
	s.ai_start_x = attr_num(x, "ai_start_x", -1);
	s.ai_start_y = attr_num(x, "ai_start_y", -1);
	s.times_played = 0;
	if (s.enemy_override == 0) s.enemy_override = -1;
	int32_t time_limit = 0;
	try {
		time_limit = K(g, "ctw_conquest_time_limit");
	} catch (...) {
	}
	s.description = replace_num0(attr_str(x, "description"), time_limit);
	s.id = attr_str(x, "id");
	s.title = attr_str(x, "title");
	s.objective = replace_num0(attr_str(x, "objective"), time_limit);
	s.victory_text = attr_str(x, "victory_text");
	s.defeat_text = attr_str(x, "defeat_text");
	return s;
}

// Categories::find_data: the first item whose data[0] is `v`.
int32_t find_data(const CtwGame& g, const char* var, int32_t v) {
	const CategoryList* l = g.rules->category_list(var);
	if (!l) return -1;
	for (size_t i = 0; i < l->items.size(); ++i)
		if (l->items[i].data[0] == v) return int32_t(i);
	return -1;
}

// ConquestStyle::set_game_rules @7a9440.
void set_game_rules(CtwGame& g, const CtwBattleStyle& s, CtwBattle& b) {
	if (s.victory >= 0) {
		b.victory = s.victory;
		if (s.min_victory >= 0 && s.max_victory >= 0) {
			switch (s.victory) {
			case 3:
				b.score_goal = g.random.get(find_data(g, "scores", s.min_victory), find_data(g, "scores", s.max_victory) + 1);
				break;
			case 4:
				b.custom_time_limit = g.random.get(s.min_victory, s.max_victory);
				b.time_limit = 8;
				break;
			case 7:
				b.popwin = g.random.get(find_data(g, "popwins", s.min_victory), find_data(g, "popwins", s.max_victory) + 1);
				break;
			case 8:
				b.econwin = g.random.get(find_data(g, "econwins", s.min_victory), find_data(g, "econwins", s.max_victory) + 1);
				break;
			}
		}
	}
	if (s.rush_rule >= 0) b.rush_rules = s.rush_rule;
	if (s.starting_resource >= 0) b.starting_resources = s.starting_resource;
	if (s.game_rule >= 0) b.game_rules = s.game_rule;
	if (s.reveal_map >= 0) b.reveal_map = s.reveal_map;
	if (s.map_size >= 0) b.map_size = s.map_size;
	if (s.team_style >= 0) b.team_style = s.team_style;
	if (s.elimination >= 0) b.elimination = s.elimination;
	b.victory_message = s.victory_text;
	b.defeat_message = s.defeat_text;
}

// LinkList<int,short> with its current node (ordered_insert / remove_current / head).
struct List {
	std::vector<std::pair<int32_t, int16_t>> v;
	size_t cur = 0;
	void insert(int32_t d, int16_t m) { cur = ordered_insert(v, d, m); }
	void remove_current() {
		if (v.empty()) return;
		v.erase(v.begin() + std::ptrdiff_t(cur));
		if (cur >= v.size()) cur = 0;
	}
	int32_t current() const { return v[cur].first; }
};

}  // namespace

// ConquestNode::num_allied_supporting_armies @7a56a0: the masters of the node's other neighbours (not `exclude`) that
// are allied to the master of `of` and have an army free to move there.
int32_t num_allied_supporting_armies(const CtwGame& g, int node, int of, std::vector<int32_t>* out) {
	const int32_t m = master(g, of);
	out->clear();
	for (const CtwNodeLink& l : g.nodes[size_t(node)].links) {
		if (l.to == of) continue;
		const int32_t o = master(g, l.to);
		if (o < 0 || o == m || m < 0) continue;
		if (g.leaders[size_t(o)].stances[size_t(m)] != 2) continue;
		if (!has_available_armies(g, l.to, true)) continue;
		out->push_back(o);
	}
	return int32_t(out->size());
}

}  // namespace ctw

using namespace ctw;

void ctw_init_styles(CtwGame& g, const CtwCampaign& c) {
	const std::vector<CtwStyle>& src = c.styles.empty() ? g.crules->styles : c.styles;
	g.styles.assign(g.crules->game_cats.items.size(), {});
	for (size_t k = 0; k < g.crules->game_cats.items.size(); ++k) {
		const ustr& key = g.crules->game_cats.items[k].key;
		for (const CtwStyle& s : src)
			if (iequals(W(s.group), key)) g.styles[k].push_back(make_style(g, s));
	}
}

bool ctw_pick_style(CtwGame& g, int cat, bool water, int from, int to, int32_t* cat_out, int32_t* index_out) {
	if (cat < 0 || cat > 5 || size_t(cat) >= g.styles.size()) return false;
	Random local(0);
	if (from >= 0 && to >= 0) local.reseed(g.seed + uint32_t(to) * 0x25 + uint32_t(from) * 0x11);
	int32_t reinf = 0, enemy_reinf = 0, allies = 0, enemy_allies = 0;
	if (from >= 0 && to >= 0) {
		reinf = num_supporting_armies(g, to, from) + 1;
		enemy_reinf = num_supporting_armies(g, to, to);
		if (g.nodes[size_t(to)].owner >= 0 && has_army(g, to)) enemy_reinf++;
		std::vector<int32_t> a, e;
		allies = num_allied_supporting_armies(g, to, from, &a);
		enemy_allies = num_allied_supporting_armies(g, to, to, &e);
		if (allies || enemy_allies) {
			// Tribes allied to both sides count for neither.
			std::vector<int32_t> common;
			for (int32_t x : a)
				for (int32_t y : e)
					if (x == y) common.push_back(x);
			for (int32_t c : common) {
				auto ia = std::find(a.begin(), a.end(), c);
				if (ia != a.end()) a.erase(ia);
				auto ie = std::find(e.begin(), e.end(), c);
				if (ie != e.end()) e.erase(ie);
				allies--, enemy_allies--;
			}
		}
	}
	List list;
	bool any_special = false;
	int32_t out_cat = cat;
	if (cat == 4 || cat == 5) {
		list.insert(g.cur_espionage_level, 0);
	} else {
		const std::vector<CtwBattleStyle>& v = g.styles[size_t(cat)];
		const int32_t max_infra = K(g, "ctw_max_infra_special_scen");
		for (size_t i = 0; i < v.size(); ++i) {
			const CtwBattleStyle& s = v[i];
			bool ok = s.default_style != 0 || (cat != 0 && cat != 1);
			if (!ok && to >= 0) {
				const CtwNode& n = g.nodes[size_t(to)];
				ok = !(n.flags & kCtwNodeCapital) && n.level <= max_infra &&
				     (reinf == enemy_reinf || (reinf == 1 && enemy_reinf == 0)) && allies == 0 && enemy_allies == 0;
			}
			if (!ok) continue;
			if (!(g.has_fought_barbarian || s.not_first_time == 0) || s.min_age > g.cur_age) continue;
			if ((water ? s.land_only : s.water_only) != 0) continue;
			const int32_t m = (from < 0 ? g.random : local).get(0, 100);
			if (s.default_style == 0) any_special = true;
			list.insert(int32_t(i), int16_t(m));
		}
		// With a special style the default ones go, from the head: the loop runs once per remaining node and only
		// a removal moves the current node, so it stops at the first special one (or when the count runs out).
		if (any_special && !list.v.empty()) {
			list.cur = 0;
			for (size_t k = 0; k < list.v.size(); ++k)
				if (v[size_t(list.current())].default_style != 0) list.remove_current();
		}
	}
	if (list.v.empty()) return false;
	int32_t index = list.v.front().first;
	if (!g.battle_script_file.empty() && cat != 4 && cat != 5 && from >= 0 && to >= 0) {
		const int32_t player_master = g.player_tribe;
		const int32_t enemy = master(g, to);
		std::string result;
		const int st = run_battle_override(g, g.nodes[size_t(from)].id, g.nodes[size_t(to)].id,
		                                   ctw_tribe_key(g, player_master), enemy < 0 ? std::string() : ctw_tribe_key(g, enemy),
		                                   g.cur_round, g.cur_age, g.nodes[size_t(to)].level, reinf, enemy_reinf, allies,
		                                   enemy_allies, &result);
		if (st == 0 && !result.empty() && g.styles.size() > 3)
			for (size_t i = 0; i < g.styles[3].size(); ++i)
				if (g.styles[3][i].id == result) out_cat = 3, index = int32_t(i);
	}
	if (g.cheat_scen_index >= 0 && g.cheat_scen_cat >= 0 && (g.cheat_scen_cat == cat || g.cheat_scen_cat == 3))
		index = g.cheat_scen_index;
	if (cat_out) *cat_out = out_cat;
	if (index_out) *index_out = index;
	return true;
}

const CtwBattleStyle* ctw_battle_style(const CtwGame& g) {
	const CtwBattle& b = g.battle;
	if (b.category < 0 || size_t(b.category) >= g.styles.size()) return nullptr;
	const auto& v = g.styles[size_t(b.category)];
	return b.style >= 0 && size_t(b.style) < v.size() ? &v[size_t(b.style)] : nullptr;
}

const CtwBattle& ctw_setup_battle(CtwGame& g, int link) {
	CtwBattle& b = g.battle;
	b = CtwBattle();
	b.link = link;
	g.link = link;
	// setup_scenario_rules @78cc80: the GameInfo defaults, then the style's.
	b.starting_technology = b.ending_technology = g.cur_age;
	if (g.cur_age < g.ending_age) b.ending_technology++;
	b.wonderwin = 12, b.game_rules = 1, b.team_style = 1, b.reveal_map = 1;
	b.difficulty = g.difficulty;
	int32_t cat = 0;
	if (link < 0) {
		cat = (g.player_tribe != 20) + 4;
		ctw_pick_style(g, cat, false, -1, -1, &g.style_index1, &g.style_index2);
	} else {
		const CtwNodeLink& l = g.alink(link);
		b.from = l.from, b.to = l.to;
		const int32_t defender = master(g, l.to);
		b.player_defends = defender == g.player_tribe;
		if (!b.player_defends) {
			cat = defender < 0 ? 2 : 0;
			ctw_pick_style(g, cat, l.sea != 0, l.from, l.to, &g.style_index1, &g.style_index2);
			b.starting_town = 2;
		} else {
			cat = 1;
			ctw_pick_style(g, cat, l.sea != 0, l.from, l.to, &g.style_index1, &g.style_index2);
		}
	}
	b.category = g.style_index1, b.style = g.style_index2;
	const CtwBattleStyle* s = ctw_battle_style(g);
	if (!s) {
		g.warnings.push_back("ctw: no battle style for category " + std::to_string(cat));
		return b;
	}
	set_game_rules(g, *s, b);
	b.runtime_script = s->runtime_script;
	b.setup_script = s->setup_script;
	b.objective = s->objective;
	b.custom_map = s->custom_map;

	// setup_scenario @7999e0: the players.
	const int32_t p = g.player_tribe;
	b.players.clear();
	CtwBattlePlayer me;
	me.flags = 7, me.tribe = p, me.who = 0, me.team = 0, me.name = g.leaders[size_t(p)].name;
	b.players.push_back(me);
	int32_t players = 0;
	const int diff = std::clamp(g.difficulty, 0, 5);
	if (link < 0) {
		players = s->additional_opponents[size_t(diff)];
	} else {
		CtwNodeLink& l = g.alink(link);
		players = s->additional_opponents[size_t(diff)] + int32_t(l.opponents.size());
		if (s->default_style == 0) {
			for (int32_t t : l.supporters)
				if (t >= 0 && g.leaders[size_t(t)].stances[size_t(p)] == 2) b.allied_punks.push_back(t);
			l.supporters.clear();
			l.supporter_nodes.clear();
		} else {
			players += int32_t(l.supporters.size());
		}
	}
	if (players == 2 || players == 3) b.map_size = 3;
	else if (players > 3) b.map_size = 4;
	if (link >= 0 && g.alink(link).sea) b.map_size = b.map_size < 0 ? -1 : b.map_size + 1;
	if (s->map_size >= 0) b.map_size = s->map_size;
	int32_t slot = 1;
	if (b.player_defends) {
		CtwBattlePlayer e;
		e.flags = 1, e.who = 1, e.team = 1;
		e.tribe = master(g, b.from);
		if (e.tribe >= 0) e.name = g.leaders[size_t(e.tribe)].name;
		b.players.push_back(e);
		slot = 2;
	}
	std::vector<size_t> barbarian_slots;
	for (int32_t k = 0; k < players; ++k) {
		const CtwNodeLink* l = link >= 0 ? &g.alink(link) : nullptr;
		const int32_t nopp = l ? int32_t(l->opponents.size()) : 0;
		if (l && k < nopp && l->opponents[size_t(k)] == p) continue;
		CtwBattlePlayer q;
		q.flags = 1;
		q.who = slot;
		bool barbarian = true;
		if (l) {
			if (k < nopp) {
				const int32_t t = l->opponents[size_t(k)];
				if (t >= 0) {
					q.tribe = t, q.team = slot, q.name = g.leaders[size_t(t)].name;
					barbarian = false;
				}
			} else if (k < nopp + int32_t(l->supporters.size())) {
				const int32_t t = l->supporters[size_t(k - nopp)];
				q.tribe = t, q.name = g.leaders[size_t(t)].name;
				const int32_t t0 = b.players[0].tribe;
				q.team = g.leaders[size_t(t)].stances[size_t(t0)] == 2 ? b.players[0].team
				                                                     : (b.players.size() > 1 ? b.players[1].team : 1);
				barbarian = false;
			}
		}
		if (barbarian) {
			q.barbarian = true;
			q.team = s->opp_team_together ? 1 : slot;
			barbarian_slots.push_back(b.players.size());
		}
		b.players.push_back(q);
		slot++;
	}
	b.num_players = players;
	if (!barbarian_slots.empty()) {
		// The barbarians take the first tribe no slot uses, set up for the continent of the fight.
		int32_t t = 0;
		for (; t < kCtwTribes; ++t) {
			bool used = false;
			for (const CtwBattlePlayer& q : b.players)
				if (!q.barbarian && q.tribe == t) used = true;
			if (!used) break;
		}
		const int32_t node = link < 0 ? g.leaders[size_t(p)].capital : g.alink(link).to;
		b.barbarian_tribe = t;
		b.barbarian_continent = node >= 0 ? g.nodes[size_t(node)].continent : -1;
		for (size_t i : barbarian_slots) b.players[i].tribe = t;
	}
	// build_conquest_game @797c40: the territory's tileset (the defender's node in a Attacker map style).
	if (link >= 0) {
		const CtwNodeLink& l = g.alink(link);
		b.tileset = g.nodes[size_t(s->map_style == 5 ? l.from : l.to)].tileset;
	} else if (g.leaders[size_t(p)].capital >= 0) {
		b.tileset = g.nodes[size_t(g.leaders[size_t(p)].capital)].tileset;
	}
	return b;
}

// ---------------------------------------------------------------- the outcome (process_results @798940)
namespace ctw {
namespace {

bool contains(const std::vector<int32_t>& v, int32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

// The cards a party selected for the battle are counted as played and spent (a first Oath of Fealty, type 0x13,
// stays). The loop walks the selection bits while the card list shrinks under it, as the game does.
void spend_selected_cards(CtwGame& g, int who) {
	if (who < 0) return;
	CtwLeader& L = g.leaders[size_t(who)];
	const size_t bits = L.bonus_cards_selected.size();
	std::ptrdiff_t pos = 0;
	for (size_t i = 0; i < bits; ++i, ++pos) {
		if (!L.bonus_cards_selected[i] || pos < 0 || size_t(pos) >= L.bonus_cards.size()) continue;
		const int32_t type = L.bonus_cards[size_t(pos)].type;
		if (type < 0 || type >= kCtwCardTypes) continue;
		L.bonus_card_types_played[size_t(type)]++;
		if (type != 0x13 || L.bonus_card_types_played[0x13] != 1) {
			L.bonus_cards.erase(L.bonus_cards.begin() + pos);
			pos--;
		}
	}
}

// A wonder that no living player holds after the battle leaves the map: the first territory showing it, and the
// first valid leader listing it.
void remove_wonder(CtwGame& g, int32_t type) {
	for (CtwNode& n : g.nodes) {
		if (n.wonder != type) continue;
		n.wonder = -1;
		for (CtwLeader& L : g.leaders) {
			if (!L.valid) continue;
			auto it = std::find(L.wonders.begin(), L.wonders.end(), type);
			if (it != L.wonders.end()) {
				L.wonders.erase(it);
				return;
			}
		}
	}
}

void add_bonus_amt_card(CtwGame& g, int32_t amt) {
	if (amt > 0) g.leaders[size_t(g.player_tribe)].bonus_cards.push_back({0xe, -1, amt});
}

}  // namespace

void process_results(CtwGame& g, const CtwBattleResult& r) {
	g.player_scenarios++;
	g.processed_results = 1;
	CtwBattleStyle* style = nullptr;
	if (g.battle.category >= 0 && size_t(g.battle.category) < g.styles.size() && g.battle.style >= 0 &&
	    size_t(g.battle.style) < g.styles[size_t(g.battle.category)].size())
		style = &g.styles[size_t(g.battle.category)][size_t(g.battle.style)];
	if (style) style->times_played++;
	if (r.mode == 0) g.player_time += r.ticks;
	const int32_t p = g.player_tribe;
	if (g.link < 0) {  // espionage (the Steam achievements are left out)
		if (r.victory) g.cur_espionage_level++;
		g.finished_espionage = 1;
		if (style) add_bonus_amt_card(g, r.bonus_amt);
		save_game(g, true, true);
		return;
	}
	const CtwNodeLink lk = g.alink(g.link);
	const int32_t to = lk.to, from = lk.from;
	const int32_t def = master(g, to);
	if (def != p) g.turns_skipped = 0;
	if (g.nodes[size_t(to)].owner < 0) g.has_fought_barbarian = 1;
	bool victory = r.mode == 1;
	if (r.mode == 0) {
		spend_selected_cards(g, master(g, from));
		spend_selected_cards(g, def);
		for (int32_t w : r.wonders_destroyed) remove_wonder(g, w);
		for (const CtwBattleCity& c : r.cities) {
			const bool supporter = g.link >= 0 && contains(lk.supporters, c.player);
			if (!r.rename_cities || supporter || c.node < 0 || size_t(c.node) >= g.nodes.size()) continue;
			if (!g.nodes[size_t(to)].capital_name.empty() && g.nodes[size_t(c.node)].capital_name != c.name)
				g.nodes[size_t(c.node)].capital_name = c.name;
		}
		victory = r.victory;
	}
	if (victory) {
		const int32_t amt = style ? r.bonus_amt : -1;
		g.last_battle_victory = 1;
		if (def == p) {  // the invasion is repelled
			news_failed_invasion(g, master(g, from), p, from, to);
			g.need_defensive_bonus = 1;
			g.return_to_node = from;
		} else {
			CtwNode& tn = g.nodes[size_t(to)];
			int32_t loser = def;
			if (tn.owner >= 0 && g.leaders[size_t(tn.owner)].vassal_of >= 0 && tn.is_capital()) loser = tn.owner;
			bool only_capital = false;
			if (loser >= 0 && is_only_capital(g, loser, to)) {
				only_capital = true;
			} else if (tn.is_capital() && loser >= 0) {
				popup_msg(g, 0x1ae0, {tribe_name(g, loser)}, "capital_taken");
			}
			if (loser < 0 || g.leaders[size_t(loser)].base_armies != 0) {
				news_conquest(g, p, loser, from, to, only_capital);
				ctw_transfer_node(g, to, p, from, true, false);
			} else {
				if (has_army(g, to)) retreat(g, loser, to);
				CtwLeader& P = g.leaders[size_t(p)];
				set_vassal(g, p, loser, true);
				P.tribute += tn.tribute;
				if (tn.bonus_card.type >= 0) P.bonus_cards.push_back(tn.bonus_card);
				news_conquest(g, p, loser, from, to, true);
				move_army(g, from, to);
				// The whole continent held: the leader's continents and continents_captured.
				const int32_t cont = g.nodes[size_t(to)].continent;
				bool all = true;
				for (size_t i = 0; i < g.nodes.size() && all; ++i)
					if (g.nodes[i].continent == cont && master(g, int(i)) != p) all = false;
				if (all) {
					if (!contains(P.continents, cont)) P.continents.push_back(cont);
					if (!contains(g.continents_captured, cont)) g.continents_captured.push_back(cont);
				}
			}
			add_bonus_amt_card(g, amt);
			if (loser >= 0) game_place_new_armies(g, loser);
			g.return_to_node = to;
		}
	} else {
		if (r.armageddon) {
			g.game_end = 4;
			g.last_battle_victory = -1;
			g.return_to_node = to;
		} else if (r.player_defeat_type == 10) {
			g.game_end = 9;
			g.last_battle_victory = 0;
			g.return_to_node = to;
		} else {
			g.last_battle_victory = 0;
			if (def == p) {  // the player loses the territory
				const int32_t att = master(g, from);
				const bool oc = att >= 0 && is_only_capital(g, att, to);
				news_conquest(g, att, p, from, to, oc);
				ctw_transfer_node(g, to, att, from, true, false);
				if (att >= 0) game_place_new_armies(g, att);
				g.process_player_armies = 1;
				const CtwNode& tn = g.nodes[size_t(to)];
				if (tn.is_capital() && tn.founder == p) g.game_end = 2;
				g.return_to_node = to;
			} else {  // the invasion failed: no income check, no renaming
				news_failed_invasion(g, p, def, from, to);
				g.return_to_node = to;
				if (g.nodes[size_t(to)].owner >= 0) g.leaders[size_t(def)].tribute += K(g, "ctw_def_victory_bonus");
				return;
			}
		}
	}
	if (def == p) {
		const int32_t att = master(g, from);
		if (att >= 0 && g.leaders[size_t(att)].active && g.leaders[size_t(att)].valid) check_income(g, att);
	}
	if (r.mode != 0 && g.nodes[size_t(from)].capital_name.empty()) g.nodes[size_t(from)].capital_name = get_city_name(g, p);
}

}  // namespace ctw

using namespace ctw;

int ctw_player_attack(CtwGame& g, int link) {
	if (link < 0 || size_t(link) >= g.available_links.size()) return -1;
	const CtwNodeLink lk = g.alink(link);
	const int32_t from = lk.from, to = lk.to, def = master(g, to);
	const bool overrun = check_overrun(g, from, to, -1, nullptr);
	const bool paid = demand_tribute(g, g.player_tribe, def, to, overrun, 0);
	bool sea = false;
	for (const CtwNodeLink& l : g.nodes[size_t(from)].links)
		if (l.to == to && l.sea) sea = true;
	int32_t c = -1, i = -1;
	ctw_pick_style(g, def < 0 ? 2 : 0, sea, from, to, &c, &i);
	if (paid) {
		reset_moves(g, false);
		g.win.cur_country = g.win.cur_link = -1;
		return 0;
	}
	if (overrun) {
		g.link = link;
		resolve_overrun(g, link);
		g.win.cur_country = g.win.cur_link = -1;
		return 1;
	}
	CtwLeader& L = g.leaders[size_t(g.player_tribe)];
	find_num_player_cards(g);
	L.bonus_cards_selected.assign(L.bonus_cards.size(), 0);
	g.link = link;
	g.win.cur_country = g.win.cur_link = -1;
	g.finished_espionage = 0;
	g.news.clear();
	ctw_setup_battle(g, link);
	return 2;
}

const CtwBattle& ctw_player_fight_invasion(CtwGame& g) {
	g.win.invade = 0;
	g.win.cur_country = g.win.cur_link = -1;
	g.reject_bribe = 0;
	return ctw_setup_battle(g, g.link);
}

bool ctw_player_bribe_invasion(CtwGame& g) {
	if (!g.win.invade || g.link < 0) return false;
	const CtwNodeLink& lk = g.alink(g.link);
	if (!demand_tribute(g, master(g, lk.from), master(g, lk.to), lk.to, 0, 1)) return false;
	g.step_ai = 0;
	g.win.invade = 0;
	g.reject_bribe = 0;
	return true;
}

void ctw_setup_reinforcements(CtwGame& g) {
	g.reinforcements.clear();
	if (g.link < 0) return;
	int32_t lo = g.crules->min_arrival_time, hi = g.crules->max_arrival_time;
	std::array<int32_t, 10> times{};
	for (int32_t& t : times) {
		t = g.random.get(lo, hi);
		lo += t, hi += t;
	}
	const CtwNodeLink lk = g.alink(g.link);
	const int32_t att = master(g, lk.from), def = master(g, lk.to);
	std::array<int32_t, 2> used{};
	for (const CtwNodeLink& l : g.nodes[size_t(lk.to)].links) {
		const int32_t j = l.to;
		if (j < 0 || j == lk.from) continue;
		const int32_t m = master(g, j);
		bool joins = false;
		if (m == att) joins = has_available_armies(g, j, true);
		else if (m == def) joins = has_army(g, j) != 0;
		if (!joins) continue;
		CtwReinforcement r;
		r.who = m != g.player_tribe;
		r.time = times[size_t(std::min<int32_t>(used[size_t(r.who)]++, 9))] * 60;
		r.node = j;
		g.reinforcements.push_back(r);
	}
	// (Default styles then add the reinforcements of wonder 0x211 for the parties: with the battle map, later.)
}

void ctw_battle_finished(CtwGame& g, const CtwBattleResult& r) {
	process_results(g, r);
	// ConquestWin::exec(1): init closes the window (ConquestWin::clear), then the round goes on from the battle.
	g.win.picking_node = -1;
	g.win.cur_country = g.win.cur_link = -1;
	g.next_tribe = g.step_ai = g.post_turn_proc = 0;
	g.ret_from_scen = 0;
	g.win.begin_turn = 0;
	ctw_find_available_links(g, g.attacking_tribe >= 0 ? g.attacking_tribe : g.player_tribe);
	if (!g.valid_tribes.empty()) reset_moves(g, false);
}

}  // namespace ron::sim
