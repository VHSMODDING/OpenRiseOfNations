// ScenarioFuncSet builtins that the shipped scripts call and the other script_funcs*.cpp files did not cover
// (docs/script-spec.md 7.2): special forces and general spells, guard orders, craft points, start locations, city
// names, contact and alliance offers, counters over types and goods, CtW objectives and links. Each body follows the
// decompiled ScenarioFuncSet method named in its comment.
#include "script/bhs_stdlib.hpp"
#include "sim/ai.hpp"
#include "sim/air.hpp"
#include "sim/combat.hpp"
#include "sim/capture.hpp"
#include "sim/ctw_internal.hpp"
#include "sim/economy.hpp"
#include "sim/fog.hpp"
#include "sim/groups.hpp"
#include "sim/guard.hpp"
#include "sim/orders.hpp"
#include "sim/patrol.hpp"
#include "sim/production.hpp"
#include "sim/script_funcs_internal.hpp"
#include "sim/spells.hpp"
#include "sim/territory.hpp"

namespace ron::sim {
namespace sf {

namespace {

U16 unnamed(int32_t who) { return U16(u"_Unnamed") + bhs::itow_text(who); }

bool is_plane_unit(const Unit& u) { return u.ptype->domain == kDomainAir && !(u.ptype->unit_flags & utflag::kHelicopter); }

// Unit::set_group(n, 0) @605220.
void set_group(Game& g, int32_t w, int32_t o, int32_t n) {
	Unit* u = unit_at(g, w, get_captain(g, w, o));
	for (int guard = 0; u && guard < kUnitLimit; guard++) {
		u->group = int16_t(n);
		if (u->o_down < 0) return;
		u = unit_at(g, w, u->o_down);
		if (!u || !(u->flags & objflag::kValid)) return;
	}
}

// ScenarioFuncSet::create_game_group @9e1dc0 (as in script_funcs_order.cpp).
Group* create_game_group(Game& g, int32_t who, const std::vector<int32_t>& ids) {
	if (!live_leader(g, who)) return nullptr;
	Group tmp;
	group_clear(tmp, -1);
	tmp.id = -1;
	for (int32_t o : ids) {
		if (!live_leader(g, who) || uint32_t(o) >= uint32_t(kUnitLimit)) continue;
		Unit* u = unit_at(g, who, o);
		if (!u || !(u->flags & objflag::kValid)) continue;
		if (!is_plane_unit(*u)) clear_orders(g, *u);
		group_add(g, tmp, o, who, 0, 0);
	}
	const int32_t slot = groups_push_group(g, who, tmp, 1);
	return slot >= 0 ? &g.groups.g[size_t(slot)] : nullptr;
}

bool unit_group_arg(NativeCall& c, size_t k, int32_t* who, std::vector<int32_t>* ids) {
	bhs::Value* s = k < c.args.size() ? c.args[k].get() : nullptr;
	if (!s || s->elems.size() < 2 || !s->elems[0] || !s->elems[1]) return false;
	*who = bhs::value_int(s->elems[0].get()) - 1;
	ids->clear();
	for (const VP& v : s->elems[1]->elems) ids->push_back(v ? bhs::value_int(v.get()) : -1);
	return true;
}

// ScenarioFuncSet::cast_spell @9e2140: a valid leader and unit, a spell type the leader has and is_castable == 3, then
// Unit::add_cast_order(target o, target who, x, y, t, QUEUE_NEW).
int32_t cast_spell(Game& g, int32_t w, int32_t o, int32_t t, int32_t to, int32_t twho, int32_t x, int32_t y) {
	if (!valid_leader(g, w) || !valid_unit(g, w, o)) return -1;
	Unit& u = *unit_at(g, w, o);
	if (!leader_has_spell(g, w, t) || spell_is_castable(g, t, u.o, w, false) != 3) return -1;
	add_cast_order(g, u, to, twho, x, y, t, kQueueNew, false);
	return 1;
}

// Leader::set_age @6d25a0: the age techs above `age` are lost and those below gained, then the techs and objects whose
// prerequisites are gone are lost, and the stats recomputed.
void leader_set_age(Game& g, int32_t who, int32_t age) {
	age = std::clamp(age, 0, 7);
	const int32_t top = kAges + age;
	for (int32_t t = kAges + 6; t >= top; --t)
		if (has_tech(g, who, t)) lose_tech(g, who, t);
	for (int32_t t = kAges; t < top; ++t)
		if (!has_tech(g, who, t)) gain_tech(g, who, t, 0, 0, false, true);
	for (int32_t t = kAges; t < 0x275; ++t)
		if (!is_age_type(t) && has_tech(g, who, t) && !has_preq(g, who, t)) lose_tech(g, who, t);
	for (int32_t t = kUnits; t < 0x192; ++t)
		if (has_tech(g, who, t) && !has_preq(g, who, t)) lose_tech(g, who, t);
	for (int32_t t = kBuilds; t < 0x21f; ++t)
		if (has_tech(g, who, t) && !has_preq(g, who, t)) lose_tech(g, who, t);
	reset_obs_flags(g, who);
	calc_unit_stats(g, who);
	calc_wall_stats(g, who);
}

int32_t good_index(const Game& g, const U16& name) {
	const int32_t t = type_index(g, name);
	return t >= 0 && is_good_type(t) ? t : -1;
}

}  // namespace

void install_extra_funcs(ScriptHost& h) {
	Game& g = h.game;
	bhs::Runtime& rt = h.rt;
	auto& fc = h.find_counters;
	auto def = [&rt](const char* name, Fn f, int overload = 0) { rt.set_native(name, std::move(f), overload); };
	// Order bodies clear ScenarioData::ignore_orders around the action and restore it.
	auto def_order = [&rt, &g](const char* name, Fn f, int overload = 0) {
		rt.set_native(name, [&g, f = std::move(f)](NativeCall& c) {
			struct Restore { int32_t& flag; int32_t old; ~Restore() { flag = old; } } restore{g.scen.ignore_orders, g.scen.ignore_orders};
			g.scen.ignore_orders = 0;
			return f(c);
		}, overload);
	};

	// ---- group_guard_order @9fb4b0 (UnitGroup), @9fa510 (named group), @4ce240 (default group)
	auto guard = [&g](NativeCall& c, Group& gr) {
		const int32_t tw = c.arg_int(1) - 1, to = c.arg_int(2);
		if (!valid_object(g, tw, to)) return make_int(-1);
		if (gr.num != 0) {
			if (Build* tb = build_at(g, tw, to)) tb->ever_seen = uint8_t(tb->ever_seen | (1u << (gr.who & 31)));
			group_action_guard(g, gr, to, tw, kQueueNew, 0);
		}
		return make_int(gr.num);
	};
	def_order("group_guard_order", [&g, guard](NativeCall& c) {
		const int32_t gi = g.scen.find_group(unnamed(c.arg_int(0)));
		if (gi < 0) return make_int(-1);
		ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
		Group* gr = create_game_group(g, sg.who, sg.ids);
		return gr ? guard(c, *gr) : make_int(-1);
	}, 0);
	def_order("group_guard_order", [&g, guard](NativeCall& c) {
		const int32_t gi = g.scen.find_group(c.arg_str(0));
		if (gi < 0) return make_int(-1);
		ScenarioData::Group& sg = g.scen.groups[size_t(gi)];
		Group* gr = create_game_group(g, sg.who, sg.ids);
		return gr ? guard(c, *gr) : make_int(-1);
	}, 1);
	def_order("group_guard_order", [&g, guard](NativeCall& c) {
		int32_t who;
		std::vector<int32_t> ids;
		if (!unit_group_arg(c, 0, &who, &ids)) return make_int(-1);
		Group* gr = create_game_group(g, who, ids);
		return gr ? guard(c, *gr) : make_int(-1);
	}, 2);

	// ---- unit_patrol_order_queue @9f81d0: QUEUE_LAST patrol (air patrol for planes)
	def_order("unit_patrol_order_queue", [&g](NativeCall& c) {
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1), x = c.arg_int(2), y = c.arg_int(3);
		Unit* u = valid_unit(g, w, o);
		if (!u || !tile_ok(g, x, y)) return make_int(-1);
		set_group(g, w, o, -1);
		Group& gr = push_one(g, w, o);
		if (is_plane_unit(*u)) group_action_launch_patrol(g, gr, tile_centre(x), tile_centre(y), kQueueLast);
		else group_action_patrol(g, gr, tile_centre(x), tile_centre(y), kQueueLast);
		return make_int(1);
	});

