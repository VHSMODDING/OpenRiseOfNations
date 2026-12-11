// Conquer the World: ConquestNode, ConquestPieces, ConquestLeader (stances, costs, purchases, armies) and
// ConquestNews, ported one function each (docs/ctw-spec.md section 3). The AI decisions (plan_strategy,
// do_diplomacy, the cards) live in ctw_ai.cpp; the turn in ctw_turn.cpp.
#include <algorithm>
#include <stdexcept>

#include "sim/ctw_internal.hpp"

namespace ron::sim {

int32_t CtwGame::stance(int a, int b) const {
	if (b < 0) return leaders[size_t(a)].base_rate[5];  // stances[-1]
	return leaders[size_t(a)].stances[size_t(b)];
}

namespace ctw {

// ---------------------------------------------------------------- helpers
int32_t K(const CtwGame& g, const char* name) {
	const int off = constant_offset(name);
	if (off < 0) throw std::runtime_error(std::string("ctw: unknown constant ") + name);
	return g.rules->constants.at(uint32_t(off));
}

int32_t master_of(const CtwGame& g, int owner) {
	if (owner < 0) return owner;
	const int32_t v = g.leaders[size_t(owner)].vassal_of;
	return v < 0 ? owner : v;
}

int32_t no_attack(const CtwGame& g, int a, int b) {
	if (b < 0) return g.leaders[size_t(a)].attitude_base[23];  // no_attack_time[-1]
	return g.leaders[size_t(a)].no_attack_time[size_t(b)];
}

// conquest_stances name +0x14 (item 1 peace, 2 alliance, 3 vassal): the offer given to the response script.
std::string u8_category_key(const CtwGame& g, int k) {
	if (size_t(k) >= g.crules->stances.items.size()) return std::string();
	return to_utf8(g.crules->stances.items[size_t(k)].key);
}

bool win_visible(const CtwGame& g) { return g.initialized && !g.in_setup; }

bool is_active(const CtwGame& g, int t) {
	return t >= 0 && t < kCtwTribes && g.leaders[size_t(t)].active && g.leaders[size_t(t)].valid;
}

int32_t card_data(const CtwGame& g, int type, int k) {
	if (type < 0 || size_t(type) >= g.crules->bonus_cards.items.size()) return 0;
	return g.crules->bonus_cards.items[size_t(type)].data[size_t(k)];
}
bool card_is_strategic(const CtwGame& g, int type) { return card_data(g, type, 0) != 0; }

int popup(CtwGame& g, const CtwPopup& p) {
	static CtwUi defaults;
	std::string line = p.kind;
	if (p.loc >= 0) line += " loc=" + std::to_string(p.loc);
	for (const std::string& a : p.args) line += " [" + a + "]";
	if (!p.text.empty()) line += " \"" + p.text + "\"";
	CtwUi* ui = g.ui ? g.ui : &defaults;
	const int r = ui->popup(g, p);
	if (p.yes_no) line += r >= 0 ? " -> yes" : " -> no";
	if (!p.buttons.empty()) line += " -> button " + std::to_string(r);
	g.log.push_back(line);
	return r;
}
int popup_msg(CtwGame& g, int32_t loc, std::vector<std::string> args, const char* kind) {
	CtwPopup p;
	p.loc = loc, p.args = std::move(args), p.kind = kind;
	return popup(g, p);
}
int popup_yes_no(CtwGame& g, int32_t loc, std::vector<std::string> args, const char* kind) {
	CtwPopup p;
	p.loc = loc, p.args = std::move(args), p.kind = kind, p.yes_no = true;
	return popup(g, p);
}

std::string tribe_name(const CtwGame& g, int t) {
	return t >= 0 && size_t(t) < g.tribes.size() ? g.tribes[size_t(t)].name : std::string();
}
std::string node_name(const CtwGame& g, int n) {
	return n >= 0 && size_t(n) < g.nodes.size() ? g.nodes[size_t(n)].name : std::string();
}

size_t ordered_insert(std::vector<std::pair<int32_t, int16_t>>& l, int32_t v, int16_t metric) {
	size_t at = 0;
	while (at < l.size() && l[at].second < metric) at++;
	l.insert(l.begin() + std::ptrdiff_t(at), {v, metric});
	return at;
}

// ---------------------------------------------------------------- ConquestNode
int32_t has_army(const CtwGame& g, int n) {
	if (g.nodes[size_t(n)].owner < 0) return 0;
	int32_t c = 0;
	for (const auto& list : g.pieces)
		for (const CtwPiece& p : list) c += p.node == n;
	return c;
}

int32_t get_army(const CtwGame& g, int n, int32_t* list) {
	if (g.nodes[size_t(n)].owner < 0) return -1;
	for (int t = 0; t < kCtwTribes; ++t)
		for (size_t i = 0; i < g.pieces[size_t(t)].size(); ++i)
			if (g.pieces[size_t(t)][i].node == n) {
				if (list) *list = t;
				return int32_t(i);
			}
	return -1;
}

int32_t get_move_army(const CtwGame& g, int n, int32_t* list, int skip) {
	if (g.nodes[size_t(n)].owner < 0) return -1;
	for (int t = 0; t < kCtwTribes; ++t)
		for (size_t i = 0; i < g.pieces[size_t(t)].size(); ++i)
			if (g.pieces[size_t(t)][i].move_node == n && (skip < 0 || skip != int(i))) {
				if (list) *list = t;
				return int32_t(i);
			}
	return -1;
}

bool has_available_armies(const CtwGame& g, int n, bool not_moving) {
	if (g.nodes[size_t(n)].owner < 0) return false;
	for (const auto& list : g.pieces)
		for (const CtwPiece& p : list)
			if (p.node == n && p.moved == 0 && (!not_moving || p.move_node < 0)) return true;
	return false;
}

bool has_current_link_to(const CtwGame& g, int n, int to) {
	for (size_t i = 0; i < g.available_links.size(); ++i) {
		const CtwNodeLink& l = g.alink(int(i));
		if (l.from == n && l.to == to) return true;
		if (l.from == to && l.to == n) return true;
	}
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links)
		if (l.to == to) return master(g, n) == master(g, to);
	return false;
}

bool has_link_to(const CtwGame& g, int n, int to) {
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links)
		if (l.to == to) return true;
	return false;
}

