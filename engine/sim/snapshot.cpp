// The whole simulation state as bytes (see snapshot.hpp).
#include "sim/snapshot.hpp"

#include <cstdio>
#include <cstdlib>

#include "sim/game.hpp"
#include "sim/script_host.hpp"

namespace ron::sim {

// pathfinder.cpp: the time-sliced search trees (pointers into the node arena become indices).
void snapshot_search(snap::Ar& a, std::unique_ptr<SavedSearch, SavedSearchDel>& s);
BlockSnapshot* saved_search_blocks(SavedSearch* s);

namespace snap {

void io(Ar& a, std::unique_ptr<SavedSearch, SavedSearchDel>& s) { snapshot_search(a, s); }

// ---- structs with non-trivial members (blob: the bytes, then the listed members)

void io(Ar& a, Unit& u) { blob(a, u, u.ptype, u.launching, u.path, u.orders, u.guys, u.openlist); }
void io(Ar& a, BuildQueue& q) { blob(a, q, q.queue); }
void io(Ar& a, Build& b) { blob(a, b, b.ptype, b.launching, b.build_queue, b.gather_from, b.gather); }
void io(Ar& a, Ammo& m) { blob(a, m, m.path); }
void io(Ar& a, Order& o) { blob(a, o, o.wp_x, o.wp_y); }
void io(Ar& a, ObjectList& l) { blob(a, l, l.units, l.builds); }
void io(Ar& a, Leader& l) {
	blob(a, l, l.name, l.oil_patches, l.new_rares, l.prod_script, l.oil_wells, l.mil_trainers);
}
void io(Ar& a, City& c) { blob(a, c, c.vans, c.name); }
void io(Ar& a, CaravanRec& c) { blob(a, c, c.road, c.search); }
void io(Ar& a, PlacedRange& r) { blob(a, r, r.solid, r.tiles); }
void io(Ar& a, HeroRec& h) { blob(a, h, h.spells); }
void io(Ar& a, NukeBlast& n) { blob(a, n, n.damaged); }
void io(Ar& a, Heights& h) { blob(a, h, h.h); }
void io(Ar& a, Region& r) { blob(a, r, r.coords); }
void io(Ar& a, Regions& r) { blob(a, r, r.r); }
void io(Ar& a, World& w) {
	blob(a, w, w.wdata, w.tdata, w.seen, w.seen2, w.seen3, w.wcoord_seen, w.danger, w.coll_blocks,
	     w.free_coll_blocks);
}
void io(Ar& a, ScenarioData::Goal& g) { blob(a, g, g.id, g.message); }
void io(Ar& a, ScenarioData::Group& g) { blob(a, g, g.name, g.ids); }
void io(Ar& a, ScenarioData& d) {
	blob(a, d, d.goals, d.groups, d.involved_objects, d.objects_ignoring_orders, d.attrition_free_points, d.extra_starting_locs,
	     d.victory_message, d.defeat_message);
}
void io(Ar& a, PathFinder& p) {
	BlockSnapshot* keep = p.blocklist;
	uint8_t linked = keep != nullptr;
	a.raw(&linked, 1);
	blob(a, p, p.lists, p.blocklist);
	p.blocklist = !a.loading ? keep : linked && p.lists ? saved_search_blocks(p.lists.get()) : nullptr;
}
void io(Ar& a, ScriptEvent& e) { blob(a, e, e.text, e.text2, e.text3, e.text4); }
void io(Ar& a, ScriptObjective& o) { blob(a, o, o.id, o.text, o.sound); }
void io(Ar& a, ScriptArrow& r) { blob(a, r, r.pts); }
void io(Ar& a, ScriptPresentation& p) {
	blob(a, p, p.events, p.objectives, p.scenario_message, p.arrows, p.arrow_pts, p.flags, p.victory_message, p.defeat_message,
	     p.music_mood, p.unit_scale);
}
void io(Ar& a, ScriptTimers::Timer& t) { blob(a, t, t.name); }
void io(Ar& a, ScriptTimers& t) { field(a, t.list); }
void io(Ar& a, ScriptHost::Sound& s) { blob(a, s, s.name, s.path); }
void io(Ar& a, ScriptHost::XmlNode& n) { fields(a, n.name, n.attribs, n.children); }
// The rules tables (own_rules).
void io(Ar& a, U16Array& u) { blob(a, u, u.v); }
void io(Ar& a, TexInfo& t) { blob(a, t, t.id); }
void io(Ar& a, BuildMask& m) { blob(a, m, m.data); }
void io(Ar& a, DooberMask& m) { blob(a, m, m.data, m.words); }
void io(Ar& a, Type& t) {
	blob(a, t, t.display_name, t.name, t.graph_name, t.help_name, t.type_name, t.abbrev, t.desc, t.is_list,
	     t.is_strict_list, t.relative_value, t.mask_name, t.doober_name, t.mask, t.doober_mask, t.tex,
	     t.alternate_name);
}
void io(Ar& a, Tribe& t) { blob(a, t, t.file, t.name, t.eng_name, t.old_name, t.cities); }
// Script values (shared: a variable and an array element can be the same object).
void io(Ar& a, bhs::Value& v) { blob(a, v, v.s, v.elems, v.blank); }

}  // namespace snap

namespace {

using namespace snap;

// The scripts' run-time state: per loaded file (by source path) the static variables and trigger bits of each
// script. A file the game has not loaded yet is compiled first.
void walk_runtime(Ar& a, ScriptHost& h) {
	bhs::Runtime& rt = h.rt;
	uint32_t n = a.count(rt.files.size());
	for (uint32_t k = 0; k < n && a.ok; k++) {
		std::string src = a.loading ? std::string() : rt.files[k]->source_file;
		field(a, src);
		bhs::RtFile* f = nullptr;
		for (int pass = 0; pass < 2 && !f; pass++) {
			for (auto& p : rt.files)
				if (p && p->source_file == src) f = p.get();
			if (!f && a.loading && pass == 0 && !h.compile(src, nullptr)) break;
		}
		if (!f) {
			a.ok = false;
			return;
		}
		uint32_t ns = a.count(f->scripts.size());
		if (ns != f->scripts.size()) {
			a.ok = false;
			return;
		}
		for (bhs::RtScript& sc : f->scripts) fields(a, sc.static_vars, sc.trigger_bit_count, sc.trigger_bits);
	}
}

void walk(Ar& a, Game& g) {
	static const bool trace = std::getenv("RON_SNAP_TRACE") != nullptr;
#define M(x) (trace && !a.loading ? (void)std::printf("snap %8zu %s\n", a.out->size(), #x) : (void)0), field(a, x)
	// The rules tables, when scripts rewrote them.
	uint8_t own = g.own_rules != nullptr;
	a.raw(&own, 1);
	if (own) {
		if (a.loading && !g.own_rules) g.mut_rules();
		field(a, g.own_rules->types);
		field(a, g.own_rules->balance);
		field(a, g.own_rules->tribes);
		field(a, g.own_rules->constants);
	}
	M(g.info);
	M(g.world);
	M(g.regions);
	M(g.heights);
	M(g.rng);
	M(g.frame);
	M(g.tick);
	M(g.seed);
	M(g.leaders);
	M(g.objects);
	M(g.daemon);
	M(g.market);
	M(g.groups);
	M(g.forms);
	M(g.pathfinder);
	M(g.total_units);
	M(g.grouppath);
	M(g.group_cols);
	M(g.ammo);
	M(g.ammo_counter);
	M(g.deaths);
	M(g.fire_proj);
	M(g.range_swap_type);
	M(g.range_swap_value);
	M(g.editor);
	M(g.scripted_rules);
	M(g.ctw);
	M(g.multiplayer);
	M(g.field_battle);
	M(g.ai_speed);
	M(g.start_locs);
	M(g.goods);
	M(g.items);
	M(g.good_mark);
	M(g.herds);
	M(g.everyone_mask);
	M(g.scen_ally_mask);
	M(g.scen_diplomacy_setting);
	M(g.reveal_points);
	M(g.cities);
	M(g.forts);
	M(g.wonder_records);
	M(g.unbuilt_cities);
	M(g.unbuilt_forts);
	M(g.unbuilt_wonders);
	M(g.wonders);
	M(g.terra_cotta_total);
	M(g.world_pop);
	M(g.world_cities);
	M(g.starting);
	M(g.farms);
	M(g.hold_doobers);
	M(g.world_total_land);
	M(g.buildings_gather);
	M(g.scen_plunder);
	M(g.caravans);
	M(g.heroes);
	M(g.specials);
	M(g.supplies);
	M(g.queue_fail);
	M(g.check_borders_budget);
	M(g.world_seed);
	M(g.armageddon);
	M(g.game_over);
	M(g.victory_checked);
	M(g.musical_chairs);
	M(g.player_speed);
	M(g.cannon_time_who);
	M(g.cannon_time_stamp);
	M(g.attrition_warn_frame);
	M(g.pop_cap_frame);
	M(g.nukes);
	M(g.pop_warned);
	M(g.caravan_warned);
	M(g.attrition_warned);
	M(g.mountains);
	M(g.armies);
	M(g.armies_find_dist);
	M(g.find_dist);
	M(g.find_who);
	M(g.ai_off);
	M(g.scenario_loading);
	M(g.scenario_mode);
	M(g.building_unit_bonus);
	M(g.building_resource_bonus);
	M(g.scen);
#undef M
	// The scripts' run-time state.
	uint8_t has_scripts = g.scripts != nullptr;
	a.raw(&has_scripts, 1);
	if (has_scripts && !g.scripts) a.ok = false;
	if (has_scripts && g.scripts) {
		ScriptHost& h = *g.scripts;
		fields(a, h.scenario_script, h.general_powers_script, h.timers, h.find_counters, h.pres,
		       h.scenario_dir, h.sound, h.xml_files, h.ctw_ints, h.ctw_strs, h.xml_root, h.xml_curr, h.xml_parent,
		       h.xml_elements, h.xml_curr_entry, h.xml_curr_index);
		walk_runtime(a, h);
	}
}

// Pointers rebuilt after a load: object types, the pathfinder's block snapshot.
void relink(Game& g) {
	for (ObjectList& l : g.objects) {
		for (auto& u : l.units)
			if (u) u->ptype = u->type >= 0 && u->type < kNumTypes ? &g.type(u->type) : nullptr;
		for (auto& b : l.builds)
			if (b) b->ptype = b->type >= 0 && b->type < kNumTypes ? &g.type(b->type) : nullptr;
	}
}

constexpr uint32_t kMagic = 0x50414e53;  // "SNAP"

}  // namespace

uint32_t snapshot_layout() {
	const size_t sizes[] = {sizeof(Game), sizeof(Leader), sizeof(Unit), sizeof(Build), sizeof(Object), sizeof(Order),
	                        sizeof(Guy), sizeof(PathData), sizeof(World), sizeof(WData), sizeof(CollBlock),
	                        sizeof(City), sizeof(Army), sizeof(Type), sizeof(ScenarioData), sizeof(GoodObj), sizeof(HerdRec),
	                        sizeof(Ammo), sizeof(Group), sizeof(FormData), sizeof(Region)};
	// Explicit schema revision: bump whenever the walk or a field meaning changes.
	uint32_t h = 2166136261u ^ 0x00000006u;
	for (size_t s : sizes) h = (h ^ uint32_t(s)) * 16777619u;
	return h;
}

std::vector<uint8_t> snapshot_save(const Game& cg) {
	Game& g = const_cast<Game&>(cg);  // the walk is shared with loading; saving only reads
	std::vector<uint8_t> out;
	Ar a;
	a.out = &out;
	uint32_t head[2] = {kMagic, snapshot_layout()};
	a.raw(head, sizeof head);
	walk(a, g);
	return out;
}

bool snapshot_load(Game& g, const std::vector<uint8_t>& bytes, std::string* error) {
	Ar a;
	a.loading = true;
	a.in = bytes.data(), a.size = bytes.size();
	uint32_t head[2] = {};
	a.raw(head, sizeof head);
	if (!a.ok || head[0] != kMagic || head[1] != snapshot_layout()) {
		if (error) *error = "snapshot from another build";
		return false;
	}
	walk(a, g);
	if (!a.ok || a.pos != a.size) {
		if (error) *error = "snapshot does not fit this game";
		return false;
	}
	relink(g);
	return true;
}

}  // namespace ron::sim
