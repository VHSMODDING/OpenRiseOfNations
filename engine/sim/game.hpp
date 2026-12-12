// The simulation core (docs/frame-spec.md, docs/orders-spec.md, docs/movement-spec.md): the data model shared by every
// sim module — objects (units, buildings) with the original slot allocation, orders, the path stack, guys, leaders —
// and the Game that owns them together with the rules, the world grid, game_random and the frame counter.
//
// Conventions:
// - Coordinates are plain world units (the original stores x/y/z XORed with 0x63637; a save/checksum walk must XOR).
// - Angles are 32-bit binary angles held in uint32_t (the original's int; all arithmetic is mod 2^32).
// - Function names follow the original's methods; the address in each comment is the function the code ports.
// - Modules: objects.cpp (slots, lifecycle, Objects::process_all/inc_time, world links), orders.cpp (order list and
//   Unit::work), movement.cpp (do_move, find_path, move_step, speed), collision.cpp (CollCheck, unit collisions),
//   pathfinder.cpp (PathFinder), guys.cpp (Guy, set_new_location, set_angle, terrain z), groups.cpp (Group, Groups,
//   formations, group moves), game.cpp (load, do_frame), commands.cpp (CommandPackage equivalent), view.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/scenario.hpp"
#include "sim/nuke.hpp"
#include "sim/ai_types.hpp"
#include "sim/anims.hpp"
#include "sim/compass.hpp"
#include "sim/fog.hpp"
#include "sim/groups.hpp"
#include "sim/objects.hpp"
#include "sim/pathfinder.hpp"
#include "sim/random.hpp"
#include "sim/regions.hpp"
#include "sim/rules.hpp"
#include "sim/scenario_data.hpp"
#include "sim/world.hpp"

namespace ron::sim {

// ---------------------------------------------------------------- leaders

// The leader (player) state the movement core reads. LeaderData is ~0x6eec bytes in the original; most of it is
// economy and AI and lives in later modules.
struct Leader {
	uint32_t flags = 0, flags2 = 0;
	int32_t tribe = 0, color = 0, age = 0;
	std::string name;
	float plunder_scale = -1.0f;  // +0x914: set_plunder_scale (< 0 = not set; Unit / Build::plunder multiply by it)
	// LeaderOptions: default stances per stance type (Unit::init reads them).
	int8_t combat_stance = 0, worker_stance = 0;
	uint32_t options_flags = 0;  // leader_options +0x1c (caster/packer defaults, transport bit 2)
	int32_t units_built = 0;
	// LeaderData +0x74 diplos[8] then +0x94 treaties[8], kept contiguous: the original indexes diplos by any leader
	// slot, so diplos[8] / diplos[9] (slot 8, gaia) read treaties[0] / treaties[1]. diplos: 0 war, 1 peace, 2 allied.
	std::array<int32_t, 8> chat_status{};  // +0x54 (declare_war sets both ways)
	std::array<int32_t, 16> diplo{};
	int32_t diplos(int32_t who) const { return who >= 0 && who < 16 ? diplo[size_t(who)] : 0; }
	int32_t& treaty(int32_t who) { return diplo[size_t(8 + who)]; }
	int32_t treaty(int32_t who) const { return diplo[size_t(8 + who)]; }

	// ---- fog of war (docs/fog-spec.md sections 1.3, 6.6)
	uint8_t ally_mask = 0;  // +0x6929: players whose vision this leader shares (always includes itself)
	// +0x6c18 tech: the known-tech bitmask, indexed by TypeIndex. Filled from the scenario's tech list (Leader::gain_tech
	// and its other effects are not ported).
	std::array<uint8_t, (kNumTypes + 7) / 8> tech{};
	bool has_tech_bit(int32_t t) const { return t >= 0 && t < kNumTypes && (tech[size_t(t >> 3)] >> (t & 7)) & 1; }
	// +0x6da4 rare / +0x6dcc rare_conquest: owned rare resources, bit = TypeIndex - 6 (economy: always empty so far).
	std::array<uint8_t, 8> rare{}, rare_conquest{};
	std::array<uint8_t, 4> conquest_racial_powers{};  // CTW racial power cards (has_tribe_bonus)
	// +0x6d74 conquest_wonders (BitMask<17> at +0x6d68): the wonders (bit type - 0x20e) the leader's campaign tribe and
	// its colonies hold (ConquestGame::setup_scenario_wonders); has_wonder's 2 bit once epoch[1] reaches
	// ctw_wonder_min_civics. Laying out one of them in the battle clears its bit (Leader::produce_building).
	std::array<uint8_t, 3> conquest_wonders{};
	bool conquest_wonder(int32_t t) const {
		return t >= 0x20e && t <= 0x21e && ((conquest_wonders[size_t((t - 0x20e) >> 3)] >> ((t - 0x20e) & 7)) & 1);
	}
	int32_t ctw_hero_stamp = 0;  // +0x200: the last CtW hero danger warning (Object::do_damage, 2683)
	std::array<uint8_t, 3> ctw_wonders_started{};     // +0x6d84: CtW wonders (bit type - 0x20e) laid out in the battle
	int32_t science = 0;   // LeaderDataEncrypt.epoch[3]: the science epoch (techs 551..557 held)
	int32_t city_num = 0;  // cities owned (has_tribe_bonus: a nomad without a city has no bonuses)
	// +0x125e reg_cities / +0x12de reg_forts: allied cities and forts per land region (was_seen). TODO(territory).
	std::array<int16_t, 64> reg_cities{}, reg_forts{};
	std::array<int16_t, kEndUnits - kUnits> num_units{};  // +0x56fe..: alive units per type (FOUCHE, PTOLEMY, THECEO)
	std::vector<int32_t> oil_patches;  // +0x6e88: goods found on OIL wcoords (World::reveal_fog)
	std::vector<int32_t> new_rares;    // +0x6e6c: rare goods discovered for the AI (Leader::new_rare)
	int32_t explored = 0;              // +0x9d4: Leader::check_explore's explored sample count
	// AI production (script-spec 6.4; Leader::production_ai @6c1960): the state (+0x788; non-zero: plan_strategy runs
	// production_ai instead), the script switch (+0x78c, 0 = retired), the script's `ref int step` (+0x790), the
	// personality's boom_vs_rush (+0x6dd4) and the production script name (+0x6ea4, "" = none). Set by
	// leader_init_production (Leader::init).
	int32_t production_ai = 0, prod_script_on = 0, prod_step = 1;
	std::string prod_script;
	// Combat statistics and stamps (walked LeaderData; combat-spec 5.3, 5.4, 6.4). score_combat +0x44,
	// units_killed +0x80c, units_lost +0x810, buildings_razed +0x818, buildings_lost +0x81c, frame_attacked +0xa40,
	// retarget_budget +0x9f4 (zeroed every frame); the battle counters below.
	int32_t bribes = 0;  // +0x8f4: units bribed (cast_bribe)
	int32_t score_combat = 0, units_killed = 0, units_lost = 0, buildings_razed = 0, buildings_lost = 0;
	int32_t frame_attacked = 0, retarget_budget = 0;
	// Cannon times left (+0x48, Leader::init: rules cannon_times[GameInfo.cannon_times].data[0]).
	int32_t cannon_times = 0;
	int32_t flock_frame = 0;  // +0x7b8: frame of the last flock this leader scared up (Objects::add_flock)
	// Battle counters (Leader::process_event_frame @6ec180, every 50 frames): deaths / kills / hits dealt / hits taken
	// since the last pass (+0xa58 / +0xa5a / +0xa5c / +0xa5e, zeroed by the pass), their running totals (+0xa60 /
	// +0xa62 / +0xa64 / +0xa66), the smoothed x100 rates (+0xa50 deaths, +0xa52 kills, +0xa54 hits taken, +0xa56 hits
	// dealt; u16 like the original) and the frame of the last battle event (+0xa4c).
	int16_t deaths_current_frame = 0, kills_current_frame = 0, hits_current_frame = 0, hits_taken_current_frame = 0;
	std::array<int16_t, 4> battle_total{};
	std::array<uint16_t, 4> battle_avg{};
	int32_t battle_event_stamp = 0;
	// Per attacking player (combat-spec 5.3, Object::do_damage @64a480): attack_stamp +0xf4, raid_stamp +0x114,
	// capital_stamp +0x134, ally_stamp +0x154, each set with a 300-frame throttle.
	std::array<int32_t, 8> attack_stamp{}, raid_stamp{}, capital_stamp{}, ally_stamp{};

