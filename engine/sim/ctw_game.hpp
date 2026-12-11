// Conquer the World: the campaign state (ConquestGame 0x14bc, ConquestNode 0xac, ConquestLeader 0x484,
// ConquestLink 0xa4, ConquestPiece 0x30, ConquestColony 0x54) and its setup (docs/ctw-spec.md section 2).
// Single player and outside the lockstep simulation: the campaign has its own Random (ConquestGame::random).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "sim/ctw_campaign.hpp"
#include "sim/random.hpp"
#include "sim/rules.hpp"

namespace ron::sim {

constexpr int kCtwTribes = 24;     // ConquestLeaders: one leader per tribe slot
constexpr int kCtwCardTypes = 38;  // conquest_bonus_cards
constexpr int kCtwDifficulties = 6;

// Data/conquestrules.xml (ConquestGame::init_rules_data @78d460): the categories and the per-difficulty values.
struct CtwRules {
	CategoryList stances, attitudes, bonus_cards, map_styles, game_cats, rankings;
	std::array<int32_t, kCtwDifficulties> min_no_attack{};  // MIN_NO_ATTACK / DIFFICULTY<n> val (-1 absent)
	int32_t min_arrival_time = 0, max_arrival_time = 0;     // ARMIES
};
CtwRules load_ctw_rules(const GameFiles& files, const std::string& lang_suffix = std::string());

// ConquestBonusCard: a card type (conquest_bonus_cards index) and its variant (the tribe of an Oath of Fealty, the
// tech category of a Eureka, the resource of an Economic Boom, a unit type or an amount).
struct CtwCard {
	int32_t type = -1, max_amt = -1, tribe = -1;
	bool operator==(const CtwCard& o) const { return type == o.type && max_amt == o.max_amt && tribe == o.tribe; }
};

// ConquestLink: one way, from the node that holds it.
struct CtwNodeLink {
	int32_t to = -1, from = -1, sea = 0, distance = -1, battle_cat = -1, battle_index = -1;
	std::vector<int32_t> opponents, opponent_nodes, supporters, supporter_nodes, add_supporter_armies;
};

// ConquestNode flags (+0x30).
enum : uint32_t { kCtwNodeCapital = 2, kCtwNodeSupplyDepot = 4, kCtwNodePriorityTarget = 0x10 };

struct CtwNode {
	int32_t owner = -1, level = 0, turns_held = 0, founder = -1, node = -1, wonder = -1;
	int32_t common_resource = -1, common_rate = 0, rare_resource = -1, tileset = -1, continent = -1, tribute = 0;
	uint32_t flags = 0;
	int32_t value = 0, nukes = 0, nuked_off_at_the_hip = 0, tech_cat = -1;
	std::string capital_name;
	CtwCard bonus_card;
	std::string name, id;
	std::vector<CtwNodeLink> links;
	int32_t card_target = -1;