	// ---- spells: special_forces_* @9f8ec0..9f9040, scout_counter_intel @a00170, general_ambush @9f8b80,
	// general_decoy @9f8b00 (the target leader passed as given, not minus one, as the original does).
	auto sf_spell = [&g](int32_t t) {
		return [&g, t](NativeCall& c) {
			const int32_t tw = c.arg_int(2) - 1;
			if (!live_leader(g, tw) || !valid_object(g, tw, c.arg_int(3))) return make_int(-1);
			return make_int(cast_spell(g, c.arg_int(0) - 1, c.arg_int(1), t, c.arg_int(3), tw, -1, -1));
		};
	};
	def_order("special_forces_infiltrate", sf_spell(spell::kInformer));
	def_order("special_forces_sabotage", sf_spell(spell::kSabotage));
	def_order("special_forces_sniper", sf_spell(spell::kSniper));
	def_order("special_forces_counterintel", sf_spell(spell::kCounterintel));
	// spy_bribe @9f8e40 (a valid target unit) / spy_pilfer @9f8dc0 (a valid target building): the spy (who, o) casts
	// BRIBE / PILFER on (target who, target o).
	auto spy_spell = [&g](int32_t t, bool unit) {
		return [&g, t, unit](NativeCall& c) {
			const int32_t tw = c.arg_int(2) - 1, to = c.arg_int(3);
			if (unit ? !valid_unit(g, tw, to) : !valid_build(g, tw, to)) return make_int(-1);
			return make_int(cast_spell(g, c.arg_int(0) - 1, c.arg_int(1), t, to, tw, -1, -1));
		};
	};
	def_order("spy_bribe", spy_spell(spell::kBribe, true));
	def_order("spy_pilfer", spy_spell(spell::kPilfer, false));
	def_order("scout_counter_intel", [&g](NativeCall& c) {
		const int32_t w = c.arg_int(0) - 1, tw = c.arg_int(2) - 1;
		if (!live_leader(g, w) || !live_leader(g, tw) || !valid_unit(g, w, c.arg_int(1)) ||
		    !valid_object(g, tw, c.arg_int(3)))
			return make_int(-1);
		return make_int(cast_spell(g, w, c.arg_int(1), spell::kCounterintel, c.arg_int(3), tw, -1, -1));
	});
	def_order("general_ambush", [&g](NativeCall& c) {
		return make_int(cast_spell(g, c.arg_int(0) - 1, c.arg_int(1), spell::kAmbush, -1, -1, -1, -1));
	});
	def_order("general_decoy", [&g](NativeCall& c) {
		const int32_t tw = c.arg_int(2);
		if (!live_leader(g, tw) || !valid_unit(g, tw, c.arg_int(3))) return make_int(-1);
		return make_int(cast_spell(g, c.arg_int(0) - 1, c.arg_int(1), spell::kDecoy, c.arg_int(3), tw, -1, -1));
	});
	def("general_is_ambushing", [&g](NativeCall& c) {  // @9f8ce0: unit_masks & CLOAK_RUNNING (raw)
		const Unit* u = valid_unit(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!u) return make_int(-1);
		return make_int(int32_t(u->unit_masks & umask::kCloakRunning));
	});
	def("num_decoys", [&g](NativeCall& c) {  // @9e9dc0: captains with the DECOY mask
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		int32_t n = 0;
		for (int32_t k = 0; k < g.objects[size_t(w)].unit_mark; k++) {
			const Unit* u = unit_at(g, w, k);
			if (u && u->o_up < 0 && (u->unit_masks & umask::kDecoy)) n++;
		}
		return make_int(n);
	});
	def_order("citizen_to_militia", [&g](NativeCall& c) {  // @a00010: SpellType::cast_to_arms on a citizen
		const int32_t w = c.arg_int(0) - 1;
		Unit* u = valid_unit(g, w, c.arg_int(1));
		if (!u || !unit_is(g, *u, ptype::kPeasants)) return make_int(-1);
		clear_orders(g, *u);
		cast_retype(g, *u, ptype::kMilitia, 0);
		return make_int(1);
	});