int32_t num_adjacent_enemies(const CtwGame& g, int n) {
	const int32_t own = master(g, n);
	int32_t c = 0;
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links) c += master(g, l.to) != own;
	return c;
}

int32_t num_adjacent_war(const CtwGame& g, int n) {
	const int32_t own = master(g, n);
	int32_t c = 0;
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links) {
		const int32_t m = master(g, l.to);
		if (own != m && own >= 0 && m >= 0 && g.leaders[size_t(own)].stances[size_t(m)] == 0) c++;
	}
	return c;
}

int32_t num_supporting_armies(const CtwGame& g, int n, int target) {
	const int32_t tm = master(g, target);
	int32_t c = 0;
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links) {
		if (l.to == target) continue;
		if (master(g, l.to) == tm && has_available_armies(g, l.to, true)) c++;
	}
	return c;
}

int32_t node_income(const CtwGame& g, int n) {
	return K(g, "ctw_terr_income_x") * g.nodes[size_t(n)].level + K(g, "ctw_terr_income_base");
}

// ---------------------------------------------------------------- ConquestPieces
void move_army(CtwGame& g, int from, int to) {
	int32_t list = -1;
	const int32_t i = get_army(g, from, &list);
	if (i < 0) {
		g.warnings.push_back("ctw: move_army: no army at " + node_name(g, from));
		return;
	}
	g.pieces[size_t(list)][size_t(i)].node = to;  // move_piece_to_country
}

void remove_army(CtwGame& g, int n) {
	int32_t list = -1;
	const int32_t i = get_army(g, n, &list);
	if (list >= 0 && i >= 0) g.pieces[size_t(list)].erase(g.pieces[size_t(list)].begin() + i);
}

void remove_all(CtwGame& g, int t) { g.pieces[size_t(t)].clear(); }

void reset_moves(CtwGame& g, bool keep_moved) {
	for (auto& list : g.pieces)
		for (CtwPiece& p : list) {
			if (!keep_moved) p.moved = 0;
			p.attack_node = -1;
			p.move_node = -1;
		}
	g.attacking_piece = -1;
	g.attacking_tribe = -1;
}

namespace {
bool contains(const std::vector<int32_t>& v, int32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

// ConquestPieces::process_move @7ac210: whether piece i of `t` can move (its target empty, or emptied by a piece
// that moves too, cycles included); the movable ones go to `done`.
bool process_move(CtwGame& g, int t, int i, std::vector<int32_t>& done, std::vector<int32_t>& visiting) {
	const std::vector<CtwPiece>& list = g.pieces[size_t(t)];
	const int32_t target = list[size_t(i)].move_node;
	if (!has_army(g, target)) {
		if (!contains(done, i)) done.push_back(i);
		return true;
	}
	int32_t j = -1;
	for (size_t k = 0; k < list.size(); ++k)
		if (list[k].node == target && list[k].move_node >= 0) {
			j = int32_t(k);
			break;
		}
	if (j < 0) return false;
	visiting.push_back(i);
	if (!contains(visiting, j) && !contains(done, j) && !process_move(g, t, j, done, visiting)) return false;
	done.push_back(i);
	return true;
}
}  // namespace

void process_moves(CtwGame& g, int t) {
	std::vector<int32_t> done;
	for (size_t i = 0; i < g.pieces[size_t(t)].size(); ++i) {
		if (g.pieces[size_t(t)][i].move_node < 0 || contains(done, int32_t(i))) continue;
		std::vector<int32_t> visiting;
		process_move(g, t, int(i), done, visiting);
	}
	for (int32_t i : done) {
		CtwPiece& p = g.pieces[size_t(t)][size_t(i)];
		if (p.move_node < 0) g.warnings.push_back("ctw: process_moves: piece without a move");
		p.node = p.move_node;
		p.move_node = -1;
	}
}

// ---------------------------------------------------------------- ConquestLeader: queries
int32_t get_num_adjacent(const CtwGame& g, int who, int other) {
	int32_t c = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i) {
		if (master(g, int(i)) != who) continue;
		for (const CtwNodeLink& l : g.nodes[i].links) c += master(g, l.to) == other;
	}
	return c;
}

namespace {
int32_t count_stances(const CtwGame& g, int who, int s) {
	int32_t c = 0;
	for (int k = 0; k < kCtwTribes; ++k)
		if (is_active(g, k) && g.leaders[size_t(who)].stances[size_t(k)] == s) c++;
	return c;
}
}  // namespace
int32_t get_num_allies(const CtwGame& g, int who) { return count_stances(g, who, 2); }
int32_t get_num_peace(const CtwGame& g, int who) { return count_stances(g, who, 1); }
int32_t get_num_wars(const CtwGame& g, int who) { return count_stances(g, who, 0); }

int32_t get_num_colonies(const CtwGame& g, int who) {
	int32_t c = 0;
	for (const CtwColonyState& k : g.colonies) c += k.owner == who;
	return c;
}

int32_t get_num_nukes(const CtwGame& g, int who) {
	int32_t c = 0;
	for (const CtwNode& n : g.nodes)
		if (n.owner == who) c += n.nukes;
	return c;
}

bool share_neighbor(const CtwGame& g, int who, int other) {
	if (get_num_adjacent(g, who, other)) return true;
	for (int k = 0; k < kCtwTribes; ++k) {
		if (k == who || k == other) continue;
		if (get_num_adjacent(g, who, k) && get_num_adjacent(g, k, other)) return true;
	}
	return false;
}

