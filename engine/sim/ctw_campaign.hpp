// Conquer the World: the static data of a campaign map (conquest/CTW_*_Map_01.xml), as ConquestCountries::
// load_country_data @75d630 / init_countries @75f3a0 and ConquestGame::setup_conquest_game @7928c0 read it
// (docs/ctw-spec.md section 1). Read-only after loading; the campaign state (owners, armies, leaders) lives in the
// conquest game (later stages).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "assets/files.hpp"

namespace ron::sim {

// COUNTRY / LINK: a link to another country, over the sea or by land.
struct CtwLink {
	std::string to;
	bool sea = false;
};

// COUNTRY: one territory of the strategic map (ConquestNode's static part).
struct CtwCountry {
	std::string id, name, tileset, continent, card, rare, wonder, capital, owner;
	int32_t red = 0, green = 0, blue = 0;  // its colour in the country-pick texture
	int32_t value = 0, tribute = 0, size = 0, nukes = 0;
	int32_t left = 0, right = 0, top = 0, bottom = 0, x = 0, y = 0;  // map texels
	bool supply_depot = false, priority_target = false;
	std::vector<CtwLink> links;
};

// COLONY (RARE children): an off-map holding that pays tribute.
struct CtwColony {
	std::string id, name, owner, wonder;
	int32_t tribute = -1, value = 0;  // tribute -1: absent
	std::vector<std::string> rares;
};

// TRIBES / TRIBE: a nation of the campaign (FILE the tribe XML, KEY its id).
struct CtwTribe {
	std::string file, key;
	std::string intro, intro_image, victory_conditions, voiceover;
	bool no_standard_uu = false;
	int32_t skill = -1, base_armies = -1;  // -1: absent
	bool no_propose_ally = false, no_eliminating = false;
	std::vector<std::string> bonus_cards, unique_units;
	std::map<std::string, std::string> end_game_images;
};

// CONQUESTSTYLES / <group> / STYLE: a battle style (its attributes as written).
struct CtwStyle {
	std::string group;  // DEFENSIVE, OFFENSIVE, BARBARIAN, CUSTOM, ...
	std::map<std::string, std::string> attrs;
};

struct CtwContinent {
	std::string id, name, barbarian_file, image_file;
};

struct CtwCampaign {
	std::string file;  // the map file, relative to the install
	// ROOT attributes (setup_conquest_game reads them with these defaults).
	std::string name, desc, intro, intro_image, victory_conditions, voiceover, disclaimer, minimap_continents, camera_loc;
	std::string battle_script_file, post_turn_script_file, links_script_file, diplo_response_script_file,
	    diplo_offer_script_file, initialization_script_file, strategy_script_file, post_ai_script_file, hero_unit;
	int32_t starting_age = 0, ending_age = 7, starting_round = 0, turns_per_age = 0;
	int32_t allow_vassals = 0, allow_continue = 0, allow_wrap = 0, client_state = 0, strategic_nukes = 0, ally_move = 0,
	        free_move = 0, no_patriot = 0, territory_income = 0, no_oath_cards = 0;
	int32_t allow_random_nations = 0, allow_random_bonuses = 0;
	float tex_width = 0, tex_height = 0, map_width = 0, map_height = 0, map_scale = 0;
	std::map<std::string, std::string> root_attrs;  // every ROOT attribute, as written

	std::vector<CtwContinent> continents;
	std::vector<CtwCountry> countries;
	std::vector<CtwColony> colonies;
	std::vector<CtwTribe> tribes;
	std::vector<CtwStyle> styles;
	std::vector<std::string> bonus_card_deck;  // BONUSCARDDECK name, in file order (repeats = copies)
	std::vector<std::string> valid_nations;     // VALID_NATION owner
	std::map<std::string, std::string> end_game_images;

	// The country with this id (case-insensitive), or -1.
	int find_country(const std::string& id) const;
};

// Loads conquest/<file> (e.g. "conquest/CTW_World_Map_01.xml"). Throws on a missing or malformed file.
CtwCampaign load_ctw_campaign(const GameFiles& files, const std::string& file);
// The campaign maps of the install (conquest/CTW_*.xml, sorted).
std::vector<std::string> list_ctw_campaigns(const GameFiles& files);

}  // namespace ron::sim
