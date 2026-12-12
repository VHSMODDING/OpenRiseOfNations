#pragma once
// Heroes (docs/heroes-spec.md): the per-leader Heroes list (Heroes::init_hero / close_hero), the aura radius
// (HeroData::get_radius) and the range queries every stat function asks (HeroesData::find_hero,
// ObjectData::has_general, LeaderData::has_general). Spells (Caster) build on these records.
#include <cstdint>

namespace ron::sim {

class Game;
struct Object;

int32_t heroes_init(Game& g, int32_t who, int32_t o);    // Heroes::init_hero @73a330 (returns the slot)
void heroes_close(Game& g, int32_t who, int32_t slot);   // Heroes::close_hero @73a480
int32_t general_upgrade(const Game& g, int32_t who);     // LeaderData::get_general_upgrade @6e0830 (0..3)
int32_t hero_radius(const Game& g, int32_t who, int32_t slot);  // HeroData::get_radius @739e50 (tiles)
// HeroesData::find_hero @73a1b0: the first live, on-map hero of `who` (of type `type` when >= 0, with a unit mask in
// `mask` when non-zero) whose radius (tiles x 192) covers (x, y) within `slack`. Returns its o, or -1.
int32_t find_hero(const Game& g, int32_t x, int32_t y, int32_t who, uint32_t mask, int32_t type, int32_t slack);
// ObjectData::has_general @646b00: the object itself when it is such a hero, else find_hero around it (buildings
// add half their footprint). Gated on the leader owning a unit of `type`.
int32_t has_general(const Game& g, const Object& ob, uint32_t mask, int32_t type);
// LeaderData::has_general @6e1050.
int32_t leader_has_general(const Game& g, int32_t who, int32_t x, int32_t y, uint32_t mask, int32_t type,
                           int32_t slack);

// The government hero of `who` nearest (x, y): ObjectsData::find_unit(x, y, SEARCH_FRIENDLY, who, -1, 0x20000,
// FILTER_GOV_HERO, ..., FILTER_ALL) as Build::activate / Build::finished / City::assimilate ask it. Its o, or -1.
int32_t find_gov_hero(const Game& g, int32_t x, int32_t y, int32_t who);

// Supply wagons (Supplies @73ab50..): the per-leader list of units with UnitData::is_supply (unit_flags2 0x40).
int32_t supplies_init(Game& g, int32_t who, int32_t o);   // Supplies::init_supply @73ad40 (returns the slot)
void supplies_close(Game& g, int32_t who, int32_t slot);  // Supplies::close_supply @73acc0
// Specials (special units, unit_flags2 0x10: special forces, spies ...). init_special @7401c0 returns the slot;
// close_special @740310 frees it. find_special @740070: the first live special of `who` on the map within
// general_radius * 0x180 of (x, y) that is a SPECIALFORCES (0x4b), -1 none.
int32_t specials_init(Game& g, int32_t who, int32_t o);
void specials_close(Game& g, int32_t who, int32_t slot);
int32_t find_special(const Game& g, int32_t x, int32_t y, int32_t who);
// ObjectData::is_jammed @653660: the jamming special forces unit (o, its leader in *jammer) near `ob`, -1 none.
// Only objects with objmask 0x80000000 (radar) of leaders at war with a SPECIALFORCES owner (flag 0x40000), not air.
int32_t is_jammed(const Game& g, const Object& ob, int32_t* jammer);
int32_t supply_upgrade(const Game& g, int32_t who);       // LeaderData::get_supply_upgrade @6e0880 (0..3)
int32_t supply_radius(const Game& g, int32_t who);        // SupplyData::get_radius @73b560 (tiles)
// Supplies::find_supply @73aba0: the first live, on-map wagon of `who` within its radius (tiles x 192) of (x, y).
int32_t find_supply(const Game& g, int32_t x, int32_t y, int32_t who);

}  // namespace ron::sim