	// ---- production (docs/production-spec.md section 11; plain values, the original keeps the LeaderDataEncrypt
	// fields XORed). `age` above is LeaderDataEncrypt.ages (the number of age techs gained); `science` mirrors epoch[3].
	// Stockpile (economy-spec 2.1): bucket[k] (+0x00 ^ 0x8221) per good 0..5, escrow[k] (+0x468, AI savings).
	std::array<int32_t, 6> bucket{}, escrow{};
	int32_t epochs = 0, discovered = 0;       // LeaderDataEncrypt +0xe0 / +0xe4
	std::array<int32_t, 4> epoch{};          // +0xe8: library lines (0 military, 1 civic, 2 commerce, 3 science)
	std::array<uint8_t, (kNumTypes + 7) / 8> tech_at_start{}, obs_flags{};  // +0x6c80 / +0x6cf4 BitMask<806>
	std::array<int32_t, 7> age_stamp{};      // +0x8f8
	int32_t gov = -1, gov_hero_frame = -1, misery = 0;  // +0x14, +0xa48, +0x7ec
	std::array<uint16_t, kNumTypes> num_queued{};           // +0x5a22: queued items per type, all buildings
	std::array<int16_t, kEndBuilds - kBuilds> num_buildings{}, high_buildings{};  // +0x555e / +0x5660
	std::array<std::array<int16_t, kEndBuilds - kBuilds>, 64> reg_buildings{};      // +0x14de [region][type - 414]
	std::array<int16_t, kEndUnits - kUnits> last_unit_finished{};  // +0x6274
	std::array<int32_t, kEndBuilds - kBuilds> last_building_finished{};  // +0x6070
	// Per-class unit counters (track_unit_type / track_queued, production-spec 6.10): barracks, stable, factory,
	// combat (barracks + stable), dock, air; and peasants, scholars, scouts, scholar_militia.
	int32_t barracks_units = 0, stable_units = 0, factory_units = 0, combat_units = 0, dock_units = 0, air_units = 0;
	int32_t barracks_queued = 0, stable_queued = 0, factory_queued = 0, combat_queued = 0, dock_queued = 0,
	        air_queued = 0;
	int32_t peasants = 0, scholars = 0, scouts = 0, scholar_militia = 0;
	// +0xa28..+0xa34: captains inside a building (Object::insert_inside / remove_from_inside): citizens, stable
	// units (where 0x1ac), special units (UnitData::is_special), barracks units (where 0x1ab). The Lakota and
	// American gather bonuses leave them out.
	int32_t garr_peasants = 0, garr_stable = 0, garr_special = 0, garr_barracks = 0;
	uint8_t ages_queued = 0, epochs_queued = 0;  // +0x67f4 / +0x67f5
	int32_t tech_frame = 0;                        // +0x7c4
	std::array<int32_t, 4> tech_cat_frame{};       // +0x7c8
	// Population (economy-spec 7.1): pop (city statistic) +0x95c, pop_cap +0x7e4, pop_issues +0x7e8, control (pop in
	// use) +0x940, active (unit count) +0x93c, caras (caravans) +0x980.
	int32_t pop = 0, pop_cap = 0, pop_issues = 0, control = 0, active = 0, caras = 0;
	// Cities, forts, wonders (production-spec 5.0.2).
	int32_t city_mine = 0, city_mark = 0, city_name = 0, fort_mark = 0, wonder_mark = 0, lost_city_stamp = 0;
	std::array<int16_t, 64> reg_pop{};
	// Territory (production-spec 5.10, sim/territory.hpp): +0x145e reg_terr (ushort[64], wcoords owned per land region),
	// +0x4d4 reg_known_rares (int[64], zeroed with reg_terr at a region's fresh pass), +0x9d8 territory (sum of reg_terr
	// over non-empty land regions) and +0x9dc territory_high (its high-water mark).
	std::array<uint16_t, 64> reg_terr{};
	std::array<int32_t, 64> reg_known_rares{};
	int32_t territory = 0, territory_high = 0;
	std::array<uint8_t, 38> num_bonus_cards{};  // +0x68f6: CTW bonus cards held per card type ([32] missionaries)
	int32_t buildings_built = 0, cities_built = 0, wonders_built = 0, wonders_held = 0, senates_built = 0,
	        forts_built = 0, defense = 0;
	std::array<int32_t, 6> gather_slots{}, gather_slots_high{};  // +0x8a4 / +0x8d4
	int32_t attrition_stamp3 = 0, disable_building_attrition = 0, repair_stamp = 0;
	int32_t give_att_disabled = 0;  // +0x7f8 (disable_give_attrition: this leader's territory causes no attrition)
	int32_t take_att_disabled = 0;  // +0x7fc (disable_take_attrition: this leader's units take no attrition)
	int32_t neutral_attrition = 0;  // +0x800 (set_neutral_attrition; attrition in neutral territory)
	int32_t nukes_used = 0, nukes_launched = 0, missiles_used = 0;
	int32_t handicap = 0, difficulty = 0;  // +0x4c / +0x50 (scenario file values; difficulty = multi_diff)
	int32_t wonderwin_timer = 0;           // +0x44c: wonder-victory clock running (flag; GameDaemon::process_victory)
	// Victory / elimination clocks (docs/capture-spec.md 7): each stamp is "minus the elapsed time" while its flag is
	// clear (stepped toward 0 every timer_refresh_ratio frames by Leaders::process_all) and "start frame minus the
	// elapsed time" while it runs. lost_capital_stamp +0x414 / lost_capital_timer +0x418 (flag) /
	// lost_capital_modifier +0x41c (x256), popwin_stamp +0x440 (flag popwin_timer +0x444), wonderwin_stamp +0x448.
	int32_t lost_capital_stamp = 0, lost_capital_timer = 0, lost_capital_modifier = 0x100;
	int32_t popwin_stamp = 0, wonderwin_stamp = 0;
	// Capture / defeat bookkeeping: cities_captured +0x824, cities_lost +0x828, defeated_by +0x10 (-1 until
	// Leader::defeat_by names a conqueror), defeat_stamp +0x6924, defeat_type +0x7dc, victory_type +0x7d8.
	int32_t cities_captured = 0, cities_lost = 0, defeated_by = -1, defeat_stamp = 0, defeat_type = 0, victory_type = 0;

