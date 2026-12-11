// Conquer the World: the player's side of the strategic map (docs/ctw-spec.md section 5). ConquestWin::on_left_click
// for the modes the interface starts, ConquestPieces::drop_piece and ConquestNode::can_drop_army (the armies the
// player drags), ConquestGame::set_diplo_targets, the buttons of ConquestIFace / ConquestDiploWin / ConquestWin
// (cards, infrastructure, nukes, espionage) and ConquestNegotiateWin opened by the player. The windows are the
// interface's; this file is what they change in the campaign.
#include <algorithm>
#include <cctype>

#include "sim/ctw_internal.hpp"

namespace ron::sim {

using namespace ctw;

namespace {

int32_t enemy_of_player(const CtwGame& g) { return g.player_tribe != 20 ? 20 : 13; }

// NamedSimpleArray keys compare without case.
bool same_key(const std::string& a, const std::string& b) {
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
		       return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	       });
}

// ConquestWin::add_error: a translated message (loc) shown for a few seconds.
void add_error(CtwGame& g, int32_t loc, std::vector<std::string> args = {}) {
	CtwPopup p;
	p.loc = loc, p.args = std::move(args), p.kind = "error";
	g.win.errors.push_back(p);
	g.log.push_back("error " + std::to_string(loc));
}

CtwPiece* player_piece(CtwGame& g, int piece) {
	std::vector<CtwPiece>& l = g.pieces[size_t(g.player_tribe)];
	return piece >= 0 && size_t(piece) < l.size() ? &l[size_t(piece)] : nullptr;
}

// ConquestPiece::reset_moves @7aea80 (the direction is the drawing's).
void piece_reset_moves(CtwPiece& p, bool keep_moved) {
	if (!keep_moved) p.moved = 0;
	p.attack_node = -1;
	p.move_node = -1;
}

bool has_sea_link_to(const CtwGame& g, int from, int to) {
	for (const CtwNodeLink& l : g.nodes[size_t(from)].links)
		if (l.to == to && l.sea) return true;
	return false;
}

// ConquestPieces::dangerous_attack_checks @7ac180: the style of the battle is picked (a default style alone warns
// of a difficult attack), then the potential overrun of the target, then the difficult attack. True: not now.
bool dangerous_attack_checks(CtwGame& g, int piece, int to) {
	const int32_t from = g.pieces[size_t(g.player_tribe)][size_t(piece)].node;
	int32_t c = -1, i = -1;
	ctw_pick_style(g, g.player_tribe < 0 ? 2 : 0, has_sea_link_to(g, from, to), from, to, &c, &i);
	if (check_potential_overrun(g, g.player_tribe, to)) return true;
	const bool default_style = c >= 0 && size_t(c) < g.styles.size() && i >= 0 && size_t(i) < g.styles[size_t(c)].size() &&
	                           g.styles[size_t(c)][size_t(i)].default_style != 0;
	return default_style && check_difficult_attack(g, from, to);
}

// ConquestNegotiateWin::exec's end: the continents, then the armies of territories that changed hands.
void negotiation_closed(CtwGame& g, int other) {
	check_continent_capture(g);
	if (g.win.place_armies_on_exit) {
		g.no_new_armies = 0;
		if (other >= 0) place_new_armies(g, other, false);
		const int32_t r = place_new_armies(g, g.player_tribe, false);
		g.win.picking_node = r;
		g.win.place_armies_on_exit = 0;
	}
	g.win.negotiate_with = -1;
}

// After an accepted deal that is more than an exchange of goods: the player's attack is called off.
void deal_accepted(CtwGame& g, const CtwDiploOffer& o) {
	if (o.offer_type == "exchange" && o.tribe_terr.empty() && o.tribe2_terr.empty()) return;
	if (g.attacking_piece >= 0 && g.ret_from_scen < 0) {
		if (CtwPiece* p = player_piece(g, g.attacking_piece)) piece_reset_moves(*p, false);
		g.attacking_piece = g.attacking_tribe = -1;
		g.win.cur_country = g.win.cur_link = -1;
	}
}

}  // namespace

