// Conquer the World: the campaign's layer on a battle's tactical game and the reading of its outcome
// (docs/ctw-spec.md sections 4.5, 4.6).
#include "sim/ctw_tactical.hpp"

#include <algorithm>
#include <string>

#include "script/bhs_vm.hpp"
#include "sim/ai.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/game.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/rules_xml.hpp"
#include "sim/script_host.hpp"
#include "sim/spells.hpp"
#include "sim/territory.hpp"

namespace ron::sim {

namespace {

// ".\conquest\scripts\battlebonus.bhs" -> "conquest/scripts/battlebonus.bhs".
std::string install_path(std::string p) {
	std::replace(p.begin(), p.end(), '\\', '/');
	while (p.rfind("./", 0) == 0) p.erase(0, 2);
	return p;
}

// String::get_file then the extension cut: the name of the script a file defines.
std::string script_name(const std::string& path) {
	std::string f = install_path(path);
	const size_t slash = f.find_last_of('/');
	if (slash != std::string::npos) f = f.substr(slash + 1);
	const size_t dot = f.find_last_of('.');
	if (dot != std::string::npos) f.resize(dot);
	return f;
}

bool valid(const Game& game, int32_t who) {
	return (game.leaders[size_t(who)].flags & leaderflag::kValid) != 0;
}

// A rules.xml constant (-1 when missing, as in techs.cpp).
int32_t cst(const Game& g, const char* name) {
	const int off = constant_offset(name);
	return off < 0 ? -1 : g.rules->constants.at(uint32_t(off));
}

bool mutual_allies(const Game& game, int32_t a, int32_t b) {
	return game.leaders[size_t(a)].diplos(b) == 2 && game.leaders[size_t(b)].diplos(a) == 2;
}

// ScenarioFuncSet natives called directly by the original (create_unit_upgrade, create_building_near): the port
// runs the game's registered builtin. -1 without a script host or an implementation.
int32_t call_native(Game& game, const char* name, std::vector<bhs::VP> args) {
	if (!game.scripts) return -1;
	bhs::Runtime& rt = game.scripts->rt;
	for (const bhs::BuiltinFunc& f : rt.registry.funcs()) {
		if (f.name8 != name) continue;
		if (size_t(f.index) >= rt.natives.size() || !rt.natives[size_t(f.index)]) return -1;
		bhs::NativeCall c{rt, f, args};
		const bhs::VP r = rt.natives[size_t(f.index)](c);
		return r ? bhs::value_int(r.get()) : 0;
	}
	return -1;
}

// The Eureka card: the next `n` techs of a library line (base, base + 7) past the ones already held.
void eureka(Game& game, int32_t who, int32_t base, int32_t n) {
	const Leader& l = game.leaders[size_t(who)];
	int32_t t = base;
	if (l.has_tech_bit(t))
		do {
			if (base + 7 <= t) break;
			++t;
		} while (l.has_tech_bit(t));
	for (int32_t i = 0; i < n; ++i)
		if (t < base + 7) gain_tech(game, who, t++, -1, -1, false, true);
}

// setup_scenario_bonuses @78be90. Every computer leader's campaign tribe picks its tactical cards
// (select_tactical_cards, campaign Random): the battle's parties select them for a default style (but against the
// player on the easy levels), the others clear them and stop there. The player's cards are those of the card window
// (bonus_cards_selected). Any card of type 0x18 opens units 0x105..0x108 to the tribe; each selected card whose type
// has data[1] counts in num_bonus_cards and takes effect (docs/ctw-spec.md 4.6). Then the free library techs of the
// tribe powers (Leader::init skips them in a campaign).
void scenario_bonuses(Game& game, CtwGame& g, int32_t who) {
	if (g.link < 0) return;
	const int32_t t = game.leaders[size_t(who)].tribe;  // LeaderData +0xc
	if (t < 0 || t >= kCtwTribes) return;
	const CtwNodeLink lk = g.alink(g.link);
	const int32_t to_m = ctw::master(g, lk.to), from_m = ctw::master(g, lk.from);
	const int32_t opponent = t == to_m ? from_m : to_m;
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (t != g.player_tribe) {
		bool select = false;
		if (t == to_m || t == from_m)
			select = st && st->default_style != 0 && !(g.difficulty < 2 && opponent == g.player_tribe);
		ctw::select_tactical_cards(g, t, select, lk.to, false, g.link);
		if (!select) return;
	}
	Leader& l = game.leaders[size_t(who)];
	const bool custom = st && !st->custom_map.empty();
	const int32_t sx = !st ? -1 : t == g.player_tribe ? st->player_start_x : st->ai_start_x;
	const int32_t sy = !st ? -1 : t == g.player_tribe ? st->player_start_y : st->ai_start_y;
	auto racial = [&](int32_t bit) {
		if (bit >= 0 && bit < 32) l.conquest_racial_powers[size_t(bit >> 3)] |= uint8_t(1u << (bit & 7));
	};
	const CtwLeader& L = g.leaders[size_t(t)];
	for (size_t i = 0; i < L.bonus_cards.size(); ++i) {
		const CtwCard& card = L.bonus_cards[i];
		if (card.type == 0x18) {
			Rules& R = game.mut_rules();
			for (int32_t u = 0x105; u <= 0x108; ++u) R.types[size_t(u)].tribe_mask |= int32_t(1u << (t & 31));
		}
		if (i >= L.bonus_cards_selected.size() || !L.bonus_cards_selected[i]) continue;
		const int32_t type = card.type;
		if (type < 0 || type >= int32_t(l.num_bonus_cards.size()) || ctw::card_data(g, type, 1) == 0) continue;
		l.num_bonus_cards[size_t(type)]++;
		switch (type) {
		case 0:  // a tribe's racial power (+0x6d94; the +0x6d90 cache is not kept by the port)
			racial(card.tribe);
			if (card.tribe == 9 && custom) {
				const int32_t have = get_units(game, who, 0x45, 0);
				if (have < 2)
					call_native(game, "create_unit_upgrade",
					            {bhs::make_int(who + 1), bhs::make_int(sx), bhs::make_int(sy),
					             bhs::make_string(bhs::to_u16("Scout")), bhs::make_int(2 - have)});
			}
			if (card.tribe == 0x17)
				l.bucket[0] = (cst(game, "persians_bonus_food") + 100) * l.bucket[0] / 100;
			break;
		case 3:  // Eureka: tech line 0 military, 1 civic, 2 commerce, 3 science; 4 all of them
			if (card.tribe == 4) {
				const int32_t n = cst(game, "ctw_eureka_all_techs");
				for (int32_t base : {0x23c, 0x235, 0x22e, 0x227}) eureka(game, who, base, n);
			} else if (card.tribe >= 0 && card.tribe < 4) {
				static const int32_t kBase[4] = {0x23c, 0x235, 0x22e, 0x227};
				eureka(game, who, kBase[card.tribe], cst(game, "ctw_eureka_techs"));
			}
			break;
		case 4:
			if (card.tribe >= 0 && card.tribe < int32_t(l.num_ctw_rate_bonuses.size()))
				l.num_ctw_rate_bonuses[size_t(card.tribe)]++;
			break;
		case 5:  // one more army at the start position (ConquestGame::build_units reads it)
			g.battle.start_add_armies[size_t(who & 7)]++;
			break;
		case 0xb:  // the first leader that is not an ally
			for (int32_t k = 0; k < int32_t(game.leaders.size()); ++k)
				if ((game.leaders[size_t(k)].flags & leaderflag::kValid) && !is_ally(game, who, k)) {
					game.leaders[size_t(k)].flags2 |= 0x40;
					break;
				}
			break;
		case 0xd:  // the opponent's racial power
			racial(opponent);
			break;
		case 0xe:  // the amount of every good
			for (int32_t k = 0; k < 6; ++k) l.bucket[size_t(k)] += card.tribe;
			break;
		case 0x11:
			l.flags |= leaderflag::kExploreMap;
			break;
		case 0x1f: {  // two military techs, and on a custom map a barracks, a stable and a siege factory
			int32_t m = 0x23c;
			for (bool held = l.has_tech_bit(m); held && m < 0x243; held = l.has_tech_bit(m)) ++m;
			for (int32_t n = 0; n < 2; ++n)
				if (m < 0x243) gain_tech(game, who, m++, -1, -1, false, true);
			if (custom && game.ctw && l.num_bonus_cards[0x1f] != 0 && sx >= 0 && sy >= 0)
				for (const char* b : {"Barracks", "Stable", "Siege Factory"})
					call_native(game, "create_building_near",
					            {bhs::make_int(who + 1), bhs::make_int(sx), bhs::make_int(sy),
					             bhs::make_string(bhs::to_u16(b)), bhs::make_int(0x1e)});
			break;
		}
		default:
			break;
		}
	}
	// Leader::init's free library techs, which it leaves to the campaign.
	auto free_epoch = [&](int32_t bonus, const char* name, int32_t cat, int32_t base) {
		if (!has_tribe_bonus(game, who, bonus) || cst(game, name) == 0) return;
		const int32_t lvl = l.epoch[size_t(cat)];
		if (lvl < 7) gain_tech(game, who, base + lvl, 0, 0, false, true);
	};
	free_epoch(0x16, "dutch_free_commerce", 2, 0x22e);
	free_epoch(0xd, "russian_free_civic", 1, 0x235);
	free_epoch(0, "aztec_free_military", 0, 0x23c);
	free_epoch(6, "roman_free_military", 0, 0x23c);
	free_epoch(0x14, "americans_free_science", 3, 0x227);
	if (has_tribe_bonus(game, who, 0x17) && cst(game, "persians_despotism") != 0)
		gain_tech(game, who, ptype::kGovBase, 0, 0, false, true);
}

// setup_scenario_rares @78ca60: a default style (on a custom map, leaders 0..5 only) gives each leader the rare
// resources of its campaign tribe, and of its colonies unless blockaded, unless an enemy holds card 4.
void scenario_rares(Game& game, const CtwGame& g, int32_t who) {
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (!st || st->default_style == 0 || (st->map_style == 8 && who >= 6)) return;
	const int32_t t = game.leaders[size_t(who)].tribe;
	if (t < 0 || t >= kCtwTribes) return;
	const CtwLeader& L = g.leaders[size_t(t)];
	if (L.no_strat_resources) return;
	for (int32_t k = 0; k < 8; ++k)
		if (valid(game, k) && game.ctw && game.leaders[size_t(k)].num_bonus_cards[4] != 0 && k != who &&
		    !mutual_allies(game, k, who))
			return;
	auto give = [&](int32_t r) {
		if (type_avail(game, who, r, 1) == 0) return;
		const int32_t bit = r - 6;
		if (bit >= 0 && bit < 64) game.leaders[size_t(who)].rare_conquest[size_t(bit >> 3)] |= uint8_t(1u << (bit & 7));
	};
	for (int32_t r : L.rare_resources) give(r);
	if (L.colony_blockade == 0)
		for (const CtwColonyState& c : g.colonies)
			if (c.owner == t)
				for (int32_t r : c.rares) give(r);
}

}  // namespace

void ctw_battle_rules(Rules& rules, const CtwGame& g) {
	const CtwBattle& b = g.battle;
	if (b.barbarian_tribe < 0 || b.barbarian_tribe >= int32_t(rules.tribes.size()) || !g.files) return;
	Tribe& t = rules.tribes[size_t(b.barbarian_tribe)];
	t.barbarian = 1;
	if (b.barbarian_continent >= 0 && b.barbarian_continent < int32_t(g.barbarian_files.size()))
		t.file = bhs::to_u16("TRIBES/" + g.barbarian_files[size_t(b.barbarian_continent)]);
	XDoc d = read_game_xml(*g.files, bhs::to_utf8(t.file), std::string(), false);
	if (!d.root) {
		t.file = bhs::to_u16("TRIBES/BARBARIANS.xml");
		d = read_game_xml(*g.files, bhs::to_utf8(t.file), std::string(), false);
		if (!d.root) return;  // the original reports the error and leaves the rest
	}
	t.unit_continent = xml::get_text_num(d.root, u"UNIT_CONTINENT", -1);
	t.build_continent = xml::get_text_num(d.root, u"BUILD_CONTINENT", -1);
	t.backup_build_continent = xml::get_text_num(d.root, u"BACKUP_BUILD_CONTINENT", -1);
	t.old_name = t.name;
	t.name = xml::get_attrib(d.root, u"name");
}

void ctw_setup_scenario_leader(Game& game, int32_t who) {
	if (!game.ctw || !game.ctw_campaign || who < 0 || who > 7) return;
	const CtwGame& g = *game.ctw_campaign;
	Leader& L = game.leaders[size_t(who)];
	const int32_t tribe = L.tribe;
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (g.link >= 0) {
		const CtwNodeLink& lk = g.alink(g.link);
		bool nomad = std::find(lk.supporters.begin(), lk.supporters.end(), tribe) != lk.supporters.end();
		if (!nomad && st) {
			const int32_t ms = st->map_style;
			nomad = (ms == 2 && who != 0) || (ms == 3 && who != 1) || (ms == 7 && who > 1) || (ms == 6 && who > 1);
		}
		if (nomad) L.flags2 |= 0x80;
	}
	if (g.no_gov_hero) L.flags2 |= 0x1000;
	if (tribe < 0 || size_t(tribe) >= game.rules->tribes.size()) return;
	if (game.rules->tribes[size_t(tribe)].barbarian) {
		L.flags2 |= 0x40;
		return;
	}
	// setup_scenario_wonders @796040.
	if (!st || !st->default_style || tribe >= kCtwTribes) return;
	auto set = [&](int32_t w) {
		if (w >= 0x20e && w <= 0x21e) L.conquest_wonders[size_t((w - 0x20e) >> 3)] |= uint8_t(1u << ((w - 0x20e) & 7));
	};
	for (int32_t w : g.leaders[size_t(tribe)].wonders) set(w);
	for (const CtwColonyState& c : g.colonies)
		if (c.owner == tribe && c.wonder >= 0) set(c.wonder);
}

void ctw_begin_battle(Game& game, CtwGame& g) {
	game.ctw = true;
	game.ctw_campaign = &g;
}

void ctw_build_battle(Game& game, CtwGame& g) {
	ctw_begin_battle(game, g);
	const CtwBattle& b = g.battle;
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (b.time_limit == 8 && b.custom_time_limit > 0) game.scen.custom_time_limit = b.custom_time_limit;
	// MapScenario::make @68c8f0 (custom battle maps): the style's player then AI start, each when inside the map.
	if (st && !st->custom_map.empty()) {
		game.start_locs.clear();
		auto add = [&game](int32_t x, int32_t y) {
			if (x >= 0 && y >= 0 && x < game.world.tile_xs && y < game.world.tile_ys) game.start_locs.push_back({x >> 2, y >> 2});
		};
		add(st->player_start_x, st->player_start_y);
		add(st->ai_start_x, st->ai_start_y);
	}
	// (setup_scenario_diplo is the Setup's teams: net::ctw_battle_setup.)
	for (int32_t who = 0; who < 8; ++who)
		if (valid(game, who)) scenario_bonuses(game, g, who);
	for (int32_t who = 0; who < 8; ++who)
		if (valid(game, who)) scenario_rares(game, g, who);

	// build_conquest_game: a leader holding card 0x1b makes every leader not allied with it both ways lose the WMD
	// techs 0x26f..0x274 (and sets their flags2 0x800). LeaderData +8 is the leader's own index.
	for (int32_t u = 0; u < 8; ++u) {
		if (!game.ctw || game.leaders[size_t(u)].num_bonus_cards[0x1b] == 0) continue;
		for (int32_t k = 0; k < 8; ++k) {
			if (k == u || mutual_allies(game, k, u)) continue;
			game.leaders[size_t(k)].flags2 |= 0x800;
			for (int32_t t = 0x26f; t < 0x275; ++t) lose_tech(game, k, t);
		}
	}
	// Card 0x19: its holder's informers are planted (ObjectData +0x3a) in every building of the leaders not allied
	// with it both ways that the Informer spell may target, outside a city radius ('e'), not a gatherer ('g'), not a
	// city.
	for (int32_t u = 0; u < 8; ++u) {
		if (!game.ctw || game.leaders[size_t(u)].num_bonus_cards[0x19] == 0) continue;
		for (int32_t k = 0; k < 8; ++k) {
			if (k == u || mutual_allies(game, k, u)) continue;
			for (int32_t o = kBuildBase; o < game.objects[size_t(k)].build_mark; ++o) {
				Build* bd = game.build(k, o);
				if (!bd || !(bd->flags & objflag::kValid) || !bd->ptype) continue;
				if (!spell_is_valid_target(game, spell::kInformer, u, o, k)) continue;
				const Type& T = *bd->ptype;
				if (!(T.build_flags & 0x10) || (T.build_flags & 0x40) || type_is(T, kVillage)) continue;
				bd->infiltrated = int8_t(uint8_t(bd->infiltrated) | (1u << (u & 31)));
			}
		}
	}

	if (st && st->reveal_buildings)
		for (int32_t who = 0; who < 8; ++who)
			if (valid(game, who)) explored_show_buildings(game, who);
	// Setup::build_game's CtW units (ConquestGame::build_units) for every leader with a start, after the cards.
	for (int32_t who = 0; who < 8; ++who)
		if (valid(game, who)) ctw_build_units(game, g, who);
	ctw_setup_reinforcements(game, g);

	if (!game.scripts) return;
	ScriptHost& h = *game.scripts;
	ctw_install_battle_natives(h.rt, g);
	// setup_scenario_rules: the style's runtime script is the game's scenario script (GameInfo.scenario_script).
	if (st && !st->runtime_script.empty()) {
		std::string err;
		if (h.compile(install_path(st->runtime_script), &err)) h.scenario_script = bhs::to_u16(script_name(st->runtime_script));
		else g.warnings.push_back("ctw: runtime script " + st->runtime_script + ": " + err);
	}
	// Setup::build_game: get_setup_script compiled and run once, then World::compute_all_territory.
	if (st && !st->setup_script.empty()) {
		std::string err;
		if (h.compile(install_path(st->setup_script), &err)) {
			h.run(bhs::to_u16(script_name(st->setup_script)), {});
			compute_all_territory(game);
		} else {
			g.warnings.push_back("ctw: setup script " + st->setup_script + ": " + err);
		}
	}
}

CtwBattleResult ctw_read_battle(Game& game, const CtwGame& g) {
	CtwBattleResult r;
	const Leader& p = game.leaders[0];
	r.victory = (p.flags & leaderflag::kVictory) != 0 || (p.flags2 & leaderflag2::kVictoryFlag) != 0;
	r.ticks = game.tick;
	r.armageddon = get_armageddon(game) <= game.armageddon;
	r.player_defeat_type = p.defeat_type;
	// process_results: a wonder (0x20e..0x21e) a valid leader started in the battle that no valid leader holds in a
	// city at its end was destroyed (LeaderData::has_wonder & 1).
	for (int32_t w = 0x20e; w <= 0x21e; ++w) {
		bool started = false, held = false;
		for (int32_t k = 0; k < 8; ++k) {
			const Leader& l = game.leaders[size_t(k)];
			if (!(l.flags & leaderflag::kValid)) continue;
			if ((l.ctw_wonders_started[size_t((w - 0x20e) >> 3)] >> ((w - 0x20e) & 7)) & 1) started = true;
			if (has_wonder_bits(game, k, w) & 1) held = true;
		}
		if (started && !held) r.wonders_destroyed.push_back(w);
	}
	// The cities tied to territories (City flags 0x11), by player then city; a barbarian's cities do not rename their
	// territory (the original tests each city owner's tribe, so rename_cities is set here and the cities filtered).
	r.rename_cities = true;
	for (int32_t k = 0; k < 8; ++k) {
		const Leader& l = game.leaders[size_t(k)];
		if (!(l.flags & leaderflag::kValid)) continue;
		const auto& cl = game.cities[size_t(k)];
		for (int32_t i = 0; i < l.city_mark && size_t(i) < cl.size(); ++i) {
			const City& c = cl[size_t(i)];
			if ((c.city_flags & 0x11) != 0x11) continue;
			if (l.tribe >= 0 && size_t(l.tribe) < game.rules->tribes.size() && game.rules->tribes[size_t(l.tribe)].barbarian)
				continue;
			CtwBattleCity bc;
			bc.player = k;
			bc.node = c.conquest_node;
			bc.name = c.name;
			r.cities.push_back(bc);
		}
	}
	// ConquestStyle::get_bonus_amt @7a9240: the bonus script's `int name(ref string text)`, -1 without one.
	const CtwBattleStyle* st = ctw_battle_style(g);
	if (st && !st->bonus_script.empty() && game.scripts) {
		ScriptHost& h = *game.scripts;
		std::string err;
		if (h.compile(install_path(st->bonus_script), &err)) {
			bhs::VP text = bhs::make_string(bhs::U16(), bhs::SC_VAR);
			if (h.run(bhs::to_u16(script_name(st->bonus_script)), {text}) == bhs::Runtime::kOk) {
				r.bonus_amt = h.rt.ret_int();
				r.bonus_text = bhs::to_utf8(bhs::value_string(text.get()));
			}
		}
	}
	return r;
}

}  // namespace ron::sim
