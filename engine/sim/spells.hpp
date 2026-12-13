#pragma once
// Spells (docs/heroes-spec.md section 2): the SPELL command (Group::action_spell), the CAST_SPELL order
// (Unit::add_cast_order, Unit::do_cast), SpellType::cast for the casts ported so far (generals: ambush, forced
// march, restock supplies), the running spells on heroes (Caster::process_spells) and casters' mana.
#include <cstdint>

#include "sim/objects.hpp"

namespace ron::sim {

class Game;
struct Group;

namespace spell {
constexpr int32_t kPilfer = 0x276, kCounterintel = 0x277, kInformer = 0x27f, kSabotage = 0x280, kSniper = 0x281;
constexpr int32_t kBribe = 0x275, kAmbush = 0x27b, kMarch = 0x27c, kEntrench = 0x27d, kSupplies = 0x27e,
                  kDecoy = 0x27a;
// SpellTypeData::spell_flags (craftrules FLAGS letters, a = bit 0).
constexpr uint32_t kResearched = 0x1, kTargetMask = 0xe, kNoCancel = 0x40, kAsGroup = 0x1000;
constexpr int32_t kPack = 0x28b, kUnpack = 0x28c;  // PACK 651 / UNPACK 652; PACK2..4 / UNPACK2..4 follow in pairs
}  // namespace spell

// TypeData::is_pack @470540 / is_unpack @470510.
inline bool spell_is_pack(int32_t t) { return t == 0x28b || t == 0x28d || t == 0x28f || t == 0x291; }
inline bool spell_is_unpack(int32_t t) { return t == 0x28c || t == 0x28e || t == 0x290 || t == 0x292; }
// UnitData::is_unpacking @60a4b0, is_packing_or_unpacking @60a410 (fog.cpp, with is_packing).
bool unit_is_packing(const Unit& u);
bool unit_is_unpacking(const Unit& u);
bool unit_is_packing_or_unpacking(const Unit& u);
bool unit_is_entering_or_exiting(const Unit& u);  // UnitData::is_entering_or_exiting @60a6f0
// UnitData::get_packer_stance @610970: the unit's stance when its type has the packer stance (0 AUTO, 1 NEVER),
// else PACKER_NEVER.
int32_t unit_packer_stance(const Unit& u);

int32_t unit_mana(const Game& g, const Unit& u);       // UnitData::mana @609a50
int32_t unit_mana_left(const Game& g, const Unit& u);  // UnitData::mana_left @609a30
bool unit_is_casting(const Unit& u, int32_t t);        // UnitData::is_casting @60a530
int32_t spy_upgrade(const Game& g, int32_t who);  // LeaderData::get_spy_upgrade @6e1090 (0..3)
bool leader_has_spell(const Game& g, int32_t who, int32_t t);  // LeaderData::has_spell @6e0bc0
// SpellTypeData::is_castable @675bc0: 0 no, 2 not here, 3 yes (only the cases of the ported casts are decoded).
int32_t spell_is_castable(const Game& g, int32_t t, int32_t o, int32_t who, bool queued);
// SpellTypeData::get_range @676a80 (world units; 0 = no range) for caster leader `who` on target (ox, whom).
int32_t spell_get_range(const Game& g, int32_t t, int32_t who, int32_t ox, int32_t whom);
// SpellTypeData::is_valid_target @6763c0 (caster leader `who`, target object (ox, whom)); *why gets the reason code.
bool spell_is_valid_target(const Game& g, int32_t t, int32_t who, int32_t ox, int32_t whom, int32_t* why = nullptr);
int32_t spell_job_time(const Game& g, int32_t t, int32_t o, int32_t who);  // SpellTypeData::get_job_time @675800

// Unit::add_cast_order @5e4a60.
Order* add_cast_order(Game& g, Unit& u, int32_t ox, int32_t whom, int32_t x, int32_t y, int32_t t, QueuePos q,
                      bool expl);
int32_t do_cast(Game& g, Unit& u, Order& o);  // Unit::do_cast @5ebfe0
void unpay_cast_costs(Game& g, int32_t t, int32_t o, int32_t who);  // SpellType::unpay_cast_costs @676ff0
void spell_cast(Game& g, int32_t t, int32_t o, int32_t who, int32_t x, int32_t y);
// SpellType::cast_pack @670be0 / cast_unpack @6709c0 on a valid map unit (no castable test: the scenario loader).
void cast_pack_unpack(Game& g, Unit& u, bool pack);  // SpellType::cast @676ce0
// Group::action_spell @6fe1a0: spells (self-targeted and targeted), the TRANSPORT branch, and an aircraft unit type
// (carriers queue fighter-bombers, air.cpp).
void group_action_spell(Game& g, Group& gr, int32_t t, int32_t ox, int32_t whom, int32_t x, int32_t y);
void group_action_stop_spell(Game& g, Group& gr);  // Group::action_stop_spell @6fd7a0 (STOP_SPELL, opcode 29)

// Caster::process_spells @739ad0 on hero slot `slot` of `who` (all: end every spell, as close_hero does).
void caster_process_spells(Game& g, int32_t who, int32_t slot, bool all);
void leader_verify_spell_flags(Game& g, int32_t who);  // Leader::verify_spell_flags @6ce190
// Unit::process's caster part: running spells, then mana regeneration.
void unit_process_caster(Game& g, Unit& u);

// SpellType::cast_civilian @6704a0 (militia back to citizen).
void cast_civilian(Game& g, int32_t o, int32_t who);
void cast_retype(Game& g, Unit& u, int32_t base, int32_t form);  // to arms / immortals
void build_spell_cast(Game& g, Build& b, int32_t t);  // SpellType::cast for a building caster (Build::finished)

}  // namespace ron::sim