// ---------------------------------------------------------------- targets
int ctw_set_diplo_targets(CtwGame& g, int who, int mode) {
	for (CtwNode& n : g.nodes) n.card_target = 0;
	int count = 0;
	const int N = int(g.nodes.size());
	auto mark = [&](int i) {
		g.nodes[size_t(i)].card_target = 1;
		count++;
	};
	switch (mode) {
	case kCtwPickTerritory:  // a neighbour's territory, not a capital
		for (int i = 0; i < N; ++i) {
			if (master(g, i) != who) continue;
			for (const CtwNodeLink& lk : g.nodes[size_t(i)].links) {
				const CtwNode& t = g.nodes[size_t(lk.to)];
				if (master(g, lk.to) != who && t.owner >= 0 && !t.is_capital()) mark(lk.to);
			}
		}
		break;
	case kCtwPickVassal:  // the capitals of the others
		for (int i = 0; i < N; ++i)
			if (master(g, i) != who && g.nodes[size_t(i)].owner >= 0 && g.nodes[size_t(i)].is_capital()) mark(i);
		break;
	case kCtwPickPeace:  // the territories of nations not allied
	case kCtwPickWar:    // the territories of nations not at war
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			if (m == who || g.nodes[size_t(i)].owner < 0) continue;
			const int32_t s = g.leaders[size_t(m)].stances[size_t(who)];
			if (mode == kCtwPickPeace ? s != 2 : s != 0) mark(i);
		}
		break;
	case kCtwPickNegotiate:  // the capitals of nations that are no one's vassal
		for (int i = 0; i < N; ++i) {
			const CtwNode& n = g.nodes[size_t(i)];
			if (master(g, i) != who && n.owner >= 0 && n.is_capital() && g.leaders[size_t(n.owner)].vassal_of < 0) mark(i);
		}
		break;
	default: break;
	}
	return count;
}

std::vector<int32_t> ctw_card_targets(CtwGame& g, int who, int card) { return set_card_targets(g, who, card); }

int ctw_player_set_mode(CtwGame& g, int mode, int card) {
	const int32_t was = g.win.picking_node;
	g.win.picking_node = -1;
	g.win.selected_card = -1;
	for (CtwNode& n : g.nodes) n.card_target = 0;
	if (mode < 0 || (mode == was && mode != kCtwPickCard) || g.game_end || g.ret_from_scen >= 0) return 0;
	switch (mode) {
	case kCtwPickCard: {
		// ConquestIFace::on_left_click on a strategic card (not while negotiation is off).
		const CtwLeader& L = g.leaders[size_t(g.player_tribe)];
		if (card < 0 || size_t(card) >= L.bonus_cards.size() || !card_is_strategic(g, L.bonus_cards[size_t(card)].type) ||
		    !g.no_negotiation_text.empty())
			return 0;
		g.win.picking_node = kCtwPickCard;
		g.win.selected_card = card;
		return int(set_card_targets(g, g.player_tribe, card).size());
	}
	case kCtwPickInfra:
	case kCtwPickNuke:
		g.win.picking_node = mode;
		return 0;
	case kCtwPickTerritory:
	case kCtwPickVassal:
	case kCtwPickPeace:
	case kCtwPickWar:
	case kCtwPickNegotiate:
		if (mode == kCtwPickNegotiate && !g.no_negotiation_text.empty()) return 0;
		g.win.picking_node = mode;
		return ctw_set_diplo_targets(g, g.player_tribe, mode);
	default: return 0;
	}
}