	// ---- economy (docs/economy-spec.md 0, 2; sim/economy.hpp). The LeaderDataEncrypt fields as plain values (the
	// original keeps each XORed with its key in RAM; saves and checksums hold plain values).
	std::array<int32_t, 6> leftover{};      // +0x18: sub-unit remainder of the per-frame income (x7200)
	std::array<int32_t, 7> resource_cap{};  // +0x30: commerce cap on the income rate, x16 (slot 6 unused)
	std::array<int32_t, 6> over_cap{};      // +0x4c: 0 under cap, 1 capped, 2 capped at the 999 ceiling
	std::array<int32_t, 6> resources{};     // +0x64: the gather rate (x16 per gather_rate frames) from calc_gather
	std::array<int32_t, 6> support{};       // +0x7c: always 0 (Leader::gather)
	std::array<int32_t, 6> income{};        // +0x94: the capped rate the HUD shows
	std::array<int32_t, 6> rate{};          // +0xac: never written by the economy (economy-spec 13.1)
	std::array<int32_t, 6> bonus{};         // +0xc4: reset by every calc_gather recompute
	std::array<int32_t, 6> escrow_rate{};   // +0x480: AI savings rate (percent of income)
	std::array<int32_t, 6> tributes{};      // +0x498: resources held while a tribute deal is pending
	std::array<int32_t, 6> base_rate{};     // +0x4b0: added to the rate (only zeroed by Leader::init)
	std::array<int32_t, 6> collected{};     // +0x874: total gathered (statistics)
	std::array<int32_t, 7> bonus_cap{};     // +0x918: commerce cap bonus per good (techs / cards)
	std::array<int32_t, 44> rares_collected{};  // +0x6d8
	int32_t known_rares = 0;                // +0x6d4: sum of reg_known_rares
	int32_t gather_stamp = 0;               // +0x7ac: frame of the last calc_gather recompute
	std::array<uint8_t, 8> rare_owned{};    // +0x6dac BitMask<44>: rares collected by merchants / Porcelain
	std::array<uint8_t, 6> num_ctw_rate_bonuses{};  // CTW production cards per good
	// LeaderOptions (LEADER_OPTIONS command; LeaderOptions::init defaults): auto-gather delay, caravan delay, buildings.
	int32_t opt_peasants = 0, opt_peasants_wait = 2, opt_buildings = 0;
	// Diplomacy deals (economy-spec 5.6): Diplomacy dip[8] (agree, any_offer, offers[6], dows[6]), tribute statistics.
	struct Deal {
		int32_t agree = 0, any_offer = 0, treaty = -1;  // Diplomacy::clear_all state
		std::array<int32_t, 6> offers{}, dows{};
		std::array<int32_t, 8> attacks{};
	};
	std::array<Deal, 8> dip{};
	int32_t tribute_sent = 0, tribute_received = 0;
	std::array<int32_t, 8> tribute_stamp{}, gift_stamp{};
	// Taunts (sim/taunts.hpp): the last request per asker and its frame (+0x354 / +0x374), the queue of 8 (request
	// +0x394, asker +0x3b4, due frame +0x3d4) and its next slot (+0x3f4).
	std::array<int32_t, 8> taunt_last{}, taunt_last_frame{}, taunt_req{}, taunt_from{}, taunt_at{};
	int32_t taunt_mark = 0;
	// Records of this leader (OilWells / Caravans lists, economy-spec 6.1, 7.4): slot -> object o (-1 free).
	std::vector<int16_t> oil_wells;  // OilWell.o per slot; the mark is the vector size
	int32_t caravan_mark = 0;
	int32_t hero_mark = 0;  // +0x420: Heroes list high-water mark (sim/heroes.hpp)
	int32_t supply_mark = 0;  // +0x434: Supplies list high-water mark (sim/heroes.hpp)
	int32_t special_mark = 0;  // +0x43c: Specials list high-water mark (sim/heroes.hpp)

	// ---- the computer opponent (docs/ai-spec.md; sim/ai.hpp). Census fields shared with production / economy
	// (active, control, pop, peasants, scholars, scouts, caras, defense, reg_cities, gather_slots ...) are above.
	Personality pers;                      // +0x6dd4
	std::array<Site, 10> sites{};          // +0x6e34
	std::array<MakeObject, 11> make_list{};  // +0x6ec8
	std::vector<int32_t> mil_trainers;     // +0x6e50: active military trainers (Wall::increment_stats order)
	uint32_t site_mark = 0;                // +0x7e0
	int32_t village_num = 0, village_mine = 0;  // +0x3fc / +0x404 (only Leader::init writes them: always 0)
	int32_t score = 0;                     // +0x18 (Leader::compute_score)
	// The score parts (Leader::compute_*_score @6bc190..6bc5e0): explored +0x1c (always 0), territory +0x20, units
	// +0x24 (attack units also +0x28), buildings +0x2c, economy +0x30, pop +0x34 (always 0), unit upgrades +0x38,
	// research +0x3c, wonders +0x40 (score_combat +0x44 is the last term).
	int32_t score_explored = 0, score_territory = 0, score_units = 0, score_attack_units = 0, score_buildings = 0;
	int32_t score_economy = 0, score_pop = 0, score_upgrades = 0, score_research = 0, score_wonders = 0;
	std::array<int32_t, 6> econ{};         // +0x450: need bits per good (production_ai_setup)
	int32_t worst_good = 0, best_good = 0, shortages = 0;  // +0x4c8..
	std::array<int32_t, 64> reg_unpack_merch{};  // +0x5d4
	int32_t wonder_mod = 0, ground_mod = 0x100, air_mod = 0x100, sea_mod = 0x100, infra_mod = 0x100,
	        defense_mod = 0x100;          // +0x794..+0x7a8 (Leader::init: 0x100, wonder_mod 0)
	int32_t army_high = 0, peasant_high = 0, scholar_high = 0, caravan_high = 0, merchant_high = 0, city_high = 0,
	        village_high = 0, population_high = 0, city_pop_high = 0, resources_controlled = 0;  // +0x82c..
	std::array<int32_t, 6> filled_gather_slots{};  // +0x8bc
	int32_t combat = 0, non_siege = 0, sea_combat = 0, siege = 0, attack = 0, naval = 0, air = 0, missile = 0,
	        transports = 0, fishermen = 0, idle_fishermen = 0, merchants = 0, fighters = 0, bombers = 0, cruise = 0,
	        nuke = 0;                      // +0x944..+0x998
	int32_t wars = 0, allies = 0, active_wars = 0, active_wars_with = 0, free_peasants = 0, xport_peasants = 0,
	        gatherers = 0, home_reg = 0, attacked = 0, full_cities = 0;  // +0x9ac..+0x9d0
	int32_t effective_pop = 0, other_team_terr = 0, min_other_team_terr = 0, my_team_terr = 0;  // +0x9e0..
	int32_t attacked_by = 0, nukes_in_flight = 0, popwin_timer = 0;  // +0xa44, +0xa3c, +0x444
	std::array<uint16_t, 64> strategy{};   // +0xa68
	std::array<uint16_t, 127> reg_active{}, reg_combat{}, reg_attack{};  // +0xae8 / +0xbe6 / +0xd64
	std::array<uint16_t, 64> reg_defense{}, reg_peasants{}, reg_free_peasants{}, reg_xport_peasants{},
	    reg_gatherers{}, reg_gather_slots{}, reg_land{};
	std::array<uint16_t, 63> reg_naval{}, reg_transports{};
	std::array<uint8_t, 64> reg_attacked{}, reg_wars{}, reg_neutrals{}, reg_allies{};  // +0x67f6..
	// Diplomacy AI (ai-spec 10): agendas +0xb4, good_deeds +0xd4, hire_stamp +0x1b4, hire_who +0x1d4, blacken +0x20c,
	// aggression / strong / weak +0x210 / +0x230 / +0x250, dow +0x270, invaders +0x290, broke_alliance +0x2b0,
	// made_peace +0x2d0, got_diplo_message +0x2f0, counteroffer +0x314, tribute_demanded +0x334.
	std::array<int32_t, 8> agendas{}, good_deeds{}, hire_stamp{}, hire_who{}, aggression{}, strong{}, weak{}, dow{},
	    invaders{}, broke_alliance{}, made_peace{}, counteroffer{}, tribute_demanded{};
	int32_t blacken = 0, got_diplo_message = 0;
	int32_t goody_box_resources = 0;  // +0x86c (statistics)

