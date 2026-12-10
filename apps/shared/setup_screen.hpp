// The game setup screen's content, shared by the macOS (Metal) and SDL front ends so that both show the same screen
// and send the same net::Setup: one row per scenario player (who plays it, nation, colour, difficulty, team), then the
// game options with the map's own values preselected.
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "assets/scenario.hpp"
#include "net/lan.hpp"
#include "net/setup.hpp"
#include "mapgen/mapgen.hpp"
#include "sim/game.hpp"

// One row: a label and cyclable cells (each a list of choices); sel holds the chosen index per cell.
struct SetupRow {
	std::string label;
	std::vector<std::vector<std::string>> cells;
	std::vector<int> sel;
	int swatch = -1;  // a cell drawn as a colour swatch (choice i = team colour i)
};

namespace setup_screen {

inline const std::vector<std::string>& headers() {
	static const std::vector<std::string> h = {"Player", "Nation", "Color", "Difficulty", "Team"};
	return h;
}

constexpr int kNumOptions = 11;

// The rows for `sc` (`tribes`: nation names by tribe index). `whos` receives the player of each player row.
inline std::vector<SetupRow> build(const ron::Scenario& sc, const std::string& map_name, const std::vector<std::string>& tribes,
                                   int peers, int difficulty, std::vector<int32_t>& whos) {
	static const char* const kDiff[6] = {"Easiest", "Easy", "Moderate", "Tough", "Tougher", "Toughest"};
	static const char* const kColors[9] = {"Red", "Blue", "Purple", "Green", "Yellow", "Cyan", "White", "Orange", "Grey"};
	ron::Scenario probe = sc;
	const std::vector<int32_t> autoSeats = ron::net::apply_setup(probe, ron::net::Setup(), peers);
	std::vector<SetupRow> rows;
	whos.clear();
	for (const ron::ScenarioPlayer& p : sc.players) {
		if (p.who == ron::sim::kGaiaWho) continue;
		SetupRow r;
		r.label = p.name;
		std::vector<std::string> ctl = {"Computer", peers > 1 ? "You (host)" : "You"};
		for (int i = 1; i < peers; i++) ctl.push_back("LAN player " + std::to_string(i));
		r.cells = {ctl, tribes, std::vector<std::string>(kColors, kColors + 9), std::vector<std::string>(kDiff, kDiff + 6),
		           {"-", "1", "2", "3", "4"}};
		const int diff = p.difficulty > 0 && p.difficulty <= 5 ? p.difficulty : difficulty;
		r.sel = {0, std::clamp(p.tribe, 0, std::max(0, int(tribes.size()) - 1)), std::clamp(p.color, 0, 8), std::clamp(diff, 0, 5), 0};
		r.swatch = 2;
		for (size_t i = 0; i < autoSeats.size(); i++)
			if (autoSeats[i] == p.who) r.sel[0] = int(i) + 1;
		rows.push_back(r);
		whos.push_back(p.who);
	}
	auto opt = [&](const char* label, std::vector<std::string> items, int value) {
		SetupRow r;
		r.label = label;
		r.sel = {std::clamp(value, 0, int(items.size()) - 1)};
		r.cells = {std::move(items)};
		rows.push_back(r);
	};
	opt("Resources:", {"Low", "Standard", "x2", "x3", "x5", "x10", "x20", "Deathmatch"}, 1);
	opt("Technology:", {"Cheap and Fast", "Cheap", "Normal and Fast", "Normal", "Normal and Slow", "Expensive", "Expensive and Slow",
	                    "Very Expensive", "Very Expensive and Slow"},
	    3);
	opt("Reveal Map:", {"No Ally LOS", "Normal", "Explored", "All Visible"}, sc.reveal_map >= 0 ? sc.reveal_map : 1);
	opt("Population:", {"50", "75", "100", "125", "150", "200"}, sc.pop_limit >= 0 ? sc.pop_limit : 5);
	opt("Rush Rules:", {"Standard", "Peace until Classical", "Peace until Medieval", "Peace until Gunpowder", "Peace until Enlightenment",
	                    "Peace until Industrial", "Peace until Modern", "Peace until Information", "Non Violent", "Peace for 2 minutes"},
	    sc.rush_rules);
	opt("Start Age:", {"Ancient", "Classical", "Medieval", "Gunpowder", "Enlightenment", "Industrial", "Modern", "Information"},
	    sc.start_tech);
	// The combo shows GameInfo.ending_technology - 1 (SetupWin::setup_combos); "Early Info" is the last entry.
	opt("End Age:", {"Classical", "Medieval", "Gunpowder", "Enlightenment", "Industrial", "Modern", "Information", "Early Info"},
	    (sc.has_settings ? sc.end_tech : 7) - 1 + (sc.early_info ? 1 : 0));
	opt("Elimination:", {"Conquest", "Capital", "Sudden Death Capital", "Sudden Death"}, sc.elimination);
	opt("Victory:", {"Standard", "Sudden Death", "Conquest", "Score", "Time Limit", "Musical Chairs", "Wonder", "Territory", "Economic",
	                 "Tech Race", "Scenario Victory"},
	    sc.victory);
	opt("Wonder Victory:", {"1 point", "2 points", "3 points", "4 points", "6 points", "8 points", "10 points", "12 points", "14 points",
	                        "16 points", "20 points", "24 points", "None"},
	    sc.wonderwin);
	opt("Territory Goal:", {"30%", "35%", "40%", "45%", "50%", "55%", "60%", "65%", "70%", "75%", "80%", "90%", "None"}, sc.popwin);
	opt("Map:", {map_name}, 0);
	return rows;
}

// Reads the screen back. Returns "" or the reason the setup cannot start.
inline std::string read(const std::vector<SetupRow>& rows, const std::vector<int32_t>& whos, int peers,
                        std::vector<ron::net::Setup::Player>& players, ron::net::Setup::Options& o) {
	players.clear();
	std::vector<int> count(size_t(peers), 0);
	for (size_t i = 0; i < whos.size() && i < rows.size(); i++) {
		ron::net::Setup::Player pl;
		pl.who = whos[i];
		pl.peer = rows[i].sel[0] - 1;
		pl.tribe = rows[i].sel[1];
		pl.color = rows[i].sel[2];
		pl.difficulty = rows[i].sel[3];
		pl.team = rows[i].sel[4] > 0 ? rows[i].sel[4] : -1;
		if (pl.peer >= 0 && pl.peer < peers) count[size_t(pl.peer)]++;
		players.push_back(pl);
	}
	int32_t* opts[kNumOptions] = {&o.resources, &o.tech_cost, &o.reveal, &o.pop_limit, &o.rush, &o.start_age,
	                              &o.end_age, &o.elimination, &o.victory, &o.wonderwin, &o.popwin};
	for (size_t k = 0; k < size_t(kNumOptions) && whos.size() + k < rows.size(); k++) *opts[k] = rows[whos.size() + k].sel[0];
	if (!std::all_of(count.begin(), count.end(), [](int k) { return k == 1; }))
		return "Every human player (you and each LAN player) must play exactly one nation.";
	return "";
}

// ---- random maps: 8 player slots (Closed / Computer / You / LAN players), map style, size and start, then the options.

constexpr const char* kRandomPath = "random:";

inline std::vector<SetupRow> build_random(const ron::GameFiles& files, const std::vector<std::string>& tribes, int peers,
                                          int difficulty, std::vector<int32_t>& whos) {
	static const char* const kDiff[6] = {"Easiest", "Easy", "Moderate", "Tough", "Tougher", "Toughest"};
	static const char* const kColors[9] = {"Red", "Blue", "Purple", "Green", "Yellow", "Cyan", "White", "Orange", "Grey"};
	std::vector<SetupRow> rows;
	whos.clear();
	const int open = std::max(4, peers);
	for (int i = 0; i < 8; i++) {
		SetupRow r;
		std::vector<std::string> ctl = {"Closed", "Computer", peers > 1 ? "You (host)" : "You"};
		for (int k = 1; k < peers; k++) ctl.push_back("LAN player " + std::to_string(k));
		r.cells = {ctl, tribes, std::vector<std::string>(kColors, kColors + 9), std::vector<std::string>(kDiff, kDiff + 6),
		           {"-", "1", "2", "3", "4"}};
		const int ctl_sel = i < peers ? 2 + i : i < open ? 1 : 0;
		r.sel = {ctl_sel, int((i * 5 + 3) % std::max<size_t>(1, tribes.size())), i % 9, std::clamp(difficulty, 0, 5), 0};
		r.swatch = 2;
		rows.push_back(r);
		whos.push_back(i);
	}
	auto opt = [&](const char* label, std::vector<std::string> items, int value) {
		SetupRow r;
		r.label = label;
		r.sel = {std::clamp(value, 0, int(items.size()) - 1)};
		r.cells = {std::move(items)};
		rows.push_back(r);
	};
	ron::Scenario defaults;  // a scenario without settings: the standard values
	std::vector<SetupRow> std_rows;
	{
		std::vector<int32_t> none;
		defaults.has_settings = true, defaults.end_tech = 7, defaults.elimination = 1, defaults.wonderwin = 5, defaults.popwin = 8;
		std_rows = build(defaults, "", tribes, 1, difficulty, none);
	}
	for (const SetupRow& r : std_rows)
		if (r.cells.size() == 1 && r.label != "Map:") rows.push_back(r);
	std::vector<std::string> style_names, size_names;
	for (const auto& s : ron::mapgen::styles(files)) style_names.push_back(s.name);
	for (const auto& s : ron::mapgen::sizes()) size_names.push_back(s.name);
	opt("Map Style:", style_names, 0);
	opt("Map Size:", size_names, 3);
	opt("Start With:", {"Nomad", "City Center Only", "Small Town", "Large Town"}, 2);
	return rows;
}

// Reads a random-map setup: the generated map's path (in `path`), its players (generated index = the open slots in
// order) and the options. Returns "" or the reason it cannot start.
inline std::string read_random(const ron::GameFiles& files, const std::vector<SetupRow>& rows, int peers, uint32_t seed,
                               std::string& path, std::vector<ron::net::Setup::Player>& players, ron::net::Setup::Options& o) {
	players.clear();
	std::vector<int> count(size_t(peers), 0);
	ron::mapgen::Params mp;
	mp.seed = seed;
	int n = 0;
	for (size_t i = 0; i < 8 && i < rows.size(); i++) {
		const int ctl = rows[i].sel[0];
		if (ctl == 0) continue;  // closed
		ron::net::Setup::Player pl;
		pl.who = n++;
		pl.peer = ctl - 2;  // 1 computer -> -1
		pl.tribe = rows[i].sel[1];
		pl.color = rows[i].sel[2];
		pl.difficulty = rows[i].sel[3];
		pl.team = rows[i].sel[4] > 0 ? rows[i].sel[4] : -1;
		if (pl.peer >= 0 && pl.peer < peers) count[size_t(pl.peer)]++;
		mp.teams.push_back(pl.team);
		players.push_back(pl);
	}
	if (n < 2) return "A game needs at least two nations.";
	if (!std::all_of(count.begin(), count.end(), [](int k) { return k == 1; }))
		return "Every human player (you and each LAN player) must play exactly one nation.";
	int32_t* opts[kNumOptions] = {&o.resources, &o.tech_cost, &o.reveal, &o.pop_limit, &o.rush, &o.start_age,
	                              &o.end_age, &o.elimination, &o.victory, &o.wonderwin, &o.popwin};
	size_t k = 8;
	for (int j = 0; j < kNumOptions && k < rows.size(); j++, k++) *opts[j] = rows[k].sel[0];
	const auto styles = ron::mapgen::styles(files);
	const auto sizes = ron::mapgen::sizes();
	if (k < rows.size()) mp.style = styles[size_t(std::clamp(rows[k].sel[0], 0, int(styles.size()) - 1))].file, k++;
	if (k < rows.size()) mp.size = sizes[size_t(std::clamp(rows[k].sel[0], 0, int(sizes.size()) - 1))].wcoords, k++;
	if (k < rows.size()) mp.start_town = rows[k].sel[0], k++;
	mp.players = n;
	path = ron::mapgen::encode(mp);
	return "";
}

// Nation names (rules.xml tribes), capitalised.
template <class Rules>
std::vector<std::string> nation_names(const Rules& rules) {
	std::vector<std::string> out;
	for (const auto& t : rules.tribes) {
		std::string n = ron::sim::to_utf8(t.eng_name.empty() ? t.name : t.eng_name);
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
