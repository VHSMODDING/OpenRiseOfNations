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
	// ARMIES / UNIT (ConquestGame::army_comp, a TypeSpec each): an army on the battle map, its units by type name (the
	// battle's Types::get_type_index resolves them), count and least difficulty (always, for a human).
	struct ArmyUnit {
		std::string type;
		int32_t num = 0, min_diff = 0;
	};
	std::vector<ArmyUnit> army_comp;
	std::vector<CtwStyle> styles;  // CONQUESTSTYLES: the battle styles of a map without its own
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
	// BasePop::button: the buttons' loc_str_array offsets, in order. popup() then returns the button pressed, from 1
	// (BasePop's result), 0 when the popup closes without one.
	std::vector<int32_t> buttons;
	std::string kind;  // a short tag for logs and tests ("demand_tribute", "end_turn", ...)
};

// A battle style (ConquestStyle 0x178, ConquestStyle::init @7a7ce0): the tactical game's rules, scripts and map for
// one kind of battle. Category ids index the rules.xml lists (eliminations, victories, gamestyles, ...); -1 = unset.
struct CtwBattleStyle {
	int32_t elimination = -1, victory = -1, team_style = 1, rush_rule = -1, starting_resource = -1, game_rule = -1;
	int32_t reveal_map = -1, reveal_buildings = 0, probability = 100, min_players = 2, default_style = 0;
	int32_t map_style = 0, map_size = -1;  // conquest_map_styles (8 Custom: custom_map), mapsizes
	std::array<int32_t, 6> additional_opponents{};  // per difficulty
	int32_t land_only = 0, water_only = 0, min_victory = -1, max_victory = -1, min_age = 0, opp_team_together = 0;
	int32_t no_rare = 0, no_hero = 0, not_first_time = 0, times_played = 0, enemy_override = -1, enemy_override_tribe = -1;
	int32_t player_start_x = -1, player_start_y = -1, ai_start_x = -1, ai_start_y = -1;
	std::string setup_script, runtime_script, bonus_script, description, title, id, objective, victory_text, defeat_text;
	std::string custom_map;
};

// A tactical game slot (GameInfo.player[k]) as setup_scenario fills it.
struct CtwBattlePlayer {
	int32_t tribe = -1, team = 0, who = 0;
	uint32_t flags = 0;  // 1 in use, 7 the human player
	std::string name;
	bool barbarian = false;  // a slot of the barbarian tribe (Tribe::set_barbarian)
};

// What ConquestGame::setup_scenario @7999e0 (with setup_scenario_rules @78cc80 and ConquestStyle::set_game_rules
// @7a9440) writes into GameInfo for the battle of the current link: the front end turns it into a tactical game.
struct CtwBattle {
	int32_t link = -1;           // available_links index (-1: espionage / sandbox)
	bool player_defends = false;
	int32_t from = -1, to = -1;  // the link's nodes
	int32_t category = -1, style = -1;  // conquest_game_cats index and the style in it
	// GameInfo settings (rules.xml list indexes; -1 keeps the game's default).
	int32_t starting_technology = 0, ending_technology = 0, wonderwin = 12, game_rules = 1, team_style = 1;
	int32_t reveal_map = 1, difficulty = 0, victory = -1, elimination = -1, rush_rules = -1, starting_resources = -1;
	int32_t map_size = -1, starting_town = -1, score_goal = -1, time_limit = -1, popwin = -1, econwin = -1;
	int32_t custom_time_limit = -1;  // ScenarioData::custom_time_limit (minutes; time_limit 8 = custom)
	int32_t num_players = 0;
	std::vector<CtwBattlePlayer> players;  // slot 0 the player
	std::vector<int32_t> allied_punks;     // the player's allies that support without a slot (non-default styles)
	int32_t ally_tribute = 0;  // what each of one or two allied_punks sent instead (ctw_ally_failure_comp), else 0
	int32_t barbarian_tribe = -1, barbarian_continent = -1;
	int32_t tileset = -1;  // the territory's tileset (TileSet::available_tilesets index; build_conquest_game)
	// ConquestGame::start_add_armies by start slot (start_who holds the leader indexes): card 5 adds one; the start
	// armies on the battle map (ConquestGame::build_units) are not built yet.
	std::array<int32_t, 8> start_add_armies{};
	std::string runtime_script, setup_script, objective, victory_message, defeat_message, custom_map;
};