bool has_bonus_card(const CtwGame& g, int who, int type) {
	for (const CtwCard& c : g.leaders[size_t(who)].bonus_cards)
		if (c.type == type) return true;
	return false;
}

void give_bonus_card(CtwGame& g, int who, const CtwCard& c) {
	CtwLeader& l = g.leaders[size_t(who)];
	l.bonus_cards.push_back(c);
	if (card_is_strategic(g, c.type)) g.num_strategic_cards++;
	else g.num_tactical_cards++;
	l.bonus_cards_selected.push_back(0);
}

bool is_only_capital(const CtwGame& g, int who, int n) {
	const CtwLeader& l = g.leaders[size_t(who)];
	return (n == l.capital && l.capital2 < 0) || (n == l.capital2 && l.capital < 0);
}

void set_stance(CtwGame& g, int who, int other, int s) {
	CtwLeader& l = g.leaders[size_t(who)];
	if (s != 2 && (s != 1 || l.stances[size_t(other)] != 2)) l.stance_time[size_t(other)] = 0;
	l.stances[size_t(other)] = s;
}

void set_stances(CtwGame& g, int a, int b, int s) {
	set_stance(g, a, b, s);
	set_stance(g, b, a, s);
}

void set_attitudes(CtwGame& g, int a, int b, int v) {
	g.leaders[size_t(a)].attitude_base[size_t(b)] = v;
	g.leaders[size_t(b)].attitude_base[size_t(a)] = v;
}

// ConquestLeader::get_attitude @7a2e80.
int32_t get_attitude(const CtwGame& g, int who, int other) {
	const CtwLeader& l = g.leaders[size_t(who)];
	int32_t v = l.attitude_base[size_t(other)];
	int32_t most = -1;
	for (int k = 0; k < kCtwTribes; ++k)
		if (g.leaders[size_t(k)].valid) most = std::max(most, g.nodes_controlled(k, true));
	if (g.nodes_controlled(other, true) == most) v += 2;
	const int32_t adj = get_num_adjacent(g, who, other);
	if (adj > 1) v += adj - 1;
	const int32_t s = l.stances[size_t(other)];
	v += s == 0 ? l.stance_time[size_t(other)] : -l.stance_time[size_t(other)];
	if (s >= 1) v -= 2;
	if (s == 2) v -= 2;
	if (l.no_attack_time[size_t(other)] != 0) v -= 1;
	return v;
}

int32_t ctw_war_cost_impl(const CtwGame& g, int who, int other) {
	const CtwLeader& l = g.leaders[size_t(who)];
	int32_t c = l.stance_time[size_t(other)] * K(g, "ctw_war_cost_stance_time_x") + K(g, "ctw_base_war_cost");
	if (g.strategic_nukes) {
		const int32_t enemy = g.player_tribe != 20 ? 20 : 13;
		if (g.player_tribe == who && other == enemy) {
			c = K(g, "ctw_nuclear_enemy_war_cost");
			if (g.cur_age == g.ending_age) c -= K(g, "ctw_nuclear_war_age_discount");
			c -= K(g, "ctw_defcon_war_discount") * std::max(g.defcon_level - 1, 0);
		}
	}
	if (l.stances[size_t(other)] == 2) return K(g, "ctw_ally_war_cost_x") * c;
	return c;
}

int32_t get_peace_cost(const CtwGame& g, int who, int other) {
	return K(g, "ctw_base_peace_cost") + get_attitude(g, other, who) * K(g, "ctw_peace_cost_att_x");
}
int32_t get_ally_cost(const CtwGame& g, int who, int other) {
	return get_num_allies(g, who) * K(g, "ctw_additional_ally_inc") + get_peace_cost(g, who, other);
}
int32_t get_territory_cost(const CtwGame& g, int who, int n, int other) {
	return g.nodes[size_t(n)].level * K(g, "ctw_territory_cost_str_x") + K(g, "ctw_base_territory_cost") +
	       get_attitude(g, who, other) * K(g, "ctw_territory_cost_att_x");
}
int32_t get_build_cost(const CtwGame& g, int n) {
	return g.nodes[size_t(n)].level * K(g, "ctw_build_cost_time_held_x") + K(g, "ctw_base_build_cost");
}
int32_t get_nuke_cost(const CtwGame& g, int who) {
	return K(g, "ctw_nuke_ramp") * get_num_nukes(g, who) + K(g, "ctw_nuke_base");
}
bool can_buy_bonus_card(const CtwGame& g, int who) { return ctw_card_cost(g, who) <= g.leaders[size_t(who)].tribute; }
bool can_buy_infra(const CtwGame& g, int who, int n) {
	if (n < 0) {
		for (size_t i = 0; i < g.nodes.size(); ++i)
			if (can_buy_infra(g, who, int(i))) return true;
		return false;
	}
	if (master(g, n) != who) return false;
	const int32_t lvl = g.nodes[size_t(n)].level;
	return g.leaders[size_t(who)].tribute >= get_build_cost(g, n) && lvl <= 6;
}
bool can_buy_nuke(const CtwGame& g, int who, int n) {
	if (n < 0) {
		for (size_t i = 0; i < g.nodes.size(); ++i)
			if (can_buy_nuke(g, who, int(i))) return true;
		return false;
	}
	return g.nodes[size_t(n)].owner == who && get_nuke_cost(g, who) <= g.leaders[size_t(who)].tribute &&
	       g.nodes[size_t(n)].nukes < 3;
}

// ---------------------------------------------------------------- ConquestNews
namespace {
void add_news(CtwGame& g, int type, int tribe, int tribe2, int node, int node2, int32_t loc, int variant = 0) {
	CtwNewsItem it;
	it.type = type, it.tribe = tribe, it.tribe2 = tribe2, it.node = node, it.node2 = node2;
	it.headline_loc = loc, it.variant = variant;
	g.news.push_back(it);
}
}  // namespace

