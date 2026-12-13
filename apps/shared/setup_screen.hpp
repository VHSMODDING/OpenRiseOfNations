// The game setup screen's content (SetupWin, re/decomp/setupwin), shared by the macOS (Metal) and SDL front ends so
// that both show the same screen and send the same net::Setup. The original keeps 78 combo boxes: 8 player rows of
// player / nation / who (colour) / handicap / team / diff, then rules0..29 (combo 48 + N), each filled from a rules.xml
// category (IFaceComboBox::category: the localised category title is the combo's title, its entries the items).
// Here a SetupRow is one player row (5 cells) or one rulesN combo; FrontEnd::drawSetup places them as setupwin.xml does.
#pragma once

#include <algorithm>
#include <cctype>
#include <functional>
#include <string>
#include <vector>

#include "assets/scenario.hpp"
#include "net/lan.hpp"
#include "net/setup.hpp"
#include "mapgen/mapgen.hpp"
#include "sim/game.hpp"
#include "sim/production.hpp"

// One row: a player row (cells: player, nation, colour, difficulty, team) or a rules combo (one cell, `rule` >= 0).
struct SetupRow {
	std::string label;  // a rules combo's title ("Resources:"), drawn right-aligned left of it
	std::vector<std::vector<std::string>> cells;
	std::vector<int> sel;
	int swatch = -1;            // a cell drawn as a colour swatch (choice i = team colour i)
	int rule = -1;              // rulesN (combo 48 + N); -1 for a player row
	std::vector<int> values;    // a rules combo: the category value of each item (empty: the item index)
	bool visible = true, enabled = true;
	std::vector<bool> cell_enabled;  // a player row: per cell (empty: all)
	std::vector<bool> item_hidden;   // ComboBox::hide_entry
	int value() const { return values.empty() ? sel[0] : values[size_t(std::clamp(sel[0], 0, int(values.size()) - 1))]; }
	bool cell_on(size_t k) const { return enabled && (cell_enabled.empty() || (k < cell_enabled.size() && cell_enabled[k])); }
};