	bool has_tech_raw(int32_t t) const { return has_tech_bit(t); }
	void set_tech_bit(int32_t t, bool on) {
		if (t < 0 || t >= kNumTypes) return;
		const uint8_t b = uint8_t(1u << (t & 7));
		tech[size_t(t >> 3)] = on ? uint8_t(tech[size_t(t >> 3)] | b) : uint8_t(tech[size_t(t >> 3)] & ~b);
	}
	static bool bit_of(const std::array<uint8_t, (kNumTypes + 7) / 8>& m, int32_t t) {
		return t >= 0 && t < kNumTypes && (m[size_t(t >> 3)] >> (t & 7)) & 1;
	}
	static void set_bit(std::array<uint8_t, (kNumTypes + 7) / 8>& m, int32_t t, bool on) {
		if (t < 0 || t >= kNumTypes) return;
		const uint8_t b = uint8_t(1u << (t & 7));
		m[size_t(t >> 3)] = on ? uint8_t(m[size_t(t >> 3)] | b) : uint8_t(m[size_t(t >> 3)] & ~b);
	}
};

// ---------------------------------------------------------------- cities, forts, wonders (production-spec 5.0)

// City (CityData, 0xb8). Records live in Game::cities[who], index = city number (slot allocation 5.0.3).
namespace cityflag {
constexpr uint16_t kValid = 0x1, kUnderAttack = 0x2, kAttacking = 0x4, kEverAttacked = 0x8, kCapital = 0x10,
                   kAlarm = 0x40, kHasTemple = 0x80, kGotCaptured = 0x100, kHasGranary = 0x200, kHasLumber = 0x400,
                   kHasMarket = 0x800, kVeryNearBorder = 0x1000, kCrowded = 0x2000, kOriginalCapital = 0x4000,
                   kWasOrigCapital = 0x8000;
}
struct City {
	uint16_t city_flags = 0;
	int16_t city = 0, o = -1, reg = 0;
	int32_t x = 0, y = 0;
	int32_t attack_stamp = 0, raid_stamp = 0, reduce_stamp = 0, capture_stamp = 0, assimilation_timer = 0;
	int32_t capture_strength = 0;
	std::array<int32_t, 8> traded_with{};
	int16_t scouted = 0, in_port = 0, peasant_dist = 0, trade_val = 0, conquest_node = -1;
	uint8_t granary = 0, lumber_mill = 0, smelter = 0, refinery = 0;
	uint8_t free = 0, busy = 0, gatherers = 0, pop = 0;
	int8_t who = 0, race = 0, founder = -1;
	uint8_t plundered = 0, ocean = 0, land = 9, filled = 1, bordering = 0, ocean_filled = 0, dock_tile = 0;
	uint8_t was_capital_flags = 0;
	std::array<uint8_t, 3> space{};  // +0x69: free building squares of size 2..4 (AI census)
	std::array<uint8_t, 6> ter{};
	std::vector<std::array<int16_t, 2>> vans;  // CaravanLink {cara, who} (Array, capacity 10)
	std::string name;           // from the file, else City::generate_name (cities.cpp); not walked
	bool valid() const { return (city_flags & cityflag::kValid) != 0; }
};
struct Fort {
	int16_t fort = 0, o = -1, reg = 0;
	uint8_t fort_flags = 0;  // 1 VALID
	int8_t who = 0;
};
struct Wonder {
	int16_t wonder = 0, o = -1;
	int32_t stamp = 0, timer = 0;
	uint8_t wonder_flags = 0;  // 1 VALID
	int8_t who = 0;
};
// A placed mountain range as MountainsData keeps it (mountain_locs / mountain_types / ranges): the stamp's wcoord,
// the range's solid wcoords (offsets from it; find_nearest, gather_size) and mountain tcoords (offsets from 4 * the
// wcoord; find_gather_tcoords), and the range's tcoord count (mount_tx, gather_size's size class).
struct PlacedRange {
	int32_t wx = 0, wy = 0, range = 0;
	std::vector<std::array<int32_t, 2>> solid, tiles;
	int32_t tcoord_count = 0;
};

// UnbuiltCities / UnbuiltForts / UnbuiltWonders entries {o, who} (append order = creation order).
struct Unbuilt {
	int16_t o = -1;
	int8_t who = 0;
};

// The GameInfo (lobby) settings the simulation reads so far: teams for the starting diplomacy (Leader::init).
struct GameInfo {
	uint8_t team_style = 0;  // Game::teams_locked: locked unless 0, 8 or 11
	// rules.xml revealmaps: 0 No Ally LOS, 1 Normal, 2 Explored, 3 All Visible (3 also starts every treaty set).
	uint8_t reveal_map = 1;
	uint8_t rush_rules = 0;  // peace until this age (war_allowed, ai.hpp; the end-of-rush war declarations: game.cpp)
	uint8_t starting_town = 1;       // 0: nomad start (citizens' LOS bonus, has_tribe_bonus)
	uint8_t starting_resources = 0;  // the frame-0 ally share of explored areas needs this or reveal_map != 0
	uint8_t game_rules = 0;          // 8: team-0 starting cities share their explored area with everyone
	uint32_t flags = 0;              // GameInfo.flags: 4 = no tribe bonuses
	// Global fallback difficulty; explicit per-player choices take precedence (0 = easiest).
	uint8_t difficulty = 2;
	std::array<int8_t, 8> start_order{0, 1, 2, 3, 4, 5, 6, 7};
	std::array<int8_t, 8> player_difficulty{-1, -1, -1, -1, -1, -1, -1, -1};
	std::array<int8_t, 8> team{-1, -1, -1, -1, -1, -1, -1, -1};  // GameInfo.player[get_player(who)].team, -1 none
	// Production settings (production-spec 2, 7): the tech span TypeData::get_preq reads live, the research price /
	// speed setting (rules "techcost", 3 = standard), victory / elimination modes, pop limit index, players and
	// nations for the research speed-ups. From the scenario header when loading a scenario (Game::load).
	int32_t starting_technology = 0, starting_technology2 = 0, ending_technology = 7;
	uint8_t tech_cost = 3, victory = 0, elimination = 0, pop_limit = 5, starting_resources2 = 0;
	int32_t num_players = 2, num_nations = 2;
	// Number of starting camps: distinct teams plus independent nations.
	int32_t num_sides = 2;
	// AI settings (ai-spec 0, 14): the map style (scenario header 0xd8), the lobby player flags (GameInfo.player[p].flags:
	// 0x1000 rusher, 0x2000 boomer; none in scenarios), the wonder-victory setting index.
	uint8_t map_style = 0, wonderwin = 0;
	// Victory settings indexes into the rules lists (scenario header 0x100..0x110): score_goal (scores), time_limit
	// (time_limits; 8+ = custom), popwin (popwins), econwin (econwins); chairs (chairs, lobby only).
	uint8_t score_goal = 0, time_limit = 0, popwin = 0, econwin = 0, chairs = 0;
	uint8_t cannon_times = 0;  // rules cannon_times index (lobby only; 0 None)
	std::array<uint32_t, 8> player_flags{};
	GameSetup setup() const {
		GameSetup s;
		s.starting_technology = starting_technology;
		s.starting_technology2 = starting_technology2;
		s.ending_technology = ending_technology;
		s.game_rules = game_rules;
		s.flag8 = (flags & 8) != 0;
		return s;
	}
};

constexpr int kNumLeaders = 10;
constexpr int kGaiaWho = 9;  // leader slot of gaia (animals, birds, herds)
constexpr int32_t kUnitLimit = 2000, kBuildBase = 2000, kBuildLimit = 3000;

// Objects (objects.obj): per-leader slot lists. Units use o in [0, unit_mark), buildings [2000, build_mark).
struct ObjectList {
	std::vector<std::unique_ptr<Unit>> units;    // index o
	std::vector<std::unique_ptr<Build>> builds;  // index o - 2000
	int32_t unit_mark = 0, build_mark = kBuildBase;
	uint16_t obj_ctr = 0;  // uid counter (u16, wraps)
};

// GameDaemon state used by movement.
struct GameDaemon {
	int32_t busy = 0;  // set to 4 by every fog refresh (update_all_seen), decremented every frame
	std::array<int32_t, 8> repaths{};  // per-player path-request throttle (halved every frame)
};

// The market (Game +0x564..; docs/economy-spec.md 5.1): per good (Food, Timber, Wealth, Knowledge, Metal, Oil) the
// supply/demand level and the drifting price offset. Setup::build_game's values.
struct Market {
	int32_t tick = 0;
	std::array<int32_t, 6> level{50, 50, 50, 50, 50, 50};  // market[]: the base price
	std::array<int32_t, 6> flux{15, 15, 15, 15, 15, 15};   // market_flux[]
	std::array<int32_t, 6> next_flux{15, 15, 15, 15, 15, 15};
	std::array<int32_t, 6> delta_flux{};
	std::array<int32_t, 6> flux_length{1, 1, 1, 1, 1, 1};
};

// A wheat farm or animal pen (FarmStruct, farms.obj; docs/farms-spec.md section 2, 3.3): the simulation part (growth
// cells, type). Farms::add gives a farm building its slot (Build.fort union = farm index).
struct FarmRec {
	int32_t who = -1, o = -1;
	bool valid = false;
	uint8_t farm_type = 0;  // +0xbd: 0 wheat, 1 animal pen (bit 4: ambience sound; presentation)
	std::array<std::array<float, 4>, 4> percent{};  // [x][y] growth 0..1
	std::array<std::array<uint8_t, 4>, 4> status{};  // [x][y] 0 bare, 1 growing, 2 ripe, 3 harvested
};

// A land caravan's route record (Caravan, 0x50; economy-spec 6.1, 6.4): the cities, the road (Stack<PathData>
// +0x10, top = the end nearest the caravan) and the time-sliced road search (making_road +0x20, reset_road +0x24, the
// search trees +0x28..+0x30, dir0 +0x34, goal +0x38 / +0x3c, expansions +0x40; movement-spec 12.2).
struct CaravanRec {
	int16_t city2 = -1, whom = -1, city3 = -1, whose = -1, cara = -1, o = -1;
	uint8_t caravan_flags = 0;  // 1 in use, 2 route assigned, 4 a round trip completed
	int8_t who = -1;
	std::vector<PathData> road;
	int32_t making_road = 0, reset_road = 0;
	std::unique_ptr<SavedSearch, SavedSearchDel> search;
	int32_t road_dir = 0, road_gx = 0, road_gy = 0, road_count = 0;
};

// An active spell on a caster (ActiveSpell, 12 bytes; Caster's Array<ActiveSpell>): type, start frame, end frame.
struct ActiveSpell {
	int32_t type = -1, start = 0, frame = 0;
};
// A hero's record (Hero = Caster + HeroData, 0x30; heroes-spec 1): the unit o, its leader, the in-use flag (+0x28 bit 1)
// and the spells running on it.
struct HeroRec {
	int16_t hero = -1, o = -1;  // +0x24 slot, +0x26 unit
	uint8_t flags = 0;          // +0x28: 1 in use
	int8_t who = -1;            // +0x29
	std::vector<ActiveSpell> spells;
};

// A supply wagon's record (Supply = SupplyData, 0x10): slot +0, unit o +2, in-use flag +4 bit 1, leader +5.
struct SupplyRec {
	int16_t slot = -1, o = -1;
	uint8_t flags = 0;
	int8_t who = -1;
};

// Terrain heights for z (TerrainOut height grid, (4xs+1) x (4ys+1) floats).
struct Heights {
	int32_t vxs = 0, vys = 0;
	std::vector<float> h;
	float at(int32_t tx, int32_t ty) const { return h[size_t(ty) * size_t(vxs) + size_t(tx)]; }
};

// A notable simulation event for tools (ron-sim, ronmap): city captures, defeats, victories. Written by the capture /
// victory code (sim/capture.hpp) and never read by the simulation (not walked, not in any digest). kind: 1 city
// captured (who = new owner, other = old owner, o / o2 = old / new city object, value = new city index, goods = plunder
// paid to the captor, goods2 = to the victim, n_* = buildings / units handled), 2 leader defeated (who, other = the
// conqueror or -1, value = defeat type), 3 victory (who, value = victory type), 4 game over, 5 capital lost (who, other =
// holder), 6 capital recaptured (who), 7 building captured (who = new owner, other = old owner, o / o2), 8 tech gained with
// notification (Leader::gain_tech param_4: who, value = the type; the front end turns it into MessageWin lines), 9 attack
// warning (Object::do_damage stamps: who = victim, other = attacker, value = translated string index 2684..2691,
// x / y = the target's position, city = the victim's city index or -1), 10 leaders met (LeaderOut::say_meet: who met other),
// 11 diplomacy changed (Leader::set_diplo: who, other, value = new state 0 war / 1 peace / 2 alliance, o = old state),
// 12 a team mate follows a diplomacy change (Leader::ally_diplo: who, other, value = new state), 13 exploration
// (Unit::explore_goody: who, value = good, o = amount, x / y), 14 attrition warning (Unit::suffer_attrition: who,
// value = translated string offset), 15 planes crash without a landing place (Unit::check_fuel: who), 16 city
// assimilated (City::assimilate: who, value = city), 17 city grew (City::check_upgrade: who, value = city, o = the new
// city type), 18 caravan arrival (City::new_caravan: who, value = city, o = amount, o2 = good), 19 order feedback
// (MessageWin::add_feedback / add_message in RED + S_INVALID_ORDER for the console player: who, value = translated
// string offset, x / y = the order's point or -1), 22 building notice (Build::activate: who, value = 1 city founded /
// 2 capital moved / 3 wonder finished / 4 wonder captured / 5 wonder abandoned (who = the loser) / 6 capital timer
// stopped, o = the type, city, x / y), 23 unit(s) created (Build::train: who, value = the type, x / y), 24 production
// limit, once a game per leader (Build::do_queue: who, value = 0 population / 1 caravans, o = 1 when the pop cap is
// under the game's limit, x / y), 25 nuclear weapons research started (Build::do_queue: who), 28 city alarm sound
// (Group::action_alarm, once per command: who, value = 1 S_SOUND_ALARM / 0 S_ALL_CLEAR, played for the console player),
// 29 any other MessageWin line (game_message below), 45 CtW wonder powers (Leader::gain_tech: who reached
// ctw_wonder_min_civics with campaign wonders; do_notice "wonder_notice" with 0xb338, for the console leader), 46 CtW
// hero out of the battle (Unit::close: who, value = the type, o, x / y; a popup 0x11e68 for the console leader),
// 47 Achieve::add_event for the events no other kind carries (who, value = AchieveEventType: 0 battle victory /
// 1 battle defeat (Leader::process_event_frame), 7 nuke explosion (Ammo::do_damage), 8 timer start / 9 timer stop
// (GameDaemon::process_victory: wonder and territory victory clocks)).
struct GameEvent {
	int32_t frame = 0, kind = 0, who = -1, other = -1, o = -1, o2 = -1, value = 0;
	int32_t x = -1, y = -1, city = -1;
	std::array<int32_t, 6> goods{}, goods2{};
	int32_t n_swapped = 0, n_closed = 0, n_disbanded = 0, n_units = 0;
	std::string text;  // 41 chat, 29 the sound, 42 the ping path (i32 pairs)
	std::string arg;   // 29: a string parameter (the string's first $NAME0), "" none
	int32_t duration = 0;  // 29: MessageWin::add_message's duration argument (0 standard, < -1 (1 - d) / 2 lengths)
	// 29: 0 a message line, 1 a feedback line (MessageWin::add_feedback; colour 0 = RED), 2 a text bubble only (at x / y),
	// 3 a message line and its text bubble.
	int32_t style = 0;
};

// ---------------------------------------------------------------- the game

class ScriptHost;  // sim/script_host.hpp
class CtwGame;     // sim/ctw_game.hpp

class Game {
public:
	Game();
	~Game();
	Game(const Game&) = delete;
	Game& operator=(const Game&) = delete;