void news_conquest(CtwGame& g, int tribe, int tribe2, int node, int node2, bool only_capital) {
	for (CtwNewsItem& it : g.news)
		if ((it.type == 0 || it.type == 1) && (it.node2 == node2 || it.node == node2)) it.no_arrow = 1;
	int variant = 0;
	int32_t loc = 0x2bfc;
	if (!only_capital) {
		if (tribe2 < 0) variant = 1, loc = 0x2c10;
	} else {
		const bool gone = tribe2 < 0 || !is_active(g, tribe2) || g.leaders[size_t(tribe2)].vassal_of >= 0;
		if (gone) variant = 2, loc = 0x2c24;
		else variant = 3, loc = 0x2c38;
	}
	add_news(g, kCtwNewsConquest, tribe, tribe2, node, node2, loc, variant);
}
void news_overrun(CtwGame& g, int tribe, int tribe2, int node, int node2) {
	add_news(g, kCtwNewsOverrun, tribe, tribe2, node, node2, tribe2 < 0 ? 0x2c60 : 0x2c4c);
}
void news_failed_invasion(CtwGame& g, int tribe, int tribe2, int node, int node2) {
	add_news(g, kCtwNewsFailedInvasion, tribe, tribe2, node, node2, tribe2 < 0 ? 0x2c88 : 0x2c74);
}
void news_simple(CtwGame& g, int type, int tribe, int tribe2, int node, int32_t loc) {
	add_news(g, type, tribe, tribe2, node, -1, loc);
}

// ---------------------------------------------------------------- ConquestLeader: stances
void set_war(CtwGame& g, int who, int other, bool quiet) {
	CtwLeader& l = g.leaders[size_t(who)];
	if (l.stances[size_t(other)] == 0) return;
	const int32_t v = std::min(l.stance_time[size_t(other)] + l.attitude_base[size_t(other)] + 5, K(g, "ctw_max_attitude"));
	set_attitudes(g, who, other, v);
	l.stance_time[size_t(other)] = 0, l.stances[size_t(other)] = 0;
	g.leaders[size_t(other)].stance_time[size_t(who)] = 0, g.leaders[size_t(other)].stances[size_t(who)] = 0;
	if (!quiet) news_simple(g, kCtwNewsWar, who, other, -1, 0x2cb0);
	if (g.strategic_nukes && g.leaders[size_t(other)].base_armies != 0)
		g.defcon_level = std::clamp(g.defcon_level + 2, 0, 5);
	bool talleyrand = false;
	if (who == g.player_tribe && g.talleyrand_diplo_tribe == other) {
		g.talleyrand_diplo_tribe = -1, g.talleyrand_diplo_state = -1;
		talleyrand = true;
	}
	if (!win_visible(g)) return;
	if (who == g.player_tribe && g.leaders[size_t(other)].base_armies > 0) {
		if (talleyrand) return;
		popup_msg(g, 0x2350, {tribe_name(g, other)}, "declare_war");
	} else if (other == g.player_tribe) {
		popup_msg(g, 0x2364, {tribe_name(g, who)}, "war_declared");
	}
}

namespace {
void set_peace_or_ally(CtwGame& g, int who, int other, bool quiet, int s) {
	if (s == 1) {
		set_stances(g, who, other, 1);
	} else {
		g.leaders[size_t(who)].stances[size_t(other)] = 2;
		g.leaders[size_t(other)].stances[size_t(who)] = 2;
	}
	set_attitudes(g, who, other, std::max(g.leaders[size_t(who)].attitude_base[size_t(other)] - 2, 0));
	if (who == g.player_tribe && g.talleyrand_diplo_tribe == other)
		g.talleyrand_diplo_tribe = -1, g.talleyrand_diplo_state = -1;
	if (!quiet) news_simple(g, s == 1 ? kCtwNewsPeace : kCtwNewsAlly, who, other, -1, s == 1 ? 0x2cc4 : 0x2cd8);
}

void picking_from(CtwGame& g, int32_t r) {
	if (r >= 0) {
		g.win.overrun = 1;
		g.win.picking_node = r;
	}
}
}  // namespace

void set_peace(CtwGame& g, int who, int other, bool quiet) { set_peace_or_ally(g, who, other, quiet, 1); }
void set_ally(CtwGame& g, int who, int other, bool quiet) { set_peace_or_ally(g, who, other, quiet, 2); }

void set_vassal(CtwGame& g, int who, int vassal, bool in_negotiation) {
	for (int k = 0; k < kCtwTribes; ++k)
		if (g.leaders[size_t(k)].vassal_of == vassal) set_vassal(g, who, k, false);
	g.leaders[size_t(vassal)].vassal_of = who;
	CtwLeader& l = g.leaders[size_t(who)];
	l.stance_time[size_t(vassal)] = 0, l.stances[size_t(vassal)] = 3;
	g.leaders[size_t(vassal)].stance_time[size_t(who)] = 0, g.leaders[size_t(vassal)].stances[size_t(who)] = 3;
	for (int k = 0; k < kCtwTribes; ++k)
		if (g.leaders[size_t(vassal)].stances[size_t(k)] == 2) set_stances(g, vassal, k, 1);
	l.supply_depots = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (master(g, int(i)) == who && (g.nodes[i].flags & kCtwNodeSupplyDepot)) l.supply_depots++;
	g.leaders[size_t(vassal)].supply_depots = 0;
	if (vassal >= 0) picking_from(g, place_new_armies(g, vassal, false));
	const bool player = who == g.player_tribe;
	if (!(in_negotiation && player) && (!player || win_visible(g)) && !g.in_setup)
		picking_from(g, place_new_armies(g, who, true));
	news_simple(g, kCtwNewsVassal, who, vassal, -1, 0x2cec);
}

