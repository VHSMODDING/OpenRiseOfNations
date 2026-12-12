// ron-ctw-check <game dir> [campaign.xml] [--setup [seed]]: loads every Conquer the World campaign map (or one) and
// checks it: links to unknown countries, one-way links, tribe files, owners and colonies naming no tribe. Prints a
// summary per map. --setup also sets each campaign up (ctw_setup_game) and prints the starting leaders.
// --play N (implies --setup) then plays N rounds: the player always skips the attack (end_turn), places its new
// armies on its first free territories and never fights an invasion; the AI plays its turns. With --attack the
// player attacks one available link each turn and fights the invasions; the battles' outcomes are drawn from a
// local generator (60% won when attacking, 50% when defending), the campaign Random is not touched.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <exception>
#include <memory>
#include <set>

#include "assets/files.hpp"
#include "mapgen/mapgen.hpp"
#include "net/ctw_setup.hpp"
#include "net/setup.hpp"
#include "sim/ctw_tactical.hpp"
#include "sim/game.hpp"
#include "sim/script_host.hpp"
#include "sim/ctw_campaign.hpp"
#include "sim/ctw_game.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/ctw_journal.hpp"
#include "sim/combat.hpp"
#include "sim/rules.hpp"

namespace {

bool g_attack = false;
int g_tactical = 0;  // --tactical N: the first N battles of each campaign are built as tactical games
bool g_fast_reinforce = false;
bool g_hero_test = false;
bool g_talleyrand_test = false;  // --talleyrand-test: card 0x23 played on each stance with each button  // --hero-test: an enemy unit wounds the player's hero to 60%, then it dies (CtW hero rules)  // --fast-reinforce: the battle's reinforcements arrive from tick 2 (to see them placed)

// The battle as the front end builds it (net::ctw_battle_setup, Game::load), played for 300 frames by the AI.
void build_tactical(ron::sim::CtwGame& g) {
	using namespace ron;
	const net::Setup st = net::ctw_battle_setup(g);
	Scenario sc = mapgen::load_scenario(*g.files, st.scenario);
	const std::vector<int32_t> seats = net::apply_setup(sc, st, 1);
	net::ctw_apply_battle_header(sc, g);
	sim::Rules rules = *g.rules;
	sim::ctw_battle_rules(rules, g);
	sim::start_game(rules, sim::GameSetup());
	auto game = std::make_unique<sim::Game>();
	sim::ctw_begin_battle(*game, g);
	net::apply_game_options(*game, st);
	game->load(*g.files, sc, rules, g.seed);
	const sim::ScriptLoadReport rep = sim::script_host_load(*game, *g.files, st.scenario, sc);
	auto units = [&game](int who) {
		int n = 0;
		for (int16_t c : game->leaders[size_t(who)].num_units) n += c;
		return n;
	};
	std::array<int, 2> before{units(0), units(1)};
	sim::ctw_build_battle(*game, g);
	std::array<int, 2> built{units(0), units(1)};
	if (g_fast_reinforce)
		for (sim::CtwReinforcement& r : g.reinforcements)
			if (r.time >= 0) r.time = 2;
	if (g_hero_test && g.hero_type >= 0) {
		// The player's hero, hit by the first enemy unit (do_damage), then healed by the frames, then killed.
		sim::Unit* hero = nullptr;
		for (int32_t o = 0; o < game->objects[0].unit_mark && !hero; o++)
			if (sim::Unit* u = game->unit(0, o); u && u->alive() && u->type == g.hero_type) hero = u;
		sim::Unit* foe = nullptr;
		for (int32_t w = 1; w < 8 && !foe; w++)
			for (int32_t o = 0; o < game->objects[size_t(w)].unit_mark && !foe; o++)
				if (sim::Unit* u = game->unit(w, o); u && u->alive() && u->ptype->attack != 0) foe = u;
		if (hero && foe) {
			const int32_t hp = sim::obj_hits(*game, *hero);
			for (int i = 0; i < 200; i++) game->do_frame();  // (no warning in the first 120 frames: the stamp starts at 0)
			sim::take_damage(*game, *hero, hp * 4 / 10 - hero->damage, 0, 0, -1, true, 0, foe->o, foe->who, false);
			const int32_t d0 = hero->damage;
			sim::do_damage(*game, *foe, hero->o, 0, 0, 1, -1, 0x100, false, true);
			const int32_t d1 = hero->damage;
			for (int i = 0; i < 400; i++) game->do_frame();
			std::printf("        hero test: hits %d, damage %d -> %d after the hit, %d after 400 frames\n", hp, d0, d1,
			            hero->damage);
			sim::object_die(*game, *hero, 0, -1, 0.0f);
		} else {
			std::printf("        hero test: no hero (%d) or no enemy unit (%d)\n", hero != nullptr, foe != nullptr);
		}
	}
	const int frames = getenv("RON_CTW_FRAMES") ? std::max(1, std::atoi(getenv("RON_CTW_FRAMES"))) : 300;
	for (int f = 0; f < frames; ++f) game->do_frame();
	{
		int hero = 0, danger = 0, out = 0, powers = 0;
		if (g.hero_type >= 0) hero = game->leaders[0].num_units[size_t(g.hero_type - sim::kUnits)];
		for (const sim::GameEvent& e : game->events) {
			danger += e.kind == 9 && e.value == 2683;
			out += e.kind == 46;
			powers += e.kind == 45;
		}
		if (g.hero_type >= 0 || danger || out || powers)
			std::printf("        hero: type %d alive %d, in danger %d, out %d, wonder powers %d\n", g.hero_type, hero,
			            danger, out, powers);
	}
	int placed = 0;
	std::string places;
	for (const sim::CtwReinforcement& r : g.reinforcements) {
		placed += r.placed;
		places += " " + std::to_string(r.who) + "@" + std::to_string(r.loc_x) + "," + std::to_string(r.loc_y) + "->" +
		          std::to_string(r.dest_x) + "," + std::to_string(r.dest_y);
	}
	std::printf("        armies: units %d+%d / %d+%d at the start (campaign armies %d / %d), reinforcements placed %d of "
	            "%zu, units now %d / %d, arrived %d %d;%s\n",
	            before[0], built[0] - before[0], before[1], built[1] - before[1], g.battle.start_add_armies[0],
	            g.battle.start_add_armies[1], placed, g.reinforcements.size(), units(0), units(1),
	            game->scen.reinforcements_arrived[0], game->scen.reinforcements_arrived[1], places.c_str());
	const sim::CtwBattleResult res = sim::ctw_read_battle(*game, g);
	std::printf("        tactical %s: %dx%d %s, seat %d, ages %d-%d victory %d time %d elim %d, frame %d, scripts %s%s%s "
	            "(%zu errors), victory %d bonus %d%s, reinforcements %zu (first at %ds)\n",
	            st.scenario.c_str(), game->world.xs, game->world.ys, sc.terrain.tileset.c_str(),
	            seats.empty() ? -1 : seats[0], game->info.starting_technology, game->info.ending_technology,
	            game->info.victory, game->info.time_limit, game->info.elimination, game->frame,
	            game->scripts ? ron::bhs::to_utf8(game->scripts->scenario_script).c_str() : "-",
	            rep.general_powers_script.empty() ? "" : " +general_powers", "", rep.errors.size(), res.victory,
	            res.bonus_amt, res.bonus_text.empty() ? "" : (" \"" + res.bonus_text.substr(0, 40) + "\"").c_str(),
	            g.reinforcements.size(), g.reinforcements.empty() ? -1 : g.reinforcements[0].time);
	for (const std::string& e : rep.errors) std::printf("          script error: %s\n", e.c_str());
	if (game->scripts) {
		for (const std::string& m : game->scripts->messages) std::printf("          script: %s\n", m.c_str());
		for (const auto& [name, n] : game->scripts->todo_calls) std::printf("          script todo: %s x%d\n", name.c_str(), n);
	}
	if (g.battle.barbarian_tribe >= 0)
		std::printf("          barbarians: tribe %d %s (%s)\n", g.battle.barbarian_tribe,
		            ron::bhs::to_utf8(rules.tribes[size_t(g.battle.barbarian_tribe)].name).c_str(),
		            ron::bhs::to_utf8(rules.tribes[size_t(g.battle.barbarian_tribe)].file).c_str());
	for (int32_t who = 0; who < sim::kNumLeaders; who++) {
		const sim::Leader& l = game->leaders[size_t(who)];
		if (!(l.flags & sim::leaderflag::kValid) || who == sim::kGaiaWho) continue;
		int units = 0;
		for (int32_t o = 0; o < game->objects[size_t(who)].unit_mark; o++) {
			const sim::Unit* u = game->unit(who, o);
			units += u && u->alive();
		}
		std::printf("          leader %d tribe %-10s team %d diplos", who, size_t(l.tribe) < g.tribes.size() ? g.tribes[size_t(l.tribe)].key.c_str() : "?",
		            game->info.team[size_t(who & 7)]);
		for (int32_t i = 0; i < 8; i++) std::printf(" %d", l.diplos(i));
		int cards = 0;
		for (uint8_t n : l.num_bonus_cards) cards += n;
		const uint32_t cw = l.conquest_wonders[0] | (uint32_t(l.conquest_wonders[1]) << 8) |
		                    (uint32_t(l.conquest_wonders[2]) << 16);
		std::printf("  units %d cities %d cards %d flags2 %#x wonders %#x\n", units, l.city_num, cards,
		            l.flags2 & 0x10c0u, cw);
	}
}

// --talleyrand-test: the player plays Talleyrand (card 0x23) on a territory of another tribe, at war, at peace and
// allied, pressing each button the popup offers; prints the stance after it and whether the card is kept.
struct ButtonUi : ron::sim::CtwUi {
	int button = 0, offered = 0;
	int popup(ron::sim::CtwGame&, const ron::sim::CtwPopup& p) override {
		if (p.buttons.empty()) return 0;
		offered = int(p.buttons.size());
		return button;
	}
};
void talleyrand_test(const ron::sim::CtwGame& g0) {
	using namespace ron::sim;
	const int P = g0.player_tribe;
	int node = -1;
	for (size_t n = 0; n < g0.nodes.size() && node < 0; ++n)
		if (g0.nodes[n].owner >= 0 && g0.nodes[n].owner != P) node = int(n);
	if (P < 0 || node < 0) return;
	const int o = g0.nodes[size_t(node)].owner;
	std::printf("    talleyrand on %s (tribe %d):", g0.nodes[size_t(node)].name.c_str(), o);
	for (int s = 0; s < 3; ++s) {
		for (int b = 1; b <= 3; ++b) {
			CtwGame g = g0;
			ButtonUi ui;
			ui.button = b;
			g.ui = &ui;
			g.leaders[size_t(P)].stances[size_t(o)] = s;
			g.leaders[size_t(o)].stances[size_t(P)] = s;
			CtwCard c;
			c.type = 0x23;
			g.leaders[size_t(P)].bonus_cards.push_back(c);
			g.leaders[size_t(P)].bonus_cards_selected.resize(g.leaders[size_t(P)].bonus_cards.size());
			const size_t before = g.leaders[size_t(P)].bonus_cards.size();
			ctw::play_strategic_card(g, P, int(before - 1), node);
			if (b > ui.offered) continue;
			std::printf(" [%s b%d/%d -> %d%s%s]", s == 0 ? "war" : s == 1 ? "peace" : "ally", b, ui.offered,
			            g.leaders[size_t(P)].stances[size_t(o)], g.talleyrand_diplo_tribe == o ? " one-turn" : "",
			            g.leaders[size_t(P)].bonus_cards.size() == before ? " kept" : "");
		}
	}
	std::printf("\n");
}
int tactical_built = 0;
uint32_t g_rng = 1;
int rnd(int n) {
	g_rng = g_rng * 1103515245u + 12345u;
	return int((g_rng >> 16) % uint32_t(n));
}

// The player's side of --play: always skip.
ron::sim::CtwJournal g_journal;  // --play records the decisions; the replay must give the same campaign
int act(ron::sim::CtwGame& g, ron::sim::CtwOpKind k, int a = 0, std::vector<int32_t> v = {}) {
	ron::sim::CtwOp op;
	op.kind = k, op.a = a, op.v = std::move(v);
	g_journal.ops.push_back(op);
	return ron::sim::ctw_apply_op(g, op);
}
struct AutoUi : ron::sim::CtwUi {
	int popups = 0;
	int popup(ron::sim::CtwGame&, const ron::sim::CtwPopup& p) override {
		ron::sim::CtwOp op;  // Popup, answer 0; a popup with buttons gets one of them (1..n)
		if (!p.buttons.empty()) op.a = 1 + rnd(int(p.buttons.size()));
		g_journal.ops.push_back(op);
		return popups++, op.a;
	}
	int pick_card(ron::sim::CtwGame&, const std::vector<ron::sim::CtwCard>&) override {
		ron::sim::CtwOp op;
		op.kind = ron::sim::CtwOpKind::PickCard;
		g_journal.ops.push_back(op);
		return 0;
	}
	bool skip_attack_pref(ron::sim::CtwGame&) override { return !g_attack; }
	int pick_wonder(ron::sim::CtwGame&, const std::vector<int32_t>& w) override {
		ron::sim::CtwOp op;
		op.kind = ron::sim::CtwOpKind::PickWonder;
		op.a = w.empty() ? -1 : 0;
		g_journal.ops.push_back(op);
		return op.a;
	}
};

// --actions: the player's map actions at random (local generator), before the turn's attack or skip.
bool g_actions = false;
int actions_done[16] = {};
int random_target(const ron::sim::CtwGame& g) {
	std::vector<int> t;
	for (size_t n = 0; n < g.nodes.size(); ++n)
		if (g.nodes[n].card_target > 0) t.push_back(int(n));
	return t.empty() ? -1 : t[size_t(rnd(int(t.size())))];
}
bool map_actions(ron::sim::CtwGame& g) {
	using namespace ron::sim;
	const int P = g.player_tribe;
	auto still = [&]() { return !g.game_end && ctw_waiting(g) == CtwWait::PlayerTurn; };
	if (still() && rnd(3) == 0 && ctw_card_cost(g, P) <= g.leaders[size_t(P)].tribute) {
		act(g, CtwOpKind::BuyCard);
		actions_done[0]++;
	}
	const CtwLeader& L = g.leaders[size_t(P)];
	for (size_t c = 0; c < L.bonus_cards.size() && still(); ++c) {
		if (rnd(3) != 0) continue;
		if (act(g, CtwOpKind::Mode, kCtwPickCard, {int32_t(c)}) > 0) {
			const int t = random_target(g);
			if (t >= 0) act(g, CtwOpKind::Click, t), actions_done[1]++;
			if (g.win.picking_node == kCtwPickCard) act(g, CtwOpKind::Mode, -1);
		}
		break;
	}
	if (still() && rnd(3) == 0) {
		act(g, CtwOpKind::Mode, kCtwPickInfra);
		std::vector<int> own;
		for (size_t n = 0; n < g.nodes.size(); ++n)
			if (g.node_master(int(n)) == P) own.push_back(int(n));
		if (!own.empty()) act(g, CtwOpKind::Click, own[size_t(rnd(int(own.size())))]), actions_done[2]++;
		if (g.win.picking_node == kCtwPickInfra) act(g, CtwOpKind::Mode, -1);
	}
	static const int kModes[] = {kCtwPickTerritory, kCtwPickVassal, kCtwPickPeace, kCtwPickWar, kCtwPickNegotiate};
	if (still() && rnd(2) == 0) {
		const int mode = kModes[rnd(5)];
		if (act(g, CtwOpKind::Mode, mode) > 0) {
			const int t = random_target(g);
			if (t >= 0) act(g, CtwOpKind::Click, t), actions_done[mode == kCtwPickNegotiate ? 7 : 3 + (mode - kCtwPickTerritory)]++;
		}
		if (g.win.picking_node == mode) act(g, CtwOpKind::Mode, -1);
	}
	if (g.win.negotiate_with >= 0) {
		const int other = g.win.negotiate_with;
		const std::vector<std::string> types = ctw_offer_types(g, other);
		CtwDiploOffer o;
		o.offer_type = types.empty() ? "exchange" : types[size_t(rnd(int(types.size())))];
		if (rnd(2) == 0) o.tribe_trib = rnd(std::max(1, g.leaders[size_t(P)].tribute / 2));
		const bool gift = rnd(3) == 0;  // tribute for nothing: the scripts accept it
		if (gift) o.offer_type = "exchange", o.tribe_trib = std::max(o.tribe_trib, 1);
		for (size_t n = 0; n < g.nodes.size() && !gift; ++n)
			if (g.nodes[n].owner == other && !g.nodes[n].is_capital() && o.tribe2_terr.empty() && rnd(4) == 0)
				o.tribe2_terr.push_back(g.nodes[n].id);
		const CtwOp op = ctw_propose_op(o);
		g_journal.ops.push_back(op);
		const int r = ctw_apply_op(g, op);
		actions_done[8 + std::clamp(r + 1, 0, 3)]++;
		if (g.win.negotiate_from >= 0) act(g, CtwOpKind::Offer, rnd(2));
		if (g.win.negotiate_with >= 0) act(g, CtwOpKind::CloseNegotiation);
	}
	// an army moved or sent to attack
	const std::vector<CtwPiece>& pieces = g.pieces[size_t(P)];
	if (still() && !pieces.empty() && rnd(2) == 0) {
		const int p = rnd(int(pieces.size()));
		const CtwNode& at = g.nodes[size_t(pieces[size_t(p)].node)];
		if (!at.links.empty()) {
			const int to = at.links[size_t(rnd(int(at.links.size())))].to;
			if (act(g, CtwOpKind::Drop, p, {to}) > 0) actions_done[12]++;
		}
	}
	if (still() && ctw_espionage_enabled(g) && rnd(4) == 0 && act(g, CtwOpKind::Espionage) == 2) {
		actions_done[13]++;
		return true;
	}
	return false;
}

int battles = 0, battles_won = 0;
void fight(ron::sim::CtwGame& g, int win_pct) {
	using namespace ron::sim;
	const CtwBattle& b = g.battle;
	const CtwBattleStyle* st = ctw_battle_style(g);
	CtwBattleResult r;
	r.victory = rnd(100) < win_pct;
	r.ticks = 6000 + rnd(30000);
	battles++;
	battles_won += r.victory;
	if (std::getenv("CTW_LOG") || std::getenv("CTW_BATTLES"))
		std::printf("      round %d battle %s %s -> %s (%s) \"%s\": %s\n", g.cur_round,
		            b.link < 0 ? "espionage" : b.player_defends ? "defend" : "attack",
		            b.from >= 0 ? g.nodes[size_t(b.from)].id.c_str() : "-", b.to >= 0 ? g.nodes[size_t(b.to)].id.c_str() : "-",
		            b.to >= 0 && g.nodes[size_t(b.to)].owner >= 0 ? g.tribes[size_t(g.nodes[size_t(b.to)].owner)].key.c_str() : "free",
		            st ? st->title.c_str() : "-", r.victory ? "won" : "lost");
	if (tactical_built < g_tactical) {
		tactical_built++;
		try {
			build_tactical(g);
		} catch (const std::exception& e) {
			std::printf("        tactical FAILED: %s\n", e.what());
		}
	}
	const CtwOp op = ctw_battle_op(g, r);
	g_journal.ops.push_back(op);
	ctw_apply_op(g, op);
}

int autoplay(ron::sim::CtwGame& g, int rounds) {
	using namespace ron::sim;
	auto ui = std::make_unique<AutoUi>();
	g.ui = ui.get();
	const int32_t start = g.cur_round;
	int steps = 0, guard = 0, nukes = 0;
	try {
		while (!g.game_end && g.cur_round - start < rounds && guard++ < 20000) {
			if (g.win.picking_node == 1 || g.win.picking_node == 7) {
				bool done = false;
				for (size_t n = 0; n < g.nodes.size() && !done; ++n)
				{
					// Only a node the API takes goes in the journal.
					CtwGame probe = g;
					probe.ui = nullptr;
					const bool ok = g.win.picking_node == 1 ? ctw_player_place_army(probe, int(n)) : ctw_player_remove_army(probe, int(n));
					if (ok) done = act(g, g.win.picking_node == 1 ? CtwOpKind::PlaceArmy : CtwOpKind::RemoveArmy, int(n)) != 0;
				}
				if (!done && std::getenv("CTW_LOG")) {
					// No node takes the pick: the interface would wait forever. Where the player's armies are.
					std::printf("      no node takes picking %d (round %d step_ai %d next_tribe %d ret_from_scen %d)\n",
					            g.win.picking_node, g.cur_round, g.step_ai, g.next_tribe, g.ret_from_scen);
					for (const auto& pc : g.pieces[size_t(g.player_tribe)]) {
						const int32_t o = g.nodes[size_t(pc.node)].owner;
						std::printf("        army at node %d (%s) owner %d vassal_of %d\n", pc.node,
						            g.nodes[size_t(pc.node)].id.c_str(), o, o >= 0 ? g.leaders[size_t(o)].vassal_of : -1);
					}
				}
				if (!done) g.win.picking_node = -1;
				continue;
			}
			if (g.win.picking_node == 10) {
				bool any = false;
				for (size_t n = 0; n < g.nodes.size() && g.win.picking_node == 10; ++n) {
					CtwGame probe = g;
					probe.ui = nullptr;
					if (ctw_player_nuke_target(probe, int(n))) any |= act(g, CtwOpKind::NukeTarget, int(n)) != 0;
				}
				if (!any && g.win.picking_node == 10) g.win.picking_node = -1, g.win.nuke_effect = 1;
				nukes++;
				continue;
			}
			if (g.win.nuke_effect) {
				act(g, CtwOpKind::FinishNuke);
				continue;
			}
			if (g.win.negotiate_from >= 0) {
				act(g, CtwOpKind::Offer, 0);
				continue;
			}
			if (g.win.negotiate_with >= 0) {
				act(g, CtwOpKind::CloseNegotiation);
				continue;
			}
			if (g.win.invade) {
				if (g_attack) {
					act(g, CtwOpKind::Fight);
					fight(g, 50);
					continue;
				}
				act(g, CtwOpKind::Skip);
				continue;
			}
			if (g.ret_from_scen < 0) {
				if (std::getenv("CTW_LOG")) {
					std::string types;
					for (const auto& n : g.news)
						types += std::to_string(n.type) + ":" + std::to_string(n.tribe) + ">" + std::to_string(n.tribe2) + " ";
					std::printf("      round %d: player armies %d tribute %d, news %s\n", g.cur_round, g.num_armies(g.player_tribe),
					            g.leaders[size_t(g.player_tribe)].tribute, types.c_str());
				}
				if (std::getenv("CTW_BATTLES") && !g.available_links.empty()) {
					CtwGame copy = g;  // a preview: setup_battle draws from the campaign Random
					const int link = int(size_t(g.cur_round) % g.available_links.size());
					const CtwBattle& b = ctw_setup_battle(copy, link);
					const CtwBattleStyle* st = ctw_battle_style(copy);
					std::string pl;
					for (const auto& q : b.players)
						pl += " " + (q.barbarian ? std::string("barb") : copy.tribes[size_t(q.tribe)].key) + "/t" + std::to_string(q.team);
					std::printf("      battle %s -> %s: cat %d style %d \"%s\" map_style %d size %d victory %d time %d elim %d "
					            "tileset %d%s players%s\n",
					            g.nodes[size_t(b.from)].id.c_str(), g.nodes[size_t(b.to)].id.c_str(), b.category, b.style,
					            st ? st->title.c_str() : "-", st ? st->map_style : -1, b.map_size, b.victory,
					            b.custom_time_limit, b.elimination, b.tileset,
					            st && !st->custom_map.empty() ? (" map " + st->custom_map).c_str() : "", pl.c_str());
				}
				if (g_actions) {
					if (map_actions(g)) {
						fight(g, 60);
						continue;
					}
					if (ctw_waiting(g) != CtwWait::PlayerTurn) continue;
				}
				if (g_actions && g_attack && g.win.cur_link >= 0) {
					const int r = act(g, CtwOpKind::Attack, g.win.cur_link);
					if (r == 2) {
						fight(g, 60);
						continue;
					}
				}
				if (g_attack && !g.available_links.empty()) {
					const int r = act(g, CtwOpKind::Attack, rnd(int(g.available_links.size())));
					if (r == 2) {
						fight(g, 60);
						continue;
					}
				}
				if (!act(g, CtwOpKind::EndTurn)) break;
				continue;
			}
			const int before = g.num_armies(g.player_tribe);
			// One step at a time, stopping where the interface (and a replay) would: the same decision points.
			int s = 0;
			while (s < 1000 && ctw_waiting(g) == CtwWait::Ai) {
				const int k = ctw_run_ai_phase(g, 1);
				if (k == 0) break;
				s += k;
				if (std::getenv("CTW_LOG")) break;
			}
			if (std::getenv("CTW_LOG") && g.num_armies(g.player_tribe) != before)
				std::printf("      player armies %d -> %d (round %d, next_tribe %d step_ai %d picking %d)\n", before,
				            g.num_armies(g.player_tribe), g.cur_round, g.next_tribe, g.step_ai, g.win.picking_node);
			steps += s;
			if (s >= 1000) {
				std::printf("    play: AI phase does not end (round %d, valid_tribes %zu, picking %d nuke_effect %d ai_nuke %d "
				            "invade %d step_ai %d next_tribe %d)\n",
				            g.cur_round, g.valid_tribes.size(), g.win.picking_node, g.win.nuke_effect, g.win.ai_nuke,
				            g.win.invade, g.step_ai, g.next_tribe);
				return 1;
			}
			if (s == 0 && g.ret_from_scen >= 0 && !g.win.invade && g.win.picking_node != 1 && g.win.picking_node != 7) {
				std::printf("    play: stuck (ret_from_scen %d step_ai %d next_tribe %d picking %d nuke_effect %d ai_nuke %d "
				            "valid_tribes %zu round %d armies %d nodes %d)\n", g.ret_from_scen, g.step_ai, g.next_tribe,
				            g.win.picking_node, g.win.nuke_effect, g.win.ai_nuke, g.valid_tribes.size(), g.cur_round,
				            g.num_armies(g.player_tribe), g.nodes_controlled(g.player_tribe, false));
				return 1;
			}
		}
	} catch (const std::exception& e) {
		std::printf("    play FAILED at round %d: %s\n", g.cur_round, e.what());
		return 1;
	}
	std::printf("    play: %d rounds (round %d age %d), %d AI steps, %d popups, %d nuclear exchanges, game_end %d, log %zu",
	            g.cur_round - start, g.cur_round, g.cur_age, steps, ui->popups, nukes, g.game_end, g.log.size());
	if (g_attack)
		std::printf(", %d battles (%d won), player %d territories", battles, battles_won,
		            g.nodes_controlled(g.player_tribe, false));
	std::printf("\n");
	if (g_actions) {
		std::printf("    actions: %d cards bought, %d cards played, %d infra, territory %d vassal %d peace %d war %d negotiate %d, "
		            "offers cancelled %d refused %d accepted %d countered %d, %d drops, %d espionage\n",
		            actions_done[0], actions_done[1], actions_done[2], actions_done[3], actions_done[4], actions_done[5],
		            actions_done[6], actions_done[7], actions_done[8], actions_done[9], actions_done[10],
		            actions_done[11], actions_done[12], actions_done[13]);
		for (int& x : actions_done) x = 0;
	}
	battles = battles_won = 0;
	tactical_built = 0;
	for (int t = 0; t < kCtwTribes; ++t) {
		const auto& l = g.leaders[size_t(t)];
		if (!l.valid) continue;
		int war = 0, ally = 0;
		for (int k = 0; k < kCtwTribes; ++k)
			if (k != t && g.leaders[size_t(k)].valid) war += l.stances[size_t(k)] == 0, ally += l.stances[size_t(k)] == 2;
		std::printf("      %2d %-12s %s nodes %2d armies %2d tribute %4d cards %zu war %d ally %d%s\n", t,
		            g.tribes[size_t(t)].key.c_str(), l.active ? "  " : "XX", g.nodes_controlled(t, true), g.num_armies(t),
		            l.tribute, l.bonus_cards.size(), war, ally, l.vassal_of >= 0 ? " (vassal)" : "");
	}
	if (std::getenv("CTW_LOG"))
		for (const auto& m : g.log) std::printf("      | %s\n", m.c_str());
	for (const auto& w : g.warnings) std::printf("    ! %s\n", w.c_str());
	return 0;
}

}  // namespace

