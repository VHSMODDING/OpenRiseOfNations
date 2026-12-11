// ron-ctw-check <game dir> [campaign.xml] [--setup [seed]]: loads every Conquer the World campaign map (or one) and
// checks it: links to unknown countries, one-way links, tribe files, owners and colonies naming no tribe. Prints a
// summary per map. --setup also sets each campaign up (ctw_setup_game) and prints the starting leaders.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <exception>
#include <set>

#include "assets/files.hpp"
#include "sim/ctw_campaign.hpp"
#include "sim/ctw_game.hpp"
#include "sim/rules.hpp"

int main(int argc, char** argv) {
	if (argc < 2) {
		std::fprintf(stderr, "usage: ron-ctw-check <game dir> [conquest/CTW_x.xml]\n");
		return 2;
	}
	ron::GameFiles files(argv[1]);
	std::vector<std::string> maps;
	bool setup = false;
	uint32_t seed = 1;
	for (int i = 2; i < argc; ++i) {
		const std::string a = argv[i];
		if (a == "--setup") {
			setup = true;
			if (i + 1 < argc && argv[i + 1][0] != '-') seed = uint32_t(std::strtoul(argv[++i], nullptr, 10));
		} else {
			maps.push_back(a);
		}
	}
	if (maps.empty()) maps = ron::sim::list_ctw_campaigns(files);
	ron::sim::Rules rules;
	ron::sim::CtwRules crules;
	if (setup) {
		rules = ron::sim::load_rules(files);
		crules = ron::sim::load_ctw_rules(files);
		std::printf("conquestrules.xml: %zu cards, %zu stances, %zu attitudes, min_no_attack", crules.bonus_cards.items.size(),
		            crules.stances.items.size(), crules.attitudes.items.size());
		for (int32_t v : crules.min_no_attack) std::printf(" %d", v);
		std::printf(", arrival %d-%d\n", crules.min_arrival_time, crules.max_arrival_time);
	}
	int problems = 0;
	for (const std::string& m : maps) {
		ron::sim::CtwCampaign c;
		try {
			c = ron::sim::load_ctw_campaign(files, m);
		} catch (const std::exception& e) {
			std::printf("%s: FAILED %s\n", m.c_str(), e.what());
			problems++;
			continue;
		}
		size_t links = 0, one_way = 0, unknown = 0, sea = 0;
		for (const auto& k : c.countries) {
			for (const auto& l : k.links) {
				links++;
				sea += l.sea;
				const int t = c.find_country(l.to);
				if (t < 0) {
					unknown++;
					std::printf("  %s: link %s -> unknown %s\n", m.c_str(), k.id.c_str(), l.to.c_str());
					continue;
				}
				bool back = false;
				for (const auto& b : c.countries[size_t(t)].links) back = back || ron::to_lower(b.to) == ron::to_lower(k.id);
				one_way += !back;
				if (!back) std::printf("  %s: one-way link %s -> %s\n", m.c_str(), k.id.c_str(), l.to.c_str());
			}
		}
		std::set<std::string> keys;
		size_t missing_files = 0;
		for (const auto& t : c.tribes) {
			keys.insert(ron::to_lower(t.key));
			if (files.resolve(t.file).empty() && files.resolve("Data/" + t.file).empty()) {
				missing_files++;
				std::printf("  %s: tribe %s file %s not found\n", m.c_str(), t.key.c_str(), t.file.c_str());
			}
		}
		size_t bad_owner = 0;
		for (const auto& k : c.countries)
			if (!k.owner.empty() && !keys.count(ron::to_lower(k.owner))) bad_owner++;
		std::printf("%s: \"%s\" ages %d-%d, %zu countries, %zu links (%zu sea, %zu one-way, %zu unknown), %zu colonies, "
		            "%zu tribes (%zu files missing), %zu styles, deck %zu, %zu owners naming no tribe\n",
		            m.c_str(), c.name.c_str(), c.starting_age, c.ending_age, c.countries.size(), links, sea, one_way, unknown,
		            c.colonies.size(), c.tribes.size(), missing_files, c.styles.size(), c.bonus_card_deck.size(), bad_owner);
		problems += int(unknown + missing_files);
		if (!setup) continue;
		ron::sim::CtwGame g;
		ron::sim::CtwSetupOptions o;
		o.seed = seed;
		o.player_name = "Player";
		try {
			ron::sim::ctw_setup_game(g, files, rules, crules, c, o);
		} catch (const std::exception& e) {
			std::printf("  setup FAILED: %s\n", e.what());
			problems++;
			continue;
		}
		int owned = 0;
		for (const auto& n : g.nodes) owned += n.owner >= 0;
		std::printf("  setup seed %u: player %d (%s), %zu nodes (%d owned), %zu colonies, deck %zu, turns_no_attack %d, "
		            "victory \"%s\"\n",
		            seed, g.player_tribe, g.player_tribe >= 0 ? g.tribes[size_t(g.player_tribe)].name.c_str() : "-",
		            g.nodes.size(), owned, g.colonies.size(), g.bonus_card_deck.size(), g.turns_no_attack,
		            g.victory_conditions.substr(0, 60).c_str());
		for (int t = 0; t < ron::sim::kCtwTribes; ++t) {
			const auto& l = g.leaders[size_t(t)];
			if (!l.valid) continue;
			std::string cards;
			for (const auto& k : l.bonus_cards) cards += (cards.empty() ? "" : ", ") + g.card_name(k, false);
			std::printf("    %2d %-12s %-22s capital %-18s nodes %2d armies %d tribute %3d skill %3d terr %2d rates "
			            "%d/%d/%d/%d/%d/%d rares %zu wonders %zu cards [%s]\n",
			            t, g.tribes[size_t(t)].key.c_str(), l.name.c_str(),
			            l.capital >= 0 ? (g.nodes[size_t(l.capital)].name + "/" + g.nodes[size_t(l.capital)].capital_name).c_str() : "-",
			            g.nodes_controlled(t, true), g.num_armies(t), l.tribute, l.inherent_skill, l.territory_value,
			            l.base_rate[0], l.base_rate[1], l.base_rate[2], l.base_rate[3], l.base_rate[4], l.base_rate[5],
			            l.rare_resources.size(), l.wonders.size(), cards.c_str());
		}
		int cards_on_map = 0;
		for (const auto& n : g.nodes) cards_on_map += n.bonus_card.type >= 0;
		std::printf("    %d node cards; warnings %zu\n", cards_on_map, g.warnings.size());
		for (const auto& w : g.warnings) std::printf("    ! %s\n", w.c_str());
	}
	return problems ? 1 : 0;
}