void set_not_vassal(CtwGame& g, int who) {
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t m = l.vassal_of;
	if (m < 0) return;
	l.vassal_of = -1;
	set_stances(g, who, m, 1);
	l.supply_depots = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (master(g, int(i)) == who && (g.nodes[i].flags & kCtwNodeSupplyDepot)) l.supply_depots++;
	CtwLeader& ml = g.leaders[size_t(m)];
	ml.supply_depots = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (master(g, int(i)) == m && (g.nodes[i].flags & kCtwNodeSupplyDepot)) ml.supply_depots++;
	bool retreat_all = true;
	if (m == g.player_tribe && !win_visible(g)) {
		retreat_all = false;
	} else {
		const int32_t r = place_new_armies(g, m, true);
		if (r >= 0) {
			picking_from(g, r);
			if (g.ret_from_scen >= 0 && m == g.player_tribe) g.step_ai = 1;
		}
		if (m == g.player_tribe) retreat_all = false;
	}
	if (retreat_all)
		for (size_t i = 0; i < g.pieces[size_t(m)].size(); ++i) {
			const int32_t n = g.pieces[size_t(m)][i].node;
			if (master(g, n) != m) retreat(g, m, n);
		}
	if (who >= 0) picking_from(g, place_new_armies(g, who, false));
}

void defeat(CtwGame& g, int who, int by, int node) {
	(void)node;
	CtwLeader& l = g.leaders[size_t(who)];
	l.active = 0;
	l.eliminated_by = uint8_t(by);
	if (!g.strategic_nukes || g.nuke_launch_turns != 0)
		for (int k = 0; k < kCtwTribes; ++k)
			if (g.leaders[size_t(k)].vassal_of == who) set_not_vassal(g, k);
	if (by >= 0) g.leaders[size_t(by)].tribute += l.tribute;
	if (by == g.player_tribe) g.tribute_amt = l.tribute;
	l.tribute = 0;
	for (size_t i = 0; i < g.nodes.size(); ++i) {
		if (g.nodes[i].owner != who) continue;
		ctw_transfer_node(g, int(i), by, -1, false, false);
		g.nodes[i].flags &= ~1u;  // fortified
	}
	if (by >= 0)
		for (CtwColonyState& c : g.colonies)
			if (c.owner == who) c.owner = by;
	g.pieces[size_t(who)].clear();
	if (who == g.player_tribe) g.game_end = 2;
}

int32_t find_best_army_loc(const CtwGame& g, int who, const std::vector<int32_t>& nodes) {
	int32_t best = -1, best_score = -1;
	for (int32_t n : nodes) {
		int32_t score = 0;
		bool foreign = false;
		for (const CtwNodeLink& l : g.nodes[size_t(n)].links) {
			const int32_t m = master(g, l.to);
			if (m < 0) score += 1;
			else if (m != who) score += 3, foreign = true;
		}
		const bool cap = (g.nodes[size_t(n)].flags & kCtwNodeCapital) != 0;
		if (best_score < score || (cap && foreign)) {
			best_score = score;
			best = n;
			if (cap) return n;
		}
	}
	return best;
}

void retreat(CtwGame& g, int who, int n) {
	std::vector<int32_t> free_nodes;
	for (const CtwNodeLink& l : g.nodes[size_t(n)].links)
		if (master(g, l.to) == who && !has_army(g, l.to)) free_nodes.push_back(l.to);
	if (free_nodes.empty()) {
		remove_army(g, n);
		if (who == g.player_tribe) g.army_lost = 1;
	} else {
		move_army(g, n, find_best_army_loc(g, who, free_nodes));
	}
}

bool need_new_armies(const CtwGame& g, int who) {
	const CtwLeader& l = g.leaders[size_t(who)];
	if (l.vassal_of >= 0) return false;
	int32_t n = l.base_armies;
	if (g.client_state == 0)
		for (const CtwLeader& k : g.leaders)
			if (k.valid && k.vassal_of == who) n++;
	return std::max<int32_t>(g.num_armies(who), 0) < l.supply_depots + n;
}

int32_t place_new_armies(CtwGame& g, int who, bool cant_move) {
	if (g.no_new_armies && who == g.player_tribe) return -1;
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t pieces = g.num_armies(who);
	int32_t allow = (l.capital >= 0 && l.capital2 >= 0) ? 2 : 1;
	if (g.client_state == 0)
		for (const CtwLeader& k : g.leaders)
			if (k.valid && k.vassal_of == who) allow++;
	allow = l.vassal_of < 0 ? l.supply_depots - pieces + allow : -pieces;
	if (allow < 1) {
		if (allow < 0) {
			if (who == g.player_tribe) {
				if (g.num_armies(who) > 1) {
					popup_msg(g, 0x2314, {}, "remove_army");
					return 7;
				}
				g.pieces[size_t(who)].erase(g.pieces[size_t(who)].begin());
			} else {
				if (!g.pieces[size_t(who)].empty()) g.pieces[size_t(who)].erase(g.pieces[size_t(who)].begin());
				if (allow < -1) place_new_armies(g, who, cant_move);
			}
		}
		return -1;
	}
	if (g.nodes_controlled(who, true) <= pieces) return -1;
	std::vector<int32_t> empty;
	for (size_t i = 0; i < g.nodes.size(); ++i)
		if (master(g, int(i)) == who && !has_army(g, int(i))) empty.push_back(int32_t(i));
	const bool vassals = g.allow_vassals && g.client_state == 0;
	if (who == g.player_tribe) {
		if (empty.size() != 1) {
			if (allow == 1) {
				int32_t loc = vassals ? 0x22b0 : 0x22c4;
				if (g.army_lost) g.army_lost = 0, loc = 0x2288;
				popup_msg(g, loc, {}, "place_army");
			} else {
				popup_msg(g, vassals ? 0x22ec : 0x2300, {std::to_string(allow)}, "place_armies");
			}
			return 1;
		}
		ctw_add_army(g, empty[0], !cant_move);
		int32_t loc = vassals ? 0x2260 : 0x2274;
		if (g.army_lost) g.army_lost = 0;
		popup_msg(g, loc, {node_name(g, empty[0])}, "army_placed");
		return -1;
	}
	const int32_t n = find_best_army_loc(g, who, empty);
	if (n >= 0) {
		ctw_add_army(g, n, !cant_move);
		if (need_new_armies(g, who)) place_new_armies(g, who, cant_move);
	}
	return -1;
}