// ---------------------------------------------------------------- ConquestWin::on_left_click @779b90
void ctw_player_click(CtwGame& g, int node) {
	if (g.game_end || g.win.nuke_effect || node < 0 || size_t(node) >= g.nodes.size()) return;
	const int32_t mode = g.win.picking_node;
	const int32_t P = g.player_tribe;
	CtwNode& n = g.nodes[size_t(node)];
	const int32_t m = master(g, node);
	switch (mode) {
	case kCtwPickCard: {
		const int32_t card = g.win.selected_card;
		CtwLeader& L = g.leaders[size_t(P)];
		if (card < 0 || size_t(card) >= L.bonus_cards.size()) return;
		if (n.card_target > 0) {
			play_strategic_card(g, P, card, node);
			if (g.win.picking_node != kCtwPickCard) g.win.selected_card = -1;
			return;
		}
		const int32_t type = L.bonus_cards[size_t(card)].type;
		if (type == 1 && m == P && n.wonder >= 0) {
			add_error(g, 0x31c4);
		} else if (type == 6) {
			if (m >= 0 && m != P && g.leaders[size_t(m)].stances[size_t(P)] == 2) add_error(g, 0x31d8);
			else if (n.is_capital() && m != P) add_error(g, 0x31ec);
			else if (n.level > K(g, "ctw_max_treachery_infra") && m != P)
				add_error(g, 0x132f4, {std::to_string(K(g, "ctw_max_treachery_infra") + 1)});
			else add_error(g, 0x3200);
		} else {
			add_error(g, 0x3200);
		}
		return;
	}
	case kCtwPickInfra:
		if (can_buy_infra(g, P, node)) {
			buy_build(g, P, node);
			g.win.picking_node = -1;
		} else if (m == P) {
			if (g.leaders[size_t(P)].tribute < get_build_cost(g, node))
				popup_msg(g, 0x3278, {std::to_string(get_build_cost(g, node))}, "build_cost");
			else
				add_error(g, 0x328c, {std::to_string(g.ending_age + 1)});
		} else {
			add_error(g, 0x3264);
		}
		return;
	case kCtwPickTerritory:
		if (n.card_target > 0) {
			propose_buy_territory(g, P, node, m);
			return;
		}
		if (n.owner < 0) add_error(g, 0x32a0);
		else if (!n.is_capital()) add_error(g, 0x32c8);
		else add_error(g, 0x32b4);
		g.win.picking_node = -1;
		return;
	case kCtwPickVassal:
		if (n.card_target > 0) propose_buy_vassal(g, P, m);
		return;
	case kCtwPickPeace:
		if (n.card_target <= 0) return;
		propose_peace(g, P, m);
		g.win.picking_node = -1;
		return;
	case kCtwPickWar:
		if (n.card_target <= 0) return;
		declare_war(g, P, m, false);
		g.win.picking_node = -1;
		return;
	case kCtwPickNegotiate:
		if (n.card_target <= 0) return;
		g.win.picking_node = -1;
		for (CtwNode& k : g.nodes) k.card_target = 0;
		g.win.negotiate_with = m;
		return;
	case kCtwPickNuke:
		if (can_buy_nuke(g, P, node)) {
			buy_nuke(g, P, node);
			g.win.picking_node = -1;
		} else if (m != P) {
			add_error(g, 0x32dc);
		}
		return;
	default: return;
	}
}

// ---------------------------------------------------------------- the armies
bool ctw_piece_can_move(const CtwGame& g, int piece) {
	const std::vector<CtwPiece>& l = g.pieces[size_t(g.player_tribe)];
	return piece >= 0 && size_t(piece) < l.size() && l[size_t(piece)].moved == 0;
}

