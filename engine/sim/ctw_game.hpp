// Conquer the World: the campaign state (ConquestGame 0x14bc, ConquestNode 0xac, ConquestLeader 0x484,
// ConquestLink 0xa4, ConquestPiece 0x30, ConquestColony 0x54) and its setup (docs/ctw-spec.md section 2).
// Single player and outside the lockstep simulation: the campaign has its own Random (ConquestGame::random).
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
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

// ConquestNewsItem (0x18) and the headline that ConquestNews::add_* builds with it (kept as its loc string and
// arguments; the interface formats it).
enum CtwNewsType : int32_t {
	kCtwNewsConquest = 0, kCtwNewsOverrun, kCtwNewsFailedInvasion, kCtwNewsWar, kCtwNewsPeace, kCtwNewsAlly,
	kCtwNewsVassal, kCtwNewsBuyCard, kCtwNewsBuyInfra, kCtwNewsBonusCard, kCtwNewsBuyNuke
};
struct CtwNewsItem {
	int32_t tribe = -1, tribe2 = -1, node = -1, node2 = -1, type = 0, no_arrow = 0;
	int32_t headline_loc = -1;  // loc_str_array offset of the headline format
	int32_t variant = 0;        // add_conquest: 0 normal, 1 barbarian loser, 2 eliminated, 3 took the capital
};

// A popup the strategic layer raises (Popup::init + BasePop::exec): the text is a loc string (offset) with its
// parse arguments, or a literal. yes_no popups are answered >= 0 (yes) or < 0 (no); the others are messages.
struct CtwPopup {
	int32_t loc = -1;
	std::vector<std::string> args;
	std::string text;  // literal text (script popups) when loc < 0
	bool yes_no = false;
	std::string kind;  // a short tag for logs and tests ("demand_tribute", "end_turn", ...)
};

class CtwGame;
// The strategic layer's presentation: every popup goes through it synchronously (the game blocks in BasePop::exec).
// The defaults answer yes / OK, pick the first card and never skip an invasion of the player.
struct CtwUi {
	virtual ~CtwUi() = default;
	virtual int popup(CtwGame&, const CtwPopup&) { return 0; }
	virtual int pick_card(CtwGame&, const std::vector<CtwCard>&) { return 0; }  // ConquestPickCardWin::exec
	virtual bool skip_attack_pref(CtwGame&) { return false; }  // prefs2 "Skip attack?" (a debug preference)
};

// ConquestWin's state that the game logic reads and writes (the window itself is the interface, stage 4).
struct CtwWinState {
	int32_t picking_node = -1;  // 1 the player picks an army's node, 7 removes one, 10 nuke target
	int32_t cur_country = -1, cur_link = -1;
	int32_t overrun = 0, resolving_overrun = 0, ai_nuke = 0, nuke_effect = 0;
	int32_t dragging_attack_node = -1, dragging_move_node = -1;
	int32_t invade = 0;          // ConquestInvadeWin::exec requested (the AI attacks the player)
	int32_t negotiate_from = -1;  // ConquestNegotiateWin::exec requested by an AI offer (that tribe)
	int32_t place_armies_on_exit = 0;
	int32_t end_screen_shown = 0, begin_turn = 0;
};

// The strategic script offer (ScriptConquestDiploOffer, the ConquestDiploOffer script struct).
struct CtwDiploOffer {
	std::string tribe, tribe2;
	int32_t accepted = 0, counter_offer = 0, tribe_trib = 0, tribe2_trib = 0, disable_counter_offer = 0;
	std::vector<std::string> tribe_terr, tribe2_terr, tribe_col, tribe2_col, tribe_cards, tribe2_cards;
	std::string offer_type, response, id;
};

struct CtwScripts;  // engine/sim/ctw_script.cpp: the strategic BigHugeScript run time

class CtwGame {
public:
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