	def_order("militia_to_citizen", [&g](NativeCall& c) {  // @a000c0: SpellType::cast_civilian on a militia unit
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1);
		Unit* u = valid_unit(g, w, o);
		if (!u || !unit_is(g, *u, ptype::kMilitia)) return make_int(-1);
		clear_orders(g, *u);
		cast_civilian(g, o, w);
		return make_int(1);
	});

	// ---- craft points (mana)
	def("unit_craft", [&g](NativeCall& c) {  // @9f6830: mana - mana_burn of the unit, at least 0
		const Unit* u = valid_unit(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!u) return make_int(-1);
		return make_int(std::max(0, unit_mana(g, *u) - u->mana_burn));
	});
	def("unit_max_craft", [&g](NativeCall& c) {  // @9f6ab0: the captain's mana
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_unit(g, w, c.arg_int(1))) return make_int(-1);
		const Unit* cap = unit_at(g, w, get_captain(g, w, c.arg_int(1)));
		return make_int(cap ? unit_mana(g, *cap) : -1);
	});
	def("set_unit_craft", [&g](NativeCall& c) {  // @9f68a0: mana_burn = mana * (100 - percent) / 100 on the captain
		const int32_t w = c.arg_int(0) - 1, o = c.arg_int(1), p = c.arg_int(2);
		if (!valid_unit(g, w, o) || p < 0) return make_int(-1);
		Unit* cap = unit_at(g, w, get_captain(g, w, o));
		if (!cap) return make_int(-1);
		const int32_t pc = std::clamp(p, 0, 100);
		cap->mana_burn = int16_t(int32_t(float(unit_mana(g, *cap)) * (float(100 - pc) / 100.0f)));
		return make_int(1);
	});
	def("craft_percent", [&g](NativeCall& c) {  // @9f90c0
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_object(g, w, c.arg_int(1))) return make_int(-1);
		const Unit* u = unit_at(g, w, c.arg_int(1));
		if (!u) return make_int(-1);
		const int32_t m = unit_mana(g, *u);
		if (m == 0) return make_int(0);
		return make_int(std::max(0, m - u->mana_burn) * 100 / m);
	});
	def("set_unit_type_max_craft", [&g](NativeCall& c) {  // @9f6980: mana of every unit type that is(t), then stats
		const int32_t t = type_index(g, c.arg_str(0));
		const int32_t n = c.arg_int(1);
		if (t < 0 || n < 1 || !is_unit_type(t)) return make_int(-1);
		Rules& R = g.mut_rules();
		for (int32_t k = kUnits; k < 402; k++) {
			if (!type_is(R.types[size_t(k)], t)) continue;
			R.types[size_t(k)].mana = n;
			R.types[size_t(k)].modified = 1;
		}
		for (int32_t w = 0; w < 8; w++)
			if (live_leader(g, w)) calc_unit_stats(g, w);
		return make_int(t);
	});

	// ---- map and start locations
	auto start_loc = [&g](NativeCall& c, size_t k) {  // get_starting_loc_x @9e9250 / _y @9e92a0: World +0x90 / +0xac
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w) || w >= int32_t(g.start_locs.size())) return make_int(-1);
		return make_int(g.start_locs[size_t(w)][k] << 2);
	};
	def("get_starting_loc_x", [start_loc](NativeCall& c) { return start_loc(c, 0); });
	def("get_starting_loc_y", [start_loc](NativeCall& c) { return start_loc(c, 1); });
	def("get_tileset", [&g](NativeCall&) {  // @9e4d20: tilesets.cur_tileset name
		return make_string(bhs::to_u16(g.tileset_name));
	});
	def("is_object_at", [&g](NativeCall& c) {  // @9f0b70: the object's (captain's) tile
		const int32_t w = c.arg_int(0) - 1;
		int32_t o = c.arg_int(1);
		if (!valid_object(g, w, o)) return make_int(-1);
		o = captain_of(g, w, o);
		const Object* ob = object_at(g, w, o);
		if (!ob) return make_int(-1);
		return make_int(tile_of(ob->x) == c.arg_int(2) && tile_of(ob->y) == c.arg_int(3) ? 1 : 0);
	});
	def("set_attrition_free_point", [&g](NativeCall& c) {  // @a02aa0: ScenarioData::attrition_free_points[who]
		const int32_t w = c.arg_int(0) - 1, x = c.arg_int(1), y = c.arg_int(2), r = c.arg_int(3);
		if (!live_leader(g, w) || !tile_ok(g, x, y) || r < 1) return make_int(-1);
		g.scen.attrition_free_points[size_t(w)].push_back({x, y, r});
		return make_int(1);
	});

	// ---- objects and types
	def("object_type", [&g](NativeCall& c) {  // @9f1580: the type name of a valid object, "" otherwise
		const Object* ob = valid_object(g, c.arg_int(0) - 1, c.arg_int(1));
		return make_string(ob ? U16(ob->ptype->name) : U16());
	});
	def("building_active", [&g](NativeCall& c) {  // @9f1ea0
		const Build* b = valid_build(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!b) return make_int(-1);
		return make_int((b->flags & objflag::kValid) && (b->flags & objflag::kActive) ? 1 : 0);
	});
	def("is_gathering", [&g](NativeCall& c) {  // @9f9420
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_object(g, w, c.arg_int(1))) return make_int(-1);
		const Unit* u = unit_at(g, w, c.arg_int(1));
		return make_int(u && unit_is_gathering(g, *u) ? 1 : 0);
	});
	def("garrisoned_in", [&g](NativeCall& c) {  // @9f2fb0: the building a unit is inside, -1
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_object(g, w, c.arg_int(1))) return make_int(-1);
		const Unit* u = unit_at(g, w, c.arg_int(1));
		if (!u || u->inside_up < 0) return make_int(-1);
		const Object* in = object_at(g, u->inside_up_who, u->inside_up);
		if (!in || in->is_unit) return make_int(-1);
		return make_int(u->inside_up);
	});
	def("disable_unit_transport", [&g](NativeCall& c) {  // @9f30f0: unit_masks2 |= DISABLE_TRANSPORT
		Unit* u = valid_unit(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!u) return make_int(-1);
		u->unit_masks2 |= umask2::kDisableTransport;
		return make_int(c.arg_int(1));
	});
	def("kill_unit_type_anim", [&g](NativeCall& c) {  // @9f6ea0: die with death animation anim - 1 (1..4)
		const int32_t w = c.arg_int(0) - 1, anim = c.arg_int(2);
		const U16 name = c.arg_str(1);
		int32_t t = -1;
		if (!name.empty()) {
			t = type_index(g, name);
			if (t < 0) return make_int(-1);
		}
		if (uint32_t(anim - 1) >= 4u || !valid_leader(g, w)) return make_int(-1);
		int32_t n = 0;
		for (int32_t k = 0; k < g.objects[size_t(w)].unit_mark; k++) {
			Unit* u = unit_at(g, w, k);
			if (!u || !(u->flags & objflag::kValid)) continue;
			if (t >= 1 ? !unit_is(g, *u, t) : t >= 0) continue;
			object_die(g, *u, anim - 1, -1, 0.0f);
			n++;
		}
		return make_int(n);
	});
	def("num_civilian_units", [&g](NativeCall& c) {  // @9e9e70: unit types of category 5
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		int32_t n = 0;
		for (int32_t t = kUnits; t < kUnits + 0x160; t++)
			if (g.type(t).cat == 5) n += uint16_t(g.leaders[size_t(w)].num_units[size_t(t - kUnits)]);
		return make_int(n);
	});
	def("num_civilian_buildings", [&g](NativeCall& c) {  // @9e9ce0: building types of category 0
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		int32_t n = 0;
		for (int32_t k = 0; k < 129; k++)
			if (g.type(kBuilds + k).cat == 0) n += uint16_t(g.leaders[size_t(w)].num_buildings[size_t(k)]);
		return make_int(n);
	});
	auto find_build_by = [&g, &fc](int32_t w, int32_t slot, const std::function<bool(const Build&)>& ok) {
		const int32_t mark = g.objects[size_t(w)].build_mark;
		int32_t& counter = fc[size_t(slot)];
		const int32_t start = (counter >= mark || counter < 0) ? kBuildBase : counter;
		int32_t i = start + 1;
		for (;;) {
			if (i >= mark) i = kBuildBase;
			const Build* b = build_at(g, w, i);
			if (b && (b->flags & objflag::kValid) && ok(*b)) {
				counter = i;
				return i;
			}
			i++;
			if (i == start + 1) return -1;
		}
	};
	def("find_build_with_type_name", [&g, &fc, find_build_by](NativeCall& c) {  // @9ec310 (counter 2)
		const int32_t w = c.arg_int(0) - 1;
		if (fc[2] < 0) fc[2] = kBuildBase;
		int32_t t = -1;
		if (!c.arg_str(1).empty()) {
			t = type_index(g, c.arg_str(1));
			if (t < 0 || !is_build_type(t)) return make_int(-1);
		}
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(find_build_by(w, 2, [&](const Build& b) {
			return (t < 0 || type_is(*b.ptype, t)) && (b.flags & objflag::kActive);
		}));
	});
	def("find_civilian_build", [&g, &fc, find_build_by](NativeCall& c) {  // @9ec630 (counter 0x15)
		const int32_t w = c.arg_int(0) - 1;
		const int32_t mark = uint32_t(w) < 8 ? g.objects[size_t(w)].build_mark : 0;
		if (fc[0x15] < 0 || mark <= fc[0x15]) fc[0x15] = kBuildBase;
		if (!live_leader(g, w)) return make_int(-1);
		return make_int(find_build_by(w, 0x15, [](const Build& b) {
			const Type& T = *b.ptype;
			// not military (build_flags 0x2000 / 0x10), or a city, or a gather building (0x40)
			return !(T.build_flags & 0x2010u) || type_is(T, kBuilds) || (T.build_flags & 0x40u);
		}));
	});
	def_order("set_rally", [&g](NativeCall& c) {  // @9f2020: Build::add_gather_point(tile centre, 1, QUEUE_NEW)
		Build* b = valid_build(g, c.arg_int(0) - 1, c.arg_int(1));
		if (!b) return make_int(-1);
		build_add_gather_point(g, *b, tile_centre(c.arg_int(2)), tile_centre(c.arg_int(3)), 1, kQueueNew);
		return make_int(1);
	});
	def_order("train_unit", [&g, &fc, find_build_by](NativeCall& c) {  // @9f4030 (counter 0x1b, no cost check)
		if (fc[0x1b] < 0) fc[0x1b] = kBuildBase;
		const int32_t num = c.arg_int(1);
		if (num < 1 || num > 2000) return make_int(-1);
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t0 = type_index(g, c.arg_str(2));
		if (t0 < 0 || !live_leader(g, w)) return make_int(-1);
		const int32_t t = current_upgrade(g, w, t0);
		const int32_t bt = get_graft(g, w, current_upgrade(g, w, g.type(t).where));
		const int32_t o = find_build_by(w, 0x1b, [bt](const Build& b) {
			return type_is(*b.ptype, bt) && (b.flags & objflag::kActive);
		});
		if (o < 0) return make_int(0);
		group_action_queue_up(g, push_one(g, w, o), t, num);
		return make_int(o);
	});
	auto tribe_type_name = [&g](NativeCall& c) {  // @a00d90: by TYPE name (+0xb0), the leaders' obsolete bit cleared
		const U16 tn = c.arg_str(0);
		int32_t t = -1;
		for (int32_t k = 0; !tn.empty() && k < kNumTypes; k++)
			if (bhs::ieq(U16(g.rules->types[size_t(k)].type_name), tn)) { t = k; break; }
		const int32_t tr = tribe_index(g, c.arg_str(1));
		if (tr < 0 || t < 0 || (!is_unit_type(t) && !is_build_type(t))) return -1;
		Type& T = g.mut_rules().types[size_t(t)];
		T.tribe_mask |= int32_t(1u << (tr & 31));
		T.modified = 1;
		for (int32_t w = 0; w < 8; w++) {
			Leader& l = g.leaders[size_t(w)];
			if ((l.flags & leaderflag::kValid) && l.tribe == tr) Leader::set_bit(l.obs_flags, t, false);
		}
		return t;
	};
	def("enable_type_by_tribe_with_type_name", [tribe_type_name](NativeCall& c) { return make_int(tribe_type_name(c)); });
	def("enable_type_by_tribe_with_type_name", [&g, tribe_type_name](NativeCall& c) {  // @a01090: + where / column / row
		const int32_t t = tribe_type_name(c);
		if (t < 0) return make_int(-1);
		if (is_build_type(t)) return make_int(1);
		const int32_t b = type_index(g, c.arg_str(2));
		if (b < 0 || !is_build_type(b)) return make_int(-1);
		Type& T = g.mut_rules().types[size_t(t)];
		T.where = b;
		T.grid_x = int8_t(c.arg_int(4));
		T.grid_y = int8_t(c.arg_int(3));
		return make_int(1);
	}, 1);
	def("enable_tech", [&g](NativeCall& c) {  // @9ea590: TechTypeData leader_off &= ~(1 << (who - 1))
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = type_index(g, c.arg_str(1));
		if (t < 0 || is_unit_type(t) || is_build_type(t) || !is_tech_type(t)) return make_int(-1);
		if (uint32_t(w) < 8) {
			Type& T = g.mut_rules().types[size_t(t)];
			T.leader_off = uint8_t(T.leader_off & ~(1u << w));
		}
		return make_int(t);
	});
	def("lose_upgrade", [&g](NativeCall& c) {  // @9eed00: Leader::lose_tech, stats, territory
		const int32_t w = c.arg_int(0) - 1;
		const int32_t t = type_index(g, c.arg_str(1));
		if (t < 0 || !live_leader(g, w) || !has_tech(g, w, t)) return make_int(-1);
		lose_tech(g, w, t);
		calc_unit_stats(g, w);
		calc_wall_stats(g, w);
		compute_all_territory(g);
		return make_int(has_tech(g, w, t) ? 0 : 1);
	});
	def("lose_current_age", [&g](NativeCall& c) {  // @9ee6a0: Leader::set_age(age - 1)
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w) || g.leaders[size_t(w)].age == 0x220) return make_int(-1);
		leader_set_age(g, w, g.leaders[size_t(w)].age - 1);
		return make_int(1);
	});

	// ---- economy counters
	def("num_units_built", [&g](NativeCall& c) {  // @9e9880: LeaderData +0x808
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w)) return make_int(-1);
		return make_int(g.leaders[size_t(w)].units_built);
	});
	def("num_good_collected", [&g](NativeCall& c) {  // @9e97d0: LeaderData +0x874 collected[good]
		const int32_t t = good_index(g, c.arg_str(1));
		const int32_t w = c.arg_int(0) - 1;
		if (t < 0 || !valid_leader(g, w)) return make_int(-1);
		const auto& col = g.leaders[size_t(w)].collected;
		return make_int(size_t(t) < col.size() ? col[size_t(t)] : 0);
	});
	def("get_commerce_cap", [&g](NativeCall& c) {  // @9fbcc0: resource_cap[good] / 16
		const int32_t t = good_index(g, c.arg_str(1));
		const int32_t w = c.arg_int(0) - 1;
		if (t < 0 || !live_leader(g, w)) return make_int(-1);
		const auto& cap = g.leaders[size_t(w)].resource_cap;
		return make_int(size_t(t) < cap.size() ? cap[size_t(t)] / 16 : 0);
	});
	def("resource_cap_warning", [&g](NativeCall& c) {  // @9f3720: over_cap[good] (the leader index as given)
		const int32_t w = c.arg_int(0);
		if (mp(g) || !live_leader(g, w)) return make_int(-1);
		const int32_t t = good_index(g, c.arg_str(1));
		if (t < 0 || w < 1) return make_int(-1);
		const auto& oc = g.leaders[size_t(w - 1)].over_cap;
		return make_int(size_t(t) < oc.size() ? oc[size_t(t)] : 0);
	});
	def("have_trade", [&g](NativeCall& c) {  // @9fcea0: a caravan in use trading with `whom`
		const int32_t w = c.arg_int(0) - 1, whom = c.arg_int(1) - 1;
		if (!live_leader(g, w) || !live_leader(g, whom)) return make_int(-1);
		for (const CaravanRec& r : g.caravans[size_t(w)])
			if ((r.caravan_flags & 1) && (r.whom == whom || r.whose == whom)) return make_int(1);
		return make_int(0);
	});
	def("num_rare_resources", [&g](NativeCall& c) {  // @a004b0: live rare goods the leader can use
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		int32_t n = 0;
		for (const GoodObj& good : g.goods) {
			if (!good.alive()) continue;
			const int32_t t = good.type;
			if (t == 5 || t == 0x21f || t == 6 || t == 0x1f) continue;  // oil, item, fish, whales
			if (type_avail(g, w, t, 1) != 0) n++;
		}
		return make_int(n);
	});
	def("find_resource", [&g, &fc](NativeCall& c) {  // @a015d0 (counter 0x1a)
		const int32_t n = int32_t(g.goods.size());
		if (fc[0x1a] < 0 || fc[0x1a] >= n) fc[0x1a] = 0;
		const int32_t t = type_index(g, c.arg_str(0));
		int32_t i = fc[0x1a] + 1;
		for (int guard = 0; i != fc[0x1a] && guard <= n + 1; guard++) {
			if (i < 0) i = 0;
			if (i >= n) { i = 0; continue; }
			const GoodObj& good = g.goods[size_t(i)];
			if (good.alive() && good.type == t) {
				fc[0x1a] = i + 1;
				return make_int(i);
			}
			i++;
		}
		return make_int(-1);
	});
	auto resource_pos = [&g](NativeCall& c, bool y) {  // resource_position_x @a016b0 / _y
		const int32_t i = c.arg_int(0);
		if (i < 0 || i >= int32_t(g.goods.size()) || !g.goods[size_t(i)].alive()) return make_int(-1);
		return make_int(tile_of(y ? g.goods[size_t(i)].y : g.goods[size_t(i)].x));
	};
	def("resource_position_x", [resource_pos](NativeCall& c) { return resource_pos(c, false); });
	def("resource_position_y", [resource_pos](NativeCall& c) { return resource_pos(c, true); });

	// ---- cities
	def("get_city_name", [&g](NativeCall& c) {  // @9efd00: the city of a city building
		const int32_t w = c.arg_int(0) - 1;
		const Build* b = valid_build(g, w, c.arg_int(1));
		if (!b || !type_is(*b->ptype, kBuilds) || b->city < 0) return make_string(U16());
		const auto& cl = g.cities[size_t(w)];
		return make_string(size_t(b->city) < cl.size() ? bhs::to_u16(cl[size_t(b->city)].name) : U16());
	});
	auto set_city_name = [&g](int32_t w, int32_t ci, const U16& raw) {
		std::u16string s = raw;
		while (!s.empty() && s.back() == u' ') s.pop_back();
		while (!s.empty() && s.front() == u' ') s.erase(s.begin());
		if (s.size() > 0x15) s.resize(0x15);
		if (s.empty() || ci < 0 || size_t(ci) >= g.cities[size_t(w)].size()) return -1;
		g.cities[size_t(w)][size_t(ci)].name = bhs::to_utf8(s);
		return 1;
	};
	def("rename_city", [&g, set_city_name](NativeCall& c) {  // @9effc0: by the city's current name
		const int32_t w = c.arg_int(0) - 1;
		if (!valid_leader(g, w)) return make_int(-1);
		return make_int(set_city_name(w, city_index(g, w, c.arg_str(1)), c.arg_str(2)));
	});
	def("rename_city", [&g, set_city_name](NativeCall& c) {  // @9f00d0: by the city building
		const int32_t w = c.arg_int(0) - 1;
		const Build* b = valid_build(g, w, c.arg_int(1));
		if (!b || b->city < 0) return make_int(-1);
		return make_int(set_city_name(w, b->city, c.arg_str(2)));
	}, 1);
	def("enable_city_defeat", [&g](NativeCall& c) {  // @9ffc40: leader_flags2 &= ~1
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		g.leaders[size_t(w)].flags2 &= ~leaderflag2::kNoCityDefeat;
		return make_int(1);
	});

	// ---- diplomacy
	def("offer_alliance", [&g](NativeCall& c) {  // @9fc270: Leader::action_treaty(whom, 2)
		const int32_t a = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, a) || !live_leader(g, b) || a == b) return make_int(-1);
		leader_action_treaty(g, a, b, 2);
		return make_int(1);
	});
	def("offer_accepted", [&g](NativeCall& c) {  // @9fcab0: Diplomacy[whom].agree == 1
		const int32_t a = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, a) || !live_leader(g, b)) return make_int(-1);
		return make_int(g.leaders[size_t(a)].dip[size_t(b)].agree == 1 ? 1 : 0);
	});
	def("set_contact", [&g](NativeCall& c) {  // @9fcde0: bit 0 of both treaties
		const int32_t a = c.arg_int(0) - 1, b = c.arg_int(1) - 1;
		if (!live_leader(g, a) || !live_leader(g, b)) return make_int(-1);
		Leader& la = g.leaders[size_t(a)];
		Leader& lb = g.leaders[size_t(b)];
		if (c.arg_int(2) == 0) {
			la.treaty(b) &= ~1;
			lb.treaty(a) &= ~1;
		} else {
			la.treaty(b) |= 1;
			lb.treaty(a) |= 1;
		}
		return make_int(1);
	});

	// ---- game settings and the local player
	def("set_difficulty", [&g](NativeCall& c) {  // @9e52f0: GameInfo.difficulty = n - 1 (1..6)
		const int32_t d = c.arg_int(0);
		if (d < 1 || d > 6) return make_int(-1);
		g.info.difficulty = uint8_t(d - 1);
		return make_int(1);
	});
	def("switch_player_control", [&g](NativeCall& c) {  // @9e5960 (single player): the console moves to `who`
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w) || mp(g)) return make_int(-1);
		const int32_t old = g.local_play;
		if (uint32_t(old) < 8) g.leaders[size_t(old)].flags &= ~leaderflag::kHuman;
		g.leaders[size_t(w)].flags |= leaderflag::kHuman;
		g.local_play = w;
		input(g).selected.clear();
		push_event(g, ScriptEvent::kCamera).a = CameraRequest::kNone;
		pres(g).events.back().text = "clear_selection";
		return make_int(1);
	});
	def("select_object", [&g](NativeCall& c) {  // @9f0760 (single player): the selection becomes that object
		const int32_t w = c.arg_int(0) - 1, tw = c.arg_int(1) - 1, o = c.arg_int(2);
		if (!live_leader(g, w) || !live_leader(g, tw) || mp(g) || !valid_object(g, tw, o)) return make_int(-1);
		ScriptInput& in = input(g);
		in.selected.assign(1, o);
		in.select_who = tw;
		ScriptEvent& e = push_event(g, ScriptEvent::kCamera);
		e.a = CameraRequest::kNone;
		e.text = "select_object";
		e.who = tw;
		e.x = o;
		return make_int(1);
	});
	def("resource_selected", [&g](NativeCall&) {  // @9f03a0: the good under the cursor is selected
		const ScriptInput& in = input(g);
		if (in.cursor_over_iface || mp(g)) return make_int(in.cursor_over_iface ? 0 : -1);
		if (!tile_ok(g, in.cursor_tx, in.cursor_ty)) return make_int(0);
		const int32_t good = find_good_at_wcoord(g, in.cursor_tx >> 2, in.cursor_ty >> 2);
		if (good < 0) return make_int(0);
		for (int32_t s : in.selected)
			if (s == good) return make_int(1);
		return make_int(0);
	});
	def("ui_hide_score", [&g](NativeCall&) {  // @9ff4c0: Window::hide(stat_win)
		ScriptEvent& e = push_event(g, ScriptEvent::kCamera);
		e.a = CameraRequest::kNone;
		e.text = "ui_hide_score";
		pres(g).score_hidden = true;
		return make_int(1);
	});

	// ---- scenario orders list (ScenarioData::objects_ignoring_orders)
	def("object_ignore_orders", [&g](NativeCall& c) {  // @a01850
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		g.scen.ignore_orders = 1;
		g.scen.objects_ignoring_orders[size_t(w)].push_back(c.arg_int(1));
		return make_int(1);
	});
	def("unit_obey_orders", [&g](NativeCall& c) {  // @a017d0: the entries of o become -1
		const int32_t w = c.arg_int(0) - 1;
		if (!live_leader(g, w)) return make_int(-1);
		for (int32_t& v : g.scen.objects_ignoring_orders[size_t(w)])
			if (v == c.arg_int(1)) v = -1;
		return make_int(1);
	});

	// ---- CtW
	auto objective_text = [&g](NativeCall& c) {  // ctw_change_objective_text @a01a60: MessageWin::change_ctw_objective
		const U16 id = c.arg_str(0);
		for (ScriptObjective& o : pres(g).objectives)
			if (bhs::ieq(bhs::to_u16(o.id), id)) o.text = bhs::to_utf8(c.arg_str(1));
		return make_int(1);
	};
	def("ctw_change_objective_text", objective_text);
	def("ctw_remove_objective", [&g](NativeCall& c) {  // @a01b20: MessageWin::remove_ctw_objective
		const U16 id = c.arg_str(0);
		auto& v = pres(g).objectives;
		v.erase(std::remove_if(v.begin(), v.end(), [&](const ScriptObjective& o) { return bhs::ieq(bhs::to_u16(o.id), id); }),
		        v.end());
		return make_int(1);
	});
	def("ctw_reinforcements_arrived", [&g](NativeCall& c) {  // @9e8d20: read and clear the flag
		const int32_t w = c.arg_int(0) - 1;
		if (!g.ctw_campaign || !live_leader(g, w)) return make_int(-1);
		uint8_t& f = g.scen.reinforcements_arrived[size_t(w)];
		if (!f) return make_int(0);
		f = 0;
		return make_int(1);
	});
	def("get_attack_terr_str", [&g](NativeCall&) {  // @9e61e0: the attacked node's level + 1
		const CtwGame* cg = g.ctw_campaign;
		if (!g.ctw || !cg || cg->link < 0 || cg->link >= int32_t(cg->available_links.size())) return make_int(-1);
		const CtwNodeLink& lk = cg->alink(cg->link);
		if (lk.to < 0 || lk.to >= int32_t(cg->nodes.size())) return make_int(-1);
		return make_int(cg->nodes[size_t(lk.to)].level + 1);
	});
	def("defeat_attacker_and_allies", [&g](NativeCall&) {  // @9e5f60: the attacking tribe's leader and its allies
		const CtwGame* cg = g.ctw_campaign;
		if (!g.ctw || !cg || cg->link < 0 || cg->link >= int32_t(cg->available_links.size())) return make_int(-1);
		const CtwNodeLink& lk = cg->alink(cg->link);
		if (lk.from < 0 || lk.from >= int32_t(cg->nodes.size())) return make_int(-1);
		const int32_t tribe = ctw::master(*cg, lk.from);
		for (int32_t i = 0; i < 8; i++) {
			if (!(g.leaders[size_t(i)].flags & leaderflag::kValid) || g.leaders[size_t(i)].tribe != tribe) continue;
			for (int32_t j = 0; j < 8; j++) {
				if (j == i || (g.leaders[size_t(j)].diplos(i) == 2 && g.leaders[size_t(i)].diplos(j) == 2))
					leader_defeat(g, j, 0, -1, 0);
			}
			leader_defeat(g, i, 0, -1, 0);
			return make_int(1);
		}
		return make_int(-1);
	});
}

}  // namespace sf
}  // namespace ron::sim