	// ---- static data
	const Rules* rules = nullptr;
	// The rules tables the scenario builtins rewrite (set_type_build_time, disable_type, set_object_type_max_health,
	// ...: the original writes the global types.list, which the next game reloads). The first write copies *rules into
	// own_rules, repoints `rules` and every object's ptype at the copy, so a shared Rules stays pristine.
	std::unique_ptr<Rules> own_rules;
	const Rules* base_rules = nullptr;  // the tables as loaded (enable_type restores from them: GameAccess::typesbak)
	Rules& mut_rules();
	GameInfo info;  // set before load()
	// Art data for the guy animation clock (sim/anims.hpp; sim/anim_assets.hpp builds it from the install). Null:
	// no art (every animation absent, 3 frames long, looping approximated by category); the original cannot run
	// without it ("No Animation Packet"), so bit-exact runs need a source.
	const AnimSource* anims = nullptr;

	// ---- simulation state
	World world;
	// World +0x84 / +0x90 / +0xac: the map makers' starting locations (wcoords, World::add_starting_location), read by
	// get_starting_loc_x / _y. Set at load (random maps) or by the CtW battle (custom maps); never changed after.
	std::vector<std::array<int32_t, 2>> start_locs;
	std::string tileset_name;  // tilesets.cur_tileset->name (get_tileset)
	Regions regions;
	Heights heights;
	// Bumped when the heights change (terraforming): a change counter for renderers, not simulation state.
	uint32_t heights_changes = 0;
	Random rng;  // game_random
	int32_t frame = 0, tick = 0;
	uint32_t seed = 0;  // GameInfo.seed (GameAccessConst::gamec->info.seed; bird graphics pieces use it)
	std::array<Leader, kNumLeaders> leaders{};
	std::array<ObjectList, kNumLeaders> objects{};
	GameDaemon daemon;
	Market market;
	Groups groups;
	std::array<FormData, kNumForms> forms{};  // the global `forms` (Forms), scratch of Group::compute_form
	PathFinder pathfinder;
	int32_t total_units = 0;  // GameData.total_units: units of leaders 0..8 (Unit::init ++, Unit::close --)
	// Function statics of Group::action_move_near: the shared group path `grouppath` (its length is reset on every
	// call) and `cols` (a SimpleArray<int> resized to the group size and never written; see groups.cpp).
	std::vector<PathData> grouppath;
	std::vector<int32_t> group_cols;
	// Combat (combat-spec 4.7, 6.3): the Ammo pool (200 slots at start, grows), its running graph_index counter
	// (Objects +0x1f8), the 100 corpse slots, and per unit type the projectile piece decided by the art at load
	// (UnitTypeData.fire_proj: -1 = fires from animation release events (the original's 0), >= 0 = ammo piece
	// fired directly by fight; see combat.cpp init_combat_data).
	std::vector<Ammo> ammo;
	int32_t ammo_counter = 0;
	std::array<DeathObj, 100> deaths{};
	std::vector<int32_t> fire_proj;
	// The temporary ptype.max_range swap of do_attack / cavarch_fight for MELEE_AND_RANGED types (the original
	// writes the shared type; here every combat range read goes through raw_max_range(), which applies it).
	int32_t range_swap_type = -1, range_swap_value = 0;
	int32_t local_play = 0;  // console.play / the local leader (seat-local; never feeds the simulation)
	bool editor = false;     // semaphore byte1 & 8
	bool scripted_rules = false;  // semaphore byte1 & 0x10 (scenario scripts: reveal points, scripted ally masks)
	bool ctw = false;             // semaphore byte2 & 2 (Conquer the World)
	CtwGame* ctw_campaign = nullptr;  // GameAccess::conquest_game: the campaign of a CtW battle (sim/ctw_tactical.hpp)
	bool multiplayer = false;     // semaphore byte0 & 4
	bool field_battle = false;    // semaphore byte2 & 0x10 (field_battle_enable)
	int32_t ai_speed = 1;         // GameAccess::ai_speed (strategy cadence 200 / ai_speed)
	// The BigHugeScript run time of this game (sim/script_host.hpp): scenario, general powers and AI production scripts.
	// Null: no scripts (Game::do_frame skips the script steps); created by script_host_load.
	std::unique_ptr<ScriptHost> scripts;