// ---------------------------------------------------------------- ConquestLeader: purchases
bool declare_war(CtwGame& g, int who, int other, bool free) {
	CtwLeader& l = g.leaders[size_t(who)];
	bool nuclear = false;
	if (g.strategic_nukes) {
		const int32_t enemy = g.player_tribe != 20 ? 20 : 13;
		nuclear = g.player_tribe == who && other == enemy;
	}
	const int32_t cost = ctw_war_cost(g, who, other);
	const bool player = who == g.player_tribe;
	if (l.tribute < cost && !free) {
		if (player) {
			if (nuclear) popup_msg(g, 0x24e0, {std::to_string(cost)}, "war_cost");
			else if (g.leaders[size_t(other)].base_armies == 0) popup_msg(g, 0x24f4, {std::to_string(cost)}, "war_cost");
			else popup_msg(g, 0x132e0, {tribe_name(g, other), std::to_string(cost)}, "war_cost");
		}
		return false;
	}
	if (player && !free) {
		int32_t loc = 0x24cc;
		if (nuclear) loc = 0x2490;
		else if (l.stances[size_t(other)] == 2) loc = 0x24a4;
		else if (g.leaders[size_t(other)].base_armies == 0) loc = 0x24b8;
		if (popup_yes_no(g, loc, {tribe_name(g, other), std::to_string(cost), std::to_string(l.tribute)}, "declare_war?") < 0)
			return false;
	}
	if (l.stance_time[size_t(other)] < K(g, "ctw_min_keep_alliance")) set_attitudes(g, who, other, K(g, "ctw_max_attitude"));
	const int32_t c2 = ctw_war_cost(g, who, other);
	if (l.tribute < c2) {
		if (!free) return true;
	} else if (!free) {
		l.tribute -= c2;
	}
	set_war(g, who, other, false);
	return true;
}

bool buy_ally(CtwGame& g, int who, int other, int cost) {
	if (cost < 0) cost = get_ally_cost(g, who, other);
	if (g.leaders[size_t(who)].tribute < cost) return false;
	g.leaders[size_t(who)].tribute -= cost;
	g.leaders[size_t(other)].tribute += cost;
	set_ally(g, who, other, false);
	return true;
}

bool buy_peace(CtwGame& g, int who, int other, int cost) {
	if (cost < 0) cost = get_peace_cost(g, who, other);
	if (g.leaders[size_t(who)].tribute < cost) return false;
	g.leaders[size_t(who)].tribute -= cost;
	g.leaders[size_t(other)].tribute += cost;
	set_peace(g, who, other, false);
	return true;
}

bool buy_war(CtwGame& g, int who, int other, bool free) {
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t t = l.tribute;
	if (t < ctw_war_cost(g, who, other)) {
		if (!free) return false;
	} else if (!free) {
		l.tribute = t - ctw_war_cost(g, who, other);
	}
	set_war(g, who, other, false);
	return true;
}

bool buy_vassal(CtwGame& g, int who, int other, int cost) {
	if (cost < 0) cost = 100;
	if (g.leaders[size_t(who)].tribute < cost) return false;
	g.leaders[size_t(who)].tribute -= cost;
	g.leaders[size_t(other)].tribute += cost;
	set_vassal(g, who, other, false);
	return true;
}

bool buy_territory(CtwGame& g, int who, int n, int other) {
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t cost = get_territory_cost(g, who, n, other);
	if (l.tribute < cost) return false;
	l.tribute -= cost;
	g.leaders[size_t(other)].tribute += cost;
	ctw_transfer_node(g, n, who, -1, true, false);
	const int32_t v = std::max(l.attitude_base[size_t(other)] - 1, 0);
	set_attitudes(g, who, other, v);
	ctw_find_available_links(g, who);
	picking_from(g, place_new_armies(g, who, true));
	if (other >= 0) picking_from(g, place_new_armies(g, other, false));
	return true;
}

bool buy_bonus_card(CtwGame& g, int who) {
	CtwLeader& l = g.leaders[size_t(who)];
	if (ctw_card_cost(g, who) > l.tribute) return false;
	const bool with_wonder = l.wonder_cards_purchased < K(g, "ctw_max_wonder_cards");
	CtwCard card;
	if (who == g.player_tribe) {
		const CardList list = make_card_list(g, 0, false, with_wonder);
		std::vector<CtwCard> choices;
		for (const auto& it : list.items) choices.push_back(it.first);
		static CtwUi defaults;
		CtwUi* ui = g.ui ? g.ui : &defaults;
		const int k = choices.empty() ? -1 : ui->pick_card(g, choices);
		if (k < 0 || size_t(k) >= choices.size()) return false;
		card = choices[size_t(k)];
	} else {
		const CardList list = make_card_list(g, 0, true, with_wonder);
		if (list.items.empty()) {
			// the AI takes the head of an empty list: an invalid card (the game reads stale data)
			return false;
		}
		card = list.items.front().first;
	}
	l.tribute -= ctw_card_cost(g, who);
	l.bonus_cards_selected.push_back(0);
	l.bonus_cards.push_back(card);
	if (card.type == 1) l.wonder_cards_purchased++;
	news_simple(g, kCtwNewsBuyCard, who, -1, -1, 0x2d14);
	l.num_cards_purchased++;
	return true;
}

