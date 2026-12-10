#pragma once
// Gaia animals (animals.obj, herds.obj): the Animal unit class (Animal::process / work / do_idle / think_bird /
// think_farm_animal / is_seen), the herds of the herd goods (Herds::init_herd, Herd::create_units, Herds::process) and
// the bird flocks raised by fights and group moves (Objects::add_flock).
//
// Herd animals belong to leader 8, birds and farm animals to gaia (9); Game::init_rules_and_teams makes both slots
// VALID | ACTIVE | HUMAN, so their units run in the unit pass of Objects::process_all.

#include <cstdint>

namespace ron::sim {

class Game;
struct Object;
struct Unit;
struct Order;

constexpr int32_t kHerdWho = 8;  // leader slot of the herd animals (Herd::create_units)

// The Animal class: units of the gaia types (402..413) whatever their owner.
bool is_animal(const Object& ob);

// Objects::init_good tail: a herd good (fish, horses, furs, bison, silk, whales, wool) opens its Herd at the good's
// wcoord. `good` is the new good's index.
void herd_init_good(Game& g, int32_t good);
// Setup::build_game after World::compute_all_territory: Herd::create_units for every valid herd.
void herds_start(Game& g);
// Herds::process @741cc0 (Objects::process_all, every 64 frames): one herd drifts.
void herds_process(Game& g);

// Animal::process @5d72c0 (vtable +0x9c): Animal::work then the guys; none of Unit::process's timers.
void animal_process(Game& g, Unit& u);
// Animal::do_idle @5d7460 (vtable +0x184).
void animal_do_idle(Game& g, Unit& u);
// Animal::think_bird @5d79e0 (vtable +0x180, called by Unit::do_air_patrol / do_strafe): a bird's patrol point
// wanders around its region.
void animal_think_bird(Game& g, Unit& u, Order& o, int32_t p2);
// AnimalData::is_seen @5d8160: herd animals are seen where their good was spotted; farm animals as their pen.
bool animal_is_seen(const Game& g, const Unit& u, int32_t who);

// Objects::add_flock @65c0e0: n FLOCKBIRDs scared up at tcoord (tx, ty); who >= 0: at most once per 225 frames for
// that leader (Leader +0x7b8).
void add_flock(Game& g, int32_t tx, int32_t ty, int32_t who, int32_t n);

}  // namespace ron::sim