	// ---- goods, items and fog state outside the grids (sim/fog.hpp; docs/fog-spec.md)
	std::vector<GoodObj> goods, items;  // global arrays in creation order (Objects::init_good / init_item)
	int32_t good_mark = 0;              // Objects +0x154: highest good index + 1
	std::vector<HerdRec> herds;         // Herds (Herds::init_herd slots; sim/animals.cpp)
	uint32_t everyone_mask = 0;         // Game.everyone_mask: bit of every scenario leader
	struct RevealPoint {
		int32_t tx = 0, ty = 0, radius = 0;  // tcoords
	};
	std::array<uint8_t, 8> scen_ally_mask{};                  // ScenarioData::ally_mask (add_visibility)
	// ScenarioData::diplomacy_setting (Leader::diplomacy: 1 no AI diplomacy, 2 accept, 3 refuse). TODO(script): the
	// scenario natives that set it are not ported (always 0).
	std::array<uint8_t, 8> scen_diplomacy_setting{};
	std::array<std::vector<RevealPoint>, 8> reveal_points{};  // ScenarioData::reveal_points (add_reveal_point)

	// ---- production state (docs/production-spec.md section 11)
	std::array<std::vector<City>, 8> cities{};    // cities.lists[who]
	std::array<std::vector<Fort>, 8> forts{};     // forts.lists[who]
	std::array<std::vector<Wonder>, 8> wonder_records{};  // wonders.lists[who]
	std::array<std::vector<Unbuilt>, 8> unbuilt_cities{}, unbuilt_forts{}, unbuilt_wonders{};
	std::array<int32_t, 17> wonders{};  // Game +0x618: bit 0 = wonder type 526 + i has been completed by someone
	int32_t terra_cotta_total = 0, world_pop = 0, world_cities = 0;
	std::array<int32_t, 6> starting{};  // Game +0x600: starting resources per good (Game::init_starting_resources)
	// ---- economy (sim/economy.hpp)
	std::vector<FarmRec> farms;                     // Farms (FarmStruct list; slot = Build.fort of a FARM)
	std::vector<uint8_t> hold_doobers;              // Doober hold slots in use (Doober::add_hold_doober indices)
	int32_t world_total_land = 0;                   // World +0x78 land_size (World::analyze_map: land regions' sizes)
	// ScenarioData::buildings_gather: scenario buildings and cities produce (buildings_gather_disable / _enable;
	// ScenarioFuncSet::init sets it).
	bool buildings_gather = true;
	bool scen_plunder = true;  // ScenarioData::plunder (plunder_disable / _enable; off = no plunder in scenarios)
	std::array<std::vector<CaravanRec>, 8> caravans{};  // caravans.lists[who]
	std::array<std::vector<HeroRec>, 8> heroes{};       // heroes.lists[who] (sim/heroes.hpp)
	std::array<std::vector<SupplyRec>, 8> supplies{};   // supplies.lists[who] (sim/heroes.hpp)
	// specials.lists[who] (Special = Caster + SpecialData, the HeroRec layout; Specials::init gives 40 slots).
	std::array<std::vector<HeroRec>, 8> specials{};
	int32_t queue_fail = 0;             // BuildData::queue_fail (static, walked)
	int32_t check_borders_budget = 0;   // GameDaemon.borders (per-frame territory budget counter)
	int32_t world_seed = 0;             // WorldData.seed (scenario header h[0x38]; City::generate_name)
	int32_t armageddon = 0;             // Game.armageddon (nukes left before Armageddon; ARMAGEDDON_BONUS -2)
	// Game over (semaphore byte0 & 0x40, set by Game::check_victory): TurnControl stops stepping the simulation, so
	// Game::do_frame returns at once. victory_checked = semaphore byte2 & 0x40. musical_chairs = Game.musical_chairs
	// (frame of the last defeat / chairs elimination). docs/capture-spec.md 7.
	bool game_over = false, victory_checked = false;
	// TurnControl cannon time (start_cannon_time @956500 / check_cannon_time @9579e0): the leader who started the
	// running one (-1 none) and its frame. The game speed it forces is the front end's (events 43 / 44).
	int32_t cannon_time_who = -1, cannon_time_stamp = 0;
	// GameInfo.player[].synced_* (CommandPackage::process_player_speed), per leader: zoomed-in frames, zoomed-out
	// frames, clicks, hotkeys, minimap clicks, main map clicks, groups formed, groups activated (AchieveWin tab 6).
	std::array<std::array<int32_t, 8>, kNumLeaders> player_speed{};
	int32_t musical_chairs = 0;
	std::vector<NukeBlast> nukes;   // nuclear blasts in progress (sim/nuke.hpp)
	std::vector<GameEvent> events;  // tool log (see GameEvent); not simulation state
	// GameInfo player flags 0x800 / 0x400 as presentation flags: the once-a-game population / caravan limit lines (event 24).
	uint8_t pop_warned = 0, caravan_warned = 0;
	uint8_t attrition_warned = 0;   // Leader +0x1f8 as a presentation flag: the once-a-game attrition warning (event 14)
	// Presentation-only message stamps (frames; read only to throttle event 29 lines, never by the simulation):
	// Leader +0x1f4 territory attrition warning; GameInfo player pop_cap_frame (the population limit line).
	std::array<int32_t, 8> attrition_warn_frame{}, pop_cap_frame{};
	std::vector<PlacedRange> mountains; // MountainsData (placed ranges, scenario order)
	// ---- the computer opponent (sim/ai.hpp)
	std::array<std::array<Army, 16>, 8> armies{};  // Armies.lists[who]: 16 slots per player (Armies::init)
	int32_t armies_find_dist = 0;                  // ArmiesData::find_dist @cb4bac (walked global)
	// ObjectsData +0x1fc find_dist / +0x200 find_who: outputs of the ObjectsData::find_* searches that the AI reads
	// back (written by the sim/ai.hpp finders; the movement searches do not model them).
	mutable int32_t find_dist = 99999999, find_who = -1;
	bool ai_off = false;  // *GameAccess::ai_off (cheat toggle)
	// True while Game::load creates the scenario's objects: the world loader has already applied the buildings'
	// grid effects (start_me, mask_me, fog marks), so Build::init / Build::start skip them.
	bool scenario_loading = false;
	// Game::is_scenario @43ec70 (semaphore byte1 & 0x10 or byte2 & 2, i.e. scripted rules or Conquer the World; set by
	// Game::load). Free units and resource bonuses of Build::activate apply only outside it, or with ScenarioData's
	// building_unit_bonus / building_resource_bonus (ScenarioFuncSet::init / close set both to 1; the
	// building_*_bonus_disable builtins clear them).
	bool scenario_mode = false;
	bool building_unit_bonus = true, building_resource_bonus = true;
	// The rest of ScenarioData's script state (sim/scenario_data.hpp).
	ScenarioData scen;