// ReinforcementArmy (0x24): an army of a neighbouring territory joining the battle. who 0 the player's side, 1 the
// enemy's; time in seconds (the arrival times are cumulative draws); the place on the battle map is not computed
// yet (find_reinforcement_loc, -1).
struct CtwReinforcement {
	int32_t time = 0, placed = 0, who = 0, node = -1, loc_x = -1, loc_y = -1, dest_x = -1, dest_y = -1;
};

// What process_results reads from the tactical game (filled by the front end, stage 3c, or by a test).
struct CtwBattleCity {  // a city of the battle tied to a territory (City flags 0x11; its conquest node)
	int32_t player = -1, node = -1;
	std::string name;
};
struct CtwBattleResult {
	int32_t mode = 0;          // 0 a played game, 1 the victory cheat, 2 the loss cheat
	bool victory = false;      // info.player[0].flags & 0x100
	int32_t ticks = 0;         // Game::tick (player_time)
	bool armageddon = false;   // Game::armageddon reached the limit (armageddon + per team + per nation, x resources)
	int32_t player_defeat_type = 0;  // Leader 0's defeat_type (10: game_end 9)
	int32_t bonus_amt = -1;    // ConquestStyle::get_bonus_amt: the style's bonus script run in the battle (-1 none)
	std::string bonus_text;
	std::vector<int32_t> wonders_destroyed;  // wonder types 0x20e..0x21e someone had and no living player has
	bool rename_cities = false;  // the cities' names go to their territories (ctw_read_battle: barbarians' left out)
	std::vector<CtwBattleCity> cities;  // by player, then city
};

class CtwGame;
// The strategic layer's presentation: every popup goes through it synchronously (the game blocks in BasePop::exec).
// The defaults answer yes / OK, pick the first card and never skip an invasion of the player.
struct CtwUi {
	virtual ~CtwUi() = default;
	virtual int popup(CtwGame&, const CtwPopup&) { return 0; }
	virtual int pick_card(CtwGame&, const std::vector<CtwCard>&) { return 0; }  // ConquestPickCardWin::exec
	virtual bool skip_attack_pref(CtwGame&) { return false; }  // prefs2 "Skip attack?" (a debug preference)
	// ConquestWonderWin::exec: the wonder a wonder card builds (an index into `wonders`, -1 cancels).
	virtual int pick_wonder(CtwGame&, const std::vector<int32_t>& wonders) { return wonders.empty() ? -1 : 0; }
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
	// The player's own windows. selected_card: the strategic card being played (picking_node 0); negotiate_with:
	// ConquestNegotiateWin opened by the player (picking_node 8) with that tribe; nuke_key_on: the Cold War key.
	int32_t selected_card = -1, negotiate_with = -1, nuke_key_on = 0;
	int32_t dragging_piece = -1;
	std::string negotiate_reply;  // the other side's answer to the player's last proposal (the window's text)
	// ConquestWin::add_error: messages the interface shows for a few seconds (it drains the list).
	std::vector<CtwPopup> errors;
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
	// ConquestGame +0x5dc help_pointers_shown (DynamicBitMask of 22): bit i = CONQUESTHELPPOINTER i of conquest.xml
	// shown once (ConquestWin::show_help_pointer sets it even with the hints off). Only the interface reads it.
	uint32_t help_pointers_shown = 0;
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
	std::vector<std::string> barbarian_files;  // by continent: its barbarians' nation file (default barbarians.xml)
	std::vector<std::string> bonus_card_deck;  // keys of conquest_bonus_cards, in deck order
	std::vector<int32_t> continents_captured;
	std::vector<CtwTribeInfo> tribes;
	int32_t total_territory = 0;
	std::vector<std::string> warnings;

