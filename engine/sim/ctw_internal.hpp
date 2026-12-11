// Conquer the World internals shared by ctw_game.cpp, ctw_world.cpp, ctw_turn.cpp and ctw_script.cpp: the
// ConquestNode / ConquestPieces / ConquestLeader / ConquestNews / ConquestGame operations, ported one function each
// (addresses in the comments of the definitions). Not an interface: the apps use ctw_game.hpp.
#pragma once

#include <string>
#include <vector>

#include "sim/ctw_game.hpp"
#include "sim/rules_xml.hpp"

namespace ron::sim::ctw {

// ---- helpers
// LinkList<ConquestBonusCard,int> filled by make_card_list: ordered by metric, a new card goes before the first
// card whose metric is >= its own (else at the end); `cur` is the list's current node (the last one inserted).
struct CardList {
	std::vector<std::pair<CtwCard, int32_t>> items;
	size_t cur = 0;
	void insert(const CtwCard& c, int32_t metric) {
		size_t at = 0;
		while (at < items.size() && items[at].second < metric) at++;
		items.insert(items.begin() + std::ptrdiff_t(at), {c, metric});
		cur = at;
	}
	const CtwCard& current() const { return items[cur].first; }
	void next() {
		if (!items.empty()) cur = (cur + 1) % items.size();
	}
};
// ConquestBonusCard::make_card_list @788240 (mode 0 deck, 1 tribe cards, 2 every card).
CardList make_card_list(CtwGame& g, int mode, bool random, bool with_wonder);
// no_attack_time[b], with b == -1 reading attitude_base[23] as the game does.
int32_t no_attack(const CtwGame& g, int a, int b);
bool win_visible(const CtwGame& g);  // ConquestWin shown: the game runs (not in setup)
int32_t K(const CtwGame& g, const char* name);  // a ctw_* rules constant (throws if unknown)
int32_t master_of(const CtwGame& g, int owner);  // the owner's master (vassal_of) or the owner itself
inline int32_t master(const CtwGame& g, int node) { return master_of(g, g.nodes[size_t(node)].owner); }
bool is_active(const CtwGame& g, int tribe);     // active && valid
bool card_is_strategic(const CtwGame& g, int type);  // conquest_bonus_cards data[0]
int32_t card_data(const CtwGame& g, int type, int k);
int popup(CtwGame& g, const CtwPopup& p);
int popup_msg(CtwGame& g, int32_t loc, std::vector<std::string> args, const char* kind);
int popup_yes_no(CtwGame& g, int32_t loc, std::vector<std::string> args, const char* kind);
std::string tribe_name(const CtwGame& g, int tribe);  // ctw_tribes name (the display name)
std::string node_name(const CtwGame& g, int node);
// LinkList<int,short>::ordered_insert: before the first node whose metric is >= the new one.
size_t ordered_insert(std::vector<std::pair<int32_t, int16_t>>& l, int32_t v, int16_t metric);

// ---- ConquestNode
int32_t has_army(const CtwGame& g, int node);                         // @7a6410: armies of every list there
int32_t get_army(const CtwGame& g, int node, int32_t* list);          // @7a6180
int32_t get_move_army(const CtwGame& g, int node, int32_t* list, int skip);  // @7a57e0
bool has_available_armies(const CtwGame& g, int node, bool not_moving);  // @7a6210
bool has_current_link_to(const CtwGame& g, int node, int to);         // @7a5590
bool has_link_to(const CtwGame& g, int node, int to);
int32_t num_adjacent_enemies(const CtwGame& g, int node);             // @7a5e50
int32_t num_adjacent_war(const CtwGame& g, int node);                 // @7a5da0
int32_t num_supporting_armies(const CtwGame& g, int node, int target);  // @7a5ed0
int32_t node_income(const CtwGame& g, int node);                      // @7a6330
int32_t num_allied_supporting_armies(const CtwGame& g, int node, int of, std::vector<int32_t>* out);  // @7a56a0

// ---- ConquestPieces
void move_army(CtwGame& g, int from, int to);           // @7acb60
void remove_army(CtwGame& g, int node);                 // @7ae8e0
void remove_all(CtwGame& g, int tribe);                 // @7acb00
void reset_moves(CtwGame& g, bool keep_moved);          // @7ae9b0
void process_moves(CtwGame& g, int tribe);              // @7ad340

// ---- ConquestLeader (who = the leader's tribe)
int32_t get_num_adjacent(const CtwGame& g, int who, int other);  // @79c040
int32_t get_num_allies(const CtwGame& g, int who);               // @79bf00
int32_t get_num_peace(const CtwGame& g, int who);
int32_t get_num_wars(const CtwGame& g, int who);
int32_t get_num_colonies(const CtwGame& g, int who);
int32_t get_num_nukes(const CtwGame& g, int who);
bool share_neighbor(const CtwGame& g, int who, int other);       // @79bfa0
bool has_bonus_card(const CtwGame& g, int who, int type);        // @79dd10
void give_bonus_card(CtwGame& g, int who, const CtwCard& c);      // @7a2fb0
bool is_only_capital(const CtwGame& g, int who, int node);        // @79da30
void set_stance(CtwGame& g, int who, int other, int stance);      // @79be80
void set_stances(CtwGame& g, int a, int b, int stance);           // ConquestLeaders::set_stances @79b600
void set_attitudes(CtwGame& g, int a, int b, int v);              // ConquestLeaders::set_attitudes @79b5b0
int32_t get_ally_cost(const CtwGame& g, int who, int other);
int32_t get_peace_cost(const CtwGame& g, int who, int other);
int32_t get_territory_cost(const CtwGame& g, int who, int node, int other);
int32_t get_build_cost(const CtwGame& g, int node);
int32_t get_nuke_cost(const CtwGame& g, int who);
bool can_buy_bonus_card(const CtwGame& g, int who);
bool can_buy_infra(const CtwGame& g, int who, int node);
bool can_buy_nuke(const CtwGame& g, int who, int node);
void set_war(CtwGame& g, int who, int other, bool quiet);     // @7a35d0
void set_peace(CtwGame& g, int who, int other, bool quiet);   // @7a3110
void set_ally(CtwGame& g, int who, int other, bool quiet);    // @7a3210
void set_vassal(CtwGame& g, int who, int vassal, bool in_negotiation);  // @7a32f0
void set_not_vassal(CtwGame& g, int who);                     // @79fed0
void defeat(CtwGame& g, int who, int by, int node);           // @79c460
void retreat(CtwGame& g, int who, int node);                  // @79da60
int32_t place_new_armies(CtwGame& g, int who, bool cant_move);  // @7a1f10 (param: the new army has moved)
bool need_new_armies(const CtwGame& g, int who);              // @7a01e0
int32_t find_best_army_loc(const CtwGame& g, int who, const std::vector<int32_t>& nodes);  // @79c300
bool declare_war(CtwGame& g, int who, int other, bool free);  // @7a1110
bool buy_ally(CtwGame& g, int who, int other, int cost);
bool buy_peace(CtwGame& g, int who, int other, int cost);
bool buy_war(CtwGame& g, int who, int other, bool free);
bool buy_vassal(CtwGame& g, int who, int other, int cost);
bool buy_territory(CtwGame& g, int who, int node, int other);
int32_t get_attitude(const CtwGame& g, int who, int other);
bool buy_bonus_card(CtwGame& g, int who);
bool buy_build(CtwGame& g, int who, int node);
bool buy_nuke(CtwGame& g, int who, int node);
bool demand_tribute(CtwGame& g, int who, int other, int node, int overrun, int bribe);  // @7a2460
bool propose_peace(CtwGame& g, int who, int other);           // @7a0c20
bool propose_buy_vassal(CtwGame& g, int who, int other);      // @7a03c0
bool propose_buy_territory(CtwGame& g, int who, int node, int other);  // @7a0800
void play_strategic_cards(CtwGame& g, int who);               // @79dd60
void select_tactical_cards(CtwGame& g, int who, bool select, int node, bool remove, int link);  // @79d600
void do_diplomacy(CtwGame& g, int who);                       // @79e030
int plan_strategy(CtwGame& g, int who);                       // @79ea80
int run_strategy_script(CtwGame& g, int who);                 // @79c630
std::vector<int32_t> find_available_wonders(const CtwGame& g, int who);  // ConquestGame @794600
std::vector<int32_t> get_rare_list(const CtwGame& g, int who);   // @7a1820
std::vector<int32_t> get_wonder_list(const CtwGame& g, int who); // @7a1980

// ---- ConquestNews
void news_conquest(CtwGame& g, int tribe, int tribe2, int node, int node2, bool only_capital);
void news_overrun(CtwGame& g, int tribe, int tribe2, int node, int node2);
void news_failed_invasion(CtwGame& g, int tribe, int tribe2, int node, int node2);
void news_simple(CtwGame& g, int type, int tribe, int tribe2, int node, int32_t loc);  // war, peace, ally, ...

// ---- ConquestGame
void process_link(CtwGame& g, int i);                          // @78ad20
bool check_overrun(CtwGame& g, int from, int to, int forced_def, int32_t* out);  // @791f90
bool check_potential_overrun(CtwGame& g, int tribe, int node);  // @78aba0
bool check_difficult_attack(CtwGame& g, int from, int to);     // @78a860
void resolve_overrun(CtwGame& g, int link);                    // @792260
int resolve_ai_strategy(CtwGame& g, int tribe);                // @78b360
int return_from_scen(CtwGame& g);                              // @78f040
void advance_round(CtwGame& g);                                // @790220
void post_adjust_attitudes(CtwGame& g);                        // @78bd10
void check_income(CtwGame& g, int tribe);                      // @78edb0
void check_elimination(CtwGame& g);                            // @78ed00
void check_continent_capture(CtwGame& g);                      // @794910
void check_allied_victory(CtwGame& g);                         // @795170
void check_continue_playing(CtwGame& g);                       // @78aac0
void game_place_new_armies(CtwGame& g, int tribe);             // ConquestGame::place_new_armies @78ec80
int32_t get_continent_bonus(const CtwGame& g, int continent);  // @794780
int32_t find_link_index(const CtwGame& g, int from, int to);   // @78ec30
int32_t nuke_enemy(const CtwGame& g);                            // the player's nuclear enemy (-1 without nukes)
void shall_we_play_a_game(CtwGame& g, int p1, int p2);           // @790be0
void the_only_move_is_not_to_play(CtwGame& g, int p1, int p2);   // @791160
void play_strategic_card(CtwGame& g, int who, int card, int target);  // @78f3c0
std::vector<int32_t> set_card_targets(CtwGame& g, int who, int card); // @791310
std::string get_city_name(CtwGame& g, int tribe);              // @795b10
void save_game(CtwGame& g, bool autosave, bool turn_start);    // ConquestGame::save_game (stage 5)

// ---- scripts (ctw_script.cpp)
void scripts_init(CtwGame& g);  // compiles battle, post_turn, links and post_ai, runs init_script
// Runs a strategic script; returns the run status (0 ok, 3 not found, ...) and the int result in *ret.
int run_script(CtwGame& g, const std::string& name, const std::vector<std::string>& str_args, int32_t* ret,
               const std::string& compile_first = std::string());
int run_script_int(CtwGame& g, const std::string& name, int32_t arg, int32_t* ret);
bool make_ai_offer(CtwGame& g, CtwDiploOffer& o);  // ConquestDiploOffer::make_ai_offer @742b20
// ConquestDiploOffer::make_player_offer @742c90: diplo_response(ref offer) answers the player (false: no script).
bool make_player_offer(CtwGame& g, CtwDiploOffer& o);
int run_diplo_response_script(CtwGame& g, const std::string& offer, int who, int other, std::string* response,
                              int32_t* cost);  // @79b830
void offer_transfer(CtwGame& g, CtwDiploOffer& o);     // @742610
void offer_set_stances(CtwGame& g, const CtwDiploOffer& o);  // @742490
void offer_swap_tribes(CtwDiploOffer& o);              // @742030
void offer_clear(CtwDiploOffer& o);                    // @741f90
// The battle script's battle_override (ConquestStyles::pick_style): the Custom style id to fight, or "".
int run_battle_override(CtwGame& g, const std::string& from, const std::string& to, const std::string& player,
                        const std::string& enemy, int32_t turn, int32_t age, int32_t terr_str, int32_t reinf,
                        int32_t enemy_reinf, int32_t allies, int32_t enemy_allies, std::string* result);

// ---- battles (ctw_battle.cpp)
void find_num_player_cards(CtwGame& g);                          // @7921e0
void process_results(CtwGame& g, const CtwBattleResult& r);      // @798940

}  // namespace ron::sim::ctw
