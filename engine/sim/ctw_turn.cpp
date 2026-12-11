// Conquer the World: the round (docs/ctw-spec.md section 3). ConquestWin::post_turn_processing drives
// ConquestGame::return_from_scen, which plays the AI tribes one at a time in a random order; the round ends with
// advance_round. Links, overruns and the AI invasions: find_available_links, process_link, check_overrun,
// resolve_overrun, resolve_ai_strategy.
#include <algorithm>

#include "sim/ctw_internal.hpp"

namespace ron::sim {
namespace ctw {

namespace {
bool contains(const std::vector<int32_t>& v, int32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

// LinkList<int,short>::remove_current @491be0: the current node goes, the next one becomes current.
void remove_current(CtwGame& g) {
	if (g.valid_tribes.empty()) return;
	g.valid_tribes.erase(g.valid_tribes.begin() + std::ptrdiff_t(g.valid_cur));
	if (g.valid_cur >= g.valid_tribes.size()) g.valid_cur = 0;
}
int32_t current_tribe(const CtwGame& g) { return g.valid_tribes.empty() ? -1 : g.valid_tribes[g.valid_cur].first; }

void set_fought(CtwGame& g, int a, int b) {
	if (a >= 0 && b >= 0) {
		g.leaders[size_t(a)].fought |= 1u << b;
		g.leaders[size_t(b)].fought |= 1u << a;
	}
}
}  // namespace

// ---------------------------------------------------------------- links
void process_link(CtwGame& g, int i) {
	CtwNodeLink& lk = g.alink(i);
	lk.opponents.clear(), lk.opponent_nodes.clear(), lk.supporters.clear(), lk.supporter_nodes.clear();
	lk.add_supporter_armies.clear();
	const int32_t att = master(g, lk.from), def = master(g, lk.to);
	if (g.nodes[size_t(lk.to)].owner < 0) {
		lk.opponents.push_back(-1);
		lk.opponent_nodes.push_back(lk.to);
		return;
	}
	lk.opponents.push_back(def);
	lk.opponent_nodes.push_back(lk.to);
	if (def < 0) return;
	int n1 = 0, n2 = 0;
	for (const CtwNodeLink& l2 : g.nodes[size_t(lk.to)].links) {
		const int32_t j = l2.to;
		if (j == lk.from) continue;
		const int32_t m = master(g, j);
		if (m == att || m == def || m < 0) continue;
		const int32_t sA = g.leaders[size_t(att)].stances[size_t(m)], sD = g.leaders[size_t(def)].stances[size_t(m)];
		if (!((sA == 2 && sD != 2) || (sA != 2 && sD == 2))) continue;
		const auto it = std::find(lk.supporters.begin(), lk.supporters.end(), m);
		if (!has_available_armies(g, j, true)) continue;
		if (it != lk.supporters.end()) {
			lk.add_supporter_armies[size_t(it - lk.supporters.begin())]++;
			continue;
		}
		int& side = sA == 2 ? n1 : n2;
		if (++side < 3) {
			lk.supporters.push_back(m);
			lk.supporter_nodes.push_back(j);
			lk.add_supporter_armies.push_back(0);
		}
	}
}

int32_t find_link_index(const CtwGame& g, int from, int to) {
	for (size_t i = 0; i < g.available_links.size(); ++i)
		if (g.alink(int(i)).from == from && g.alink(int(i)).to == to) return int32_t(i);
	return -1;
}

int32_t get_continent_bonus(const CtwGame& g, int continent) {
	int32_t c = 0;
	for (const CtwNode& n : g.nodes) c += n.continent == continent;
	return c * K(g, "ctw_continent_bonus");
}

// ---------------------------------------------------------------- overruns
bool check_overrun(CtwGame& g, int from, int to, int forced_def, int32_t* out) {
	if (g.nodes[size_t(to)].flags & kCtwNodeCapital) return false;
	int32_t a = has_available_armies(g, from, true) ? has_army(g, from) : 0;
	int32_t d = forced_def < 0 ? has_army(g, to) : 0;
	const int32_t att = master(g, from);
	const int32_t def = forced_def >= 0 ? forced_def : master(g, to);
	int32_t cnt = 0;
	for (const CtwNodeLink& l2 : g.nodes[size_t(to)].links) {
		const int32_t j = l2.to;
		if (j == from) continue;
		const int32_t m = master(g, j);
		if (m == att) {
			if (has_available_armies(g, j, true)) a += has_army(g, j);
			cnt++;
		} else if (m == def) {
			if (has_available_armies(g, j, true)) d += has_army(g, j);
		} else if (m >= 0) {
			const int32_t sA = att >= 0 ? g.leaders[size_t(m)].stances[size_t(att)] : g.stance(m, att);
			const int32_t sD = g.stance(m, def);
			if (sA == 2 && (def < 0 || sD != 2)) {
				if (has_available_armies(g, j, true)) a += has_army(g, j);
				cnt++;
			} else if (def >= 0 && sD == 2 && att >= 0 && sA != 2 && has_available_armies(g, j, true)) {
				d += has_army(g, j);
			}
		}
	}
	if (out && (a - d > 1 || (has_army(g, to) && a == 2 && cnt > 2))) *out = 1;
	return a - d > 1;
}

bool check_potential_overrun(CtwGame& g, int tribe, int node) {
	if (tribe == g.player_tribe && g.nodes[size_t(node)].links.size() <= 1) return false;
	int32_t flag = 0;
	for (const CtwNodeLink& lk : g.nodes[size_t(node)].links) {
		const int32_t m = master(g, lk.to);
		if (m < 0 || m == tribe || g.leaders[size_t(tribe)].stances[size_t(m)] == 2) continue;
		if (check_overrun(g, lk.to, node, tribe, &flag) || flag) {
			if (tribe == g.player_tribe && popup_yes_no(g, 0x1cac, {node_name(g, node)}, "potential_overrun") >= 0) return false;
			return true;
		}
	}
	return false;
}

bool check_difficult_attack(CtwGame& g, int from, int to) {
	const int32_t def = master(g, to);
	if (def < 0 || g.shown_dangerous_attack || g.nodes[size_t(to)].links.size() <= 1) return false;
	const int32_t a = num_supporting_armies(g, to, from) + 1, d = num_supporting_armies(g, to, to) + (has_army(g, to) ? 1 : 0);
	if (g.nodes[size_t(to)].level > 2 && a - d < 2) {
		g.shown_dangerous_attack = 1;
		return popup_yes_no(g, 0x1d38, {node_name(g, to)}, "difficult_attack") < 0;
	}
	return false;
}

void resolve_overrun(CtwGame& g, int i) {
	const CtwNodeLink lk = g.alink(i);
	const int32_t from = lk.from, to = lk.to;
	const int32_t att = master(g, from), def = master(g, to);
	if (def == g.player_tribe) popup_msg(g, 0x1cc0, {tribe_name(g, att), node_name(g, to)}, "overrun");
	g.leaders[size_t(att)].num_overruns++;
	g.attacking_piece = -1;
	g.attacking_tribe = -1;
	ctw_transfer_node(g, to, att, from, true, false);
	int32_t list = -1;
	const int32_t p = get_army(g, to, &list);
	if (p >= 0) {
		g.pieces[size_t(list)][size_t(p)].moved = 1;
		g.overrun_armies.push_back(to);
	}
	news_overrun(g, att, def, from, to);
	ctw_assign_bonuses(g);
	ctw_find_available_links(g, att);
	if (att == g.player_tribe || def == g.player_tribe) {
		g.win.resolving_overrun = 0;
		if (att == g.player_tribe) {
			reset_moves(g, true);
			check_continent_capture(g);
			process_moves(g, g.player_tribe);
		}
	}
	int32_t r = place_new_armies(g, att, true);
	if (r >= 0) g.win.picking_node = r;
	if (def >= 0) {
		r = place_new_armies(g, def, false);
		if (r >= 0) {
			g.win.picking_node = r;
			if (def == g.player_tribe && g.ret_from_scen >= 0) g.step_ai = 1;
		}
	}
	if (att == g.player_tribe) save_game(g, true, false);
}

// ---------------------------------------------------------------- the AI invasion
int resolve_ai_strategy(CtwGame& g, int t) {
	CtwLeader& L = g.leaders[size_t(t)];
	const int32_t li = L.attack_link;
	g.link = li;
	const CtwNodeLink lk = g.alink(li);
	const int32_t from = lk.from, to = lk.to;
	const int32_t def = master(g, to);
	if (g.nodes[size_t(from)].capital_name.empty()) g.nodes[size_t(from)].capital_name = get_city_name(g, t);
	int ret = 0;
	if (def == g.player_tribe) {
		g.win.cur_country = from;
		g.win.cur_link = li;
		L.prev_node_attacked = from;
		g.step_ai = 1;
		set_fought(g, t, def);
		static CtwUi defaults;
		CtwUi* ui = g.ui ? g.ui : &defaults;
		if (ui->skip_attack_pref(g) && popup_yes_no(g, -1, {tribe_name(g, t), node_name(g, to)}, "skip_attack?") >= 0) {
			g.step_ai = 0;
			L.attack_link = -1;
			return 0;
		}
		// (the game draws a taunt from help.xml with the campaign Random here: the interface, stage 4)
		popup_msg(g, -1, {tribe_name(g, t), node_name(g, to)}, "invasion");
		g.attacking_tribe = t;
		g.win.invade = 1;
		ret = 1;
	} else {
		select_tactical_cards(g, t, true, to, true, li);
		if (def >= 0) select_tactical_cards(g, def, true, to, true, li);
		int32_t chance;
		if (def < 0) {
			chance = K(g, "ctw_ai_barb_chance");
		} else if (g.leaders[size_t(def)].base_armies == 0) {
			chance = 98;
		} else {
			set_fought(g, t, def);
			chance = g.leaders[size_t(def)].inherent_skill < L.inherent_skill ? K(g, "ctw_ai_stronger_chance")
			                                                                   : 100 - K(g, "ctw_ai_stronger_chance");
		}
		if (g.random.get(0, 100) < chance) {
			if (def < 0 || g.leaders[size_t(def)].base_armies != 0) {
				ctw_transfer_node(g, to, t, from, true, false);
			} else {
				if (has_army(g, to)) retreat(g, def, to);
				set_vassal(g, t, def, false);
				L.tribute += g.nodes[size_t(to)].tribute;
				if (g.nodes[size_t(to)].bonus_card.type >= 0) L.bonus_cards.push_back(g.nodes[size_t(to)].bonus_card);
				move_army(g, from, to);
				place_new_armies(g, t, false);
				news_conquest(g, t, def, from, to, true);
			}
			bool oc = false;
			bool skip = false;
			if (def >= 0) {
				oc = is_only_capital(g, def, from);  // (the game passes the attacking node)
				skip = g.leaders[size_t(def)].base_armies < 1;
			}
			if (!skip) news_conquest(g, t, def, from, to, oc);
		} else {
			if (def >= 0) g.leaders[size_t(def)].tribute += K(g, "ctw_def_victory_bonus");
			news_failed_invasion(g, t, def, from, to);
		}
		place_new_armies(g, t, false);
		if (def >= 0) place_new_armies(g, def, false);
	}
	L.attack_link = -1;
	return ret;
}

// ---------------------------------------------------------------- the round
void post_adjust_attitudes(CtwGame& g) {
	for (int i = 0; i < kCtwTribes; ++i) {
		if (!is_active(g, i)) continue;
		for (int j = 0; j < kCtwTribes; ++j) {
			if (!is_active(g, j) || !(g.leaders[size_t(i)].fought & (1u << j))) continue;
			int32_t& v = g.leaders[size_t(i)].attitude_base[size_t(j)];
			v = std::min(v + 1, 0);
		}
	}
}

void check_income(CtwGame& g, int t) {
	if (g.game_end) return;
	CtwLeader& L = g.leaders[size_t(t)];
	int32_t col = 0;
	for (const CtwColonyState& c : g.colonies)
		if (c.owner == t) col += c.tribute;
	if (col > 0) {
		if (L.colony_blockade < 1) {
			L.tribute += col;
			if (t == g.player_tribe) popup_msg(g, 0x1d10, {std::to_string(col)}, "colony_income");
		} else {
			L.colony_blockade--;
		}
	}
	int32_t terr = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (master(g, int(i)) == t) terr += node_income(g, int(i));
	if (terr > 0 && g.territory_income) {
		L.tribute += terr;
		if (t == g.player_tribe) popup_msg(g, 0x1d24, {std::to_string(terr)}, "territory_income");
	}
}

void check_elimination(CtwGame& g) {
	for (const CtwNewsItem& it : g.news) {
		if (it.type != kCtwNewsConquest || it.tribe != g.player_tribe || it.tribe2 < 0) continue;
		const CtwLeader& l = g.leaders[size_t(it.tribe2)];
		if ((!l.active || !l.valid) && l.eliminated_by == g.player_tribe)
			popup_msg(g, -1, {tribe_name(g, it.tribe2)}, "eliminated");  // ConquestRewardWin
	}
}

void check_continent_capture(CtwGame& g) {
	for (int32_t c : g.continents_captured) {
		const int32_t bonus = get_continent_bonus(g, c);
		g.leaders[size_t(g.player_tribe)].tribute += bonus;
		popup_msg(g, -1, {c >= 0 && size_t(c) < g.continents.size() ? g.continents[size_t(c)] : std::string(), std::to_string(bonus)},
		          "continent_captured");  // ConquestRewardWin
	}
	g.continents_captured.clear();
}

void check_continue_playing(CtwGame& g) {
	if (!g.continuing) {
		if (g.allow_continue && popup_yes_no(g, 0x1cfc, {}, "continue_playing?") >= 0) {
			g.continuing = 1;
			return;
		}
		g.game_end = 3;
	} else {
		if (g.nuke_launch_turns >= 0) return;
		g.game_end = 3;
	}
}

void check_allied_victory(CtwGame& g) {
	bool all_allied = true, noarmy = false, abort = false;
	for (size_t i = 0; i < g.nodes.size() && !abort; ++i) {
		const int32_t m = master(g, int(i));
		if (m < 0) {
			if (!g.strategic_nukes) abort = true;
			continue;
		}
		if (m == g.player_tribe || !is_active(g, m)) continue;
		const int32_t s = g.leaders[size_t(m)].stances[size_t(g.player_tribe)];
		if (s != 2) all_allied = false;
		if (s != 2 && s != 3 && g.leaders[size_t(m)].base_armies > 0) abort = true;
		else if (g.leaders[size_t(m)].base_armies == 0) noarmy = true;
	}
	if (!abort && !noarmy && !all_allied && popup_yes_no(g, 0x1ce8, {}, "allied_victory?") < 0) abort = true;
	if (!abort) {
		g.game_end = (!g.strategic_nukes || g.nuke_launch_turns != 0) ? (all_allied ? 1 : 5) : 6;
		return;
	}
	if (g.nodes_controlled(g.player_tribe, true) == 0 && g.strategic_nukes && g.nuke_launch_turns == 0) g.game_end = 7;
}

void advance_round(CtwGame& g) {
	const int32_t age = g.cur_age;
	g.cur_round++;
	g.num_turns++;
	if (age < g.ending_age) {
		const bool boundary = g.scen_per_age > 0 && g.cur_round % g.scen_per_age == 0;
		if (boundary) g.cur_age = age + 1;
		for (size_t i = 0; i < g.nodes.size(); ++i) {
			CtwNode& n = g.nodes[i];
			const int32_t m = master(g, int(i));
			const bool fresh = m >= 0 && contains(g.leaders[size_t(m)].new_nodes, int32_t(i));
			if (boundary && m >= 0 && n.level < g.ending_age && !fresh) n.level++;
			if (!fresh) n.turns_held++;
		}
	}
	if (g.talleyrand_diplo_tribe >= 0) {
		const int32_t t = g.talleyrand_diplo_tribe;
		const int32_t s = g.leaders[size_t(g.player_tribe)].stances[size_t(t)];
		if (s == 2 || s == 0) {
			const int32_t st = g.talleyrand_diplo_state;
			if (st == 0) set_war(g, g.player_tribe, t, true);
			else if (st == 1) set_peace(g, g.player_tribe, t, true);
			else if (st == 2) set_ally(g, g.player_tribe, t, true);
			popup_msg(g, s == 2 ? 0x1b94 : 0x1ba8, {tribe_name(g, t)}, "talleyrand_ends");
		}
		g.talleyrand_diplo_tribe = -1;
		g.talleyrand_diplo_state = -1;
	}
	for (int i = 0; i < kCtwTribes; ++i)
		for (int j = 0; j < kCtwTribes; ++j) {
			if (i == j) continue;
			CtwLeader& l = g.leaders[size_t(i)];
			if (l.stances[size_t(j)] != 0) l.stance_time[size_t(j)]++;
			if (l.no_attack_time[size_t(j)] != 0 && --l.no_attack_time[size_t(j)] == 0) l.bribe_paid[size_t(j)] = 0;
		}
	for (CtwLeader& l : g.leaders)
		if (l.valid) {
			l.new_nodes.clear();
			l.no_attack.clear();
		}
	if (g.cur_age > 5) {
		for (CtwLeader& l : g.leaders) l.met = 0xffffffu;
		for (CtwNode& n : g.nodes) n.flags |= 8;
	}
	if (g.cur_age != age) popup_msg(g, 0x1bbc, {std::to_string(g.cur_age)}, "new_age");
	check_allied_victory(g);
	if (!g.game_end && g.cur_round == (g.ending_age - g.starting_age + 1) * g.scen_per_age) check_continue_playing(g);
	if (g.turns_no_attack > 0) g.turns_no_attack--;
	const int32_t left = (g.ending_age - g.starting_age + 1) * g.scen_per_age - g.cur_round;
	if (left == 1) popup_msg(g, 0x1bd0, {}, "turns_left");
	else if (left == 2 || left == 3) popup_msg(g, 0x1be4, {std::to_string(left)}, "turns_left");
	if (g.nuke_launch_turns > 0) g.nuke_launch_turns--;
	g.cheat_scen_index = -1;
	g.finished_espionage = 0;
	g.army_lost = 0;
	if (g.strategic_nukes)
		for (CtwNode& n : g.nodes) n.nuked_off_at_the_hip = 0;
	g.nukes_launched_this_turn = 0;
}

void game_place_new_armies(CtwGame& g, int t) {
	if (g.game_end || (g.no_new_armies && t == g.player_tribe) || !is_active(g, t)) return;
	const int32_t r = place_new_armies(g, t, false);
	if (t == g.player_tribe) {
		g.win.picking_node = r;
		if (r >= 0 && g.ret_from_scen >= 0) g.step_ai = 1;
	}
}

// ---------------------------------------------------------------- the nuclear exchange
int32_t nuke_enemy(const CtwGame& g) {
	if (!g.strategic_nukes) return -1;
	return g.player_tribe != 20 ? 20 : 13;  // the Americans and the Soviets
}

// ConquestGame::shall_we_play_a_game @790be0: both sides' nukes (one entry per nuke, by node), then the enemy (p2)
// targets one node of p1 per nuke: a priority target first, then any territory, the capital last, in the order of
// a list that takes the nodes last first (each node draws a Random metric the list never uses).
void shall_we_play_a_game(CtwGame& g, int p1, int p2) {
	g.tribe_nukes.clear(), g.tribe2_nukes.clear(), g.tribe_nuke_targets.clear(), g.tribe2_nuke_targets.clear();
	const int32_t nn = int32_t(g.nodes.size());
	for (int32_t i = 0; i < nn; ++i) {
		const CtwNode& n = g.nodes[size_t(i)];
		if (n.nukes == 0) continue;
		if (n.owner == p1)
			for (int k = 0; k < n.nukes; ++k) g.tribe_nukes.push_back(i);
		else if (n.owner == p2)
			for (int k = 0; k < n.nukes; ++k) g.tribe2_nukes.push_back(i);
	}
	std::vector<int32_t> order;
	for (int32_t i = 0; i < nn; ++i) {
		g.random.get(0, 10000);
		order.insert(order.begin(), i);  // each node becomes the head
	}
	auto targeted = [&](int32_t n) {
		return std::find(g.tribe2_nuke_targets.begin(), g.tribe2_nuke_targets.end(), n) != g.tribe2_nuke_targets.end();
	};
	for (size_t k = 0; k < g.tribe2_nukes.size(); ++k) {
		int32_t t = -1;
		for (int32_t n : order) {
			const CtwNode& x = g.nodes[size_t(n)];
			if ((x.flags & kCtwNodePriorityTarget) && x.owner == p1 && !(x.flags & kCtwNodeCapital) && !targeted(n)) {
				t = n;
				break;
			}
		}
		if (t < 0)
			for (int32_t n : order) {
				const CtwNode& x = g.nodes[size_t(n)];
				if (x.owner == p1 && !(x.flags & kCtwNodeCapital) && !targeted(n)) {
					t = n;
					break;
				}
			}
		if (t < 0 && p1 >= 0) {
			const int32_t cap = g.leaders[size_t(p1)].capital;
			if (cap >= 0 && !targeted(cap)) t = cap;
		}
		g.tribe2_nuke_targets.push_back(t);
		if (t >= 0) g.nodes[size_t(g.tribe2_nukes[k])].nukes--;
	}
	reset_moves(g, true);
	g.attacking_piece = g.attacking_tribe = -1;
	g.win.cur_link = g.win.cur_country = -1;
}

// ConquestGame::the_only_move_is_not_to_play @791160: every target becomes no man's land (nuked, no nukes left);
// both sides gone ends the game (4), else the usual end checks.
void the_only_move_is_not_to_play(CtwGame& g, int p1, int p2) {
	for (const std::vector<int32_t>* list : {&g.tribe_nuke_targets, &g.tribe2_nuke_targets})
		for (int32_t n : *list) {
			if (n < 0) continue;
			ctw_transfer_node(g, n, -1, -1, false, false);
			g.nodes[size_t(n)].nuked_off_at_the_hip = 1;
			g.nodes[size_t(n)].nukes = 0;
		}
	if ((p1 < 0 || !is_active(g, p1)) && (p2 < 0 || !is_active(g, p2))) {
		g.game_end = 4;
	} else {
		check_allied_victory(g);
		if (g.game_end == 0 && g.cur_round == (g.ending_age - g.starting_age + 1) * g.scen_per_age) g.game_end = 3;
	}
	ctw_find_available_links(g, g.ret_from_scen >= 0 ? p2 : p1);
	g.step_ai = 0;
}

int return_from_scen(CtwGame& g) {
	int r = 0;
	int32_t t = -1;
	bool first = false;
	if (g.valid_tribes.empty()) {
		for (int k = 0; k < kCtwTribes; ++k)
			if (is_active(g, k) && k != g.player_tribe) ordered_insert(g.valid_tribes, k, int16_t(g.random.get(0, 0x7fff)));
		g.valid_cur = 0;
		t = current_tribe(g);
		first = true;
		if (!g.processed_results) g.news.clear();
		g.processed_results = 0;
		reset_moves(g, false);
		g.overrun_armies.clear();
	} else {
		if (g.resolving_player_attack) {
			remove_current(g);
			g.resolving_player_attack = 0;
		}
		if (!g.valid_tribes.empty()) {
			t = current_tribe(g);
			if (g.leaders[size_t(t)].attack_link >= 0) {
				r = resolve_ai_strategy(g, t);
				if (r == 0) {
					remove_current(g);
					reset_moves(g, false);
					check_income(g, t);
					t = current_tribe(g);
				} else {
					g.resolving_player_attack = 1;
				}
			} else if (!first && !g.win.nuke_effect && !g.win.ai_nuke && g.win.picking_node != 1) {
				g.leaders[size_t(t)].tribute += K(g, "ctw_no_attack_bonus");
				check_income(g, t);
				remove_current(g);
				t = current_tribe(g);
			}
		}
	}
	if (g.valid_tribes.empty()) {
		ctw_assign_bonuses(g);
		post_adjust_attitudes(g);
		if (!g.game_end) {
			advance_round(g);
			reset_moves(g, false);
			ctw_find_available_links(g, g.player_tribe);
		}
		g.win.cur_country = g.win.cur_link = -1;
		g.style_index1 = -1;
		return 0;
	}
	if (r == 0 && is_active(g, t) && !g.win.nuke_effect && g.win.picking_node != 1) {
		if (!g.win.ai_nuke) {
			play_strategic_cards(g, t);
			do_diplomacy(g, t);
			if (g.win.picking_node == 1) g.win.ai_nuke = 1;
		}
		if (!g.win.nuke_effect && g.win.picking_node != 10 && g.win.picking_node != 1) {
			g.win.ai_nuke = 0;
			while (!g.game_end && plan_strategy(g, t)) resolve_overrun(g, g.leaders[size_t(t)].attack_link);
		}
	}
	return 1;
}

void save_game(CtwGame& g, bool autosave, bool turn_start) {
	(void)autosave;
	(void)turn_start;
	g.log.push_back("save_game (stage 5)");
}

}  // namespace ctw

// ---------------------------------------------------------------- public API
using namespace ctw;

int ctw_find_available_links(CtwGame& g, int t) {
	g.available_links.clear();
	int32_t ret = 0;
	if (run_script(g, "links", {ctw_tribe_key(g, t)}, &ret) == 0 && ret != 0) {
		for (size_t i = 0; i < g.available_links.size(); ++i) process_link(g, int(i));
		return int(g.available_links.size());
	}
	g.available_links.clear();
	const CtwLeader& L = g.leaders[size_t(t)];
	for (size_t i = 0; i < g.nodes.size(); ++i) {
		CtwNode& n = g.nodes[i];
		n.flags |= 8;
		const int32_t m = master(g, int(i));
		const bool ours = m == t || (g.ally_move && m >= 0 && L.stances[size_t(m)] == 2);
		if (!ours || !has_available_armies(g, int(i), false)) continue;
		for (size_t k = 0; k < n.links.size(); ++k) {
			const int32_t j = n.links[k].to;
			if (j < 0) continue;
			CtwNode& to = g.nodes[size_t(j)];
			if (t == g.player_tribe) to.flags |= 8;
			const int32_t mj = master(g, j);
			if (mj == t || (to.flags & 1)) continue;
			if (to.is_capital() && t != g.player_tribe && L.no_eliminating && mj != g.player_tribe) continue;
			if (contains(L.no_attack, j)) continue;
			if (t == 7 && mj == g.player_tribe && has_bonus_card(g, g.player_tribe, 0x15)) continue;
			if (t == 5 && mj == g.player_tribe && has_bonus_card(g, g.player_tribe, 0x24)) continue;
			if (to.nuked_off_at_the_hip != 0) continue;
			g.available_links.push_back({int32_t(i), int32_t(k)});
			process_link(g, int(g.available_links.size()) - 1);
		}
	}
	return int(g.available_links.size());
}

void ctw_post_turn_processing(CtwGame& g) {
	if (g.need_defensive_bonus) {
		g.leaders[size_t(g.player_tribe)].tribute += K(g, "ctw_def_victory_bonus");
		g.need_defensive_bonus = 0;
	}
	if (g.ret_from_scen >= 0) {
		if (!g.game_end && g.process_player_armies) {
			game_place_new_armies(g, g.player_tribe);
			g.process_player_armies = 0;
		}
		if (g.valid_tribes.empty() && !g.step_ai && !g.game_end) {
			check_elimination(g);
			check_continent_capture(g);
			process_moves(g, g.player_tribe);
			reset_moves(g, false);
			g.sub_goal1.clear(), g.sub_goal2.clear();
			g.no_new_armies = 0;
			g.no_negotiation_text.clear();
			if (!g.post_turn_script_file.empty()) {
				int32_t ret = 0;
				run_script_int(g, "post_turn", g.num_turns, &ret);
			}
			check_income(g, g.player_tribe);
			game_place_new_armies(g, g.player_tribe);
		}
		if (!g.game_end) {
			if (!g.step_ai || g.next_tribe) {
				g.step_ai = g.next_tribe = 0;
				const int r = return_from_scen(g);
				if (r == 0) {
					if (!g.post_ai_script.empty()) {
						int32_t ret = 0;
						run_script(g, "post_ai", {}, &ret);
					}
					g.next_tribe = 0;
					g.post_turn_proc = 1;
					g.ret_from_scen = -1;
				} else {
					g.ret_from_scen = 1;
				}
			}
		} else {
			g.ret_from_scen = -1;
		}
	}
	if (!g.game_end && g.post_turn_proc) {
		g.post_turn_proc = 0;
		if (g.win.picking_node != 1 && g.win.picking_node != 7) {
			save_game(g, true, true);
			g.win.begin_turn = 1;
		}
	}
}

int ctw_run_ai_phase(CtwGame& g, int max_steps) {
	int steps = 0;
	while (g.ret_from_scen >= 0 && !g.game_end && steps < max_steps) {
		if (g.win.picking_node == 1 || g.win.picking_node == 7 || g.win.picking_node == 10 || g.win.invade) break;
		if (g.win.nuke_effect) break;  // the strikes are shown, then ctw_finish_nuke_effect
		if (g.step_ai && !g.next_tribe) break;
		ctw_post_turn_processing(g);
		steps++;
	}
	if (g.game_end) ctw_post_turn_processing(g);
	return steps;
}

bool ctw_end_turn(CtwGame& g) {
	CtwLeader& L = g.leaders[size_t(g.player_tribe)];
	int32_t bonus = std::min((g.turns_skipped + 1) * K(g, "ctw_no_attack_bonus"), K(g, "ctw_no_attack_bonus_cap"));
	if (has_bonus_card(g, g.player_tribe, 0x14)) bonus *= 2;
	if (popup_yes_no(g, 0x1bf8, {std::to_string(bonus)}, "end_turn?") < 0) return false;
	L.tribute += bonus;
	g.overrun_armies.clear();
	g.news.clear();
	g.ret_from_scen = 0;
	g.win.cur_country = g.win.cur_link = -1;
	g.turns_skipped++;
	g.return_to_node = -1;
	return true;
}

// ConquestWin::on_left_click, picking_node 1: an empty territory of the player (or of an ally with ally_move) gets
// the army (it can move unless an overrun is shown); the picking ends when no army is due, and a paused AI phase
// goes on (next_tribe).
bool ctw_player_place_army(CtwGame& g, int node) {
	if (g.win.picking_node != 1 || node < 0 || size_t(node) >= g.nodes.size()) return false;
	const int32_t m = master(g, node);
	const bool mine = m == g.player_tribe ||
	                  (g.ally_move && m >= 0 && g.leaders[size_t(g.player_tribe)].stances[size_t(m)] == 2);
	if (!mine || has_army(g, node)) return false;
	ctw_add_army(g, node, g.win.overrun == 0);
	ctw_find_available_links(g, g.player_tribe);
	if (need_new_armies(g, g.player_tribe)) return true;
	g.win.picking_node = -1;
	if (g.step_ai) g.next_tribe = 1;
	return true;
}

// picking_node 7: one of the player's armies disbanded. The original takes only a node of the player (or of a
// vassal) holding an army. When a vassal breaks free, set_not_vassal leaves the player's armies on its nodes; if
// none of them is left on the player's own nodes, no click is ever accepted and the campaign hangs (a bug of the
// original). Only in that case, a node holding one of the player's armies is taken too.
bool ctw_player_remove_army(CtwGame& g, int node) {
	if (g.win.picking_node != 7 || node < 0 || size_t(node) >= g.nodes.size()) return false;
	auto own_army = [&](int n) {
		int32_t list = -1;
		return get_army(g, n, &list) >= 0 && list == g.player_tribe;
	};
	bool stranded = true;
	for (const CtwPiece& p : g.pieces[size_t(g.player_tribe)])
		if (master(g, p.node) == g.player_tribe) stranded = false;
	if (stranded ? !own_army(node) : (master(g, node) != g.player_tribe || !has_army(g, node))) return false;
	remove_army(g, node);
	g.win.picking_node = -1;
	if (g.step_ai) g.next_tribe = 1;
	else ctw_find_available_links(g, g.player_tribe);
	return true;
}

int ctw_can_target_nuke(const CtwGame& g, int node) {
	if (node < 0 || size_t(node) >= g.nodes.size()) return -1;
	const int32_t enemy = nuke_enemy(g);
	const CtwNode& n = g.nodes[size_t(node)];
	if (n.owner != enemy) return 2;
	const bool done = std::find(g.tribe_nuke_targets.begin(), g.tribe_nuke_targets.end(), node) != g.tribe_nuke_targets.end();
	if ((n.flags & kCtwNodeCapital) && int32_t(g.tribe_nuke_targets.size()) < g.nodes_controlled(enemy, false) - 1) return 1;
	return done ? 3 : 0;
}

bool ctw_player_nuke_target(CtwGame& g, int node) {
	if (g.win.picking_node != 10 || ctw_can_target_nuke(g, node) != 0) return false;
	if (g.tribe_nuke_targets.size() >= g.tribe_nukes.size()) return false;
	const int32_t from = g.tribe_nukes[g.tribe_nuke_targets.size()];
	g.tribe_nuke_targets.push_back(node);
	g.nodes[size_t(from)].nukes--;
	const size_t k = g.tribe_nuke_targets.size();
	if (int32_t(k) == g.nodes_controlled(nuke_enemy(g), false) || k == g.tribe_nukes.size()) {
		g.win.picking_node = -1;
		g.win.nuke_effect = 1;
	}
	return true;
}

void ctw_finish_nuke_effect(CtwGame& g) {
	if (!g.win.nuke_effect) return;
	const int32_t enemy = nuke_enemy(g);
	the_only_move_is_not_to_play(g, g.strategic_nukes ? g.player_tribe : -1, enemy);
	g.win.nuke_effect = 0;
	g.nuke_launch_turns = -1;
}

void ctw_player_skip_invasion(CtwGame& g) {
	// Until the battles (stage 3): the invasion is treated as repelled without a fight.
	if (!g.win.invade) return;
	g.win.invade = 0;
	const int32_t t = g.attacking_tribe;
	if (t >= 0 && g.link >= 0 && size_t(g.link) < g.available_links.size()) {
		const CtwNodeLink& lk = g.alink(g.link);
		news_failed_invasion(g, t, g.player_tribe, lk.from, lk.to);
	}
	g.attacking_tribe = -1;
	g.next_tribe = 1;
}

}  // namespace ron::sim
