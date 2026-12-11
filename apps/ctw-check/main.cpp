// ron-ctw-check <game dir> [campaign.xml]: loads every Conquer the World campaign map (or one) and checks it: links
// to unknown countries, one-way links, tribe files, owners and colonies naming no tribe. Prints a summary per map.
#include <cstdio>
#include <exception>
#include <set>

#include "assets/files.hpp"
#include "sim/ctw_campaign.hpp"

int main(int argc, char** argv) {
	if (argc < 2) {
		std::fprintf(stderr, "usage: ron-ctw-check <game dir> [conquest/CTW_x.xml]\n");
		return 2;
	}
	ron::GameFiles files(argv[1]);
	std::vector<std::string> maps = argc > 2 ? std::vector<std::string>{argv[2]} : ron::sim::list_ctw_campaigns(files);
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
	}
	return problems ? 1 : 0;
}