	bool is_capital() const { return (flags & kCtwNodeCapital) != 0; }
};

// Defaults: ConquestLeader::clear @79c7f0 (close @79c8c0 frees the arrays; neither touches the name).
struct CtwLeader {
	int32_t diplo = -1, tribe = -1, capital = -1, capital2 = -1, tech_level = 0, nodes_controlled = 0;
	int32_t territory_value = 0, supply_depots = 0, tribute = -1, visible_node_level = 1, strength = 0;
	int32_t attack_link = -1, inherent_skill = 0, num_cards_purchased = 0, wonder_cards_purchased = 0;
	int32_t num_overruns = 0, prev_node_attacked = -1, vassal_of = -1;
	std::array<int32_t, 6> base_rate{};
	std::array<int32_t, kCtwTribes> stances{}, stance_time{}, attitude_base{}, no_attack_time{}, bribe_paid{},
	    nodes_won_from{};
	std::array<int32_t, kCtwCardTypes> bonus_card_types_played{};
	int32_t colony_blockade = 0, base_armies = 1, no_gunpowder = 0;
	uint8_t no_strat_resources = 0, eliminated_by = 0xff, no_eliminating = 0, no_propose_ally = 0, total_techs = 0;
	uint8_t valid = 0, active = 0;
	std::vector<int32_t> rare_resources, rare_resources_num, wonders, techs, continents;
	std::vector<CtwCard> bonus_cards;
	uint32_t fought = 0, met = 0;  // BitMask<24>
	std::string name;
	std::vector<uint8_t> bonus_cards_selected;
	std::vector<int32_t> new_nodes, no_attack, no_declare_war;
};

// ConquestPiece: an army on the strategic map, in its owner's list.
struct CtwPiece {
	int32_t type = 0;  // 0 army
	int32_t dragging = 0, visible = 1, moved = 0, dir = 0, move_node = -1, attack_node = -1, node = -1;
	float loc_x = 0, loc_y = 0;
};

struct CtwColonyState {
	std::string id, name;
	std::vector<int32_t> rares;
	int32_t wonder = -1, value = 0, tribute = -1, owner = -1;
};

// A tribe of the campaign (ConquestGame::ctw_tribes, Tribes::init from the map's TRIBES).
struct CtwTribeInfo {
	std::string key, file, name;
	std::vector<std::string> cities, leaders;
};

struct CtwSetupOptions {
	int32_t player_tribe = -1;  // -1: random among the campaign's valid nations
	int32_t difficulty = 3;     // 0 easiest .. 5 toughest
	uint32_t seed = 1;          // ConquestGame::seed (the game uses the "seed" pref or timeGetTime)
	bool random_nations = false, random_bonuses = false;
	std::string player_name;  // the profile name, given to the player's leader
};

struct CtwGame {
	const Rules* rules = nullptr;
	const CtwRules* crules = nullptr;
	std::string map_file;
	int32_t player_tribe = -1, difficulty = 0;
	uint32_t seed = 0;
	Random random;
	int32_t link = -1, cur_round = 0, num_turns = 0, turns_skipped = 0, cur_age = 0;
	int32_t num_strategic_cards = 0, num_tactical_cards = 0, game_end = 0, turns_no_attack = 0, tribe_must_attack = -1;
	std::array<int32_t, kCtwTribes> city_name_mark{};
	int32_t return_to_node = -1;
	int32_t allow_wrap = 0, client_state = 0, hero_type = -1, allow_vassals = 0, allow_continue = 0;
	int32_t strategic_nukes = 0, ally_move = 0, free_move = 0, no_patriot = 0, territory_income = 0, no_oath_cards = 0;
	int32_t starting_age = 0, ending_age = 7, starting_round = 0, scen_per_age = 0;
	int32_t random_nations = 0, random_bonuses = 0;
	std::string battle_script_file, post_turn_script_file, links_script_file, diplo_response_script,
	    diplo_offer_script, initialization_script, strategy_script, post_ai_script;
	std::string victory_conditions, map_name;

	std::vector<CtwNode> nodes;
	std::array<CtwLeader, kCtwTribes> leaders;
	std::vector<CtwColonyState> colonies;
	std::array<std::vector<CtwPiece>, kCtwTribes> pieces;
	std::vector<std::string> continents;      // the continent names, by index
	std::vector<std::string> bonus_card_deck;  // keys of conquest_bonus_cards, in deck order
	std::vector<int32_t> continents_captured;
	std::vector<CtwTribeInfo> tribes;
	int32_t total_territory = 0;
	std::vector<std::string> warnings;

	// The effective owner of a node: its owner, or the owner's master when the owner is a vassal (-1 unowned).
	int32_t node_master(int n) const;
	int32_t nodes_controlled(int tribe, bool count_vassals) const;  // ConquestLeader::get_nodes_controlled
	int32_t num_armies(int tribe) const { return int32_t(pieces[size_t(tribe)].size()); }
	std::string card_name(const CtwCard& c, bool display) const;  // ConquestBonusCard::get_name
	int32_t find_node(const std::string& id) const;                // ConquestNodes::find (id, case-insensitive)
};

// ConquestGame::init (ConquestLeaders::init) + set_setupwin_data + ConquestCountries::load_country_data +
// setup_conquest_game, without the scripts (compiled and run in stage 2b). Throws on unusable data.
void ctw_setup_game(CtwGame& g, const GameFiles& files, const Rules& rules, const CtwRules& crules,
                    const CtwCampaign& campaign, const CtwSetupOptions& opts);

// Node operations (ConquestNode::transfer_to @7a6a90, ConquestPieces::add_army @7ae6a0).
void ctw_transfer_node(CtwGame& g, int node, int to_tribe, int army_from, bool take_card, bool setup);
void ctw_add_army(CtwGame& g, int node, bool can_move);

// ConquestGame::assign_bonuses @78b140 (clear_round_data, territory values and resource rates, card counts).
void ctw_assign_bonuses(CtwGame& g);

}  // namespace ron::sim
