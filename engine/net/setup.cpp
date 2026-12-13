#include "net/setup.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>

#include "sim/game.hpp"
#include "sim/checksum.hpp"
#include "mapgen/mapgen.hpp"

namespace ron::net {

namespace {

const char* const kAgeTechs[7] = {"Classical Age", "Medieval Age", "Gunpowder Age", "Enlightenment Age",
                                  "Industrial Age", "Modern Age", "Information Age"};

// Scenario header settings and the players' starting stockpiles / ages from the game options.
void apply_options(ron::Scenario& sc, const Setup::Options& o) {
	if (o.reveal >= 0) sc.reveal_map = o.reveal;
	if (o.pop_limit >= 0) sc.pop_limit = o.pop_limit;
	const bool header = o.rush >= 0 || o.start_age >= 0 || o.end_age >= 0 || o.elimination >= 0 || o.victory >= 0 ||
	                    o.wonderwin >= 0 || o.popwin >= 0;
	if (header && !sc.has_settings) {
		sc.has_settings = true;  // the defaults of a scenario without settings
		sc.end_tech = 7;
	}
	if (o.rush >= 0) sc.rush_rules = o.rush;
	if (o.cannon_times >= 0) sc.cannon_times = o.cannon_times;
	if (o.end_age >= 0) {
		// SetupWin::setup_game @5b3945: the combo index + 1; "Early Info Age" (7) plays as Information (7) with
		// GameInfo.flags bit 31.
		sc.early_info = o.end_age == 7;
		sc.end_tech = (sc.early_info ? 6 : o.end_age) + 1;
	}
	if (o.elimination >= 0) sc.elimination = o.elimination;
	if (o.victory >= 0) sc.victory = o.victory;
	if (o.wonderwin >= 0) sc.wonderwin = o.wonderwin;
	if (o.popwin >= 0) sc.popwin = o.popwin;
	if (o.start_age >= 0 && o.start_age <= 7) {
		sc.start_tech = o.start_age;
		for (ron::ScenarioPlayer& p : sc.players) {
			// The age is the number of age techs a player knows: keep the others, set the first start_age.
			std::vector<std::string> techs;
			for (const std::string& t : p.techs) {
				if (std::find(std::begin(kAgeTechs), std::end(kAgeTechs), t) == std::end(kAgeTechs)) techs.push_back(t);
			}
			for (int a = 0; a < o.start_age; a++) techs.push_back(kAgeTechs[a]);
			p.techs = techs;
			if (std::find(p.child_order.begin(), p.child_order.end(), uint16_t(38)) == p.child_order.end())
				p.child_order.insert(p.child_order.begin(), 38);
		}
	}
	if (o.resources >= 0) {
		// startingresources: Low halves the map's stockpiles; x2 .. x20 multiply them; Deathmatch gives 20000 of each.
		static const int mul[8] = {0, 1, 2, 3, 5, 10, 20, 0};
		for (ron::ScenarioPlayer& p : sc.players) {
			for (ron::ScenarioPlayer::Stock& s : p.stockpile) {
				if (o.resources == 0) s.amount /= 2;
				else if (o.resources == 7) s.amount = 20000;
				else if (o.resources < 7) s.amount *= mul[o.resources];
			}
		}
	}
}

}  // namespace

void apply_game_options(sim::Game& g, const Setup& st, bool multiplayer) {
	g.multiplayer = multiplayer;
	if (st.difficulty >= 0) g.info.difficulty = uint8_t(std::clamp(st.difficulty, 0, 5));
	g.info.team.fill(-1);
	g.info.player_difficulty.fill(-1);
	for (const auto& p : st.players) {
		if (p.who < 0 || p.who >= 8) continue;
		if (p.difficulty >= 0) g.info.player_difficulty[size_t(p.who)] = int8_t(std::clamp(p.difficulty, 0, 5));
		if (p.team >= 0 && p.team <= 8) g.info.team[size_t(p.who)] = int8_t(p.team);
	}
	const Setup::Options& o = st.options;
	if (o.tech_cost >= 0) g.info.tech_cost = uint8_t(o.tech_cost);
	if (o.resources >= 0) g.info.starting_resources = uint8_t(o.resources);
	if (o.reveal >= 0) g.info.reveal_map = uint8_t(o.reveal);
	mapgen::Params mp;
	if (mapgen::decode(st.scenario, mp)) {
		// Generated Small/Large Town starts change the city and citizen count, but place no supporting
		// buildings. Use the city-only opening so the AI builds a library before trying to research.
		// Keep the requested preset in the map path for generation, saves and LAN peers.
		g.info.starting_town = uint8_t(g.ctw ? mp.start_town : std::min(mp.start_town, 1));
		const int players = std::clamp(mp.players, 1, 8);
		std::stable_sort(g.info.start_order.begin(), g.info.start_order.begin() + players, [&](int a, int b) {
			const int ta = size_t(a) < mp.teams.size() && mp.teams[size_t(a)] >= 0 ? mp.teams[size_t(a)] : 100 + a;
			const int tb = size_t(b) < mp.teams.size() && mp.teams[size_t(b)] >= 0 ? mp.teams[size_t(b)] : 100 + b;
			return ta < tb;
		});
	}
}

std::vector<int32_t> apply_setup(ron::Scenario& sc, const Setup& st, int peers) {
	apply_options(sc, st.options);
	std::vector<int32_t> seats(size_t(std::max(1, peers)), -1);
	// Every scenario player is a nation (who 0 included); gaia never appears in the player list.
	auto playable = [](const ron::ScenarioPlayer& p) { return p.who != ron::sim::kGaiaWho; };
	if (st.players.empty()) {
		// The file's "human" flag marks the slots open to people in a multiplayer game. Peer 0 takes the first of them,
		// the other peers the next players in file order; every player nobody plays becomes a computer player.
		std::vector<int32_t> order;
		for (const ron::ScenarioPlayer& p : sc.players)
			if (playable(p) && p.is_human) order.push_back(p.who);
		for (const ron::ScenarioPlayer& p : sc.players)
			if (playable(p) && !p.is_human) order.push_back(p.who);
		for (size_t k = 0; k < seats.size() && k < order.size(); k++) seats[k] = order[k];
		for (ron::ScenarioPlayer& p : sc.players) {
			if (!playable(p)) continue;
			p.is_human = std::find(seats.begin(), seats.end(), p.who) != seats.end() ? 4 : 0;
		}
		return seats;
	}
	std::map<int32_t, ron::net::Setup::Player> cfg;
	for (const auto& pl : st.players) cfg[pl.who] = pl;
	bool teams = false;
	for (ron::ScenarioPlayer& p : sc.players) {
		auto it = cfg.find(p.who);
		if (!playable(p) || it == cfg.end()) continue;
		const auto& c = it->second;
		p.is_human = c.peer >= 0 ? 4 : 0;
		if (c.peer >= 0 && c.peer < int(seats.size())) seats[size_t(c.peer)] = p.who;
		if (c.tribe >= 0) p.tribe = c.tribe;
		if (c.difficulty >= 0) p.difficulty = c.difficulty;
		if (c.color >= 0) p.color = c.color;
		teams |= c.team >= 0;
	}
	if (teams) {
		auto team_of = [&](int32_t who) {
			auto it = cfg.find(who);
			return it == cfg.end() || it->second.team < 0 ? 100 + who : it->second.team;  // no team: alone
		};
		for (ron::ScenarioPlayer& p : sc.players) {
			if (!playable(p)) continue;
			std::vector<ron::ScenarioPlayer::Diplo> d;
			for (const auto& e : p.diplomacy)
				if (e.who == ron::sim::kGaiaWho) d.push_back(e);
			for (const ron::ScenarioPlayer& q : sc.players) {
				if (!playable(q) || q.who == p.who) continue;
				d.push_back({q.who, team_of(p.who) == team_of(q.who) ? 2 : 0, 0});
			}
			p.diplomacy = d;
			p.has_diplomacy = true;
			if (std::find(p.child_order.begin(), p.child_order.end(), uint16_t(41)) == p.child_order.end())
				p.child_order.push_back(41);
		}
	}
	return seats;
}

uint32_t state_checksum(const sim::Game& g, const sim::GameView& v) {
	(void)v;
	const uint64_t h = sim::state_digest(g);
	return uint32_t(h) ^ uint32_t(h >> 32);
}

}  // namespace ron::net