	// ---- run time (ConquestGame::clear / clear_runtime_data defaults)
	std::string map_id;  // get_ctw_campaign
	const GameFiles* files = nullptr;
	CtwUi* ui = nullptr;  // null: CtwUi's defaults
	std::shared_ptr<CtwScripts> scripts;
	CtwWinState win;
	int32_t initialized = 0, in_setup = 0, ret_from_scen = -1, post_turn_proc = 0, next_tribe = 0, step_ai = 0;
	int32_t player_scenarios = 0, player_time = 0, cheater = 0;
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
	// ConquestStyles: the battle styles per conquest_game_cats category (the map's CONQUESTSTYLES, else
	// conquestrules.xml's), and the battle being set up / fought.
	std::vector<std::vector<CtwBattleStyle>> styles;
	CtwBattle battle;
	std::vector<CtwReinforcement> reinforcements;  // setup_reinforcements (ConquestGame::reinforcements)
	int32_t reinforce_mark = 0;                     // place_reinforcements: the armies placed so far
	// The campaign map's geometry (find_reinforcement_loc): ConquestCountries::starting_coords_ws by node, the map's
	// world width (ConquestWin map +0xde4) and its texture width.
	std::vector<std::array<float, 2>> coords_ws;
	float map_width = 0;
	int32_t map_tex_width = 0;
	int32_t cur_espionage_level = 0, no_gov_hero = 0;
	std::string battle_info_text;  // battle_override's advice text (the attack mouse-over)
	CtwDiploOffer offer;  // an AI's offer to the player, its sides swapped (win.negotiate_from: ConquestNegotiateWin)
	std::vector<std::string> tileset_names;  // tilesets.xml in order (TileSet::available_tilesets; node tileset index)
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
// ConquestNegotiateWin on an AI's offer (win.negotiate_from, g.offer): accepted, its transfers and stance apply.
void ctw_player_answer_offer(CtwGame& g, bool accept);
// The player declines to fight the invasion (resolve_ai_strategy's "Skip attack?" path): continues the AI phase.
void ctw_player_skip_invasion(CtwGame& g);

// ---- the player's map (docs/ctw-spec.md section 5; sim/ctw_player.cpp)
// picking_node modes the player starts from the interface (ConquestIFace, ConquestDiploWin, ConquestWin buttons).
enum : int32_t {
	kCtwPickCard = 0, kCtwPickInfra = 2, kCtwPickTerritory = 3, kCtwPickVassal = 4, kCtwPickPeace = 5,
	kCtwPickWar = 6, kCtwPickNegotiate = 8, kCtwPickNuke = 9
};
// Starts a mode: picking_node, then the targets (set_diplo_targets for 3..8, set_card_targets for a card: `card`
// is the player's card index). The same mode again, or -1, ends it. Returns the number of targets.
int ctw_player_set_mode(CtwGame& g, int mode, int card = -1);
// ConquestGame::set_diplo_targets @7956c0 (CtwNode::card_target), ConquestGame::set_card_targets @791310.
int ctw_set_diplo_targets(CtwGame& g, int who, int mode);
std::vector<int32_t> ctw_card_targets(CtwGame& g, int who, int card);
// ConquestWin::on_left_click on `node` in modes 0, 2..6, 8 and 9. Messages go to win.errors.
void ctw_player_click(CtwGame& g, int node);
// ConquestNode::can_drop_army @7a6540 for the player's army `piece` (pieces[player] index) onto `node`: 1 a move,
// 2 an attack, negative a refusal (-1 not linked, -2 no link, ... -7 not at war, -8 tribute agreement).
int ctw_can_drop_army(const CtwGame& g, int piece, int node);
// The player drags army `piece` to `node` (ConquestWin::on_left_click / ConquestPieces::drop_piece @7ad6c0):
// a move (done at the end of the turn, or at once with free_move), an attack (win.cur_link, attacking_piece),
// or the army back home (`node` its own, or -1). Returns can_drop_army's answer, 0 when cancelled.
int ctw_player_drop_army(CtwGame& g, int piece, int node);
// The pieces of the player that may be dragged: not moved this turn (ConquestPiece +0x10).
bool ctw_piece_can_move(const CtwGame& g, int piece);
// ConquestIFace "random_card": buy_bonus_card (the player picks through CtwUi::pick_card).
bool ctw_player_buy_card(CtwGame& g);
// ConquestWin "espionage" (Cold War): pays ctw_espionage_cost after a yes, then the battle (link -1, g.battle
// set up). True when the battle is to be played. ctw_espionage_enabled: ConquestWin::update_visibility's test.
bool ctw_espionage_enabled(const CtwGame& g);
bool ctw_player_espionage(CtwGame& g);
// ConquestWin "nuke_key" / "nuke_launch" (Cold War). The key needs war with the enemy (declared after a yes);
// the launch starts the exchange (picking_node 10).
bool ctw_nuke_key_enabled(const CtwGame& g);
bool ctw_nuke_launch_enabled(const CtwGame& g);
void ctw_player_nuke_key(CtwGame& g);
void ctw_player_nuke_launch(CtwGame& g);
bool ctw_buy_nuke_enabled(const CtwGame& g);

// ConquestNegotiateWin opened by the player (win.negotiate_with). The offer types the stance allows
// (reset_controls: "peace", "ally", "vassal", "exchange"), the tradable territories and colonies.
std::vector<std::string> ctw_offer_types(const CtwGame& g, int other);
// Propose (fill_offer, confirm_offer, make_player_offer: the campaign's diplo_response script answers). Returns 1
// accepted (transferred, the window closed), 2 a counter offer (g.offer, win.negotiate_from: answer it with
// ctw_player_answer_offer), 0 refused (o.response says why), -1 cancelled at the confirmation.
int ctw_player_propose(CtwGame& g, CtwDiploOffer& o);
// The window closed without a deal (close button): ConquestNegotiateWin::exec's end.
void ctw_player_close_negotiation(CtwGame& g);

// The nuclear exchange (Cold War). While picking_node is 10 the player targets one enemy node per nuke
// (ConquestWin::on_left_click; true when taken); ConquestGame::can_target_nuke: 0 ok, 1 the capital must be last,
// 2 not an enemy node, 3 already targeted, -1 no node. When nuke_effect is set the interface shows the strikes,
// then calls ctw_finish_nuke_effect (draw_nuke_effect's end: the_only_move_is_not_to_play).
int ctw_can_target_nuke(const CtwGame& g, int node);
bool ctw_player_nuke_target(CtwGame& g, int node);
void ctw_finish_nuke_effect(CtwGame& g);

// ---- battles (docs/ctw-spec.md section 4)
// ConquestStyles::init: the styles from the map (else conquestrules.xml). Done by ctw_setup_game.
void ctw_init_styles(CtwGame& g, const CtwCampaign& c);
// ConquestStyles::pick_style @7a95f0: the style of a battle (category 0 the player attacks, 1 defends, 2 barbarians,
// 3 custom, 4 / 5 espionage), the battle script's battle_override first. Returns false without a candidate.
bool ctw_pick_style(CtwGame& g, int category, bool water, int from, int to, int32_t* cat_out, int32_t* index_out);
// ConquestGame::setup_scenario (+ setup_scenario_rules): fills g.battle for link `link` (an available_links
// index; the player defends when the target is the player's). Draws from the campaign Random as the game does.
const CtwBattle& ctw_setup_battle(CtwGame& g, int link);
// ConquestStartWin::exec @785610, when the battle starts: one or two allied_punks send ctw_ally_failure_comp tribute
// each to the player instead of troops (battle.ally_tribute; the interface shows popup 0x3048 / 0x305c). The original
// also pays again each time the window is reopened from the game menu (Options OPTION_OBJECTIVES): not ported.
void ctw_battle_start_tribute(CtwGame& g);
const CtwBattleStyle* ctw_battle_style(const CtwGame& g);  // the style of g.battle (null if none)

// The player attacks available link `link` (ConquestIFace's attack button): check_overrun, demand_tribute, then the
// battle. Returns 0 when the defender paid tribute (no battle), 1 for an overrun (resolved on the map), 2 when
// g.battle is set up: the front end plays it, then calls ctw_battle_finished. (The card window is the interface's:
// the player's selection is leaders[player].bonus_cards_selected, cleared here.)
int ctw_player_attack(CtwGame& g, int link);
// An AI invasion of the player (win.invade): ConquestInvadeWin's fight button sets up g.battle for g.link; the bribe
// button (demand_tribute with a bribe) returns true when the invader accepted it, and the AI phase goes on.
const CtwBattle& ctw_player_fight_invasion(CtwGame& g);
bool ctw_player_bribe_invasion(CtwGame& g);
// ConquestGame::process_results @798940 and ConquestWin::exec's return from the battle (ConquestWin::clear, then
// ret_from_scen 0): the campaign takes the battle's outcome; ctw_run_ai_phase then goes on with the round.
void ctw_battle_finished(CtwGame& g, const CtwBattleResult& r);

// Leader queries the interface needs (ConquestLeader).
int32_t ctw_attitude(const CtwGame& g, int who, int other);  // get_attitude @7a2e80
int32_t ctw_war_cost(const CtwGame& g, int who, int other);  // get_war_cost @79c150
int32_t ctw_card_cost(const CtwGame& g, int who);            // get_bonus_card_cost @7a1ab0
std::string ctw_tribe_key(const CtwGame& g, int tribe);       // the global tribe's eng_name (scripts' names)
int32_t ctw_find_tribe(const CtwGame& g, const std::string& key);  // Tribes::find on the global tribes

}  // namespace ron::sim
