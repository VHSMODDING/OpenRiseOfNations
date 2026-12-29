// Objects: slot allocation, creation and death, the per-wcoord object lists, and the per-frame object passes
// (docs/frame-spec.md sections 6-9; Objects::find_free / init_unit, Unit::init, Object::add_to_world /
// remove_from_world, Objects::process_all / inc_time, Unit::process).
#include <algorithm>

#include "sim/animals.hpp"
#include "sim/attrition.hpp"
#include "sim/combat.hpp"
#include "sim/combat_internal.hpp"
#include "sim/economy.hpp"
#include "sim/garrison.hpp"
#include "sim/game.hpp"
#include "sim/heroes.hpp"
#include "sim/spells.hpp"
#include "sim/guys.hpp"
#include "sim/movement.hpp"
#include "sim/orders.hpp"
#include "sim/search.hpp"
#include "sim/passability.hpp"
#include "sim/placement.hpp"
#include "sim/production.hpp"
#include "sim/air.hpp"
#include "sim/fog.hpp"

namespace ron::sim {

// ---------------------------------------------------------------- access

Unit* Game::unit(int32_t who, int32_t o) {
	if (who < 0 || who >= kNumLeaders || o < 0) return nullptr;
	auto& v = objects[size_t(who)].units;
	return size_t(o) < v.size() ? v[size_t(o)].get() : nullptr;
}
const Unit* Game::unit(int32_t who, int32_t o) const { return const_cast<Game*>(this)->unit(who, o); }

Build* Game::build(int32_t who, int32_t o) {
	if (who < 0 || who >= kNumLeaders || o < kBuildBase) return nullptr;
	auto& v = objects[size_t(who)].builds;
	return size_t(o - kBuildBase) < v.size() ? v[size_t(o - kBuildBase)].get() : nullptr;
}
const Build* Game::build(int32_t who, int32_t o) const { return const_cast<Game*>(this)->build(who, o); }

Object* Game::object(int32_t who, int32_t o) {
	if (o < 0) return nullptr;
	if (o < kUnitLimit) return unit(who, o);
	return build(who, o);
}
const Object* Game::object(int32_t who, int32_t o) const { return const_cast<Game*>(this)->object(who, o); }

Unit* Game::alive_unit(int32_t who, int32_t o) {
	Unit* u = unit(who, o);
	return u && u->alive() ? u : nullptr;
}

int32_t Game::rnd(int32_t n) { return n <= 1 ? 0 : rng.get(0, 0xffff) % n; }

// ---------------------------------------------------------------- type predicates

bool unit_is(const Game& g, const Unit& u, int32_t t, bool strict) {
	(void)g;
	return u.ptype && type_is(*u.ptype, t, strict);
}

bool unit_can_transport(const Unit& u) {
	return ((u.unit_masks & umask::kCanTransport) && !(u.unit_masks2 & umask2::kDisableTransport)) ||
	       (u.ptype && (u.ptype->unit_flags & 0x10));
}

bool unit_is_air(const Unit& u) { return u.ptype && u.ptype->domain == 2; }

// UnitData::transport_type @46f790 (re/decomp/transport): scouts, civilians (citizens, scholars, caravans, merchants)
// or the military.
int32_t unit_transport_type(const Unit& u) {
	if (type_is(*u.ptype, ptype::kScout, false)) return kTransportScout;
	const int32_t t = u.type;
	if ((t >= 50 && t <= 53) || type_is(*u.ptype, ptype::kCara, false) || t == ptype::kMerchant || t == ptype::kMerchantDutch ||
	    t == ptype::kFurTrapper)
		return kTransportCivilian;
	return kTransportMilitary;
}

// UnitData::can_ever_transport @46f290: ground units, and ships that carry (not carriers).
bool unit_can_ever_transport(const Game& g, const Unit& u) {
	if (u.ptype->domain == 0) return true;
	(void)g;
	return u.o_up < 0 && u.ptype->carry != 0 && !type_is(*u.ptype, ptype::kCarrier, false);
}

// The leader's transport level from LEADER_CAN_TRANSPORT_* (LeaderData::can_transport @6e0c60, as Unit::init reads it).
int32_t leader_transport_level(const Leader& l) {
	if (l.flags & leaderflag::kCanTransportCiv) return kTransportCivilian;
	if (l.flags & leaderflag::kCanTransportMil) return kTransportMilitary;
	return (l.flags & leaderflag::kCanTransportSct) ? kTransportScout : 0;
}

// Unit::init's transport part: the unit may board the moment it reaches water when its leader allows its kind.
constexpr bool kTransportsEnabled = true;

void unit_init_transport(const Game& g, Unit& u) {
	if (!kTransportsEnabled) return;
	const Leader& l = g.leaders[size_t(u.who)];
	if (unit_transport_type(u) > leader_transport_level(l) || !unit_can_ever_transport(g, u)) return;
	if (type_is(*u.ptype, ptype::kScout, false) && !(l.options_flags & 2)) return;
	u.unit_masks |= umask::kCanTransport;
}

// Leader::check_transport @6bc5f0: TRANSPORT_BONUS and a dock give every unit kind the ability (and all LEADER_CAN_
// TRANSPORT_* flags); losing it clears them. Leaders with locked transport (scenario flag) keep their file settings.
void leader_check_transport(Game& g, int32_t who) {
	if (!kTransportsEnabled) return;
	Leader& l = g.leaders[size_t(who)];
	if (l.flags2 & 0x20) return;
	constexpr int32_t kTransportBonus = 686, kDock = 432;
	bool on = has_preq(g, who, kTransportBonus);
	if (on) {
		int32_t docks = 0;
		for (int32_t o = kBuildBase; o < g.objects[size_t(who)].build_mark && docks == 0; o++) {
			const Build* b = g.build(who, o);
			if (b && b->alive() && (b->flags & objflag::kActive) && type_is(*b->ptype, kDock, false)) docks++;
		}
		on = docks != 0;
	}
	const uint32_t all = leaderflag::kCanTransportCiv | leaderflag::kCanTransportMil | leaderflag::kCanTransportSct;
	if (on) {
		if (leader_transport_level(l) == kTransportCivilian) return;  // already granted
		l.flags |= all;
		for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {
			Unit* u = g.unit(who, o);
			if (!u || !u->alive() || !unit_can_ever_transport(g, *u)) continue;
			if (!(l.options_flags & 2) && type_is(*u->ptype, ptype::kScout, false)) continue;
			u->unit_masks |= umask::kCanTransport;
		}
	} else if (l.flags & all) {
		l.flags &= ~all;
		for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {
			Unit* u = g.unit(who, o);
			if (u && u->alive()) u->unit_masks &= ~umask::kCanTransport;
		}
	}
}
bool unit_is_helicopter(const Unit& u) { return u.ptype && (u.ptype->unit_flags & 0x20); }

// Modern infantry: the types the original tests with is(MODERN_INFANTRY) (TODO: confirm the type index; the movement
// code uses it for the 5/4 speed bonus and the guy-0 snap). Until traced, none.
bool unit_is_modern_infantry(const Game& g, const Unit& u) {
	(void)g;
	(void)u;
	return false;
}

int32_t unit_invalid_loc(const Game& g, const Unit& u, int32_t tx, int32_t ty, bool wlevel, bool fog, bool bldg,
                         bool transp, bool p7) {
	Mover m = make_mover(*u.ptype, u.unit_masks, u.unit_masks2, u.who, u.x, u.y);
	m.path_transport = !u.path.empty() && (u.path.back().flags & pathflag::kTransport);
	m.fog_limited = (g.leaders[size_t(u.who)].flags & leaderflag::kHuman) != 0;
	LocEnv env;
	env.ctx = &g;
	env.was_seen = [](const void* ctx, int32_t fx, int32_t fy, int32_t who) {
		return was_seen(*static_cast<const Game*>(ctx), fx, fy, who);
	};
	return invalid_loc(g.world, m, tx, ty, {wlevel, fog, bldg, transp, p7}, env);
}

int32_t needs_transport(const Game& g, int32_t tx1, int32_t ty1, int32_t tx2, int32_t ty2) {
	if (tx1 == tx2 && ty1 == ty2) return 0;
	const World& w = g.world;
	if (!w.in_t(tx1, ty1) || !w.in_t(tx2, ty2)) return 0;
	const bool water1 = w.is_tocean(tx1, ty1), water2 = w.is_tocean(tx2, ty2);
	if (water1 == water2) return 0;
	return water1 ? 1 : 2;
}

// ---------------------------------------------------------------- world links

void add_to_world(Game& g, Object& ob) {
	if (ob.who >= 9) return;  // gaia is never linked
	World& w = g.world;
	const int32_t wx = wcoord_of(ob.x), wy = wcoord_of(ob.y);
	if (!w.in_w(wx, wy)) return;
	WData& d = w.w(wx, wy);
	ob.up = -1;
	if (d.down >= 0) {
		Object* head = g.object(d.down_who, d.down);
		if (head) {
			head->up = ob.o;
			head->up_who = ob.who;
		}
	}
	ob.down = d.down;
	ob.down_who = d.down_who;
	d.down = ob.o;
	d.down_who = ob.who;
	ob.linked = true;
	if (!ob.is_unit) return;
	Unit& u = static_cast<Unit&>(ob);
	// Footprints of every guy [0, guy_mark) (non-air, new_block_radius != 0), filtered by the guy tcoord's region.
	const int32_t r = u.ptype->new_block_radius;
	if (!u.on_map() || u.ptype->domain == 2 || r == 0) return;
	for (int32_t i = 0; i < u.guy_mark && size_t(i) < u.guys.size(); i++) {
		const Guy& gy = u.guys[size_t(i)];
		const int32_t tx = tcoord_of(gy.x), ty = tcoord_of(gy.y);
		const int32_t region = w.in_t(tx, ty) ? w.get_tregion(tx, ty) : -1;
		w.stamp_footprint(ucoord_of(gy.x), ucoord_of(gy.y), r, region, true);
	}
}

void remove_from_world(Game& g, Object& ob) {
	if (ob.who >= 9) return;
	World& w = g.world;
	if (ob.is_unit) {
		Unit& u = static_cast<Unit&>(ob);
		const int32_t r = u.ptype ? u.ptype->new_block_radius : 0;
		if (u.on_map() && u.ptype && u.ptype->domain != 2 && r != 0) {
			for (int32_t i = 0; i < u.guy_mark && size_t(i) < u.guys.size(); i++) {
				const Guy& gy = u.guys[size_t(i)];
				const int32_t tx = tcoord_of(gy.x), ty = tcoord_of(gy.y);
				const int32_t region = w.in_t(tx, ty) ? w.get_tregion(tx, ty) : -1;
				w.stamp_footprint(ucoord_of(gy.x), ucoord_of(gy.y), r, region, false);
			}
		}
	}
	if (!ob.linked) return;
	const int32_t wx = wcoord_of(ob.x), wy = wcoord_of(ob.y);
	if (ob.up < 0) {
		if (w.in_w(wx, wy)) {
			WData& d = w.w(wx, wy);
			d.down = ob.down;
			d.down_who = ob.down_who;
		}
		if (ob.down >= 0) {
			if (Object* n = g.object(ob.down_who, ob.down)) n->up = -1;
		}
	} else {
		Object* p = g.object(ob.up_who, ob.up);
		if (p) {
			p->down = ob.down;
			p->down_who = ob.down_who;
		}
		if (ob.down >= 0) {
			if (Object* n = g.object(ob.down_who, ob.down)) {
				n->up = ob.up;
				n->up_who = ob.up_who;
			}
		}
	}
	ob.up = -1;
	ob.down = -1;
	ob.linked = false;
}

// ---------------------------------------------------------------- slots

int32_t find_free(Game& g, int32_t who, int32_t base, int32_t limit, int32_t forced) {
	if (who < 0 || who >= kNumLeaders || (forced >= 0 && (forced < base || forced >= limit))) return -1;
	ObjectList& L = g.objects[size_t(who)];
	const bool units = base == 0;
	int32_t& mark = units ? L.unit_mark : L.build_mark;
	auto ensure = [&](int32_t o) {
		if (units) {
			if (L.units.size() <= size_t(o)) L.units.resize(size_t(o) + 1);
			if (!L.units[size_t(o)]) {
				L.units[size_t(o)] = std::make_unique<Unit>();
				L.units[size_t(o)]->who = int8_t(who);
				L.units[size_t(o)]->o = int16_t(o);
			}
		} else {
			const size_t i = size_t(o - kBuildBase);
			if (L.builds.size() <= i) L.builds.resize(i + 1);
			if (!L.builds[i]) {
				L.builds[i] = std::make_unique<Build>();
				L.builds[i]->is_unit = false;
				L.builds[i]->who = int8_t(who);
				L.builds[i]->o = int16_t(o);
			}
		}
	};
	if (forced >= 0) {
		// Load / scenario placement: allocate everything missing up to the forced slot.
		for (int32_t o = mark; o <= forced; o++) ensure(o);
		if (mark <= forced) mark = forced + 1;
		return forced;
	}
	for (int32_t o = base; o < mark; o++) {
		const Object* ob = g.object(who, o);
		if (!ob) continue;
		if (!ob->alive() && ob->hold_frames == 0 && (!units || static_cast<const Unit*>(ob)->o_up < 0)) return o;
	}
	if (mark >= limit) return -1;
	ensure(mark);
	return mark++;
}

// Objects::remove @658980: combat_death.cpp.

// ---------------------------------------------------------------- creation

// The "counted unit" test of Unit::set_type / Unit::close / Objects::init_unit: control_cost != 0, is(FIGHTERBOMBER 308)
// or a government hero (unit_flags & 0x4000000), and not a decoy.
bool unit_counted_type(const Game& g, const Unit& u) {
	return u.ptype->control_cost != 0 || unit_is(g, u, 308) || (u.ptype->unit_flags & 0x4000000);
}
bool unit_counted(const Game& g, const Unit& u) { return unit_counted_type(g, u) && !(u.unit_masks & umask::kDecoy); }

// Objects::init_unit: a follower takes back the counters Unit::init added (the captain alone counts).
void undo_follower_counts(Game& g, Unit& u) {
	if (!unit_counted_type(g, u)) return;
	Leader& l = g.leaders[size_t(u.who)];
	track_unit_type(g, u.who, u.type, -1, u.o);
	l.control -= (u.unit_masks & umask::kDecoy) ? 0 : u.ptype->control_cost;
	l.active--;
	l.units_built--;
}

void unit_init(Game& g, Unit& u, int32_t who, int32_t type, int32_t o, int32_t x, int32_t y) {
	// close(0, -1, 0): the dead slot's path, orders and search are dropped.
	u.path.clear();
	u.orders.clear();
	u.openlist.reset();
	x = ucoord_of(x) * 48 + 24;
	y = ucoord_of(y) * 48 + 24;

	// Object::init with guy_mark = 0 (Unit::init saves and restores it around the call, so add_to_world links the
	// unit without stamping any footprint).
	const int8_t saved_guy_mark = u.guy_mark;
	u.guy_mark = 0;
	u.is_unit = true;
	u.who = int8_t(who);
	u.o = int16_t(o);
	u.flags = objflag::kValid;
	u.type = type;
	u.ptype = &g.type(type);
	u.x = x;
	u.y = y;
	u.z = g.world.in_t(tcoord_of(x), tcoord_of(y)) ? find_tcoord_z(g, tcoord_of(x), tcoord_of(y), 1) : 0;
	u.healing = 0;
	u.inside_down = -1;
	u.up = u.down = -1;
	u.near_o = u.near_who = -1;
	u.damage = 0;
	u.targeted = 0;
	u.visible = 0;
	u.uid = g.objects[size_t(who)].obj_ctr++;
	u.hold_frames = 0;
	if (u.ptype->obj_masks & 0x2000000) u.flags |= objflag::kDetector;
	add_to_world(g, u);
	u.guy_mark = saved_guy_mark;

	u.angle = 0x55555555u;
	u.form = int8_t((type >= 50 && type <= 53) ? 9 : 0);  // civilians walk as a mob
	u.form_mod = -1;
	u.full = 0;
	u.mana_burn = 0;
	u.spell_time = 0;
	u.attrition = 0;
	u.attrition_hit_frame = -1;
	u.air_alt = 0;
	u.idle = 0;
	u.damage_frame = 0;
	u.damage_o = -1;
	u.damage_who = 0;
	u.waiting = 0;
	u.dest_angle = 0x55555555u;
	u.tolerance = 0;
	u.orders_x = u.orders_y = 0;
	u.los_x = x;
	u.los_y = y;
	u.unit_masks &= ~umask::kMultimove;
	close_orders(g, u, false);
	clear_partial_path(u);
	update_action(g, u);
	u.unit_masks = 0;
	u.unit_masks2 = 0;
	// TODO(frame-spec 8.1): the CEO bit (is(0x165)), Steam statistics: not simulated.
	u.recharging = 0;
	u.num_queued = 0;
	u.queue_time = 0;
	u.safe = 0;
	u.supply = -1;
	u.hero = -1;
	u.inside_up = -1;
	u.inside_up_who = int8_t(who);
	u.group = -1;
	u.gather_down = -1;
	u.good_obj = -1;
	u.rare = 0;      // +0x54
	u.doober = -1;   // +0x86 (workers; caravans get their Caravan slot below)
	u.cara = -1;
	// Stance from the leader options by stance type (the scenario loader overwrites it with the file's stance).
	{
		const Leader& LO = g.leaders[size_t(who)];
		switch (unit_stance_type(*u.ptype)) {
		case kStanceCombat: u.stance = int8_t(LO.opt_buildings); break;  // LeaderOption +0xc
		case kStanceWorker:  // LeaderOption +4 for humans
			u.stance = (LO.flags & leaderflag::kHuman) ? int8_t(LO.opt_peasants) : int8_t((g.info.starting_resources == 8) + 1);
			break;
		case kStanceCaster: u.stance = int8_t(~(LO.options_flags >> 4) & 1); break;
		case kStancePacker: u.stance = int8_t(~(LO.options_flags >> 3) & 1); break;
		default: u.stance = 0;
		}
	}
	// (UNIT_CAN_TRANSPORT: unit_init_transport at the end.) Iroquois (tribe bonus 0x12): ground units that are not
	// buildings-only (obj_masks 4) get unit_masks2 0x80, scouts also MOVE_IN_FOREST. Marines (is 0x77): MARINES.
	if (who < 8 && has_tribe_bonus(g, who, 0x12)) {
		if (u.ptype->domain == 0 && !(u.ptype->obj_masks & 4)) u.unit_masks2 |= 0x80;
		if (unit_is(g, u, 0x45)) u.unit_masks2 |= 0x80 | umask2::kMoveInForest;
	}
	if (unit_is(g, u, 0x77)) u.unit_masks2 |= umask2::kMarines;
	if (u.ptype->unit_flags2 & 4) u.unit_masks |= umask::kPacked;  // packer types start packed
	if (who < 9) g.total_units++;  // GameData.total_units (read by ObjectsData::find_unit_with_radius)
	// is(0x143): ATTACK_CIVIES, and the RAID stance (3) for computer players.
	if (unit_is(g, u, 0x143)) {
		u.unit_masks2 |= umask2::kAttackCivies;
		if (!(g.leaders[size_t(who)].flags & leaderflag::kHuman)) u.stance = 3;  // Unit::set_stance(3, 0)
	} else {
		u.unit_masks2 &= ~umask2::kAttackCivies;
	}
	// Lakota (0x13, lakota_food) citizens / scouts / stable units and Americans (0x14, americans_barracks_gather)
	// barracks units other than scouts: the leader's gather rates are recomputed.
	if (who < 8) {
		Leader& LR = g.leaders[size_t(who)];
		const Type& T0 = *u.ptype;
		if (has_tribe_bonus(g, who, 0x13) && RON_K(g, "lakota_food") != 0 &&
		    (T0.type == 50 || T0.type == 51 || unit_is(g, u, 0x45) || T0.where == 0x1ac))
			LR.flags |= leaderflag::kRecompute;
		if (has_tribe_bonus(g, who, 0x14) && RON_K(g, "americans_barracks_gather") != 0 && T0.where == 0x1ab &&
		    !unit_is(g, u, 0x45))
			LR.flags |= leaderflag::kRecompute;
	}

	// Guys: squad_size + crew_size; new ones start cleared (Guy::clear), existing ones keep their state.
	const int32_t n = u.ptype->squad_size + u.ptype->crew_size;
	if (int32_t(u.guys.size()) < n) {
		const size_t old = u.guys.size();
		u.guys.resize(size_t(n));
		for (size_t i = old; i < u.guys.size(); i++) u.guys[i].guy_num = int8_t(i);
	} else {
		u.guys.resize(size_t(n));
	}
	u.guy_mark = int8_t(u.ptype->squad_size);
	for (int32_t i = 0; i < n; i++) {
		Guy& gy = u.guys[size_t(i)];
		gy.type = type;
		gy.o = int16_t(o);
		gy.who = int8_t(who);
		guy_init_real(g, u, gy, 0);  // one game_random draw per guy
		gy.guy_num = int8_t(i);
		gy.variation = 0;
	}
	unit_update_gpiece(g, u);  // Unit::update_gpiece (same pieces as init_real chose: guy_num was already set)
	unit_set_new_location(g, u, x, y, true, true);
	u.collide_o = -1;
	u.collide_who = -1;
	u.collide_guy = -1;
	u.collide_frame = -1;
	u.announce_frame = -1;
	u.o_up = -1;
	u.o_down = -1;
	u.cavarch_o = -1;
	u.play = -1;
	u.collide = 0;
	u.cavarch_who = 0;
	u.cavarch_uid = 0;
	u.openlist.reset();
	u.start_dist = 0;
	u.avoid_sea = u.avoid_land = 0;
	u.avoid_x = u.avoid_y = -1;
	// update_hits / update_los / update_speed / update_armor / update_seen(0): the first fog stamp happens here, even
	// for a unit created inside a building (fog-spec 5.1, 11.6).
	// SubObject::init -> Unit::set_type(T, INIT): the counted leader bookkeeping (production-spec 6.8.1); followers
	// undo it in init_unit.
	if (unit_counted(g, u)) {
		track_unit_type(g, who, type, 1, o);
		g.leaders[size_t(who)].control += u.ptype->control_cost;
		g.leaders[size_t(who)].active++;
	}
	if (u.ptype->unit_flags2 & 8) g.leaders[size_t(who)].caras++;
	// Supplies::init_supply for supply wagons (UnitData::is_supply, unit_flags2 0x40).
	if (who < 8 && (u.ptype->unit_flags2 & 0x40)) u.supply = int16_t(supplies_init(g, who, o));
	// Heroes::init_hero for heroes (unit_flags2 0x20; a government hero stamps gov_hero_frame), else
	// Caravans::init_caravan for land caravans (economy-spec 6.1), else Specials::init_special for special units
	// (unit_flags2 0x10) other than citizens and scholars (50..53).
	if (who < 8 && (u.ptype->unit_flags2 & 0x20)) {
		u.hero = int16_t(heroes_init(g, who, o));
		if (u.ptype->unit_flags & 0x4000000) g.leaders[size_t(who)].gov_hero_frame = g.frame;
	} else if (who < 8 && (u.ptype->unit_flags2 & 8) && u.ptype->domain == 0) {
		u.cara = int16_t(caravans_init(g, who, o));
	} else if (who < 8 && (type < 50 || type > 53) && (u.ptype->unit_flags2 & 0x10)) {
		u.special = int16_t(specials_init(g, who, o));
	}
	unit_update_hits(g, u);  // Unit::init: update_hits(0), update_los, update_speed, update_armor
	u.damage_frac = 0;
	unit_update_los(g, u);
	update_speed(g, u);
	unit_update_armor(g, u);
	object_update_seen(g, u, false);
	if ((g.leaders[size_t(who)].flags & 0xc) != leaderflag::kHuman) u.unit_masks |= umask::kAiControl;
	unit_init_transport(g, u);
	g.leaders[size_t(who)].units_built++;
}

namespace {

// UnitData::get_captain @610ab0 (follows o_up to the top of the chain).
int32_t unit_get_captain(Game& g, const Unit& u) {
	const Unit* p = &u;
	for (int guard = 0; p->o_up >= 0 && guard < kUnitLimit; guard++) {
		const Unit* q = g.unit(p->who, p->o_up);
		if (!q) break;
		p = q;
	}
	return p->o;
}

// Objects::init_unit: a follower goes to UnitType::find_nearby_spot around its captain (radii from the captain's
// new_block_radius, probing around the captain's angle), or stays where it is.
void place_follower(Game& g, Unit& u, const Unit& cap) {
	const int32_t r = cap.ptype->new_block_radius;
	int32_t sx = 0, sy = 0;
	if (find_nearby_spot(g, *u.ptype, cap.x, cap.y, &sx, &sy, r * 0x30, r * 0x60 + 0xc0, -1, cap.angle, kFilterNotMe,
	                     u.o, u.who, 0, 0, -1, 0, -1) != 0) {
		sx = u.x;
		sy = u.y;
	}
	unit_set_new_location(g, u, sx, sy, true, true);
}

}  // namespace

int32_t init_unit(Game& g, int32_t who, int32_t type, int32_t x, int32_t y, int32_t forced_o, int32_t o_up,
                  int32_t o_down) {
	if (type < kUnits || type >= kEndGaia) return -1;
	const Type& t = g.type(type);
	const int32_t count = forced_o >= 0 ? 1 : std::max(t.uber_size, 1);
	int32_t prev = -1, captain = -1;
	for (int32_t k = 0; k < count; k++) {
		const int32_t o = find_free(g, who, 0, kUnitLimit, forced_o);
		if (o < 0) return captain >= 0 ? captain : o;
		Unit& u = *g.unit(who, o);
		unit_init(g, u, who, type, o, x, y);
		if (forced_o >= 0) {
			u.o_up = int16_t(o_up);
			u.o_down = int16_t(o_down);
			if (u.o_up < 0) return o;
			undo_follower_counts(g, u);
			// A follower placed on its captain's ucoord moves next to it.
			const int32_t cap = unit_get_captain(g, u);
			if (cap >= 0 && cap != o) {
				const Unit& c = *g.unit(who, cap);
				if (ucoord_of(x) == ucoord_of(c.x) && ucoord_of(y) == ucoord_of(c.y)) place_follower(g, u, c);
			}
			return o;
		}
		u.o_up = int16_t(prev);
		if (prev >= 0) {
			g.unit(who, prev)->o_down = int16_t(o);
			undo_follower_counts(g, u);
			place_follower(g, u, *g.unit(who, unit_get_captain(g, u)));
		} else {
			captain = o;
		}
		prev = o;
	}
	return captain;
}

// Objects::init_build / Build::init / Build::activate: production (build.cpp init_build_site, build_activate_full).

// Death: combat_death.cpp (object_die, unit_close, unit_die).

// ---------------------------------------------------------------- per-frame passes

void unit_process(Game& g, Unit& u) {
	// 1. countdowns
	if (u.recharging) u.recharging--;
	if (u.full) u.full--;
	if (u.waiting) u.waiting--;
	if (u.healing) u.healing--;
	// 2./3. spell casters: decoys, running spells and mana (sim/spells.cpp). The original runs Caster::process_spells
	// for special units too; only heroes ever hold running spells (ambush, march), so nothing is lost.
	unit_process_caster(g, u);
	air_unit_process(g, u);  // aircraft fuel and refuelling (sim/air.cpp)
	if (!u.alive()) return;
	carrier_process_queue(g, u);  // a carrier's queued fighter-bombers (sim/air.cpp)
	// 4.
	process_healing(g, u);
	if (u.on_map()) {
		// UNIT2_HOLD_ANIM freezes the guy clock for the frame fight sets it in (combat-spec 4.5.3).
		u.unit_masks2 &= ~umask2::kHoldAnim;
		// 5.
		if ((g.frame + u.o) % 16 == 0) {
			u.targeted = int8_t(u.targeted / 4);
			// TODO(frame-spec 9): process_cloak, detected marks.
		}
		// Unit::process: attrition every 32 frames, then a tick of it every `attrition` frames unless supplied.
		if ((g.frame + u.o) % 32 == 0) unit_process_attrition(g, u);
		if (u.attrition != 0 && (g.frame + u.o) % u.attrition == 0 && !unit_process_supply(g, u)) {
			unit_suffer_attrition(g, u);
			if (!u.alive()) return;
		}
		work(g, u);
		if (!u.alive()) return;
		const int32_t squad = u.ptype->squad_size;
		for (int32_t i = 0; i < u.guy_mark && size_t(i) < u.guys.size(); i++) guy_process(g, u, u.guys[size_t(i)]);
		for (int32_t i = squad; size_t(i) < u.guys.size(); i++) guy_process(g, u, u.guys[size_t(i)]);
	} else {
		// 6. TODO(frame-spec 9): garrisoned / carried units (come_out checks, guy position copies).
		for (Guy& gy : u.guys) gy.last_z = gy.z;
	}
}

namespace {

constexpr int32_t kBird = 402;  // gaia BIRD type

// The gaia bird top-up of Objects::process_all (every 32 frames).
void spawn_birds(Game& g) {
	const World& w = g.world;
	const int32_t target = std::min<int32_t>(10, w.xs * w.ys / 100);
	int32_t have = 0;
	const ObjectList& L = g.objects[kGaiaWho];
	for (int32_t o = 0; o < L.unit_mark; o++) {
		const Unit* u = g.unit(kGaiaWho, o);
		if (u && u->alive() && is_animal(*u) && u->type == kBird) have++;
	}
	for (int32_t k = 0; k < target - have; k++) {
		const int32_t tx = g.rnd(w.xs), ty = g.rnd(w.ys);
		if (w.w(tx, ty).flags & 0x20) {
			const int32_t x = tx * 768 + 384, y = ty * 768 + 384;
			const int32_t o = init_unit(g, kGaiaWho, kBird, x, y, -1, -1, -1);
			if (o >= 0) add_air_patrol_order(g, *g.unit(kGaiaWho, o), x, y, kQueueNew, -1, -1, false);
		}
	}
}

}  // namespace

void objects_process_all(Game& g) {
	// 1. units, starting with player frame % 10
	for (int32_t k = 0; k < 10; k++) {
		const int32_t who = (g.frame + k) % 10;
		if (!(g.leaders[size_t(who)].flags & leaderflag::kValid)) continue;
		for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {  // the mark is re-read every iteration
			Unit* u = g.unit(who, o);
			if (!u) continue;
			if (u->alive()) {
				if (is_animal(*u)) animal_process(g, *u);  // vtable +0x9c: Animal::process
				else unit_process(g, *u);
			}
			else if (u->hold_frames) u->hold_frames--;
		}
	}
	// 2. buildings, players 0..7
	for (int32_t who = 0; who < 8; who++) {
		if (!(g.leaders[size_t(who)].flags & leaderflag::kValid)) continue;
		for (int32_t o = kBuildBase; o < g.objects[size_t(who)].build_mark; o++) {
			Build* b = g.build(who, o);
			if (!b) continue;
			if (b->alive()) {
				// Build::process @61edf0 with Wall::process @640450 (construct.cpp). TODO(fog-spec 6.1): the
				// ACTIVE_PING territory reveal (needs territory).
				build_process(g, *b);
				if (b->alive() && (b->build_masks & bmask::kHoldsAir)) do_launch(g, *b);  // Build::process
			} else if (b->hold_frames) {
				// A destroyed building still ejecting its occupants (Build::process_ejection holds the slot).
				if (b->build_masks & bmask::kEjecting) build_process_ejection(g, *b);
				b->hold_frames--;
			}
		}
		// walls (3000+): never allocated (frame-spec 8.1)
	}
	// 3. gaia birds and herds
	if (g.frame % 32 == 0) {
		spawn_birds(g);
		herds_process(g);  // every 64 frames
	}
}

void objects_inc_time(Game& g) {
	// Objects::inc_time @65db70 (frame-spec 7): units, buildings, ammo, Nuke::do_damage, corpses, Farms (Doober and Surf
	// are presentation).
	for (int32_t who = 0; who < kNumLeaders; who++) {
		if (!(g.leaders[size_t(who)].flags & leaderflag::kValid)) continue;
		for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {
			Unit* u = g.unit(who, o);
			if (!u || !u->alive()) continue;
			unit_inc_time(g, *u);
			unit_execute_events(g, *u);
		}
		// buildings: Wall::inc_time (construction hit points; air-defence turret events TODO(combat-spec 4.13.4))
		if (who < 8) {
			for (int32_t o = kBuildBase; o < g.objects[size_t(who)].build_mark; o++) {
				Build* b = g.build(who, o);
				if (b && b->alive()) wall_inc_time(g, *b);
			}
		}
	}
	ammo_inc_time_all(g);  // every live Ammo in slot order
	nuke_do_damage(g);     // Objects::inc_time -> Nuke::do_damage
	deaths_inc_time(g);    // every corpse
	farms_inc_time(g);     // Farms::inc_time (G9); Doober / Surf: presentation
}

// Unit::set_stance(s, 0) @605310: up the uber chain to the captain, then the captain and every follower (o_down).
void unit_set_stance(Game& g, Unit& u, int32_t s) {
	Unit* p = &u;
	for (int guard = 0; p->o_up >= 0 && guard < 256; guard++) {
		Unit* up = g.unit(p->who, p->o_up);
		if (!up) break;
		p = up;
	}
	for (int guard = 0; p && guard < 256; guard++) {
		p->stance = int8_t(s);
		if (p->o_down < 0) break;
		Unit* d = g.unit(p->who, p->o_down);
		if (!d || !d->alive()) break;
		p = d;
	}
}

}  // namespace ron::sim