namespace setup_screen {

// The localised words the screen needs besides the rules categories (translated_strings.xml).
struct Texts {
	std::string you = "You";                       // the local player's name (profile)
	std::string computer = "Computer", closed = "Closed", human = "Human";  // loc 3310, 3305, 3303
	std::string random = "Random";                 // loc 3313
	std::vector<std::string> headers = {"Name", "Nation", "Color", "Difficulty", "Team"};  // loc 3389.. (title_*)
	std::string scenario = "Scenario:";            // loc 3318 (rules27, SetupWin::setup_combos)
};

// GameInfo::default_setting @5d7200 by rules index (its jump table @5d723c).
constexpr int kDefaultSetting[30] = {1, 14, 2, 1, 0, 2, 0, 0, 2, 1, 1, 3, 1, 5, 0, 0, 0, 1, 7, 1, 0, 5, 4, 8, 1, 3, 2, 0, 0, 0};

// rulesN of each game option read into net::Setup::Options, in the Options field order.
constexpr int kNumOptions = 11;
constexpr int kOptionRules[kNumOptions] = {9, 11, 12, 13, 14, 16, 18, 19, 20, 21, 23};

// The rules combos in RULESWIN and in its child CUSTOMWIN (setupwin.xml); rules3 is in the players window.
inline bool in_rules_win(int n) { return n == 0 || n == 1 || n == 2 || n == 4 || n == 5 || n == 6 || n == 7 || n == 15 || n == 29; }
inline bool in_custom_win(int n) { return n >= 8 && n <= 28 && n != 15; }

// Text markup the original renders as an inline icon ("#ICON84Random"): dropped.
inline std::string strip_icons(std::string s) {
	for (size_t i; (i = s.find("#ICON")) != std::string::npos;) {
		size_t e = i + 5;
		while (e < s.size() && std::isdigit(static_cast<unsigned char>(s[e]))) e++;
		s.erase(i, e - i);
	}
	return s;
}

inline std::string trim(const std::string& s0) {
	const std::string s = strip_icons(s0);
	size_t a = 0, b = s.size();
	while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
	return s.substr(a, b - a);
}

// A rules.xml category (localised): title and item names, trimmed.
struct Category {
	std::string title;
	std::vector<std::string> items, keys;
};
inline Category category(const ron::sim::Rules* rules, const char* var) {
	Category c;
	const ron::sim::CategoryList* cl = rules ? rules->category_list(var) : nullptr;
	if (!cl) return c;
	c.title = trim(ron::sim::to_utf8(cl->title));
	for (const ron::sim::Category& it : cl->items) {
		c.items.push_back(trim(ron::sim::to_utf8(it.name)));
		c.keys.push_back(trim(ron::sim::to_utf8(it.key)));
	}
	return c;
}

inline SetupRow* find_rule(std::vector<SetupRow>& rows, int n) {
	for (SetupRow& r : rows)
		if (r.rule == n) return &r;
	return nullptr;
}
inline const SetupRow* find_rule(const std::vector<SetupRow>& rows, int n) {
	for (const SetupRow& r : rows)
		if (r.rule == n) return &r;
	return nullptr;
}
// SetupWin::make_combo_change: select the item whose category value is `v` (kept if there is none).
inline void set_value(std::vector<SetupRow>& rows, int n, int v) {
	SetupRow* r = find_rule(rows, n);
	if (!r) return;
	if (r->values.empty()) {
		if (v >= 0 && v < int(r->cells[0].size())) r->sel[0] = v;
		return;
	}
	for (size_t i = 0; i < r->values.size(); i++)
		if (r->values[i] == v) r->sel[0] = int(i);
}
inline int value_of(const std::vector<SetupRow>& rows, int n, int def = -1) {
	const SetupRow* r = find_rule(rows, n);
	return r ? r->value() : def;
}

// A rules combo: `count` first items of category `var` (the original's IFaceComboBox::category count), or the
// listed `values` only (what the port can play), selected on `value`.
inline SetupRow rule_row(const ron::sim::Rules* rules, int n, const char* var, int count, int value,
                         std::vector<int> values = {}) {
	const Category c = category(rules, var);
	SetupRow r;
	r.rule = n;
	r.label = c.title;
	std::vector<std::string> items;
	if (values.empty())
		for (int i = 0; i < count; i++) values.push_back(i);
	for (int v : values) items.push_back(v < int(c.items.size()) ? c.items[size_t(v)] : std::to_string(v));
	r.values = values;
	r.cells = {items};
	r.sel = {0};
	for (size_t i = 0; i < values.size(); i++)
		if (values[i] == value) r.sel[0] = int(i);
	return r;
}

// ComboBox::alphabetize(first, last): the items from `first` (to `last`, -1 the end) sorted by their text.
inline void alphabetize(SetupRow& r, int first, int last = -1) {
	const int n = int(r.cells[0].size());
	const int e = last < 0 ? n : std::min(n, last + 1);
	if (first >= e) return;
	const int cur = r.values.empty() ? r.sel[0] : r.values[size_t(r.sel[0])];
	std::vector<std::pair<std::string, int>> v;
	for (int i = first; i < e; i++) v.push_back({r.cells[0][size_t(i)], r.values[size_t(i)]});
	std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	for (int i = first; i < e; i++) r.cells[0][size_t(i)] = v[size_t(i - first)].first, r.values[size_t(i)] = v[size_t(i - first)].second;
	for (size_t i = 0; i < r.values.size(); i++)
		if (r.values[i] == cur) r.sel[0] = int(i);
}

// The game options (CUSTOMWIN), the values the port plays: Resources up to Deathmatch, Rush Rules up to "Peace for
// first 2 minutes", Start Age up to Information, Victory without "Scenario Victory" (setup_combos' count 10).
// `multi`: a LAN game also offers Cannon Time (rules15).
inline void add_custom_rows(std::vector<SetupRow>& rows, const ron::sim::Rules* rules, bool random, bool multi = false) {
	auto rv = [](int n) { return kDefaultSetting[n]; };
	if (random) rows.push_back(rule_row(rules, 8, "starting_towns", 4, rv(8)));
	rows.push_back(rule_row(rules, 9, "starting_resources", 8, rv(9)));
	rows.push_back(rule_row(rules, 11, "tech_costs", 9, rv(11)));
	rows.push_back(rule_row(rules, 12, "reveal_maps", 4, rv(12)));
	rows.push_back(rule_row(rules, 13, "pop_limits", 6 + ron::sim::kNumExtraPopLimits, rv(13)));
	for (int i = 0; i < ron::sim::kNumExtraPopLimits; i++)  // the port's limits past 200 (production.hpp)
		rows.back().cells[0][size_t(6 + i)] = std::to_string(ron::sim::kExtraPopLimits[i]);
	rows.push_back(rule_row(rules, 14, "rush_rules", 10, rv(14)));
	if (multi) rows.push_back(rule_row(rules, 15, "cannon_times", 5, rv(15)));
	rows.push_back(rule_row(rules, 16, "starting_technologies", 8, rv(16)));
	// End Age shows GameInfo.ending_technology - 1; ComboBox::swap_entries(6, 7) puts Early Info before Information.
	rows.push_back(rule_row(rules, 18, "ending_technologies", 8, rv(18) - 1, {0, 1, 2, 3, 4, 5, 7, 6}));
	rows.push_back(rule_row(rules, 19, "eliminations", 4, rv(19)));
	SetupRow vic = rule_row(rules, 20, "victories", 10, rv(20));
	alphabetize(vic, 1);
	rows.push_back(vic);
	rows.push_back(rule_row(rules, 21, "wonderwins", 13, rv(21)));
	rows.push_back(rule_row(rules, 23, "popwins", 13, rv(23)));
}

// SetupWin::update_interface (the part the port plays): which combos show, which are enabled.
inline void update(std::vector<SetupRow>& rows) {
	const int rules = value_of(rows, 6, 0);
	const bool scenario = rules == 10;
	for (SetupRow& r : rows) {
		if (r.rule < 0) continue;
		if (in_custom_win(r.rule)) {
			// Standard rules: every custom combo disabled (but Cannon Time and the mods); a scenario hides them and shows
			// only its name (rules27).
			r.enabled = rules != 0 || r.rule == 15;
			r.visible = scenario ? r.rule == 27 : r.rule != 27;
		}
	}
	const int vic = value_of(rows, 20, 0);
	if (SetupRow* w = find_rule(rows, 21)) {
		if (!scenario) w->visible = vic == 0 || vic == 1 || vic == 6;
		w->item_hidden.assign(w->values.size(), false);
		for (size_t i = 0; i < w->values.size(); i++)
			if (w->values[i] == 12 && vic == 6) w->item_hidden[i] = true;  // hide_entry(12) for a Wonder victory
		if (vic == 6 && w->value() == 12) set_value(rows, 21, kDefaultSetting[21]);
	}
	if (SetupRow* p = find_rule(rows, 23))
		if (!scenario) p->visible = vic == 7 || vic == 1 || vic == 0;
	// Teams & Allies: Custom Teams lets the team column be set; Diplomacy leaves every nation on its own.
	const int style = value_of(rows, 0, 12);
	const int others = value_of(rows, 3, -1);
	int row = 0;
	for (SetupRow& r : rows) {
		if (r.rule >= 0) continue;
		if (r.cell_enabled.size() < 5) r.cell_enabled.assign(5, true);
		r.cell_enabled[4] = style == 12;
		if (style != 12) r.sel[4] = 0;
		if (others >= 0 && row > 0) r.visible = row <= others;  // solo random map: Other Nations
		row++;
	}
}

// SetupWin::process_combo_change for rules6 (@5ba2b0): every custom combo back to GameInfo::default_setting, then
// the preset's own values.
inline void apply_game_rules(std::vector<SetupRow>& rows) {
	const int gr = value_of(rows, 6, 0);
	for (int n = 8; n < 30; n++) set_value(rows, n, n == 18 ? kDefaultSetting[n] - 1 : kDefaultSetting[n]);
	switch (gr) {
	case 0: set_value(rows, 21, 5); break;                          // Standard (wonder points by team style)
	case 2: set_value(rows, 14, 3), set_value(rows, 9, 3); break;   // No Rush
	case 3: set_value(rows, 20, 1), set_value(rows, 19, 3); break;  // Sudden Death
	case 4: set_value(rows, 9, 7); break;                           // Deathmatch
	case 5: set_value(rows, 8, 0), set_value(rows, 9, 0); break;    // Nomad
	case 9: set_value(rows, 11, 2); break;                          // Fast Game
	default: break;
	}
}

// A cell changed (row index into rows).
inline void changed(std::vector<SetupRow>& rows, size_t row) {
	const int rule = row < rows.size() ? rows[row].rule : -1;
	if (rule == 6) apply_game_rules(rows);
	if (rule == 16 || rule == 18) {
		// Keep the age just chosen. End values start at Classical (age 1), and both
		// Information and Early Info end at age 7 (net::apply_setup).
		const int start = value_of(rows, 16, 0);
		const int end = std::min(value_of(rows, 18, 6) + 1, 7);
		if (start > end) {
			if (rule == 16) set_value(rows, 18, start - 1);
			else set_value(rows, 16, end);
		}
	}
	update(rows);
}

inline std::vector<std::string> colour_items() { return std::vector<std::string>(9, ""); }

// A player row: player (who plays it), nation, colour, difficulty, team.
inline SetupRow player_row(const std::vector<std::string>& ctl, const std::vector<std::string>& tribes,
                           const ron::sim::Rules* rules) {
	Category diffs = category(rules, "diffs");
	if (diffs.items.size() < 6) diffs.items = {"Easiest", "Easy", "Moderate", "Tough", "Tougher", "Toughest"};
	SetupRow r;
	r.cells = {ctl, tribes, colour_items(), std::vector<std::string>(diffs.items.begin(), diffs.items.begin() + 6),
	           {"-", "1", "2", "3", "4"}};
	r.swatch = 2;
	return r;
}

// The rows for scenario `sc` (`tribes`: nation names by tribe index). `whos` receives the player of each player row.
// Game Rules is Scenario: the scenario sets the game (SetupWin hides the custom options and shows its name).
inline std::vector<SetupRow> build(const ron::Scenario& sc, const std::string& map_name, const std::vector<std::string>& tribes,
                                   const ron::sim::Rules* rules, const Texts& tx, int peers, int difficulty,
                                   std::vector<int32_t>& whos) {
	ron::Scenario probe = sc;
	const std::vector<int32_t> autoSeats = ron::net::apply_setup(probe, ron::net::Setup(), peers);
	std::vector<SetupRow> rows;
	whos.clear();
	for (const ron::ScenarioPlayer& p : sc.players) {
		if (p.who == ron::sim::kGaiaWho) continue;
		std::vector<std::string> ctl = {tx.computer, tx.you};
		for (int i = 1; i < peers; i++) ctl.push_back(tx.human + " " + std::to_string(i + 1));
		SetupRow r = player_row(ctl, tribes, rules);
		const int diff = p.difficulty >= 0 && p.difficulty <= 5 ? p.difficulty : difficulty;
		r.sel = {0, std::clamp(p.tribe, 0, std::max(0, int(tribes.size()) - 1)), std::clamp(p.color, 0, 8), std::clamp(diff, 0, 5), 0};
		for (size_t i = 0; i < autoSeats.size(); i++)
			if (autoSeats[i] == p.who) r.sel[0] = int(i) + 1;
		rows.push_back(r);
		whos.push_back(p.who);
	}
	if (peers <= 1) rows.push_back(rule_row(rules, 5, "game_speeds", 4, kDefaultSetting[5]));
	rows.push_back(rule_row(rules, 6, "game_rules", 12, 10, {10}));
	add_custom_rows(rows, rules, false);
	SetupRow scen;
	scen.rule = 27;
	scen.label = tx.scenario;
	scen.cells = {{map_name}};
	scen.sel = {0};
	rows.push_back(scen);
	update(rows);
	return rows;
}

// Reads the screen back. Returns "" or the reason the setup cannot start.
inline std::string read(const std::vector<SetupRow>& rows, const std::vector<int32_t>& whos, int peers,
                        std::vector<ron::net::Setup::Player>& players, ron::net::Setup::Options& o) {
	players.clear();
	std::vector<int> count(size_t(peers), 0);
	size_t i = 0;
	for (const SetupRow& r : rows) {
		if (r.rule >= 0 || i >= whos.size()) continue;
		ron::net::Setup::Player pl;
		pl.who = whos[i++];
		pl.peer = r.sel[0] - 1;
		pl.tribe = r.sel[1];
		pl.color = r.sel[2];
		pl.difficulty = r.sel[3];
		pl.team = r.sel[4] > 0 ? r.sel[4] - 1 : -1;
		if (pl.peer >= 0 && pl.peer < peers) count[size_t(pl.peer)]++;
		players.push_back(pl);
	}
	// A scenario plays its own settings (Game Rules: Scenario): no option is sent.
	(void)o;
	if (!std::all_of(count.begin(), count.end(), [](int k) { return k == 1; }))
		return "Every human player (you and each LAN player) must play exactly one nation.";
	return "";
}

// ---- random maps: the players (solo: you and Other Nations computers; LAN: 8 slots), map style, size, the options.

constexpr const char* kRandomPath = "random:";

inline std::vector<SetupRow> build_random(const ron::GameFiles& files, const std::vector<std::string>& tribes,
                                          const ron::sim::Rules* rules, const Texts& tx, int peers, int difficulty,
                                          std::vector<int32_t>& whos) {
	std::vector<SetupRow> rows;
	whos.clear();
	const bool solo = peers <= 1;
	const int open = std::max(2, peers);
	for (int i = 0; i < 8; i++) {
		std::vector<std::string> ctl;
		if (solo) ctl = {i == 0 ? tx.you : tx.computer};
		else {
			ctl = {tx.closed, tx.computer, tx.you};
			for (int k = 1; k < peers; k++) ctl.push_back(tx.human + " " + std::to_string(k + 1));
		}
		SetupRow r = player_row(ctl, tribes, rules);
		const int ctl_sel = solo ? 0 : i < peers ? 2 + i : i < open ? 1 : 0;
		r.sel = {ctl_sel, int((i * 5 + 3) % std::max<size_t>(1, tribes.size())), i % 9, std::clamp(difficulty, 0, 5), 0};
		if (solo) r.cell_enabled = {false, true, true, true, true};
		rows.push_back(r);
		whos.push_back(i);
	}
	rows.push_back(rule_row(rules, 0, "team_styles", 14, 0, {0, 12}));
	// Map Style: the generator's styles, named as rules.xml mapstyles has them (localised by the English key).
	{
		const Category ms = category(rules, "map_styles");
		SetupRow r;
		r.rule = 1;
		r.label = ms.title.empty() ? "Map Style:" : ms.title;
		std::vector<std::string> items;
		const auto styles = ron::mapgen::styles(files);
		for (size_t i = 0; i < styles.size(); i++) {
			std::string n = i == 0 ? tx.random : styles[i].name;
			for (size_t k = 0; k < ms.keys.size(); k++)
				if (ms.keys[k] == styles[i].name) n = ms.items[k];
			items.push_back(n);
			r.values.push_back(int(i));
		}
		r.cells = {items};
		r.sel = {0};
		alphabetize(r, 1);
		rows.push_back(r);
	}
	rows.push_back(rule_row(rules, 2, "map_sizes", 7, 3));
	if (solo) rows.push_back(rule_row(rules, 3, "number_of_players", 8, kDefaultSetting[3], {1, 2, 3, 4, 5, 6, 7}));
	if (solo) rows.push_back(rule_row(rules, 5, "game_speeds", 4, kDefaultSetting[5]));
	// Game Rules: the presets the port plays (Peaceful Tech Race, Assassin!, Barbarians, Info Deathmatch need modes it
	// lacks); SetupWin::setup_combos alphabetize(2, 11).
	SetupRow gr = rule_row(rules, 6, "game_rules", 12, 0, {0, 1, 2, 3, 4, 5, 9});
	alphabetize(gr, 2);
	rows.push_back(gr);
	add_custom_rows(rows, rules, true, !solo);
	apply_game_rules(rows);
	update(rows);
	return rows;
}

// Reads a random-map setup: the generated map's path (in `path`), its players (generated index = the open slots in
// order) and the options. Returns "" or the reason it cannot start.
inline std::string read_random(const std::vector<SetupRow>& rows, int peers, uint32_t seed, const ron::GameFiles& files,
                               std::string& path, std::vector<ron::net::Setup::Player>& players, ron::net::Setup::Options& o) {
	players.clear();
	std::vector<int> count(size_t(peers), 0);
	ron::mapgen::Params mp;
	mp.seed = seed;
	const bool solo = peers <= 1;
	int n = 0;
	for (const SetupRow& r : rows) {
		if (r.rule >= 0 || !r.visible) continue;
		const int ctl = r.sel[0];
		ron::net::Setup::Player pl;
		if (solo) {
			pl.peer = n == 0 ? 0 : -1;
		} else {
			if (ctl == 0) continue;  // closed
			pl.peer = ctl - 2;       // 1 computer -> -1
		}
		pl.who = n++;
		pl.tribe = r.sel[1];
		pl.color = r.sel[2];
		pl.difficulty = r.sel[3];
		pl.team = r.sel[4] > 0 ? r.sel[4] - 1 : -1;
		if (pl.peer >= 0 && pl.peer < peers) count[size_t(pl.peer)]++;
		mp.teams.push_back(pl.team);
		players.push_back(pl);
	}
	if (n < 2) return "A game needs at least two nations.";
	if (!std::all_of(count.begin(), count.end(), [](int k) { return k == 1; }))
		return "Every human player (you and each LAN player) must play exactly one nation.";
	int32_t* opts[kNumOptions] = {&o.resources, &o.tech_cost, &o.reveal, &o.pop_limit, &o.rush, &o.start_age,
	                              &o.end_age, &o.elimination, &o.victory, &o.wonderwin, &o.popwin};
	for (int j = 0; j < kNumOptions; j++) *opts[j] = value_of(rows, kOptionRules[j], -1);
	o.cannon_times = value_of(rows, 15, -1);
	const auto styles = ron::mapgen::styles(files);
	const auto sizes = ron::mapgen::sizes();
	mp.style = styles[size_t(std::clamp(value_of(rows, 1, 0), 0, int(styles.size()) - 1))].file;
	mp.size = sizes[size_t(std::clamp(value_of(rows, 2, 3), 0, int(sizes.size()) - 1))].wcoords;
	mp.start_town = value_of(rows, 8, 2);
	mp.players = n;
	path = ron::mapgen::encode(mp);
	return "";
}

// Nation names (rules.xml tribes, localised), capitalised.
template <class Rules>
std::vector<std::string> nation_names(const Rules& rules) {
	std::vector<std::string> out;
	for (const auto& t : rules.tribes) {
		std::string n = ron::sim::to_utf8(t.name.empty() ? t.eng_name : t.name);
		if (!n.empty()) n[0] = char(std::toupper(static_cast<unsigned char>(n[0])));
		out.push_back(n.empty() ? "Nation " + std::to_string(out.size() + 1) : n);
	}
	return out;
}

inline std::string map_title(const std::string& scenario) {
	std::string name = scenario.substr(scenario.rfind('/') + 1);
	name = name.substr(0, name.rfind('.'));
	if (!name.empty()) name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
	return name;
}

}  // namespace setup_screen