	// ---- loading
	// Builds the world grid from the scenario (docs/world-spec.md section 3), the leaders, and every unit through
	// Objects::init_unit with the file's slot (game_random := seed before the objects, as ScenarioEditor::init_terrain).
	// Throws std::runtime_error on errors. `seed` = GameInfo.seed (also used for the terrain-load draws, see
	// docs/sim-implementation.md).
	void load(const GameFiles& files, const Scenario& s, const Rules& rules, uint32_t seed);

	// ---- the frame (docs/frame-spec.md section 3). Commands for this frame must have been executed already.
	void do_frame();

	// ---- objects (objects.cpp)
	Unit* unit(int32_t who, int32_t o);              // null if the slot was never allocated
	const Unit* unit(int32_t who, int32_t o) const;
	Build* build(int32_t who, int32_t o);            // o in [2000, 3000)
	const Build* build(int32_t who, int32_t o) const;
	Object* object(int32_t who, int32_t o);          // unit or building by slot
	const Object* object(int32_t who, int32_t o) const;
	Unit* alive_unit(int32_t who, int32_t o);        // null unless allocated and VALID
	const Type& type(int32_t t) const { return rules->types[size_t(t)]; }
	// rnd(n) = n <= 1 ? 0 (no draw) : game_random.get(0, 0xffff) % n  (GameAccess::rnd)
	int32_t rnd(int32_t n);
	// game_random.get(0, 0xffff) % n with a draw even for n == 1 (the movement call sites draw unconditionally).
	int32_t rnd_draw(int32_t n) { return rng.get(0, 0xffff) % n; }
};

// ---------------------------------------------------------------- objects.cpp

// Objects::find_free @65ad60.
int32_t find_free(Game& g, int32_t who, int32_t base, int32_t limit, int32_t forced);
// Objects::init_unit @65e0c0: creates type.uber_size units (1 when forced) as an o_up/o_down chain. Returns the
// captain's o, or -1.
int32_t init_unit(Game& g, int32_t who, int32_t type, int32_t x, int32_t y, int32_t forced_o = -1, int32_t o_up = -1,
                  int32_t o_down = -1);
// Buildings: Objects::init_build / Build::activate are production's (sim/production.hpp: init_build_site,
// build_activate_full).
// The counted-unit test of Unit::set_type / Unit::close / Objects::init_unit (production-spec 6.8.1, 6.10).
bool unit_counted_type(const Game& g, const Unit& u);  // control_cost, FIGHTERBOMBER or a government hero
bool unit_counted(const Game& g, const Unit& u);       // ... and not a decoy
// Unit::init @612100.
void unit_init(Game& g, Unit& u, int32_t who, int32_t type, int32_t o, int32_t x, int32_t y);
// Object::die @647080 -> Unit::close @60ee50 -> Object::close @647160 (dt = death type).
void unit_die(Game& g, Unit& u, int32_t dt);
// Object::add_to_world @64d8c0 / remove_from_world @647970: link in the wcoord list (head insertion) and stamp /
// clear the CollBlock footprint of every guy [0, guy_mark).
void add_to_world(Game& g, Object& ob);
void remove_from_world(Game& g, Object& ob);
// Objects::process_all @65dce0 and Objects::inc_time @65db70.
void objects_process_all(Game& g);
void objects_inc_time(Game& g);
// Unit::process @610bc0.
void unit_process(Game& g, Unit& u);
// Types: ObjectTypeData::is (non-strict / strict) on a unit.
bool unit_is(const Game& g, const Unit& u, int32_t t, bool strict = false);
// Transports (objects.cpp): TransportType, the leader level, and Leader::check_transport.
constexpr int32_t kTransportScout = 1, kTransportMilitary = 2, kTransportCivilian = 3;
int32_t unit_transport_type(const Unit& u);
bool unit_can_ever_transport(const Game& g, const Unit& u);
int32_t leader_transport_level(const Leader& l);
void unit_init_transport(const Game& g, Unit& u);
void leader_check_transport(Game& g, int32_t who);
// UnitData::can_transport @0046f960
bool unit_can_transport(const Unit& u);
// UnitData::invalid_loc @607c30 for this unit (builds the passability Mover: top path flag 4 forces transp).
int32_t unit_invalid_loc(const Game& g, const Unit& u, int32_t tx, int32_t ty, bool wlevel, bool fog, bool bldg,
                         bool transp, bool p7);
// UnitData::needs_transport @609920: 0 same tile or medium, 2 land -> water, 1 water -> land.
int32_t needs_transport(const Game& g, int32_t tx1, int32_t ty1, int32_t tx2, int32_t ty2);
// The unit-type predicates the movement code tests (UnitData::is_plane, is_helicopter, ...).
bool unit_is_air(const Unit& u);         // ptype.domain == 2
bool unit_is_helicopter(const Unit& u);  // unit_flags 'f' (0x20)
bool unit_is_modern_infantry(const Game& g, const Unit& u);

// ---- game.cpp: diplomacy (fog of war queries such as was_seen are in sim/fog.hpp; territory is not simulated yet).
// LeaderData::is_ally @6edb50 (self, or both sides at 2) and LeaderData::is_enemy @6ebaa0 (not self, either side at
// 0), on the diplos table loaded from the scenario (chunk 41) over Leader::init's defaults.
bool is_ally(const Game& g, int32_t a, int32_t b);
bool is_enemy(const Game& g, int32_t a, int32_t b);
// Event 19: an order's RED feedback line for player `who` (translated string offset `str`), shown by the front end
// with S_INVALID_ORDER when `who` is the local player.
inline void order_feedback(Game& g, int32_t who, int32_t str, int32_t x = -1, int32_t y = -1) {
	GameEvent e;
	e.frame = g.frame, e.kind = 19, e.who = who, e.value = str, e.x = x, e.y = y;
	g.events.push_back(e);
}
// Event 29: a MessageWin line for player `who` (shown only when `who` is the local player; -1 every player): value = translated string
// offset, o = colour as ARGB (0: a RED MessageWin::add_feedback line instead of an add_message one), text = the
// SoundGlobal sound without its S_ prefix ("" none), x / y = located (minimap ping, ANNOUNCE_CIRCLE) or -1, other /
// o2 / city = the string's parameters (the front end substitutes them per string offset).
inline GameEvent& game_message(Game& g, int32_t who, int32_t str, uint32_t color, const char* sound, int32_t x = -1,
                               int32_t y = -1, int32_t p1 = -1, int32_t p2 = -1, int32_t p3 = -1) {
	GameEvent e;
	e.frame = g.frame, e.kind = 29, e.who = who, e.value = str, e.o = int32_t(color), e.x = x, e.y = y;
	e.other = p1, e.o2 = p2, e.city = p3;
	e.text = sound ? sound : "";
	if (color == 0) e.style = 1;
	g.events.push_back(e);
	return g.events.back();
}
// Colours: kMsgFeedback (0) a RED feedback line, kMsgNeon (1) the leader's team neon, kMsgText (2) the text colour
// of the leader in `other` (p1), else ARGB.
// Pseudo string offsets of event 29 / 19 resolved by the front end: Game::say_no_war @592b00 (0x5f00 peace timer, 0x5f14
// never, 0x5f28 "until $AGE" by rush_rules) and Console::tell_no_war @7cb6e0 (say_no_war before war is allowed, else
// 0x35ac "declare war first, Diplomacy ($HOTKEY0)" / 0x35c0 without a hotkey).
constexpr int32_t kMsgSayNoWar = -3, kMsgTellNoWar = -4;
constexpr uint32_t kMsgWhite = 0xFFFFFFFF, kMsgRed = 0xFFFF0000, kMsgYellow = 0xFFFFFF00, kMsgFeedback = 0, kMsgNeon = 1,
                   kMsgText = 2;
// A presentation event (see GameEvent) with the common fields.
inline void game_notice(Game& g, int32_t kind, int32_t who, int32_t value, int32_t o = -1, int32_t x = -1, int32_t y = -1,
                        int32_t city = -1) {
	GameEvent e;
	e.frame = g.frame, e.kind = kind, e.who = who, e.value = value, e.o = o, e.x = x, e.y = y, e.city = city;
	g.events.push_back(e);
}
// LeaderData::is_team @6ebd30 as Leader::init calls it (frame 0): self, or the same lobby team 0..3.
bool is_team(const Game& g, int32_t a, int32_t b);

}  // namespace ron::sim