int ctw_can_drop_army(const CtwGame& g, int piece, int node) {
	const int32_t P = g.player_tribe;
	const CtwPiece& pc = g.pieces[size_t(P)][size_t(piece)];
	const int32_t at = pc.node;
	int32_t prev = g.win.dragging_attack_node;  // the order the army had before it was picked up
	if (prev < 0) prev = g.win.dragging_move_node >= 0 ? g.win.dragging_move_node : -1;
	const bool linked = has_link_to(g, at, node);
	const CtwNode& n = g.nodes[size_t(node)];
	const int32_t m = master(g, node);
	if (m == P || (g.ally_move && m >= 0 && g.leaders[size_t(P)].stances[size_t(m)] == 2)) {
		if (!linked) {
			if (!g.free_move) return -1;
		} else if (!g.free_move) {
			if (has_army(g, node)) {
				int32_t list = P;
				const int32_t a = get_army(g, node, &list);
				if (a >= 0) {
					const CtwPiece& o = g.pieces[size_t(list)][size_t(a)];
					if (o.move_node < 0 && o.attack_node < 0) return -4;
				}
			}
			int32_t list = P;
			if (get_move_army(g, node, &list, piece) >= 0) return -4;
			return g.moves_disabled == 0 ? 1 : 0;
		}
		return has_army(g, node) ? -4 : 1;
	}
	if (g.playing_teleport_card) return 0;
	if (g.attacking_piece >= 0 && piece != g.attacking_piece) return -3;
	const bool current = has_current_link_to(g, node, at);
	if (linked && current) {
		if (n.owner >= 0) {
			if (g.leaders[size_t(P)].stances[size_t(m)] != 0) return -7;
			if (g.leaders[size_t(P)].no_attack_time[size_t(m)] != 0) return -8;
		}
		return (n.flags & 1) == 0 ? 2 : -6;
	}
	if (prev >= 0 && has_link_to(g, node, prev)) return -5;
	if (linked && !current) return n.owner < 0 ? -10 : -9;
	return -2;
}