bool buy_build(CtwGame& g, int who, int n) {
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t lvl = g.nodes[size_t(n)].level;
	const int32_t cost = get_build_cost(g, n);
	if (l.tribute < cost) {
		if (lvl > 6) return false;
		if (who == g.player_tribe) popup_msg(g, 0x2378, {std::to_string(cost)}, "build_cost");
		return true;
	}
	if (lvl > 6) return false;
	l.tribute -= cost;
	g.nodes[size_t(n)].level++;
	news_simple(g, kCtwNewsBuyInfra, who, -1, n, 0x2d28);
	return true;
}

bool buy_nuke(CtwGame& g, int who, int n) {
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t cost = get_nuke_cost(g, who);
	if (cost <= l.tribute && g.nodes[size_t(n)].nukes < 3) {
		l.tribute -= cost;
		g.nodes[size_t(n)].nukes++;
		news_simple(g, kCtwNewsBuyNuke, who, -1, n, 0x2d3c);
		return true;
	}
	if (g.nodes[size_t(n)].level > 6) return false;
	if (who == g.player_tribe) popup_msg(g, 0x238c, {std::to_string(cost)}, "nuke_cost");
	return true;
}

// ConquestLeader::demand_tribute @7a2460: an AI demands tribute from the player (other == player; bribe: the
// player offers one), or the player demands it from an AI.
bool demand_tribute(CtwGame& g, int who, int other, int n, int overrun, int bribe) {
	if (other < 0) return false;
	CtwLeader& l = g.leaders[size_t(who)];
	if (other == g.player_tribe) {
		const int32_t att = get_attitude(g, who, other);
		int32_t prob = -1;
		if (g.no_negotiation_text.empty() && !g.strategic_nukes) {
			const bool hate = K(g, "ctw_max_bribe_att") < att;
			if (!bribe) {
				if (hate) prob = g.difficulty > 2 ? -1 : K(g, "ctw_demand_trib_prob");
				else prob = g.difficulty > 2 ? K(g, "ctw_demand_trib_tough_prob") : K(g, "ctw_demand_trib_prob");
			} else if (!g.reject_bribe && g.leaders[size_t(other)].tribute >= K(g, "ctw_bribe_trib_min")) {
				if (g.difficulty < 3) prob = K(g, "ctw_bribe_acc_prob");
				else prob = hate ? K(g, "ctw_bribe_tough_hate_acc_prob") : K(g, "ctw_bribe_tough_acc_prob");
			}
		}
		const int32_t r = g.random.get(0, 100);
		if (prob <= r) {
			if (!bribe) return false;
			popup_msg(g, prob < 1 ? 0x260c : 0x2620, {tribe_name(g, who)}, "bribe_refused");
			return false;
		}
		const int32_t amt = g.leaders[size_t(other)].tribute / 2;
		if (amt < 11) return false;
		const int32_t no_att = K(g, "ctw_trib_no_attack");
		int ans;
		if (n < 0)
			ans = popup_yes_no(g, 0x25bc, {tribe_name(g, who), std::to_string(no_att), std::to_string(amt),
			                               std::to_string(g.leaders[size_t(other)].tribute)}, "demand_tribute");
		else
			ans = popup_yes_no(g, 0x25d0, {tribe_name(g, who), node_name(g, n), std::to_string(amt), std::to_string(no_att),
			                               std::to_string(g.leaders[size_t(other)].tribute)}, "demand_tribute");
		if (ans < 0) return false;
		g.leaders[size_t(other)].tribute -= amt;
		l.tribute += amt;
		l.bribe_paid[size_t(other)] = -amt;
		g.leaders[size_t(other)].bribe_paid[size_t(who)] = amt;
		l.no_attack_time[size_t(other)] = no_att + 1;
		g.leaders[size_t(other)].no_attack_time[size_t(who)] = no_att + 1;
		popup_msg(g, 0x25e4, {tribe_name(g, who), std::to_string(amt), std::to_string(no_att)}, "tribute_paid");
		return true;
	}
	if (who != g.player_tribe) return false;
	int32_t amt = g.leaders[size_t(other)].tribute;
	if (amt < 10) return false;
	amt /= 2;
	if (K(g, "ctw_max_bribe_att") < get_attitude(g, who, other)) return false;
	if (!g.no_negotiation_text.empty()) return false;
	const int32_t no_att = K(g, "ctw_trib_no_attack");
	int32_t loc;
	if (n < 0 || !(g.nodes[size_t(n)].flags & kCtwNodeCapital)) {
		if (overrun == 0) loc = get_num_wars(g, other) < 2 ? 0x2670 : 0x265c;
		else loc = 0x2648;
	} else {
		loc = 0x2634;
	}
	const int32_t r = g.random.get(0, 100);
	if (r < 41) return false;
	if (popup_yes_no(g, loc, {tribe_name(g, other), std::to_string(amt), std::to_string(no_att)}, "tribute_offer") < 0)
		return false;
	l.tribute += amt;
	g.leaders[size_t(other)].tribute -= amt;
	l.bribe_paid[size_t(other)] = -amt;
	g.leaders[size_t(other)].bribe_paid[size_t(who)] = amt;
	l.no_attack_time[size_t(other)] = no_att;
	g.leaders[size_t(other)].no_attack_time[size_t(who)] = no_att;
	set_attitudes(g, who, other, l.attitude_base[size_t(other)] - 1);
	popup_msg(g, 0x2684, {tribe_name(g, other), std::to_string(amt), std::to_string(no_att)}, "tribute_received");
	return true;
}

