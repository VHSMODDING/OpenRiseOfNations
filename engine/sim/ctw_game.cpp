// Conquer the World campaign state and setup (docs/ctw-spec.md section 2). Sources: ConquestGame::init_rules_data
// @78d460, ConquestLeaders::init @79cae0, ConquestLeader::init @79cc40 / generate_name @79d2d0,
// ConquestGame::set_setupwin_data @78e9c0, ConquestCountries::load_country_data @75d630,
// ConquestGame::setup_conquest_game @7928c0, ConquestBonusCard::make_card_list @788240 / get_name @788d20,
// ConquestColonies::init @788f50, ConquestNode::add_link @7a5fe0 / transfer_to @7a6a90,
// ConquestPieces::add_army @7ae6a0, ConquestGame::get_city_name @795b10 / assign_bonuses @78b140.
#include "sim/ctw_game.hpp"

#include <algorithm>
#include <stdexcept>

#include "sim/ctw_internal.hpp"
#include "sim/rules_xml.hpp"

namespace ron::sim {

using ctw::CardList;
using ctw::get_city_name;
using ctw::make_card_list;

namespace {

ustr U(const std::string& s) { return decode_utf8(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
std::string u8(const ustr& s) { return to_utf8(s); }
bool ieq(const std::string& a, const std::string& b) { return iequals(U(a), U(b)); }
std::string trim_right_spaces(std::string s) {
	while (!s.empty() && s.back() == ' ') s.pop_back();
	return s;
}
int32_t constant(const Rules& r, const char* name) {
	const int off = constant_offset(name);
	if (off < 0) throw std::runtime_error(std::string("ctw: unknown constant ") + name);
	return r.constants.at(uint32_t(off));
}

// String::parse with one argument as the card names use it: "$TRIBE0", "$RES0", "$TECHCAT0" (the letters are
// ignored) become the argument.
std::string parse1(const std::string& fmt, const std::string& arg) {
	std::string out;
	for (size_t i = 0; i < fmt.size(); ++i) {
		if (fmt[i] != '$') {
			out += fmt[i];
			continue;
		}
		size_t k = i + 1;
		while (k < fmt.size() && !(fmt[k] >= '0' && fmt[k] <= '9')) k++;
		if (k >= fmt.size()) {
			out += fmt.substr(i);
			break;
		}
		if (fmt[k] == '0') out += arg;
		i = k;
	}
	const size_t first = out.find_first_not_of(" \t\r\n");
	if (first == std::string::npos) return std::string();
	return out.substr(first, out.find_last_not_of(" \t\r\n") - first + 1);
}

// A data file named by the campaign ("./tribes/X.XML", "./conquest/alexander/X.XML"): XML::init resolves it
// against the install; the stock nation files live under Data.
XDoc read_ctw_xml(const GameFiles& files, std::string name, const std::string& lang) {
	if (name.rfind("./", 0) == 0) name = name.substr(2);
	for (char& c : name)
		if (c == '\\') c = '/';
	XDoc d = read_game_xml(files, name, lang, false);
	if (!d.root) d = read_game_xml(files, "Data/" + name, lang, false);
	return d;
}

// ConquestBonusCardTypes::is_in_deck @787bf0: with a deck, whether the card's key is in it; else data[2].
bool card_in_deck(const CtwGame& g, int t) {
	const Category& c = g.crules->bonus_cards.items[size_t(t)];
	if (!g.bonus_card_deck.empty()) {
		for (const std::string& k : g.bonus_card_deck)
			if (iequals(U(k), c.key)) return true;
		return false;
	}
	return c.data[2] != 0;
}

// ConquestBonusCard::make_card_list @788240 (ECX the list, EDX the mode, then `random` and `with_wonder`).
// mode 0: the cards of the deck (is_in_deck); 1: the cards with data[3] (tribe cards); 2: every card, the
// Oath of Fealty once per tribe. Each card draws its metric from the campaign Random (0..4999) when `random`.
}  // namespace
CardList ctw::make_card_list(CtwGame& g, int mode, bool random, bool with_wonder) {
	CardList l;
	const Rules& r = *g.rules;
	auto metric = [&]() { return random ? g.random.get(0, 5000) : 0; };
	auto add = [&](int t, int32_t variant) {
		const int32_t m = metric();
		l.insert(CtwCard{t, -1, variant}, m);
	};
	for (int t = 0; t < kCtwCardTypes; ++t) {
		if (mode == 0) {
			if (!card_in_deck(g, t)) continue;
		} else if (mode == 2) {
			if (t == 0) {
				for (int k = 0; k < kCtwTribes; ++k) add(0, k);
				continue;
			}
		} else if (mode == 1) {
			if (g.crules->bonus_cards.items[size_t(t)].data[3] == 0) continue;
		}
		if (!with_wonder && t == 1) continue;
		switch (t) {
		case 3:  // Eureka: the 4 tech categories and the general one
			for (int k = 0; k <= 4; ++k) add(t, k);
			break;
		case 4:  // Economic Boom: resources 0..4
			for (int k = 0; k < 6; ++k)
				if (k != 5) add(t, k);
			break;
		case 18: add(t, 0x105); break;  // Elephant Brigade: the elephant unit type
		case 28: add(t, constant(r, "ctw_num_bonus_spies")); break;
		case 30: add(t, constant(r, "ctw_steal_trib_amt")); break;
		case 32: add(t, constant(r, "ctw_missionaries_bonus")); break;
		case 33: add(t, constant(r, "ctw_num_bonus_citizens")); break;
		case 36: add(t, constant(r, "schwarzenberg_commandos")); break;
		default: add(t, -1); break;
		}
	}
	return l;
}
namespace {

// Types::get_type_index: case-insensitive name, first match; -1 if none.
int32_t type_index(const Rules& r, const std::string& name) {
	if (name.empty()) return -1;
	const ustr n = U(name);
	for (size_t i = 0; i < r.types.size(); ++i)
		if (iequals(r.types[i].name, n)) return int32_t(i);
	return -1;
}

// ConquestLeader::init @79cc40. `tribe_el` null: the defaults only (ConquestLeaders::init).
void leader_init(CtwGame& g, int who, int capital, const CtwTribe* tribe_el) {
	CtwLeader& l = g.leaders[size_t(who)];
	{
		CtwLeader fresh;  // close + clear: the name and the per-round values survive
		fresh.name = std::move(l.name);
		fresh.territory_value = l.territory_value;
		fresh.fought = l.fought;
		l = std::move(fresh);
	}
	l.capital = capital;
	l.valid = 1;
	l.active = 1;
	l.tribe = who;
	l.nodes_controlled = 0;
	const int32_t start_att = constant(*g.rules, "ctw_start_attitude");
	for (int k = 0; k < kCtwTribes; ++k) {
		l.stances[size_t(k)] = 1;
		l.stance_time[size_t(k)] = 0;
		l.attitude_base[size_t(k)] = g.random.get(0, 5) + start_att - 2;
		l.no_attack_time[size_t(k)] = 0;
		l.bribe_paid[size_t(k)] = 0;
		l.nodes_won_from[size_t(k)] = 0;
	}
	l.bonus_cards_selected.clear();
	l.attitude_base[size_t(who)] = 0;
	l.techs.assign(4, 0);  // length 4, element 0 zeroed (the rest is fresh malloc memory)
	l.tribute = constant(*g.rules, "ctw_starting_tribute");
	l.met = 0xffffffu;
	if (!tribe_el) {
		l.inherent_skill = g.random.get(1, 100);
		l.no_eliminating = 0;
		return;
	}
	const CardList cards = make_card_list(g, 1, true, true);
	int32_t skill = tribe_el->skill;  // SKILL: empty (-1 here) draws 1..100, else clamped to 1..100
	if (skill < 0) skill = g.random.get(1, 100);
	l.inherent_skill = std::clamp(skill, 1, 100);
	l.no_eliminating = tribe_el->no_eliminating;
	l.no_propose_ally = tribe_el->no_propose_ally;
	l.base_armies = tribe_el->base_armies < 0 ? 1 : tribe_el->base_armies;
	for (const std::string& name : tribe_el->bonus_cards) {
		for (const auto& it : cards.items)
			if (ieq(g.card_name(it.first, false), name)) l.bonus_cards.push_back(it.first);
	}
}

// ConquestLeader::generate_name @79d2d0: LEADERS / LEADER[seed % count] of the tribe's file (no draw).
void generate_name(CtwGame& g, int who) {
	const CtwTribeInfo& t = g.tribes[size_t(who)];
	if (t.leaders.empty()) {
		g.leaders[size_t(who)].name = t.name;
		return;
	}
	g.leaders[size_t(who)].name = t.leaders[g.random.seed() % uint32_t(t.leaders.size())];
}

// ConquestGame::get_city_name @795b10: the tribe's CITIES in order; past the end it restarts at 5 (or 0 for a
// list of 5 or fewer) and stays there.
}  // namespace
std::string ctw::get_city_name(CtwGame& g, int tribe) {
	const CtwTribeInfo& t = g.tribes[size_t(tribe)];
	if (t.cities.empty()) return t.name;
	int32_t i = g.city_name_mark[size_t(tribe)]++;
	const int32_t n = int32_t(t.cities.size());
	if (n <= i) {
		i = n > 5 ? 5 : 0;
		g.city_name_mark[size_t(tribe)] = i;
	}
	return t.cities[size_t(i)];
}
namespace {

// CountryInfo (0x48), what ConquestCountries::load_country_data hands to setup_conquest_game.
struct CountryInfo {
	int32_t owner = -1, capital = 0, rare = -1, common = -1, common_rate = 0, wonder = -1, supply_depot = 0;
	int32_t tribute = 0, tileset = -1, continent = -1, size = 0, value = 0, priority_target = 0, nukes = 0;
	CtwCard card;
};

}  // namespace

// ---------------------------------------------------------------- rules
CtwRules load_ctw_rules(const GameFiles& files, const std::string& lang_suffix) {
	const XDoc d = read_game_xml(files, "conquestrules.xml", lang_suffix);
	const XNode* root = d.root;  // XMLNode::get_element("root"): the document element
	CtwRules r;
	r.stances = load_category_list(files, root, "conquest_stances", 4, u"conquest_stances", lang_suffix);
	r.attitudes = load_category_list(files, root, "conquest_attitudes", -1, u"conquest_attitudes", lang_suffix);
	r.bonus_cards = load_category_list(files, root, "conquest_bonus_cards", kCtwCardTypes, u"conquest_bonus_cards", lang_suffix);
	r.map_styles = load_category_list(files, root, "conquest_map_styles", 9, u"conquest_map_styles", lang_suffix);
	r.game_cats = load_category_list(files, root, "conquest_game_cats", 6, u"conquest_game_cats", lang_suffix);
	r.rankings = load_category_list(files, root, "conquest_rankings", 10, u"conquest_rankings", lang_suffix);
	const XNode* mna = xml::child(root, u"MIN_NO_ATTACK");
	for (int k = 0; k < kCtwDifficulties; ++k)
		r.min_no_attack[size_t(k)] = xml::get_attrib_num(xml::child(mna, U("DIFFICULTY" + std::to_string(k))), u"val", -1);
	const XNode* armies = xml::child(root, u"ARMIES");
	r.min_arrival_time = xml::get_attrib_num(armies, u"min_arrival_time", -1);
	r.max_arrival_time = xml::get_attrib_num(armies, u"max_arrival_time", -1);
	for (const XNode* e : xml::children(armies, u"UNIT"))
		r.army_comp.push_back({u8(xml::get_attrib(e, u"type")), xml::get_attrib_num(e, u"num", 0),
		                       xml::get_attrib_num(e, u"min_diff", 0)});
	if (const XNode* st = xml::child(root, u"CONQUESTSTYLES"))
		for (const auto& grp : st->children) {
			if (grp->is_text) continue;
			for (const XNode* e : xml::children(grp.get(), u"STYLE")) {
				CtwStyle cs;
				cs.group = u8(grp->tag);
				for (const auto& a : e->attrs) cs.attrs[u8(a.first)] = u8(a.second);
				r.styles.push_back(std::move(cs));
			}
		}
	return r;
}

// ---------------------------------------------------------------- queries
int32_t CtwGame::node_master(int n) const {
	const int32_t o = nodes[size_t(n)].owner;
	if (o < 0) return -1;
	const int32_t v = leaders[size_t(o)].vassal_of;
	return v >= 0 ? v : o;
}

int32_t CtwGame::nodes_controlled(int tribe, bool count_vassals) const {
	if (leaders[size_t(tribe)].vassal_of >= 0) return 0;
	int32_t n = 0;
	for (size_t i = 0; i < nodes.size(); ++i) {
		const int32_t o = count_vassals ? node_master(int(i)) : nodes[i].owner;
		n += o == tribe;
	}
	return n;
}

int32_t CtwGame::find_node(const std::string& id) const {
	for (size_t i = 0; i < nodes.size(); ++i)
		if (ieq(nodes[i].id, id)) return int32_t(i);
	return -1;
}

std::string CtwGame::card_name(const CtwCard& c, bool display) const {
	if (c.type < 0 || c.type >= int32_t(crules->bonus_cards.items.size())) return std::string();
	const Category& cat = crules->bonus_cards.items[size_t(c.type)];
	const std::string fmt = u8(display ? cat.name : cat.key);
	switch (c.type) {
	case 0:
		return parse1(fmt, c.tribe >= 0 && c.tribe < int32_t(tribes.size()) ? tribes[size_t(c.tribe)].name : std::string());
	case 3: {
		if (c.tribe < 4) {
			const CategoryList* tc = rules->category_list("tech_cats");
			const Category* k = tc && size_t(c.tribe) < tc->items.size() ? &tc->items[size_t(c.tribe)] : nullptr;
			return parse1(fmt, k ? u8(display ? k->name : k->key) : std::string());
		}
		return parse1(fmt, std::string());  // internal string 750: empty
	}
	case 4: {
		const Type* t = c.tribe >= 0 && size_t(c.tribe) < rules->types.size() ? &rules->types[size_t(c.tribe)] : nullptr;
		return parse1(fmt, t ? u8(display ? t->display_name : t->name) : std::string());
	}
	case 14: return parse1(fmt, std::to_string(c.tribe));
	default: return fmt;
	}
}

// ---------------------------------------------------------------- node operations
void ctw_add_army(CtwGame& g, int node, bool can_move) {
	const int32_t who = g.node_master(node);
	if (who < 0) return;
	CtwPiece p;
	p.node = node;
	if (!can_move) p.moved = 1;
	g.pieces[size_t(who)].push_back(p);
	for (CtwPiece& q : g.pieces[size_t(who)]) {
		if (q.move_node == node) {  // a piece moving there is reset at its node
			q.moved = 0;
			q.attack_node = -1;
			q.move_node = -1;
		}
	}
}

void ctw_transfer_node(CtwGame& g, int n, int to, int army_from, bool take_card, bool setup) {
	CtwNode& node = g.nodes[size_t(n)];
	const int32_t old_owner = node.owner;
	int32_t old_master = -1;
	if (old_owner >= 0) {
		old_master = g.leaders[size_t(old_owner)].vassal_of;
		if (old_master < 0) old_master = old_owner;
		if (ctw::has_army(g, n)) ctw::retreat(g, old_master, n);
	}
	if (to >= 0 && old_owner >= 0) g.leaders[size_t(to)].nodes_won_from[size_t(old_owner)]++;
	if ((node.flags & kCtwNodeCapital) == 0 || node.owner < 0) {
		if (node.bonus_card.type >= 0 && to >= 0 && take_card) g.leaders[size_t(to)].bonus_cards.push_back(node.bonus_card);
		node.owner = to;
	} else {
		CtwLeader& loser = g.leaders[size_t(node.owner)];
		node.owner = to;
		node.flags &= ~kCtwNodeCapital;
		if (loser.capital2 < 0 || loser.capital < 0) {
			ctw::defeat(g, old_owner, to, node.node);
		} else {
			if (loser.capital == node.node) loser.capital = -1;
			if (loser.capital2 == node.node) loser.capital2 = -1;
		}
		if (node.bonus_card.type >= 0 && take_card && to >= 0) g.leaders[size_t(to)].bonus_cards.push_back(node.bonus_card);
		node.bonus_card = CtwCard();
	}
	if (to >= 0) {
		CtwLeader& l = g.leaders[size_t(to)];
		if (node.flags & kCtwNodeSupplyDepot) l.supply_depots++;
		if (node.founder == to) {
			node.flags |= kCtwNodeCapital;
			if (l.capital < 0) l.capital = node.node;
			else if (l.capital2 < 0) l.capital2 = node.node;
		}
		if (node.wonder >= 0) l.wonders.push_back(node.wonder);
		if (node.rare_resource >= 0) {
			auto it = std::find(l.rare_resources.begin(), l.rare_resources.end(), node.rare_resource);
			if (it != l.rare_resources.end()) {
				l.rare_resources_num[size_t(it - l.rare_resources.begin())]++;
			} else {
				l.rare_resources.push_back(node.rare_resource);
				l.rare_resources_num.push_back(1);
			}
		}
		l.nodes_controlled++;
	}
	if (old_master >= 0) {
		CtwLeader& l = g.leaders[size_t(old_master)];
		if (node.flags & kCtwNodeSupplyDepot) l.supply_depots--;
		if (node.wonder >= 0) {  // SimpleArray::remove on the previous owner's list
			std::vector<int32_t>& w = g.leaders[size_t(old_owner)].wonders;
			auto it = std::find(w.begin(), w.end(), node.wonder);
			if (it != w.end()) w.erase(it);
		}
		if (node.rare_resource >= 0) {
			CtwLeader& o = g.leaders[size_t(old_owner)];
			auto it = std::find(o.rare_resources.begin(), o.rare_resources.end(), node.rare_resource);
			if (it == o.rare_resources.end()) {
				g.warnings.push_back("ctw: Invalid rare index!");
			} else {
				const size_t k = size_t(it - o.rare_resources.begin());
				if (--o.rare_resources_num[k] == 0) {
					o.rare_resources_num.erase(o.rare_resources_num.begin() + std::ptrdiff_t(k));
					o.rare_resources.erase(o.rare_resources.begin() + std::ptrdiff_t(k));
				}
			}
		}
		l.nodes_controlled--;
	}
	if (to >= 0) {
		if (take_card) g.leaders[size_t(to)].tribute += node.tribute;
		if (!setup) {
			// The continent: captured when every node on it belongs to (the master of) the new owner.
			int32_t count = 0;
			bool all = true;
			for (size_t i = 0; i < g.nodes.size() && all; ++i) {
				if (g.nodes[i].continent != node.continent) continue;
				count++;
				if (g.node_master(int(i)) != node.owner) all = false;
			}
			if (all) {
				CtwLeader& l = g.leaders[size_t(to)];
				const bool had = std::find(l.continents.begin(), l.continents.end(), node.continent) != l.continents.end();
				if (!had) {
					l.continents.push_back(node.continent);
					if (to != g.player_tribe) l.tribute += constant(*g.rules, "ctw_continent_bonus") * count;
				}
				if (to == g.player_tribe &&
				    std::find(g.continents_captured.begin(), g.continents_captured.end(), node.continent) ==
				        g.continents_captured.end())
					g.continents_captured.push_back(node.continent);
			}
		}
	}
	if (army_from >= 0) ctw::move_army(g, army_from, n);
	if (to >= 0 && !setup) g.leaders[size_t(to)].new_nodes.push_back(node.node);
	node.level = 0;
	node.turns_held = 0;
	if (g.player_tribe >= 0 && g.nodes_controlled(g.player_tribe, true) == int32_t(g.nodes.size())) g.game_end = 1;
}

void ctw_assign_bonuses(CtwGame& g) {
	// clear_round_data @78b2b0
	for (CtwLeader& l : g.leaders) {
		if (!l.valid) continue;
		l.territory_value = 0;
		l.fought = 0;
		l.base_rate.fill(0);
	}
	g.tribe_must_attack = -1;
	for (size_t i = 0; i < g.nodes.size(); ++i) {
		const int32_t who = g.node_master(int(i));
		if (who < 0) continue;
		CtwLeader& l = g.leaders[size_t(who)];
		l.territory_value++;
		const int32_t rare = g.nodes[i].rare_resource;
		if (rare < 0) continue;
		const Type& t = g.rules->types[size_t(rare)];
		for (int k = 0; k < 2; ++k)
			if (t.bonus_type[size_t(k)] >= 0 && t.bonus_type[size_t(k)] < 6) l.base_rate[size_t(t.bonus_type[size_t(k)])] += t.bonus_num[size_t(k)];
	}
	ctw::find_num_player_cards(g);
}

namespace ctw {
// find_num_player_cards @7921e0
void find_num_player_cards(CtwGame& g) {
	g.num_strategic_cards = g.num_tactical_cards = 0;
	if (g.player_tribe >= 0) {
		for (const CtwCard& c : g.leaders[size_t(g.player_tribe)].bonus_cards) {
			if (g.crules->bonus_cards.items[size_t(c.type)].data[0] == 0) g.num_tactical_cards++;
			else g.num_strategic_cards++;
		}
		g.leaders[size_t(g.player_tribe)].bonus_cards_selected.assign(size_t(g.num_tactical_cards + g.num_strategic_cards), 0);
	}
}
}  // namespace ctw

// ---------------------------------------------------------------- setup
void ctw_setup_game(CtwGame& g, const GameFiles& files, const Rules& rules, const CtwRules& crules,
                    const CtwCampaign& c, const CtwSetupOptions& o) {
	g = CtwGame();
	g.rules = &rules;
	g.crules = &crules;
	g.map_file = c.file;
	g.files = &files;
	// map_id (get_ctw_campaign, load_country_data): the ROOT's name ("Napoleon", "The New World"), which the scripts
	// and ReinforcementArmy::place_army compare.
	g.map_id = c.name;
	g.in_setup = 1;

	// set_setupwin_data: difficulty, map, player, the random options and the seed (Random seeded with it).
	g.difficulty = o.difficulty;
	g.random_nations = o.random_nations;
	g.random_bonuses = o.random_bonuses;
	g.seed = o.seed;
	g.random.reseed(o.seed);

	// ConquestGame::init -> ConquestLeaders::init: 24 leaders with the defaults, then inactive.
	for (int k = 0; k < kCtwTribes; ++k) {
		leader_init(g, k, -1, nullptr);
		g.leaders[size_t(k)].active = 0;
		g.leaders[size_t(k)].valid = 0;
	}

	g.player_tribe = o.player_tribe;
	if (g.player_tribe < 0 && !c.valid_nations.empty()) {
		const int32_t r = g.random.get(0, 5000);
		const std::string& v = c.valid_nations[size_t(r) % c.valid_nations.size()];
		for (size_t k = 0; k < rules.tribes.size(); ++k)
			if (ieq(u8(rules.tribes[k].eng_name), v)) g.player_tribe = int32_t(k);
	}
	if (g.player_tribe >= 0) g.leaders[size_t(g.player_tribe)].name = o.player_name;

	// Tribes::init(ctw_tribes, 0, TRIBES): the map's 24 nations (KEY, FILE; name, CITIES, LEADERS from the file).
	g.tribes.resize(kCtwTribes);
	for (int k = 0; k < kCtwTribes; ++k) {
		CtwTribeInfo& t = g.tribes[size_t(k)];
		if (size_t(k) < c.tribes.size()) {
			t.key = trim_right_spaces(c.tribes[size_t(k)].key);
			t.file = trim_right_spaces(c.tribes[size_t(k)].file);
		} else if (size_t(k) < rules.tribes.size()) {
			t.key = u8(rules.tribes[size_t(k)].eng_name);
			t.file = u8(rules.tribes[size_t(k)].file);
		}
		const XDoc f = read_ctw_xml(files, t.file, std::string());
		if (!f.root) {
			g.warnings.push_back("ctw: Can't Open Nation File " + t.file);
			continue;
		}
		t.name = trim_right_spaces(u8(xml::get_attrib(f.root, u"name")));
		if (const XNode* cl = xml::child(f.root, u"CITIES"))
			for (const XNode* e : xml::children(cl, u"CITY")) t.cities.push_back(u8(xml::text(e)));
		if (const XNode* ll = xml::child(f.root, u"LEADERS"))
			for (const XNode* e : xml::children(ll, u"LEADER")) t.leaders.push_back(u8(xml::text(e)));
	}
	// Owners name the global tribes (rules.xml KEY, Tribes::find on `tribes`), not the map's KEYs: the World map's
	// slots 11 / 12 have their KEYs swapped (germans / british) but their files in the global order.
	auto find_tribe = [&](const std::string& key) -> int32_t {
		for (size_t k = 0; k < rules.tribes.size(); ++k)
			if (ieq(u8(rules.tribes[k].eng_name), key)) return int32_t(k);
		return -1;
	};

	// ---- ConquestCountries::load_country_data: CONTINENTS, the map info, then one CountryInfo per COUNTRY.
	for (const CtwContinent& k : c.continents) {
		g.continents.push_back(k.name);
		g.barbarian_files.push_back(k.barbarian_file.empty() ? "barbarians.xml" : k.barbarian_file);
	}
	g.map_name = c.name;
	g.scen_per_age = c.turns_per_age > 0 ? c.turns_per_age : 2;
	std::vector<std::string> tilesets;
	{
		const XDoc ts = read_game_xml(files, "tilesets.xml", std::string(), false);
		if (ts.root) {
			const XNode* list = iequals(ts.root->tag, u"TILESETS") ? ts.root : xml::child(ts.root, u"TILESETS");
			for (const XNode* e : xml::children(list, u"TILESET")) tilesets.push_back(u8(xml::get_attrib(e, u"name")));
		}
	}
	g.tileset_names = tilesets;
	CardList country_cards = make_card_list(g, 1, true, true);
	std::vector<CountryInfo> info(c.countries.size());
	for (size_t i = 0; i < c.countries.size(); ++i) {
		const CtwCountry& k = c.countries[i];
		CountryInfo& ci = info[i];
		if (!k.owner.empty()) {
			ci.owner = find_tribe(k.owner);
			if (ci.owner >= 0) ci.capital = k.capital.empty() ? 0 : convert_int(U(k.capital));
			else g.warnings.push_back("ctw: Invalid starting tribe specified: " + k.owner);
		}
		ci.continent = -1;
		for (size_t j = 0; j < c.continents.size(); ++j)
			if (ieq(c.continents[j].id, k.continent)) {
				ci.continent = int32_t(j);
				break;
			}
		if (ieq(k.rare, "random")) {
			int32_t r;
			do r = g.random.get(6, 50);
			while (r == 20);
			ci.rare = r;
		} else {
			ci.rare = type_index(rules, k.rare);
		}
		if (ieq(k.wonder, "random")) ci.wonder = g.random.get(0x20e, 0x21f);
		else ci.wonder = type_index(rules, k.wonder);
		ci.common = -1;
		ci.common_rate = 0;
		if (ieq(k.card, "random")) {
			const int32_t r = g.random.get(0, int32_t(country_cards.items.size()));
			country_cards.cur = size_t(r);
			ci.card = country_cards.current();
		} else {
			// the list walked from its head; the last card with this name wins
			ci.card.tribe = -1;
			for (const auto& it : country_cards.items)
				if (ieq(g.card_name(it.first, false), k.card)) ci.card = it.first;
			// Oil is a valid fixed reward even though the random country deck excludes it.
			const CtwCard oil{4, -1, 5};
			if (ci.card.type < 0 && ieq(g.card_name(oil, false), k.card)) ci.card = oil;
			if (!k.card.empty() && ci.card.type < 0) g.warnings.push_back("ctw: no bonus card named \"" + k.card + "\" (" + k.id + ")");
		}
		ci.supply_depot = k.supply_depot;
		ci.priority_target = k.priority_target;
		ci.nukes = k.nukes;
		ci.tribute = k.tribute;
		ci.tileset = -1;
		if (ieq(k.tileset, "random")) {
			ci.tileset = g.random.get(0, int32_t(tilesets.size()));
		} else {
			for (size_t j = 0; j < tilesets.size(); ++j)
				if (ieq(tilesets[j], k.tileset)) ci.tileset = int32_t(j);  // no break: the last match
		}
		ci.size = std::clamp(k.size, 0, 7);
		ci.value = std::max(0, k.value);
	}
	g.starting_age = c.starting_age, g.ending_age = c.ending_age, g.starting_round = c.starting_round;

	// ---- setup_conquest_game: nodes and their one-way links, names and ids.
	for (size_t i = 0; i < c.countries.size(); ++i) {
		CtwNode n;
		n.node = int32_t(i);
		for (const CtwLink& l : c.countries[i].links) {
			CtwNodeLink k;
			k.to = c.find_country(l.to);
			k.from = n.node;
			k.sea = l.sea;
			if (k.to < 0) g.warnings.push_back("ctw: Invalid Link Data");
			n.links.push_back(std::move(k));
		}
		n.name = c.countries[i].name;
		n.id = c.countries[i].id;
		g.nodes.push_back(std::move(n));
	}
	// The map geometry (ConquestMap::init_land, ConquestCountries::init_countries): map_scale = map_width / the
	// texture's width (the ROOT's map_scale attribute is not read), a country's world point = its x, y times it.
	g.map_tex_width = int32_t(c.tex_width);
	g.map_width = c.map_width;
	const float scale = g.map_tex_width != 0 ? c.map_width / float(g.map_tex_width) : 0.0f;
	for (const CtwCountry& k : c.countries) g.coords_ws.push_back({float(k.x) * scale, float(k.y) * scale});
	if (g.nodes.empty()) throw std::runtime_error("No Conquest attack nodes found.");
	g.battle_script_file = c.battle_script_file;
	g.post_turn_script_file = c.post_turn_script_file;
	g.links_script_file = c.links_script_file;
	g.diplo_response_script = c.diplo_response_script_file;
	g.diplo_offer_script = c.diplo_offer_script_file;
	g.initialization_script = c.initialization_script_file;
	g.strategy_script = c.strategy_script_file;
	g.post_ai_script = c.post_ai_script_file;
	g.hero_type = type_index(rules, c.hero_unit);
	g.allow_vassals = c.allow_vassals, g.allow_continue = c.allow_continue, g.allow_wrap = c.allow_wrap;
	g.client_state = c.client_state, g.strategic_nukes = c.strategic_nukes, g.ally_move = c.ally_move;
	g.free_move = c.free_move, g.no_patriot = c.no_patriot, g.territory_income = c.territory_income;
	g.no_oath_cards = c.no_oath_cards;
	g.victory_conditions = c.victory_conditions;

	// COLONY elements (ConquestColonies::init).
	for (const CtwColony& k : c.colonies) {
		CtwColonyState s;
		s.id = k.id, s.name = k.name;
		for (const std::string& r : k.rares) s.rares.push_back(type_index(rules, r));
		s.tribute = k.tribute;
		s.owner = find_tribe(k.owner);
		s.wonder = type_index(rules, k.wonder);
		s.value = std::max(0, k.value);
		g.colonies.push_back(std::move(s));
	}

	// The starting tribes in a random order (random_nations shuffles them over the starting capitals).
	std::vector<std::pair<int32_t, int32_t>> order;  // (tribe, metric), ordered insert as LinkList<int,short>
	std::vector<int32_t> starters;
	for (const CountryInfo& ci : info) {
		if (ci.owner < 0 || ci.capital == 0) continue;
		const int32_t m = int16_t(g.random.get(0, 1000));
		size_t at = 0;
		while (at < order.size() && order[at].second < m) at++;
		order.insert(order.begin() + std::ptrdiff_t(at), {ci.owner, m});
		starters.push_back(ci.owner);
	}
	size_t shuffle_cur = 0;

	// The node bonuses: tileset, continent, common resource, rare (random_bonuses: a random rare of age <= 4),
	// tribute, card (random_bonuses: the deck's cards in order), wonder, supply depot, priority, nukes, value.
	CardList deck = make_card_list(g, 0, true, true);
	for (size_t i = 0; i < info.size(); ++i) {
		const CountryInfo& ci = info[i];
		CtwNode& n = g.nodes[i];
		n.tileset = ci.tileset;
		n.continent = ci.continent;
		n.common_resource = ci.common;
		n.common_rate = ci.common_rate;
		if (!g.random_bonuses || ci.rare < 0) {
			n.rare_resource = ci.rare;
		} else {
			for (;;) {
				int32_t r;
				do r = g.random.get(6, 50);
				while (r == 20 || r == 6 || r == 31);
				n.rare_resource = r;
				if (rules.types[size_t(r)].age <= 4) break;
			}
		}
		if (!g.random_bonuses || ci.tribute == 0) n.tribute = ci.tribute;
		else n.tribute = (g.random.get(0, 5) + 1) * 10;
		if (!g.random_bonuses || ci.card.type < 0) {
			n.bonus_card = ci.card;
		} else if (!deck.items.empty()) {
			n.bonus_card = deck.current();
			deck.next();
		}
		if (ci.wonder >= 0) n.wonder = ci.wonder;
		if (ci.supply_depot) n.flags |= kCtwNodeSupplyDepot;
		if (ci.priority_target) n.flags |= kCtwNodePriorityTarget;
		n.nukes = ci.nukes;
		n.value = ci.value;
	}

	// The starting capitals: founder and owner, the capital name, the infrastructure, the leader (init and name),
	// the first army, the wonder and the rare resource.
	for (size_t i = 0; i < info.size(); ++i) {
		const CountryInfo& ci = info[i];
		if (ci.owner < 0 || ci.capital == 0) continue;
		int32_t who = ci.owner;
		if (g.random_nations) {
			who = order.empty() ? ci.owner : order[shuffle_cur].first;
			if (g.leaders[size_t(who)].capital >= 0) who = ci.owner;
			if (!order.empty()) shuffle_cur = (shuffle_cur + 1) % order.size();
		}
		CtwNode& n = g.nodes[i];
		n.owner = who;
		n.founder = who;
		n.flags |= kCtwNodeCapital;
		n.capital_name = get_city_name(g, who);
		if (!g.no_oath_cards) n.bonus_card = CtwCard{0, -1, who};  // the tribe's Oath of Fealty
		n.level = ci.size < 1 ? constant(rules, "ctw_capital_starting_infra") : ci.size;
		CtwLeader& l = g.leaders[size_t(who)];
		if (l.capital < 0) {
			leader_init(g, who, int32_t(i), size_t(who) < c.tribes.size() ? &c.tribes[size_t(who)] : nullptr);
			if (who != g.player_tribe) generate_name(g, who);
		} else {
			if (l.capital2 >= 0) n.flags &= ~kCtwNodeCapital;
			l.capital2 = int32_t(i);
		}
		if (g.leaders[size_t(who)].base_armies > 0) {
			ctw_add_army(g, int32_t(i), true);
			g.leaders[size_t(who)].nodes_controlled++;
		}
		if (n.wonder >= 0) g.leaders[size_t(who)].wonders.push_back(n.wonder);
		if (!g.random_bonuses || ci.rare < 0) {
			n.rare_resource = ci.rare;
		} else {
			for (;;) {
				int32_t r;
				do r = g.random.get(6, 50);
				while (r == 20);
				n.rare_resource = r;
				if (rules.types[size_t(r)].preq[0] <= 0x220 && r != 6 && r != 31) break;
			}
		}
		if (n.rare_resource >= 0) {
			g.leaders[size_t(who)].rare_resources.push_back(n.rare_resource);
			g.leaders[size_t(who)].rare_resources_num.push_back(1);
		}
		n.flags &= ~kCtwNodeSupplyDepot;
	}
	// The other starting territories: transferred to their owner (a supply depot gets an army).
	for (size_t i = 0; i < info.size(); ++i) {
		const CountryInfo& ci = info[i];
		if (ci.owner < 0 || ci.capital != 0) continue;
		ctw_transfer_node(g, int32_t(i), ci.owner, -1, false, true);
		if (ci.size > 0) g.nodes[i].level = ci.size;
		const CtwNode& n = g.nodes[i];
		if ((n.flags & kCtwNodeSupplyDepot) && n.owner >= 0 && !(n.flags & kCtwNodeCapital)) ctw_add_army(g, int32_t(i), true);
	}

	// No player nation on the map: a random starting tribe becomes the player's.
	if (g.player_tribe < 0 || !g.leaders[size_t(g.player_tribe)].valid) {
		if (starters.empty()) throw std::runtime_error("ctw: no starting nation");
		g.player_tribe = starters[size_t(g.random.get(0, int32_t(starters.size())))];
		g.leaders[size_t(g.player_tribe)].name = o.player_name;
	}
	g.turns_no_attack = crules.min_no_attack[size_t(std::clamp(g.difficulty, 0, kCtwDifficulties - 1))];
	if (size_t(g.player_tribe) < c.tribes.size() && !c.tribes[size_t(g.player_tribe)].victory_conditions.empty())
		g.victory_conditions = c.tribes[size_t(g.player_tribe)].victory_conditions;

	// BONUSCARDDECK: the deck (keys of conquest_bonus_cards; an unknown name is skipped).
	for (const std::string& name : c.bonus_card_deck)
		if (crules.bonus_cards.find_key(U(name)) >= 0) g.bonus_card_deck.push_back(name);
	if (!c.camera_loc.empty()) g.return_to_node = g.find_node(c.camera_loc);
	g.total_territory = int32_t(g.nodes.size());
	ctw_assign_bonuses(g);
	g.cur_round = g.starting_round;
	g.cur_age = g.starting_age;
	g.num_turns = 0;
	g.initialized = 1;
	ctw_init_styles(g, c);
	// The scripts: battle, post_turn, links, post_ai compiled, then initialization_script's init_script run.
	ctw::scripts_init(g);
	g.in_setup = 0;
	g.news.clear();
}

}  // namespace ron::sim
