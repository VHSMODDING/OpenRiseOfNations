// Conquer the World: the campaign's save as a journal (docs/ctw-spec.md section 6). The campaign logic draws only
// from its own Random, so a campaign is its setup options plus the player's decisions in order: a load runs the
// setup again, then replays the decisions with the AI phase between them, as the interface drives it.
#pragma once

#include <string>
#include <vector>

#include "sim/ctw_campaign.hpp"
#include "sim/ctw_game.hpp"

namespace ron::sim {

// What the campaign waits for, in ConquestWin::exec's order of checks. Ai: one step of the AI phase
// (ctw_run_ai_phase(g, 1)) is due.
// Negotiate: the player's ConquestNegotiateWin is open (propose or close).
enum class CtwWait { Ai, GameEnd, Offer, Negotiate, PickNode, NukeEffect, Invade, PlayerTurn };
CtwWait ctw_waiting(const CtwGame& g);

// One decision of the player. Popup / PickCard / PickWonder: the answer of a popup the campaign asked during the
// previous decision or AI step (a: the button, the card, the wonder). Attack: a = the available link,
// v = bonus_cards_selected. PlaceArmy / RemoveArmy / NukeTarget / Click: a = the node. Offer: a = 1 accepted.
// Battle: the outcome of the battle the previous decision set up. The map's actions (sim/ctw_player.cpp): Mode
// (a = the mode, v = {card}), Drop (a = the piece, v = {node}), BuyCard, Espionage (a battle follows), NukeKey,
// NukeLaunch, Propose (the offer: v = {tribute given, tribute asked}, s = the type and the six lists), CloseNegotiation.
enum class CtwOpKind : int32_t {
	Popup = 0, PickCard, Attack, EndTurn, PlaceArmy, RemoveArmy, NukeTarget, FinishNuke, Fight, Bribe, Skip, Offer, Battle,
	PickWonder, Mode, Click, Drop, BuyCard, Espionage, NukeKey, NukeLaunch, Propose, CloseNegotiation
};
struct CtwOp {
	CtwOpKind kind = CtwOpKind::Popup;
	int32_t a = 0;
	std::vector<int32_t> v;
	std::vector<std::string> s;
	CtwBattleResult result;
	// Battle: the campaign as the tactical game left it. Building the battle draws from the campaign Random
	// (select_tactical_cards, setup_reinforcements) and picks the AI leaders' cards, and its scripts may change the
	// stored values. A replay does not play the battle, so it restores these.
	bool has_state = false;
	uint32_t random = 0;
	std::vector<std::pair<std::string, int32_t>> stored_ints;
	std::vector<std::pair<std::string, std::string>> stored_strs;
	std::vector<std::vector<uint8_t>> selected;  // leaders[t].bonus_cards_selected
	std::vector<int32_t> city_name_mark;          // the cities the battle named (City::generate_name), by tribe
};

// The Battle decision for the battle just played: its outcome and the campaign's state after it.
CtwOp ctw_battle_op(const CtwGame& g, const CtwBattleResult& r);
// The Propose decision for an offer the player makes, and back.
CtwOp ctw_propose_op(const CtwDiploOffer& o);
CtwDiploOffer ctw_op_offer(const CtwOp& op);

struct CtwJournal {
	std::string map_file;  // the campaign (load_ctw_campaign)
	CtwSetupOptions opts;
	std::string title;     // what a load list shows
	int32_t round = 0;     // the round when saved (for the list)
	bool skip_attack = false;  // prefs2 "Skip attack?" (CtwUi::skip_attack_pref): it changes the AI phase's popups
	uint32_t help_pointers_shown = 0;  // CtwGame::help_pointers_shown when saved (the interface sets it, not a decision)
	std::vector<CtwOp> ops;
};

std::string ctw_journal_write(const CtwJournal& j);
bool ctw_journal_read(const std::string& text, CtwJournal& j, std::string* err);

// The decision applied to the campaign (the interface's call). Attack returns ctw_player_attack's result, Bribe 1
// when accepted, the others 0.
int ctw_apply_op(CtwGame& g, const CtwOp& op);

// Rebuilds a campaign from its journal: ctw_setup_game, then each decision once the campaign waits for one (AI
// steps between them). `ui` answers nothing itself: the journal's Popup / PickCard entries do. False (and `err`)
// when the journal does not fit the campaign (an install or a version that differs).
bool ctw_replay(CtwGame& g, const GameFiles& files, const Rules& rules, const CtwRules& crules, const CtwCampaign& c,
                const CtwJournal& j, std::string* err);

}  // namespace ron::sim