int ctw_player_drop_army(CtwGame& g, int piece, int node) {
	const int32_t P = g.player_tribe;
	CtwPiece* pc = player_piece(g, piece);
	if (!pc || g.game_end || g.ret_from_scen >= 0 || g.win.nuke_effect) return 0;
	if (g.win.picking_node >= 0 && g.win.picking_node != kCtwPickCard) return 0;
	// ConquestWin::on_left_click without a dragged piece: pick it up.
	if (pc->moved != 0) {
		const bool overrun = std::find(g.overrun_armies.begin(), g.overrun_armies.end(), piece) != g.overrun_armies.end();
		add_error(g, overrun ? 0x319c : 0x31b0);
		return 0;
	}
	g.win.dragging_piece = piece;
	g.win.dragging_move_node = pc->move_node;
	pc->move_node = -1;
	if (piece == g.attacking_piece) {
		g.win.dragging_attack_node = pc->attack_node;
		pc->attack_node = -1;
		g.attacking_piece = g.attacking_tribe = -1;
		g.win.cur_country = g.win.cur_link = -1;
	}
	// ConquestPieces::drop_piece @7ad6c0
	const int32_t home = pc->node;
	int result = 0;
	int32_t dest = node;
	bool retried = false;
	for (;;) {
		if (dest < 0 || dest == home) {
			if (dest < 0) {  // dropped off the map: the old order comes back
				if (g.win.dragging_move_node >= 0) {
					pc->move_node = g.win.dragging_move_node;
				} else if (g.win.dragging_attack_node >= 0) {
					pc->attack_node = g.win.dragging_attack_node;
					g.attacking_tribe = P, g.attacking_piece = piece;
					g.win.cur_country = g.win.dragging_attack_node;
					g.win.cur_link = find_link_index(g, home, g.win.dragging_attack_node);
				}
			}
			break;
		}
		const int r = ctw_can_drop_army(g, piece, dest);
		result = r;
		if (r == 1) {
			pc->move_node = dest;
			if (piece == g.attacking_piece) {
				pc->attack_node = -1;
				g.attacking_piece = g.attacking_tribe = -1;
				g.win.cur_country = g.win.cur_link = -1;
			}
			break;
		}
		if (r == 2) {
			if (!retried && dangerous_attack_checks(g, piece, dest)) break;
			pc->attack_node = dest;
			pc->move_node = -1;
			g.attacking_tribe = P, g.attacking_piece = piece;
			g.win.cur_country = dest;
			g.win.cur_link = find_link_index(g, home, dest);
			break;
		}
		const int32_t m = master(g, dest);
		if (r == -7) {  // not at war: declare it, then drop again
			if (!retried && dangerous_attack_checks(g, piece, dest)) break;
			if (m >= 0 && g.leaders[size_t(m)].base_armies > 0) add_error(g, 0x2ddc, {tribe_name(g, m)});
			pc->visible = 0;
			if (!declare_war(g, P, m, false)) break;
			retried = true;
			continue;
		}
		if (r == -8) {  // a tribute agreement: breaking it pays the tribute back
			if (!retried && dangerous_attack_checks(g, piece, dest)) break;
			CtwLeader& L = g.leaders[size_t(P)];
			const int32_t turns = L.no_attack_time[size_t(m)];
			const int32_t cost = L.bribe_paid[size_t(m)] * K(g, "ctw_break_bribe_x");
			if (L.tribute < cost) {
				add_error(g, turns == 1 ? 0x2e18 : 0x2e2c, {tribe_name(g, m), std::to_string(turns), std::to_string(cost)});
				break;
			}
			if (popup_yes_no(g, turns == 1 ? 0x2df0 : 0x2e04, {tribe_name(g, m), std::to_string(turns), std::to_string(cost)},
			                 "break_agreement?") < 0)
				break;
			pc->visible = 0;
			// ConquestLeaders::adjust_attitudes @79b560
			L.attitude_base[size_t(m)] += 3;
			g.leaders[size_t(m)].attitude_base[size_t(P)] += 3;
			L.no_attack_time[size_t(m)] = 0, g.leaders[size_t(m)].no_attack_time[size_t(P)] = 0;
			L.bribe_paid[size_t(m)] = 0, g.leaders[size_t(m)].bribe_paid[size_t(P)] = 0;
			L.tribute -= cost;
			g.leaders[size_t(m)].tribute += cost;
			retried = true;
			continue;
		}
		static const int32_t kLoc[] = {0x2d50, 0x2d64, 0x2d8c, 0x2da0, 0x2db4, 0x2dc8, 0, 0, 0x2d78, 0x2e40};
		if (r < 0 && r >= -10 && kLoc[-r - 1]) add_error(g, kLoc[-r - 1], {tribe_name(g, m)});
		break;
	}
	// The drop's end (LAB_007addfc): an army that comes home sends back one that was moving in.
	if (dest == home) {
		int32_t list = P;
		const int32_t other = get_move_army(g, home, &list, -1);
		if (other >= 0 && !(list == P && other == piece)) g.pieces[size_t(list)][size_t(other)].move_node = -1;
		if (g.playing_teleport_card) pc->move_node = home;
	}
	pc->visible = 1;
	pc->dragging = 0;
	g.win.dragging_move_node = g.win.dragging_attack_node = -1;
	g.win.dragging_piece = -1;
	if (pc->move_node >= 0 && g.free_move) {
		if (dest == home && g.playing_teleport_card) {
			g.playing_teleport_card = 0, g.free_move = 0;
			g.win.selected_card = -1;
		}
		const int32_t to = pc->move_node;
		pc->node = to;  // move_piece_to_country
		pc->move_node = -1;
		int32_t keep_from = -1, keep_to = -1;
		if (g.win.cur_link >= 0) keep_from = g.alink(g.win.cur_link).from, keep_to = g.alink(g.win.cur_link).to;
		ctw_find_available_links(g, P);
		if (g.win.cur_link >= 0) g.win.cur_link = find_link_index(g, keep_from, keep_to);
		if (g.playing_teleport_card) {  // the teleport card is used up
			g.playing_teleport_card = 0, g.free_move = 0;
			CtwLeader& L = g.leaders[size_t(P)];
			const int32_t card = g.win.selected_card;
			if (card >= 0 && size_t(card) < L.bonus_cards.size()) {
				CtwNewsItem it;
				it.type = kCtwNewsBonusCard, it.tribe = P, it.node = to, it.headline_loc = 0x2c9c;
				it.variant = L.bonus_cards[size_t(card)].type;
				g.news.push_back(it);
				L.bonus_cards.erase(L.bonus_cards.begin() + card);
				if (size_t(card) < L.bonus_cards_selected.size())
					L.bonus_cards_selected.erase(L.bonus_cards_selected.begin() + card);
			}
			g.win.selected_card = -1;
		}
	}
	return result;
}