bool propose_peace(CtwGame& g, int who, int other) {
	if (other < 0) return false;
	CtwLeader& l = g.leaders[size_t(who)];
	const int32_t was = l.stances[size_t(other)];
	int result = 1;
	std::string response;
	int32_t cost = -1;
	const std::string offer = u8_category_key(g, was == 0 ? 1 : 2);
	if (who == g.player_tribe) {
		if (run_diplo_response_script(g, offer, who, other, &response, &cost) == 0) {
			popup_msg(g, -1, {response, tribe_name(g, other)}, "diplo_response");
			return false;
		}
	}
	if (cost < 0) cost = l.stances[size_t(other)] == 1 ? get_ally_cost(g, who, other) : get_peace_cost(g, who, other);
	if (cost > l.tribute) {
		if (who == g.player_tribe) popup_msg(g, 0x2580, {std::to_string(cost)}, "peace_cost");
		return false;
	}
	if (who == g.player_tribe) {
		if (popup_yes_no(g, was == 0 ? 0x2508 : 0x251c, {tribe_name(g, other), std::to_string(cost)}, "propose_peace?") < 0)
			return false;
	} else if (other == g.player_tribe) {
		if (was != 0 && get_num_allies(g, other) > 1 && g.random.get(0, 2) == 0) return false;
		if (popup_yes_no(g, was == 0 ? 0x2530 : 0x2544, {tribe_name(g, who), std::to_string(cost)}, "peace_offer") < 0)
			return false;
	} else if (get_num_allies(g, other) > 1) {
		result = 0;
		if (g.random.get(0, 100) > 32) return false;
		result = 1;
	}
	if (l.stances[size_t(other)] == 1) buy_ally(g, who, other, cost);
	else buy_peace(g, who, other, cost);
	if (who == g.player_tribe || other == g.player_tribe) {
		popup_msg(g, l.stances[size_t(other)] == 1 ? 0x2558 : 0x256c,
		          {tribe_name(g, who == g.player_tribe ? other : who)}, "peace_made");
		if (who == g.player_tribe) check_allied_victory(g);
	}
	return result != 0;
}

bool propose_buy_vassal(CtwGame& g, int who, int other) {
	if (other < 0) return false;
	std::string response;
	int32_t cost = -1;
	if (run_diplo_response_script(g, u8_category_key(g, 3), who, other, &response, &cost) == 0 && who == g.player_tribe) {
		popup_msg(g, response.empty() ? 0x2404 : -1, {response, tribe_name(g, other)}, "diplo_response");
		return false;
	}
	if (cost < 0) cost = 100;
	if (g.leaders[size_t(who)].tribute < cost) {
		if (who == g.player_tribe) popup_msg(g, g.client_state == 0 ? 0x247c : 0x2468, {std::to_string(cost)}, "vassal_cost");
		return false;
	}
	if (who != g.player_tribe) return false;
	if (popup_yes_no(g, g.client_state == 0 ? 0x242c : 0x2418, {tribe_name(g, other), std::to_string(cost)}, "buy_vassal?") < 0)
		return false;
	buy_vassal(g, who, other, cost);
	if (g.win.picking_node != 1) g.win.picking_node = -1;
	news_simple(g, kCtwNewsPeace, who, other, -1, 0x2cc4);
	popup_msg(g, g.client_state == 0 ? 0x2454 : 0x2440, {tribe_name(g, other)}, "vassal_bought");
	check_allied_victory(g);
	return true;
}

bool propose_buy_territory(CtwGame& g, int who, int n, int other) {
	const int32_t cost = get_territory_cost(g, who, n, other);
	const int32_t their = get_attitude(g, other, who);
	int active = 0;
	for (int k = 0; k < kCtwTribes; ++k) active += is_active(g, k);
	if (g.nodes_controlled(other, true) < K(g, "ctw_territory_min_emp_size")) {
		popup_msg(g, 0x23a0, {tribe_name(g, other), node_name(g, n)}, "territory_refused");
	} else if (K(g, "ctw_territory_max_att") <= their) {
		popup_msg(g, 0x23b4, {tribe_name(g, other)}, "territory_refused");
	} else if (active == 2) {
		popup_msg(g, 0x23c8, {tribe_name(g, other), node_name(g, n)}, "territory_refused");
	} else if (g.leaders[size_t(who)].tribute < cost) {
		popup_msg(g, 0x23f0, {tribe_name(g, other), node_name(g, n), std::to_string(cost)}, "territory_cost");
	} else if (popup_yes_no(g, 0x23dc, {tribe_name(g, other), node_name(g, n), std::to_string(cost)}, "buy_territory?") >= 0) {
		buy_territory(g, who, n, other);
		if (g.win.picking_node == 1) return true;
	}
	g.win.picking_node = -1;
	return true;
}

}  // namespace ctw

// ---------------------------------------------------------------- public queries
int32_t ctw_attitude(const CtwGame& g, int who, int other) { return ctw::get_attitude(g, who, other); }
int32_t ctw_war_cost(const CtwGame& g, int who, int other) { return ctw::ctw_war_cost_impl(g, who, other); }
int32_t ctw_card_cost(const CtwGame& g, int who) {
	using ctw::K;
	return std::min(K(g, "ctw_card_cost_num_purchased_x") * g.leaders[size_t(who)].num_cards_purchased + K(g, "ctw_base_card_cost"),
	                K(g, "ctw_card_cost_ramp_cap"));
}
std::string ctw_tribe_key(const CtwGame& g, int tribe) {
	if (tribe < 0 || size_t(tribe) >= g.rules->tribes.size()) return std::string();
	return to_utf8(g.rules->tribes[size_t(tribe)].eng_name);
}
int32_t ctw_find_tribe(const CtwGame& g, const std::string& key) {
	const ustr k = decode_utf8(reinterpret_cast<const uint8_t*>(key.data()), key.size());
	for (size_t i = 0; i < g.rules->tribes.size(); ++i)
		if (iequals(g.rules->tribes[i].eng_name, k)) return int32_t(i);
	return -1;
}

}  // namespace ron::sim
