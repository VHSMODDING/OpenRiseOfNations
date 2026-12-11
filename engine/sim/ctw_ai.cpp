// Conquer the World AI: ConquestLeader::plan_strategy, do_diplomacy, play_strategic_cards,
// select_tactical_cards and ConquestGame::set_card_targets / play_strategic_card (docs/ctw-spec.md section 3.4).
// The original's quirks are kept (they decide which attacks the AI makes): see the comments.
#include <algorithm>

#include "sim/ctw_internal.hpp"

namespace ron::sim::ctw {

namespace {
bool contains(const std::vector<int32_t>& v, int32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }
int32_t index_of(const std::vector<int32_t>& v, int32_t x) {
	auto it = std::find(v.begin(), v.end(), x);
	return it == v.end() ? -1 : int32_t(it - v.begin());
}
}  // namespace

// ---------------------------------------------------------------- plan_strategy @79ea80
// Returns 1 when the leader overruns (attack_link set, resolved at once by resolve_overrun), 0 otherwise; with 0,
// attack_link >= 0 is the invasion resolve_ai_strategy plays.
int plan_strategy(CtwGame& g, int who) {
	CtwLeader& L = g.leaders[size_t(who)];
	L.attack_link = -1;
	g.attacking_piece = -1;
	g.attacking_tribe = -1;
	g.link = -1;
	if (run_strategy_script(g, who) != 0) {
		if (g.link >= 0) {
			const CtwNodeLink& l = g.alink(g.link);
			return check_overrun(g, l.from, l.to, -1, nullptr) ? 1 : 0;
		}
		return 0;
	}
	int n = ctw_find_available_links(g, who);
	if (!g.free_move) {
		// Each army not facing an enemy (or unowned land) moves to the free neighbour with the most enemies.
		for (size_t idx = 0; idx < g.pieces[size_t(who)].size(); ++idx) {
			const int32_t node = g.pieces[size_t(who)][idx].node;
			int32_t best = -1, best_c = -1;
			bool stay = false;
			for (const CtwNodeLink& lk : g.nodes[size_t(node)].links) {
				const int32_t j = lk.to;
				const int32_t m = master(g, j);
				if (m != who) {
					if (m < 0 || L.stances[size_t(m)] == 0) {
						stay = true;
						break;
					}
					continue;
				}
				if (has_army(g, j)) continue;
				int32_t c = 0;
				for (const CtwNodeLink& l2 : g.nodes[size_t(j)].links) {
					const int32_t m2 = master(g, l2.to);
					if (m2 != who && (m2 < 0 || L.stances[size_t(m2)] == 0)) c++;
				}
				if (best_c < c) best = j, best_c = c;
			}
			if (stay || best < 0) continue;
			CtwPiece& p = g.pieces[size_t(who)][idx];
			p.node = best;
			p.moved = 1;
			p.move_node = -2 - node;
			n = ctw_find_available_links(g, who);
		}
	} else {
		// free_move: the own empty nodes next to a war enemy get the armies of nodes without one.
		std::vector<int32_t> front;
		for (size_t i = 0; i < g.nodes.size(); ++i) {
			if (g.stance(who, master(g, int(i))) != 0) continue;
			for (const CtwNodeLink& lk : g.nodes[i].links) {
				if (master(g, lk.to) != who) continue;
				if (has_army(g, lk.to)) break;
				if (!contains(front, lk.to)) front.push_back(lk.to);
			}
		}
		for (int32_t f : front)
			for (size_t q = 0; q < g.pieces[size_t(who)].size(); ++q) {
				const int32_t at = g.pieces[size_t(who)][q].node;
				if (num_adjacent_war(g, at) == 0) {
					move_army(g, at, f);
					break;
				}
			}
		n = ctw_find_available_links(g, who);
	}

	// The links grouped by the defender (M / groups); the enemies E (at war, no truce); the peace list P.
	std::vector<int32_t> M, E, P;
	std::vector<std::vector<int32_t>> groups;
	for (int k = 0; k < n; ++k) {
		const CtwNodeLink& lk = g.alink(k);
		const int32_t def = master(g, lk.to);
		int32_t gi = index_of(M, def);
		if (gi < 0) {
			M.push_back(def);
			groups.emplace_back();
			gi = int32_t(M.size()) - 1;
		}
		groups[size_t(gi)].push_back(k);
		if (def >= 0) {
			if (!contains(E, def) && L.stances[size_t(def)] == 0 && L.no_attack_time[size_t(def)] == 0) {
				E.push_back(def);
			} else if (L.stances[size_t(def)] == 1 && !contains(P, def) && L.no_attack_time[size_t(def)] == 0 &&
			           ctw_war_cost(g, def, who) <= L.tribute) {
				P.push_back(def);  // (the game also sorts them by get_attitude(def, def), unused)
			}
		}
		// The overrun: the links where the attack would win outright.
		if (no_attack(g, who, def) != 0) continue;
		if (!check_overrun(g, lk.from, lk.to, -1, nullptr)) continue;
		bool go = true;
		bool roll = def == g.player_tribe;
		if (def >= 0) {
			const int32_t s = L.stances[size_t(def)];
			const int32_t att = get_attitude(g, who, def);
			if (s == 2 || (s == 1 && (K(g, "ctw_max_attitude") * 3 / 5 < att || L.tribute < ctw_war_cost(g, who, def)))) {
				go = false;
			} else if (def != g.player_tribe) {
				if (s == 1 && K(g, "ctw_overrun_peace_prob") < g.random.get(0, 100)) go = false;
			}
		}
		if (roll) {
			int32_t prob;
			if (g.difficulty == 0) prob = K(g, "ctw_overrun_easiest_prob");
			else if (g.difficulty == 1) prob = K(g, "ctw_overrun_easy_prob");
			else if (g.difficulty == 2) prob = K(g, "ctw_overrun_moderate_prob");
			else if (L.stances[size_t(def)] == 1 && K(g, "ctw_overrun_peace_prob") < g.random.get(0, 100)) prob = 0;
			else prob = 100;
			if (prob < g.random.get(0, 100)) continue;
		}
		if (!go) continue;
		if (def >= 0 && L.stances[size_t(def)] == 1) declare_war(g, who, def, false);
		if (!demand_tribute(g, who, def, lk.to, 1, 0)) {
			int32_t list = who;
			g.attacking_piece = get_army(g, lk.from, &list);
			g.attacking_tribe = who;
			L.attack_link = k;
			g.link = k;
			return 1;
		}
	}

	// Spending: infrastructure on the weakest border node, or a card.
	if (g.random.get(0, 4) == 0) {
		int32_t best = -1, lvl = 8;
		for (size_t i = 0; i < g.nodes.size(); ++i)
			if (master(g, int(i)) == who && num_adjacent_enemies(g, int(i)) && g.nodes[i].level < lvl)
				lvl = g.nodes[i].level, best = int32_t(i);
		if (best >= 0) buy_build(g, who, best);
	} else if (ctw_card_cost(g, who) <= L.tribute && g.random.get(0, 100) < 10) {
		buy_bonus_card(g, who);
	}

	// Barbarian land first: the unowned node with the most foreign neighbours.
	const int32_t barb = index_of(M, -1);
	if (barb >= 0 && who != g.tribe_must_attack) {
		const std::vector<int32_t>& grp = groups[size_t(barb)];
		int32_t best = -1, best_c = -1;
		for (size_t q = 0; q < grp.size(); ++q) {
			const int32_t to = g.alink(grp[q]).to;
			int32_t c = 0;
			for (const CtwNodeLink& l2 : g.nodes[size_t(to)].links) {
				const int32_t o = g.nodes[size_t(l2.to)].owner;
				if (o >= 0 && master_of(g, o) >= 0 && master(g, l2.to) != who) c++;
			}
			if (best_c < c) best_c = c, best = int32_t(q);
		}
		L.attack_link = grp[size_t(best)];
		g.link = L.attack_link;
		return 0;
	}

	// The enemies: the best key (level, or -level from moderate up) then the support metric.
	if (!E.empty()) {
		std::vector<std::pair<int32_t, int16_t>> list;
		int32_t best_key = -10;
		for (int32_t e : E) {
			const int32_t gi = index_of(M, e);
			const std::vector<int32_t>& grp = groups[size_t(gi)];
			for (size_t q = 0; q < grp.size(); ++q) {
				if (who == g.tribe_must_attack && e != g.player_tribe) continue;
				// The game reads available_links[q] (q is the position in the group), not the group's link.
				const CtwNodeLink& lk = g.alink(int(q));
				const int32_t to = lk.to, from = lk.from;
				if (check_potential_overrun(g, who, to)) continue;
				int32_t key, metric;
				if (g.difficulty < 2) {
					key = g.nodes[size_t(to)].level;
					metric = num_supporting_armies(g, to, to) - num_supporting_armies(g, to, from);
				} else {
					key = -g.nodes[size_t(to)].level;
					metric = num_supporting_armies(g, to, from) - num_supporting_armies(g, to, to);
				}
				if (best_key < key) {
					best_key = key;
					list.clear();
					ordered_insert(list, grp[q], int16_t(metric));
				} else if (key == best_key) {
					ordered_insert(list, grp[q], int16_t(metric));
				}
			}
		}
		// From the tail (the highest metric) backwards.
		bool demanded = false;
		size_t cur = list.empty() ? 0 : list.size() - 1;
		for (size_t c = 0; c < list.size(); ++c) {
			const int32_t k = list[cur].first;
			const int32_t to = g.alink(k).to;
			const int32_t m = master(g, to);
			auto prev = [&]() { cur = cur == 0 ? list.size() - 1 : cur - 1; };
			if (m != g.player_tribe) {
				L.attack_link = k;
				g.link = k;
				break;
			}
			if (!demanded && g.turns_no_attack == 0 && (L.prev_node_attacked != to || list.size() < 2)) {
				if (who != g.tribe_must_attack && demand_tribute(g, who, m, -1, 0, 0)) {
					prev();
					demanded = true;
					continue;
				}
				L.attack_link = k;
				g.link = k;
				g.turns_no_attack = g.crules->min_no_attack[size_t(std::clamp(g.difficulty, 0, kCtwDifficulties - 1))];
				break;
			}
			prev();
		}
	}
	return 0;
}

// ---------------------------------------------------------------- do_diplomacy @79e030
void do_diplomacy(CtwGame& g, int who) {
	CtwLeader& L = g.leaders[size_t(who)];
	ctw_find_available_links(g, who);
	CtwDiploOffer offer;
	offer.tribe = ctw_tribe_key(g, who);
	if (make_ai_offer(g, offer)) {
		const int32_t t2 = ctw_find_tribe(g, offer.tribe2);
		if (offer.counter_offer != 0) {
			if (t2 < 0) return;
			if (t2 != g.player_tribe) {
				offer_transfer(g, offer);
				offer_set_stances(g, offer);
				return;
			}
			offer_swap_tribes(offer);
			g.offer = offer;
			g.win.negotiate_from = who;  // ConquestNegotiateWin::exec (the interface)
			g.log.push_back("negotiate offer from " + tribe_name(g, who) + ": " + offer.offer_type);
		}
		return;
	}
	ctw_find_available_links(g, who);
	// The other active leaders in a random order; by stance: wars, peace, alliances (ordered by attitude).
	std::vector<std::pair<int32_t, int16_t>> others, wars, peace, allies;
	size_t allies_cur = 0;
	for (int k = 0; k < kCtwTribes; ++k)
		if (k != who && is_active(g, k)) ordered_insert(others, k, int16_t(g.random.get(0, 100)));
	bool war_neighbour = false;
	for (const auto& o : others) {
		const int32_t t = o.first;
		if (t < 0) continue;
		const int32_t s = L.stances[size_t(t)];
		if (s == 0) {
			ordered_insert(wars, t, int16_t(get_attitude(g, who, t)));
			if (get_num_adjacent(g, who, t)) war_neighbour = true;
		} else if (s == 1) {
			ordered_insert(peace, t, int16_t(get_attitude(g, who, t)));
		} else if (s == 2) {
			allies_cur = ordered_insert(allies, t, int16_t(get_attitude(g, who, t)));
		}
	}
	// War on the neighbour at peace that borders the most nodes (no unowned neighbour, no war front).
	if (get_num_adjacent(g, who, -1) == 0 && (wars.empty() || !war_neighbour)) {
		int32_t best_adj = 0, target = -1;
		for (size_t c = 0; c < peace.size(); ++c) {
			const int32_t t = peace[peace.size() - 1 - c].first;
			const int32_t adj = get_num_adjacent(g, who, t);
			if (best_adj >= adj) continue;
			if (ctw_war_cost(g, who, t) > L.tribute || L.no_attack_time[size_t(t)] != 0) continue;
			const int32_t r = g.random.get(0, 3);
			if (!(r + 2 <= L.stance_time[size_t(t)] || g.cur_round < 2)) continue;
			if (t == g.player_tribe && !(g.turns_no_attack == 0 && g.tribe_must_attack < 0)) continue;
			if (who == 7 && has_bonus_card(g, t, 0x15)) continue;
			if (contains(L.no_declare_war, t)) continue;
			best_adj = adj;
			target = t;
		}
		if (target >= 0) {
			if (target == g.player_tribe) g.tribe_must_attack = who;
			declare_war(g, who, target, false);
		}
	}
	// Peace with the enemies threatening the capital.
	const int32_t cap = L.capital >= 0 ? L.capital : L.capital2;
	if (others.size() > 1 && cap >= 0) {
		for (size_t q = 0; q < g.nodes[size_t(cap)].links.size(); ++q) {
			const int32_t to = g.nodes[size_t(cap)].links[q].to;
			const int32_t m = master(g, to);
			if (m < 0 || L.stances[size_t(m)] != 0 || !has_available_armies(g, to, true)) continue;
			if (g.leaders[size_t(m)].nodes_won_from[size_t(who)] == 0 && g.nodes_controlled(m, true) < g.nodes_controlled(who, true) * 2)
				continue;
			if (get_attitude(g, who, m) < 18 && L.tribute > 9) propose_peace(g, who, m);
		}
	}
	if (g.difficulty < 2) return;
	if (allies.empty() && others.size() > 1 && !L.no_propose_ally) {
		int32_t best_nodes = 0, best_att = K(g, "ctw_max_attitude") + 1, best = -1;
		for (const auto& p : peace) {
			const int32_t t = p.first;
			if (!share_neighbor(g, who, t)) continue;
			const int32_t a = get_attitude(g, t, who);
			if (a < best_att || (a == best_att && best_nodes < g.nodes_controlled(t, true))) {
				best = t;
				best_att = a;
				best_nodes = g.nodes_controlled(t, true);
			}
		}
		if (best >= 0) propose_peace(g, who, best);
	} else if (!allies.empty()) {
		// The game loops once per ally on the list's current node: the last ally inserted.
		const int32_t ally = allies[allies_cur].first;
		for (size_t c = 0; c < allies.size(); ++c) {
			const int32_t a = get_attitude(g, ally, who);
			if (K(g, "ctw_min_keep_alliance") >= L.stance_time[size_t(ally)]) continue;
			if (K(g, "ctw_break_alliance_prob_x_att") * a <= g.random.get(0, 100)) continue;
			set_stance(g, who, ally, 1);
			set_stance(g, ally, who, 1);
			if (ally == g.player_tribe) popup_msg(g, 9000, {tribe_name(g, who)}, "alliance_broken");
		}
	}
}

// ---------------------------------------------------------------- cards
void select_tactical_cards(CtwGame& g, int who, bool select, int node, bool remove, int link) {
	CtwLeader& L = g.leaders[size_t(who)];
	L.bonus_cards_selected.assign(L.bonus_cards.size(), 0);
	if (!select) return;
	int mode = 0;  // 1 every card, -1 half of them, 0 by probability
	if (node == L.capital) {
		if (int32_t(L.bonus_cards.size()) < K(g, "ctw_ai_all_cards_num")) mode = 1;
		else mode = g.random.get(0, 100) < K(g, "ctw_ai_all_cards_prob") ? 1 : -1;
	}
	bool ally_support = false;
	if (link >= 0) {
		const CtwNodeLink& lk = g.alink(link);
		if (!lk.supporters.empty() && (master(g, lk.to) == g.player_tribe || master(g, lk.from) == g.player_tribe))
			ally_support = true;
	}
	int32_t count = 0;
	for (size_t k = 0; k < L.bonus_cards.size(); ++k) {
		if (card_is_strategic(g, L.bonus_cards[k].type)) continue;
		bool sel = false;
		if (mode == 0) {
			const int32_t r = g.random.get(0, 100);
			sel = r < K(g, ally_support ? "ctw_ai_tac_card_ally_prob" : "ctw_ai_tac_card_prob");
		} else if (mode > 0) {
			sel = true;
		} else if (count < int32_t(L.bonus_cards.size()) / 2) {
			sel = true;
		}
		if (sel) count++;
		for (size_t j = 0; j < k; ++j)
			if (L.bonus_cards[k].type == L.bonus_cards[j].type && card_data(g, L.bonus_cards[j].type, 4) == 0) {
				sel = false;
				break;
			}
		L.bonus_cards_selected[k] = sel;
	}
	if (remove) {
		// The game walks the bits while the array shrinks: the selections past the new length stay.
		std::vector<uint8_t> bits = L.bonus_cards_selected;
		size_t arr = 0;
		for (size_t bit = 0; bit < L.bonus_cards.size(); ++bit, ++arr) {
			if (bits[bit]) {
				L.bonus_cards.erase(L.bonus_cards.begin() + std::ptrdiff_t(arr));
				arr--;
			}
		}
		L.bonus_cards_selected.assign(L.bonus_cards.size(), 0);
	}
}

std::vector<int32_t> find_available_wonders(const CtwGame& g, int who) {
	std::vector<int32_t> out;
	for (int t = 0x20e; t <= 0x21e; ++t) {
		const int32_t preq = g.rules->types[size_t(t)].preq[0];
		if (g.strategic_nukes && preq <= 0x225) continue;
		if (!(preq == -1 || preq - 0x220 < g.cur_age + (who == 7 ? 1 : 0))) continue;
		bool owned = false;
		for (const CtwLeader& l : g.leaders)
			if (l.valid && std::find(l.wonders.begin(), l.wonders.end(), t) != l.wonders.end()) owned = true;
		bool colony = false;
		for (const CtwColonyState& c : g.colonies) colony |= c.wonder == t;
		if (colony) continue;
		if (!owned) out.push_back(t);
	}
	return out;
}

std::vector<int32_t> set_card_targets(CtwGame& g, int who, int card) {
	std::vector<int32_t> out;
	if (who == g.player_tribe && !g.no_negotiation_text.empty()) return out;
	for (CtwNode& n : g.nodes) n.card_target = 0;
	const CtwLeader& L = g.leaders[size_t(who)];
	auto mark = [&](int i) {
		g.nodes[size_t(i)].card_target = 1;
		out.push_back(i);
	};
	auto not_allied = [&](int m) { return L.stances[size_t(m)] != 2; };
	const int N = int(g.nodes.size());
	switch (L.bonus_cards[size_t(card)].type) {
	case 1:  // a wonder in an own node without one
		for (int i = 0; i < N; ++i)
			if (g.nodes[size_t(i)].owner == who && g.nodes[size_t(i)].wonder < 0) mark(i);
		break;
	case 2:
	case 6:
		for (int i = 0; i < N; ++i) {
			if (master(g, i) != who) continue;
			for (const CtwNodeLink& lk : g.nodes[size_t(i)].links) {
				const CtwNode& t = g.nodes[size_t(lk.to)];
				const int32_t m = master(g, lk.to);
				if (m == who) continue;
				if (L.bonus_cards[size_t(card)].type == 2) {
					if (t.level != 0 && t.owner >= 0 && not_allied(m)) mark(lk.to);
				} else if (!(t.flags & kCtwNodeCapital) && (m < 0 || not_allied(m)) &&
				           t.level <= K(g, "ctw_max_treachery_infra")) {
					mark(lk.to);
				}
			}
		}
		break;
	case 0xf:
		for (int i = 0; i < N; ++i) {
			if (master(g, i) != who || !has_army(g, i)) continue;
			int32_t list = -1;
			const int32_t a = get_army(g, i, &list);
			if (list != who || g.pieces[size_t(list)][size_t(a)].attack_node < 0) mark(i);
		}
		break;
	case 0x10:
		for (int i = 0; i < N; ++i)
			if (master(g, i) != who && (g.nodes[size_t(i)].flags & kCtwNodeCapital)) mark(i);
		break;
	case 0x16:
		for (int i = 0; i < N; ++i)
			if (master(g, i) == who && g.nodes[size_t(i)].level < 7) mark(i);
		break;
	case 0x17:
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			if (m != who && g.nodes[size_t(i)].owner >= 0 && not_allied(m) && !(g.nodes[size_t(i)].flags & kCtwNodeCapital)) mark(i);
		}
		break;
	case 0x1a:
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			if (m != who && g.stance(who, m) != 2 && (g.nodes[size_t(i)].flags & kCtwNodeCapital) && L.colony_blockade < 1 &&
			    m >= 0 && get_num_colonies(g, m) != 0)
				mark(i);
		}
		break;
	case 0x1d:
		if (is_active(g, 11) && g.leaders[11].capital >= 0) mark(g.leaders[11].capital);
		break;
	case 0x1e:
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			if (m != who && g.stance(who, m) != 2 && (g.nodes[size_t(i)].flags & kCtwNodeCapital)) mark(i);
		}
		break;
	case 0x22:
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			const int32_t o = g.nodes[size_t(i)].owner;
			if (m != who && (g.nodes[size_t(i)].flags & kCtwNodeCapital) && (o < 0 || g.leaders[size_t(o)].vassal_of < 0) &&
			    m != g.fouche_tribe && (g.fouche_tribe < 0 || g.stance(m, g.fouche_tribe) != 0))
				mark(i);
		}
		break;
	case 0x23:
		for (int i = 0; i < N; ++i) {
			const int32_t o = g.nodes[size_t(i)].owner;
			if (master(g, i) != who && (g.nodes[size_t(i)].flags & kCtwNodeCapital) && (o < 0 || g.leaders[size_t(o)].vassal_of < 0)) mark(i);
		}
		break;
	case 0x25:
		for (int i = 0; i < N; ++i) {
			const int32_t m = master(g, i);
			const int32_t o = g.nodes[size_t(i)].owner;
			if (m != who && g.stance(who, m) != 2 && o >= 0 && g.leaders[size_t(o)].vassal_of >= 0) mark(i);
		}
		break;
	default: break;
	}
	return out;
}