// ---------------------------------------------------------------- buttons
bool ctw_player_buy_card(CtwGame& g) {
	if (g.game_end || g.ret_from_scen >= 0) return false;
	return buy_bonus_card(g, g.player_tribe);
}

bool ctw_espionage_enabled(const CtwGame& g) {
	if (!g.strategic_nukes || g.game_end || g.finished_espionage || g.disable_espionage) return false;
	const size_t cat = g.player_tribe == 20 ? 4 : 5;
	const int32_t levels = cat < g.styles.size() ? int32_t(g.styles[cat].size()) : 0;
	if (g.cur_espionage_level > g.num_turns || g.cur_espionage_level >= levels) return false;
	if (K(g, "ctw_espionage_cost") > g.leaders[size_t(g.player_tribe)].tribute) return false;
	return g.leaders[size_t(g.player_tribe)].stances[size_t(enemy_of_player(g))] != 0;
}

bool ctw_player_espionage(CtwGame& g) {
	if (!ctw_espionage_enabled(g) || g.win.picking_node >= 0 || g.win.nuke_effect) return false;
	const int32_t cost = K(g, "ctw_espionage_cost");
	if (popup_yes_no(g, 0x33a4, {std::to_string(cost)}, "espionage?") < 0) return false;
	g.link = -1;
	g.leaders[size_t(g.player_tribe)].tribute -= cost;
	g.win.cur_country = g.win.cur_link = -1;
	g.finished_espionage = 0;
	g.news.clear();
	ctw_setup_battle(g, -1);
	ctw_battle_start_tribute(g);
	return true;
}

bool ctw_nuke_key_enabled(const CtwGame& g) {
	return g.strategic_nukes && !g.game_end && g.nuke_launch_turns < 0 && get_num_nukes(g, g.player_tribe) != 0 &&
	       !g.nukes_launched_this_turn;
}
bool ctw_nuke_launch_enabled(const CtwGame& g) {
	return g.strategic_nukes && g.win.nuke_key_on && !g.game_end && !g.nukes_launched_this_turn;
}
bool ctw_buy_nuke_enabled(const CtwGame& g) {
	return g.strategic_nukes && !g.game_end && get_nuke_cost(g, g.player_tribe) <= g.leaders[size_t(g.player_tribe)].tribute &&
	       !g.disable_nuke_buying;
}

void ctw_player_nuke_key(CtwGame& g) {
	if (!ctw_nuke_key_enabled(g) || g.win.picking_node >= 0) return;
	const int32_t P = g.player_tribe, e = enemy_of_player(g);
	if (g.leaders[size_t(P)].stances[size_t(e)] == 0 || declare_war(g, P, e, false)) {
		g.win.nuke_key_on = g.win.nuke_key_on == 0;
		return;
	}
	popup_msg(g, 0x3390, {}, "nuke_key");
}

void ctw_player_nuke_launch(CtwGame& g) {
	if (!ctw_nuke_launch_enabled(g) || g.win.picking_node >= 0) return;
	const int32_t P = g.player_tribe, e = enemy_of_player(g);
	if (g.leaders[size_t(P)].stances[size_t(e)] != 0) set_war(g, P, e, false);
	g.defcon_level = 5;
	g.win.nuke_key_on = 0;
	g.nuke_launch_turns = 0;
	// get_nuke_tribes @791ec0: the player, then the enemy
	shall_we_play_a_game(g, P, e);
	g.win.picking_node = 10;
	g.nukes_launched_this_turn = 1;
}