int main(int argc, char** argv) {
	if (argc < 2) {
		std::fprintf(stderr, "usage: ron-ctw-check <game dir> [conquest/CTW_x.xml]\n");
		return 2;
	}
	ron::GameFiles files(argv[1]);
	std::vector<std::string> maps;
	bool setup = false;
	uint32_t seed = 1;
	int play = 0;
	for (int i = 2; i < argc; ++i) {
		const std::string a = argv[i];
		if (a == "--setup") {
			setup = true;
			if (i + 1 < argc && argv[i + 1][0] != '-') seed = uint32_t(std::strtoul(argv[++i], nullptr, 10));
		} else if (a == "--talleyrand-test") {
			g_talleyrand_test = true;
		} else if (a == "--hero-test") {
			g_hero_test = true;
		} else if (a == "--fast-reinforce") {
			g_fast_reinforce = true;
		} else if (a == "--tactical" && i + 1 < argc) {
			g_tactical = std::atoi(argv[++i]);
		} else if (a == "--actions") {
			g_actions = true;
		} else if (a == "--attack") {
			g_attack = true;
		} else if (a == "--play" && i + 1 < argc) {
			setup = true;
			play = std::atoi(argv[++i]);
		} else {
			maps.push_back(a);
		}
	}
	if (maps.empty()) maps = ron::sim::list_ctw_campaigns(files);
	ron::sim::Rules rules;
	ron::sim::CtwRules crules;
	if (setup) {
		rules = ron::sim::load_rules(files);
		crules = ron::sim::load_ctw_rules(files);
		std::printf("conquestrules.xml: %zu cards, %zu stances, %zu attitudes, min_no_attack", crules.bonus_cards.items.size(),
		            crules.stances.items.size(), crules.attitudes.items.size());
		for (int32_t v : crules.min_no_attack) std::printf(" %d", v);
		std::printf(", arrival %d-%d\n", crules.min_arrival_time, crules.max_arrival_time);
	}
	int problems = 0;
	for (const std::string& m : maps) {
		ron::sim::CtwCampaign c;
		try {
			c = ron::sim::load_ctw_campaign(files, m);
		} catch (const std::exception& e) {
			std::printf("%s: FAILED %s\n", m.c_str(), e.what());
			problems++;
			continue;
		}
		size_t links = 0, one_way = 0, unknown = 0, sea = 0;
		for (const auto& k : c.countries) {
			for (const auto& l : k.links) {
				links++;
				sea += l.sea;
				const int t = c.find_country(l.to);
				if (t < 0) {
					unknown++;
					std::printf("  %s: link %s -> unknown %s\n", m.c_str(), k.id.c_str(), l.to.c_str());
					continue;
				}
				bool back = false;
				for (const auto& b : c.countries[size_t(t)].links) back = back || ron::to_lower(b.to) == ron::to_lower(k.id);
				one_way += !back;
				if (!back) std::printf("  %s: one-way link %s -> %s\n", m.c_str(), k.id.c_str(), l.to.c_str());
			}
		}
		std::set<std::string> keys;
		size_t missing_files = 0;
		for (const auto& t : c.tribes) {
			keys.insert(ron::to_lower(t.key));
			if (files.resolve(t.file).empty() && files.resolve("Data/" + t.file).empty()) {
				missing_files++;
				std::printf("  %s: tribe %s file %s not found\n", m.c_str(), t.key.c_str(), t.file.c_str());
			}
		}
		size_t bad_owner = 0;
		for (const auto& k : c.countries)
			if (!k.owner.empty() && !keys.count(ron::to_lower(k.owner))) bad_owner++;
		std::printf("%s: \"%s\" ages %d-%d, %zu countries, %zu links (%zu sea, %zu one-way, %zu unknown), %zu colonies, "
		            "%zu tribes (%zu files missing), %zu styles, deck %zu, %zu owners naming no tribe\n",
		            m.c_str(), c.name.c_str(), c.starting_age, c.ending_age, c.countries.size(), links, sea, one_way, unknown,
		            c.colonies.size(), c.tribes.size(), missing_files, c.styles.size(), c.bonus_card_deck.size(), bad_owner);
		problems += int(unknown + missing_files);
		if (!setup) continue;
		ron::sim::CtwGame g;
		ron::sim::CtwSetupOptions o;
		o.seed = seed;
		g_rng = seed;
		o.player_name = "Player";
		try {
			ron::sim::ctw_setup_game(g, files, rules, crules, c, o);
		} catch (const std::exception& e) {
			std::printf("  setup FAILED: %s\n", e.what());
			problems++;
			continue;
		}
		if (g_talleyrand_test) talleyrand_test(g);
		int owned = 0;
		for (const auto& n : g.nodes) owned += n.owner >= 0;
		std::printf("  setup seed %u: player %d (%s), %zu nodes (%d owned), %zu colonies, deck %zu, turns_no_attack %d, "
		            "victory \"%s\"\n",
		            seed, g.player_tribe, g.player_tribe >= 0 ? g.tribes[size_t(g.player_tribe)].name.c_str() : "-",
		            g.nodes.size(), owned, g.colonies.size(), g.bonus_card_deck.size(), g.turns_no_attack,
		            g.victory_conditions.substr(0, 60).c_str());
		for (int t = 0; t < ron::sim::kCtwTribes; ++t) {
			const auto& l = g.leaders[size_t(t)];
			if (!l.valid) continue;
			std::string cards;
			for (const auto& k : l.bonus_cards) cards += (cards.empty() ? "" : ", ") + g.card_name(k, false);
			std::printf("    %2d %-12s %-22s capital %-18s nodes %2d armies %d tribute %3d skill %3d terr %2d rates "
			            "%d/%d/%d/%d/%d/%d rares %zu wonders %zu cards [%s]\n",
			            t, g.tribes[size_t(t)].key.c_str(), l.name.c_str(),
			            l.capital >= 0 ? (g.nodes[size_t(l.capital)].name + "/" + g.nodes[size_t(l.capital)].capital_name).c_str() : "-",
			            g.nodes_controlled(t, true), g.num_armies(t), l.tribute, l.inherent_skill, l.territory_value,
			            l.base_rate[0], l.base_rate[1], l.base_rate[2], l.base_rate[3], l.base_rate[4], l.base_rate[5],
			            l.rare_resources.size(), l.wonders.size(), cards.c_str());
		}
		int cards_on_map = 0;
		for (const auto& n : g.nodes) cards_on_map += n.bonus_card.type >= 0;
		std::printf("    %d node cards; warnings %zu\n", cards_on_map, g.warnings.size());
		for (const auto& w : g.warnings) std::printf("    ! %s\n", w.c_str());
		g_journal = ron::sim::CtwJournal();
		g_journal.map_file = m;
		g_journal.opts = o;
		g_journal.skip_attack = !g_attack;
		if (play > 0) problems += autoplay(g, play);
		if (play > 0) {
			// The save: the journal written, read back and replayed must give the same campaign.
			ron::sim::CtwJournal j;
			std::string err;
			ron::sim::CtwGame g2;
			const std::string text = ron::sim::ctw_journal_write(g_journal);
			if (!ron::sim::ctw_journal_read(text, j, &err) || !ron::sim::ctw_replay(g2, files, rules, crules, c, j, &err)) {
				std::printf("    replay FAILED: %s\n", err.c_str());
				problems++;
			} else {
				// The interface goes on with the AI phase from the last decision, as the played campaign did.
				ron::sim::CtwUi quiet;
				g2.ui = &quiet;
				for (int k = 0; k < 100000 && ron::sim::ctw_waiting(g2) == ron::sim::CtwWait::Ai; ++k)
					if (ron::sim::ctw_run_ai_phase(g2, 1) == 0) break;
				g2.ui = nullptr;
				auto sig = [](const ron::sim::CtwGame& x) {
					std::string r = std::to_string(x.cur_round) + "/" + std::to_string(x.game_end) + "/" + std::to_string(x.ret_from_scen);
					for (int t = 0; t < ron::sim::kCtwTribes; ++t)
						r += " " + std::to_string(x.nodes_controlled(t, true)) + ":" + std::to_string(x.num_armies(t)) + ":" +
						     std::to_string(x.leaders[size_t(t)].tribute) + ":" + std::to_string(x.leaders[size_t(t)].bonus_cards.size());
					for (const auto& n : x.nodes) r += "," + std::to_string(n.owner);
					return r;
				};
				const bool same = sig(g) == sig(g2);
				std::printf("    replay: %zu decisions (%zu bytes), %s\n", g_journal.ops.size(), text.size(),
				            same ? "same campaign" : "DIFFERENT campaign");
				if (!same) {
					std::printf("      played   %s\n      replayed %s\n", sig(g).c_str(), sig(g2).c_str());
					problems++;
				}
			}
		}
	}
	return problems ? 1 : 0;
}