void play_strategic_cards(CtwGame& g, int who) {
	CtwLeader& L = g.leaders[size_t(who)];
	std::vector<int32_t> strategic;
	for (size_t k = 0; k < L.bonus_cards.size(); ++k)
		if (card_is_strategic(g, L.bonus_cards[k].type)) strategic.push_back(int32_t(k));
	if (strategic.empty()) return;
	const int32_t card = strategic[size_t(g.random.get(0, int32_t(strategic.size())))];
	if (g.random.get(0, 100) >= 75) return;
	const std::vector<int32_t> targets = set_card_targets(g, who, card);
	if (targets.empty()) return;
	const int32_t type = L.bonus_cards[size_t(card)].type;
	if (type == 6 || type == 0x22 || type == 0x23 || type == 0xf || type == 0x25) return;
	int32_t target = card;  // (the game's initial value: the card index)
	if (type == 1) {
		for (int32_t t : targets) {
			if (g.nodes[size_t(t)].flags & kCtwNodeCapital) {
				target = t;
				break;
			}
			if (g.nodes[size_t(t)].level >= 0) target = t;
		}
	} else {
		target = targets[size_t(g.random.get(0, int32_t(targets.size())))];
	}
	play_strategic_card(g, who, card, target);
}

void play_strategic_card(CtwGame& g, int who, int card, int target) {
	CtwLeader& L = g.leaders[size_t(who)];
	const int32_t type = L.bonus_cards[size_t(card)].type;
	bool consumed = true;
	CtwNode& node = g.nodes[size_t(target)];
	auto finish = [&]() {
		g.fouche_tribe = -1;
		if (g.win.picking_node != 1) g.win.picking_node = -1;
	};
	switch (type) {
	case 1: {  // a wonder
		int32_t w = -1;
		const std::vector<int32_t> av = find_available_wonders(g, who);
		if (who == g.player_tribe) {  // ConquestWonderWin::exec: the player picks one (or cancels)
			static CtwUi defaults;
			CtwUi* ui = g.ui ? g.ui : &defaults;
			const int k = av.empty() ? -1 : ui->pick_wonder(g, av);
			if (k >= 0 && size_t(k) < av.size()) w = av[size_t(k)];
		} else if (!av.empty()) {
			w = av[size_t(g.random.get(0, int32_t(av.size())))];
		}
		if (w < 0) {
			finish();
			return;
		}
		node.wonder = w;
		g.leaders[size_t(who)].wonders.push_back(w);
		if (who == g.player_tribe) g.win.picking_node = -1;
		break;
	}
	case 2: node.level = std::max(node.level - 2, 0); break;
	case 6: {  // treachery: the node changes sides
		const int32_t old = master(g, target);
		ctw_transfer_node(g, target, who, -1, true, false);
		ctw_assign_bonuses(g);
		g.win.picking_node = -1;
		if (who == g.player_tribe) {
			reset_moves(g, true);
			g.win.cur_country = g.win.cur_link = -1;
			ctw_find_available_links(g, g.player_tribe);
			check_continent_capture(g);
		}
		if (old >= 0 && L.stances[size_t(old)] != 0) declare_war(g, who, old, true);
		game_place_new_armies(g, g.player_tribe);
		break;
	}
	case 0xf: {  // teleport (the player drags the army: the interface)
		g.playing_teleport_card = 1;
		g.free_move = 1;
		g.win.picking_node = -1;
		return;
	}
	case 0x10: node.level /= 2; break;
	case 0x16: node.level = std::clamp(node.level + K(g, "ctw_memnon_infra"), 0, 7); break;
	case 0x17: ctw_transfer_node(g, target, -1, -1, true, false); break;
	case 0x1a: g.leaders[size_t(master(g, target))].colony_blockade = K(g, "ctw_colony_blockade_turns"); break;
	case 0x1d: node.level = std::clamp(node.level - 2, 0, 7); break;
	case 0x1e: {
		const int32_t m = master(g, target);
		const int32_t amt = std::min(g.leaders[size_t(m)].tribute, K(g, "ctw_steal_trib_amt"));
		L.tribute += amt;
		g.leaders[size_t(m)].tribute -= amt;
		break;
	}
	case 0x22: {  // Fouché: pick a first nation, then the one it declares war on
		const int32_t m = master(g, target);
		if (g.fouche_tribe < 0) {
			g.fouche_tribe = m;
			set_card_targets(g, who, card);
			return;
		}
		set_war(g, m, g.fouche_tribe, false);
		const int32_t f = g.fouche_tribe;
		g.fouche_tribe = -1;
		popup_msg(g, 0x1c98, {tribe_name(g, m), tribe_name(g, f)}, "fouche");
		ctw_find_available_links(g, g.player_tribe);
		break;
	}
	case 0x23: {  // Talleyrand: change the stance with the target's nation
		const int32_t o = node.owner;
		const int32_t s = L.stances[size_t(o)];
		// The popup (0x10000, S_CTW_DIPLO_MESSAGE) asks what Talleyrand does: at war 0x1c20 with Ally / Cancel, at peace
		// 0x1c5c with Pick a fight! / Ally / Cancel, allied 0x1c84 with Pick a fight! / Cancel. (A vassal's stance 3
		// has no text of its own and no button in the original; the port shows 0x1c84 with Cancel.)
		CtwPopup pop;
		pop.loc = s == 0 ? 0x1c20 : s == 1 ? 0x1c5c : 0x1c84;
		pop.args = {tribe_name(g, o)};
		pop.kind = "talleyrand";
		if (s == 0) pop.buttons = {0x1c34, 0x1c48};
		else if (s == 1) pop.buttons = {0x1c70, 0x1c34, 0x1c48};
		else if (s == 2) pop.buttons = {0x1c70, 0x1c48};
		else pop.buttons = {0x1c48};
		const int b = popup(g, pop);  // the button pressed (1..3)
		bool cancelled = false;
		if (b == 1) {
			if (s == 0) set_ally(g, who, o, true);
			else set_war(g, who, o, true);
			g.talleyrand_diplo_state = s, g.talleyrand_diplo_tribe = o;
		} else if (b == 2 && s == 1) {
			set_ally(g, who, o, true);
			g.talleyrand_diplo_state = s, g.talleyrand_diplo_tribe = o;
		} else if (b == 2 || b == 3) {
			g.talleyrand_diplo_state = -1, g.talleyrand_diplo_tribe = -1;
			cancelled = true;
		}
		ctw_find_available_links(g, g.player_tribe);
		if (cancelled) {
			consumed = false;
		}
		break;
	}
	case 0x25: set_not_vassal(g, node.owner); break;
	default: break;
	}
	if (consumed) {
		CtwNewsItem it;
		it.type = kCtwNewsBonusCard, it.tribe = who, it.node = target, it.headline_loc = 0x2c9c;
		it.variant = L.bonus_cards[size_t(card)].type;
		g.news.push_back(it);
		L.bonus_cards.erase(L.bonus_cards.begin() + card);
		if (who == g.player_tribe && size_t(card) < L.bonus_cards_selected.size())
			L.bonus_cards_selected.erase(L.bonus_cards_selected.begin() + card);
	}
	finish();
}

}  // namespace ron::sim::ctw