// ---------------------------------------------------------------- ConquestNegotiateWin (the player's)
std::vector<std::string> ctw_offer_types(const CtwGame& g, int other) {
	std::vector<std::string> out;
	if (other < 0) return out;
	switch (g.leaders[size_t(g.player_tribe)].stances[size_t(other)]) {
	case 0: out.push_back("peace"); break;
	case 1:
		if (g.leaders[size_t(other)].base_armies > 0 && !g.strategic_nukes) out.push_back("ally");
		break;
	case 2: break;
	case 3: out.push_back("vassal"); return out;
	default: return out;
	}
	out.push_back("exchange");
	if (g.allow_vassals) out.push_back("vassal");
	return out;
}

int ctw_player_propose(CtwGame& g, CtwDiploOffer& o) {
	const int32_t other = g.win.negotiate_with;
	if (other < 0) return -1;
	// fill_offer @74fa00: the window's lists (three territories and three colonies a side at most).
	o.tribe = ctw_tribe_key(g, g.player_tribe);
	o.tribe2 = ctw_tribe_key(g, other);
	o.tribe_trib = std::clamp(o.tribe_trib, 0, std::max(g.leaders[size_t(g.player_tribe)].tribute, 0));
	o.tribe2_trib = std::clamp(o.tribe2_trib, 0, std::max(g.leaders[size_t(other)].tribute, 0));
	o.accepted = o.counter_offer = o.disable_counter_offer = 0;
	o.response.clear();
	o.id.clear();
	for (std::vector<std::string>* v : {&o.tribe_terr, &o.tribe2_terr, &o.tribe_col, &o.tribe2_col})
		if (v->size() > 3) v->resize(3);
	// confirm_offer @74f8f0: an exchange that asks nothing
	if (o.offer_type == "exchange" && o.tribe2_trib == 0 && o.tribe2_cards.empty() && o.tribe2_col.empty() &&
	    o.tribe2_terr.empty() && popup_yes_no(g, 0x292c, {}, "gift?") < 0)
		return -1;
	// ConquestDiploOffer::make_player_offer @742c90: the campaign's diplo_response script answers
	if (make_player_offer(g, o) && o.accepted) {
		offer_transfer(g, o);
		offer_set_stances(g, o);
	}
	g.log.push_back("negotiate " + o.offer_type + " with " + tribe_name(g, other) + ": " +
	                (o.accepted ? "accepted" : o.counter_offer ? "counter offer" : "refused") + " \"" + o.response + "\"");
	g.win.negotiate_reply = o.response;
	if (!o.accepted) {
		if (!o.counter_offer) return 0;
		g.offer = o;
		g.win.negotiate_from = other;
		return 2;
	}
	ctw_find_available_links(g, g.player_tribe);
	deal_accepted(g, o);
	check_allied_victory(g);
	negotiation_closed(g, other);
	return 1;
}

void ctw_player_close_negotiation(CtwGame& g) {
	const int32_t other = g.win.negotiate_with;
	if (other < 0) return;
	g.win.picking_node = -1;
	negotiation_closed(g, other);
}

// ConquestNegotiateWin's accept / counter / close buttons on an offer of the other side.
void ctw_player_answer_offer(CtwGame& g, bool accept) {
	const int32_t from = g.win.negotiate_from;
	if (from < 0) return;
	g.win.negotiate_from = -1;
	CtwDiploOffer o = g.offer;
	g.offer = CtwDiploOffer();
	g.log.push_back(std::string("negotiate offer ") + (accept ? "accepted" : "declined"));
	if (accept) {
		offer_transfer(g, o);
		offer_set_stances(g, o);
		deal_accepted(g, o);
		check_allied_victory(g);
		negotiation_closed(g, from);
		return;
	}
	// declined: the deal is remembered as refused (diplo_deals[id] = 0)
	bool found = false;
	for (auto& d : g.diplo_deals)
		if (same_key(d.first, o.id)) {
			d.second = 0;
			found = true;
			break;
		}
	if (!found) g.diplo_deals.push_back({o.id, 0});
	// an AI's own offer closes the window; the player's negotiation goes on
	if (g.win.negotiate_with < 0) negotiation_closed(g, from);
}

}  // namespace ron::sim