	// ---- run time (ConquestGame::clear / clear_runtime_data defaults)
	std::string map_id;  // get_ctw_campaign
	// ConquestStyles' play counts: ("type/name" of a battle style, times played); filled by the battles (stage 3).
	std::vector<std::pair<std::string, int32_t>> times_played;
	const GameFiles* files = nullptr;
	CtwUi* ui = nullptr;  // null: CtwUi's defaults
	std::shared_ptr<CtwScripts> scripts;
	CtwWinState win;
	int32_t initialized = 0, in_setup = 0, ret_from_scen = -1, post_turn_proc = 0, next_tribe = 0, step_ai = 0;
	int32_t processed_results = 0, process_player_armies = 0, resolving_player_attack = 0;
	int32_t has_fought_barbarian = 0, shown_dangerous_attack = 0, attacking_piece = -1, attacking_tribe = -1;
	int32_t army_lost = 0, continuing = 0, tribute_amt = 0, need_defensive_bonus = 0, no_new_armies = 0;
	int32_t hide_supply_depots = 0, nukes_launched_this_turn = 0, moves_disabled = 0, last_battle_victory = -1;
	int32_t talleyrand_diplo_tribe = -1, talleyrand_diplo_state = -1, fouche_tribe = -1, reject_bribe = 0;
	int32_t playing_teleport_card = 0, finished_espionage = 0, nuke_launch_turns = -1, disable_nuke_buying = 0;
	// The nuclear exchange (Cold War): each side's nukes (a node index per nuke) and the nodes they target.
	std::vector<int32_t> tribe_nukes, tribe2_nukes, tribe_nuke_targets, tribe2_nuke_targets;
	int32_t disable_espionage = 0, defcon_level = 0, cheat_scen_index = -1, cheat_scen_cat = -1;
	int32_t style_index1 = -1, style_index2 = -1;
	// valid_tribes: LinkList<int,short> of the AI tribes still to play this round (ordered by a random metric),
	// with its current node.
	std::vector<std::pair<int32_t, int16_t>> valid_tribes;
	size_t valid_cur = 0;
	std::vector<int32_t> overrun_armies;
	std::vector<std::pair<int32_t, int32_t>> available_links;  // (node, link index) of the current tribe's links
	std::vector<CtwNewsItem> news;
	std::vector<std::pair<std::string, int32_t>> stored_ints, diplo_deals;  // NamedSimpleArray (case-insensitive)
	std::vector<std::pair<std::string, std::string>> stored_strs;
	std::string end_game_text, end_game_title, no_negotiation_text, sub_goal1, sub_goal2;
	std::vector<std::string> log;  // popups and script messages, for tests and debugging

	CtwNodeLink& alink(int i) { return nodes[size_t(available_links[size_t(i)].first)].links[size_t(available_links[size_t(i)].second)]; }
	const CtwNodeLink& alink(int i) const { return nodes[size_t(available_links[size_t(i)].first)].links[size_t(available_links[size_t(i)].second)]; }
	int32_t stance(int a, int b) const;  // leaders[a].stances[b]; b == -1 reads base_rate[5] as the game does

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

// ---- the turn (docs/ctw-spec.md section 3)
// ConquestWin::post_turn_processing @775830 without the drawing: one step of the AI phase. The player's turn ends
// with ctw_end_turn (skip) or a battle (stage 3); each call then plays one AI tribe until the round ends.
void ctw_post_turn_processing(CtwGame& g);
// Runs post_turn_processing until the player's next turn, the end of the game, or a decision of the player
// (an invasion to fight, armies to place). Returns the number of steps.
int ctw_run_ai_phase(CtwGame& g, int max_steps = 1000);
// ConquestGame::end_turn @792700: the player skips the attack for tribute (asks first). True when skipped.
bool ctw_end_turn(CtwGame& g);
// ConquestGame::find_available_links @794d80 (the "links" script first). Returns their count.
int ctw_find_available_links(CtwGame& g, int tribe);
// Places the player's army at `node` while picking_node is 1 (ConquestWin's click), then asks for the next.
bool ctw_player_place_army(CtwGame& g, int node);
// The player's army at `node` disbanded while picking_node is 7.
bool ctw_player_remove_army(CtwGame& g, int node);
// The player declines to fight the invasion (resolve_ai_strategy's "Skip attack?" path): continues the AI phase.
void ctw_player_skip_invasion(CtwGame& g);

// The nuclear exchange (Cold War). While picking_node is 10 the player targets one enemy node per nuke
// (ConquestWin::on_left_click; true when taken); ConquestGame::can_target_nuke: 0 ok, 1 the capital must be last,
// 2 not an enemy node, 3 already targeted, -1 no node. When nuke_effect is set the interface shows the strikes,
// then calls ctw_finish_nuke_effect (draw_nuke_effect's end: the_only_move_is_not_to_play).
int ctw_can_target_nuke(const CtwGame& g, int node);
bool ctw_player_nuke_target(CtwGame& g, int node);
void ctw_finish_nuke_effect(CtwGame& g);

// Leader queries the interface needs (ConquestLeader).
int32_t ctw_attitude(const CtwGame& g, int who, int other);  // get_attitude @7a2e80
int32_t ctw_war_cost(const CtwGame& g, int who, int other);  // get_war_cost @79c150
int32_t ctw_card_cost(const CtwGame& g, int who);            // get_bonus_card_cost @7a1ab0
std::string ctw_tribe_key(const CtwGame& g, int tribe);       // the global tribe's eng_name (scripts' names)
int32_t ctw_find_tribe(const CtwGame& g, const std::string& key);  // Tribes::find on the global tribes

}  // namespace ron::sim
