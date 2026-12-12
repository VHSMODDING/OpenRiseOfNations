#include "sim/checksum.hpp"
#include "sim/game.hpp"
#include "sim/script_host.hpp"
#include <cstring>
namespace ron::sim {
struct Fnv {
	uint64_t h = 0xcbf29ce484222325ull;
	void add(uint32_t v) {
		for (int i = 0; i < 4; i++) {
			h ^= (v >> (8 * i)) & 0xff;
			h *= 0x100000001b3ull;
		}
	}
	void add(int32_t v) { add(uint32_t(v)); }
	void add_bytes(const std::vector<uint8_t>& v) {
		for (uint8_t b : v) {
			h ^= b;
			h *= 0x100000001b3ull;
		}
	}
};

void hash_value(Fnv& f, const bhs::VP& v) {
	f.add(uint32_t(bool(v)));
	if (!v) return;
	f.add(uint32_t(v->cls)); f.add(v->data_type); f.add(v->i);
	uint32_t bits; std::memcpy(&bits, &v->f, sizeof bits); f.add(bits);
	f.add(uint32_t(v->s.size())); for (auto c : v->s) f.add(uint32_t(c));
	f.add(uint32_t(v->elems.size())); for (const auto& e : v->elems) hash_value(f, e);
	hash_value(f, v->blank);
}

uint64_t state_digest(const Game& g) {
	Fnv f;
	f.add(uint32_t(g.frame));
	f.add(g.rng.seed());
	for (int32_t who = 0; who < kNumLeaders; who++) {
		const Leader& ld = g.leaders[size_t(who)];
		f.add(ld.production_ai), f.add(ld.prod_script_on), f.add(ld.prod_step);
		// AI state (ai-spec): personality, sites, make list, census summary, trainer list, armies.
		{
			const Personality& p = ld.pers;
			for (int32_t v : {p.rush, p.cities, p.upgrades, p.arms, p.army, p.army_size, p.raid, p.invade,
			                  p.target, p.strategy, p.raze, p.spells, p.forts, p.nukes, p.air, p.naval,
			                  p.market, p.scouts, p.civilians, p.early_army, p.friendly_human, p.alliance_human,
			                  p.friendly_ai, p.alliance_ai}) f.add(v);
			for (const Site& st : ld.sites) f.add(uint32_t(st.wx)), f.add(uint32_t(st.wy)), f.add(uint32_t(st.val)), f.add(uint32_t(st.rank));
			for (const MakeObject& m : ld.make_list) f.add(uint32_t(m.t)), f.add(uint32_t(m.val)), f.add(uint32_t(m.num));
			f.add(ld.site_mark), f.add(uint32_t(ld.effective_pop)), f.add(uint32_t(ld.free_peasants)), f.add(uint32_t(ld.gatherers));
			for (int32_t e : ld.econ) f.add(uint32_t(e));
			for (int32_t o : ld.mil_trainers) f.add(uint32_t(o));
			if (who < 8) {
				for (const Army& A : g.armies[size_t(who)]) {
					f.add(uint32_t(A.valid));
					if (A.valid) f.add(uint32_t(A.status)), f.add(uint32_t(A.city)), f.add(uint32_t(A.target_o)), f.add(uint32_t(A.num_units));
				}
			}
		}
		const ObjectList& L = g.objects[size_t(who)];
		f.add(L.unit_mark);
		f.add(uint32_t(L.obj_ctr));
		for (int32_t o = 0; o < L.unit_mark; o++) {
			const Unit* u = g.unit(who, o);
			if (!u) continue;
			f.add(uint32_t(u->flags));
			if (!u->alive()) {
				f.add(uint32_t(u->hold_frames));
				continue;
			}
			f.add(u->x), f.add(u->y), f.add(u->z), f.add(u->angle), f.add(u->dest_angle);
			f.add(int32_t(u->mylos)), f.add(int32_t(u->visible)), f.add(int32_t(u->infiltrated));
			f.add(u->unit_masks), f.add(int32_t(u->group)), f.add(int32_t(u->collide)), f.add(int32_t(u->idle));
			f.add(u->damage), f.add(int32_t(u->damage_frac)), f.add(int32_t(u->recharging)), f.add(u->unit_masks2);
			f.add(int32_t(u->o_up)), f.add(int32_t(u->o_down)), f.add(int32_t(u->targeted)), f.add(int32_t(u->cavarch_o));
			f.add(int32_t(u->near_o)), f.add(int32_t(u->damage_frame));
			f.add(uint32_t(u->orders.size()));
			for (const Order& o2 : u->orders) {
				f.add(int32_t(o2.type)), f.add(uint32_t(o2.flags)), f.add(o2.x), f.add(o2.y), f.add(o2.dest);
				f.add(o2.dest_x), f.add(o2.dest_y), f.add(o2.pause), f.add(o2.retry), f.add(o2.attempts);
				f.add(o2.ox), f.add(o2.whom), f.add(uint32_t(o2.uid)), f.add(int32_t(o2.mandatory));
			}
			f.add(uint32_t(u->path.size()));
			for (const PathData& p : u->path) f.add(p.x), f.add(p.y), f.add(p.tol), f.add(p.flags);
			for (const Guy& gy : u->guys) {
				f.add(gy.x), f.add(gy.y), f.add(gy.z), f.add(gy.angle), f.add(int32_t(gy.cur_anim));
				f.add(gy.cur_time), f.add(gy.end_time), f.add(gy.avg_speed);
			}
		}
	}
	for (const Group& gr : g.groups.g) {
		if (gr.num == 0) continue;
		f.add(gr.id), f.add(gr.num), f.add(gr.form), f.add(gr.speed), f.add(gr.order_num);
		for (int32_t i = 0; i < gr.num; i++) f.add(int32_t(gr.list[size_t(i)])), f.add(gr.off_x[size_t(i)]), f.add(gr.off_y[size_t(i)]);
	}
	for (int32_t r : g.daemon.repaths) f.add(r);
	f.add(g.market.tick);
	for (int32_t i = 0; i < 6; i++) {
		f.add(g.market.level[size_t(i)]), f.add(g.market.flux[size_t(i)]), f.add(g.market.next_flux[size_t(i)]);
		f.add(g.market.delta_flux[size_t(i)]), f.add(g.market.flux_length[size_t(i)]);
	}
	f.add(g.daemon.busy);
	// Fog of war (docs/fog-spec.md): buildings' memory, leaders' vision state, goods / items, the five grids.
	for (int32_t who = 0; who < kNumLeaders; who++) {
		const ObjectList& L = g.objects[size_t(who)];
		f.add(L.build_mark);
		for (const auto& b : L.builds) {
			if (!b) continue;
			f.add(uint32_t(b->flags));
			if (!b->alive()) continue;
			f.add(int32_t(b->mylos)), f.add(int32_t(b->visible)), f.add(int32_t(b->infiltrated));
			f.add(uint32_t(b->ever_seen)), f.add(uint32_t(b->ever_seen_completed));
		}
		const Leader& l = g.leaders[size_t(who)];
		f.add(l.flags), f.add(uint32_t(l.ally_mask)), f.add(l.explored);
		for (int32_t d : l.diplo) f.add(d);
		f.add(uint32_t(l.oil_patches.size()));
		for (int32_t i : l.oil_patches) f.add(i);
		f.add(uint32_t(l.new_rares.size()));
		for (int32_t i : l.new_rares) f.add(i);
	}
	for (const GoodObj& gd : g.goods) f.add(uint32_t(gd.flags) | uint32_t(gd.ever_seen) << 8);
	for (const GoodObj& it : g.items) f.add(uint32_t(it.flags) | uint32_t(it.ever_seen) << 8);
	for (const HerdRec& h : g.herds) f.add(uint32_t(h.flags)), f.add(uint32_t(h.dest_x)), f.add(uint32_t(h.dest_y));
	f.add_bytes(g.world.seen);
	f.add_bytes(g.world.seen2);
	f.add_bytes(g.world.seen3);
	f.add_bytes(g.world.wcoord_seen);
	for (const WData& d : g.world.wdata) f.add(uint32_t(d.was_seen) | uint32_t(uint16_t(d.down)) << 8);
	// Combat: buildings, ammo, corpses, leader statistics.
	for (int32_t who = 0; who < kNumLeaders; who++) {
		const ObjectList& L = g.objects[size_t(who)];
		f.add(L.build_mark);
		for (int32_t o = kBuildBase; o < L.build_mark; o++) {
			const Object* b = g.object(who, o);
			if (!b) continue;
			f.add(uint32_t(b->flags)), f.add(b->damage), f.add(uint32_t(b->hold_frames));
			const Build* bb = static_cast<const Build*>(b);
			f.add(int32_t(bb->attack_ox)), f.add(int32_t(bb->recharging));
		}
		const Leader& l = g.leaders[size_t(who)];
		f.add(l.score_combat), f.add(l.units_killed), f.add(l.units_lost), f.add(l.retarget_budget);
	}
	f.add(uint32_t(g.ammo.size())), f.add(g.ammo_counter);
	for (const Ammo& a : g.ammo) {
		if (!a.in_use()) continue;
		f.add(uint32_t(a.flags)), f.add(a.ex), f.add(a.ey), f.add(a.ez), f.add(a.cur_time), f.add(a.total_time);
		f.add(a.ox), f.add(a.whom);
	}
	for (const DeathObj& d : g.deaths) {
		if (!d.valid) continue;
		f.add(d.who), f.add(d.o), f.add(d.x), f.add(d.y), f.add(d.anim), f.add(d.cur_frame);
	}
	// Production: stockpiles, population, tech bits, buildings' construction / queues / rally points, cities, grid.
	for (int32_t who = 0; who < kNumLeaders; who++) {
		const Leader& l = g.leaders[size_t(who)];
		for (int32_t k = 0; k < 6; k++) f.add(l.bucket[size_t(k)]), f.add(l.escrow[size_t(k)]);
		f.add(l.age), f.add(l.epochs), f.add(l.discovered), f.add(l.pop), f.add(l.pop_cap), f.add(l.control);
		f.add(l.active), f.add(l.caras), f.add(l.pop_issues), f.add(l.city_num), f.add(l.city_mark), f.add(l.flags2);
		f.add(l.buildings_built), f.add(l.cities_built), f.add(l.wonders_built), f.add(l.defense), f.add(l.units_built);
		f.add(l.gov), f.add(l.tech_frame), f.add(l.peasants), f.add(l.combat_units), f.add(l.combat_queued);
		f.add_bytes(std::vector<uint8_t>(l.tech.begin(), l.tech.end()));
		for (int32_t t = 0; t < kNumTypes; t++)
			if (l.num_queued[size_t(t)]) f.add(t), f.add(int32_t(l.num_queued[size_t(t)]));
		for (size_t t = 0; t < l.num_buildings.size(); t++)
			if (l.num_buildings[t] || l.high_buildings[t]) f.add(int32_t(t)), f.add(int32_t(l.num_buildings[t])), f.add(int32_t(l.high_buildings[t]));
		for (size_t t = 0; t < l.num_units.size(); t++)
			if (l.num_units[t]) f.add(int32_t(t)), f.add(int32_t(l.num_units[t]));
		const ObjectList& L = g.objects[size_t(who)];
		for (int32_t o = kBuildBase; o < L.build_mark; o++) {
			const Build* b = g.build(who, o);
			if (!b || !b->alive()) continue;
			f.add(b->type), f.add(b->x), f.add(b->y), f.add(b->job_counter), f.add(b->job_counter_2);
			f.add(int32_t(b->helpers)), f.add(uint32_t(b->build_masks)), f.add(int32_t(b->queued)), f.add(b->myhits);
			f.add(b->construct_hits), f.add(int32_t(b->city)), f.add(int32_t(b->gather_max)), f.add(int32_t(b->stance));
			for (int32_t i = 0; i < b->queued && i < b->build_queue.queue_size; i++)
				f.add(int32_t(b->build_queue.queue[size_t(i)].type)), f.add(b->build_queue.queue[size_t(i)].job_counter);
			for (const GatherPoint& gp : b->gather) f.add(gp.x), f.add(gp.y), f.add(int32_t(gp.action));
			f.add(uint32_t(b->gather_from.size()));
			for (const auto& t : b->gather_from) f.add(t[0]), f.add(t[1]);
		}
		if (who < 8) {
			for (const City& c : g.cities[size_t(who)]) {
				f.add(uint32_t(c.city_flags)), f.add(int32_t(c.o)), f.add(int32_t(c.pop)), f.add(int32_t(c.race));
				f.add(int32_t(c.founder)), f.add(int32_t(c.was_capital_flags)), f.add(c.capture_stamp), f.add(c.capture_strength);
				f.add(c.assimilation_timer), f.add(c.reduce_stamp), f.add(int32_t(c.plundered));
			}
		}
		// Capture / defeat / victory (docs/capture-spec.md).
		f.add(l.flags), f.add(l.cities_captured), f.add(l.cities_lost), f.add(l.defeated_by), f.add(l.defeat_stamp);
		f.add(l.lost_capital_stamp), f.add(l.lost_capital_timer), f.add(l.lost_capital_modifier);
		f.add(l.popwin_stamp), f.add(l.popwin_timer), f.add(l.wonderwin_stamp), f.add(l.wonderwin_timer);
	}
	f.add(uint32_t(g.game_over)), f.add(g.musical_chairs);
	// Scenario script state (ScenarioData, sim/scenario_data.hpp; the script timers and find counters of ScriptHost).
	{
		const ScenarioData& sd = g.scen;
		for (int32_t w = 0; w < 8; w++) {
			f.add(uint32_t(sd.goals[size_t(w)].size()));
			for (const auto& gl : sd.goals[size_t(w)]) f.add(uint32_t(gl.completed)), f.add(uint32_t(gl.id.size()));
			for (int16_t v : sd.units_killed[size_t(w)]) f.add(uint32_t(uint16_t(v)));
			for (int16_t v : sd.builds_destroyed[size_t(w)]) f.add(uint32_t(uint16_t(v)));
			f.add(sd.last_razed[size_t(w)]), f.add(uint32_t(sd.city_lost_to[size_t(w)])), f.add(sd.pop_cap[size_t(w)]);
			f.add(sd.last_unit_built_o[size_t(w)]);
		}
		f.add(uint32_t(sd.city_lost)), f.add(uint32_t(sd.groups.size()));
		for (const auto& gr : sd.groups) {
			f.add(uint32_t(gr.who));
			for (int32_t o : gr.ids) f.add(uint32_t(o));
		}
		for (int32_t o : sd.involved_objects) f.add(uint32_t(o));
		f.add(uint32_t(sd.units_free | (sd.buildings_free << 1) | (sd.techs_free << 2)));
		f.add(uint32_t(g.buildings_gather | (g.building_unit_bonus << 1) | (g.building_resource_bonus << 2)));
		if (const ScriptHost* h = g.scripts.get()) {
			for (int32_t c : h->find_counters) f.add(uint32_t(c));
			for (const auto& t : h->timers.list) f.add(uint32_t(t.expiry)), f.add(uint32_t(t.name.size()));
		}
	}
	// Economy: the leaders' LeaderDataEncrypt fields and savings, units' and buildings' gather state, farms, caravans.
	for (int32_t who = 0; who < kNumLeaders; who++) {
		const Leader& l = g.leaders[size_t(who)];
		for (int32_t k = 0; k < 6; k++) {
			f.add(l.leftover[size_t(k)]), f.add(l.over_cap[size_t(k)]), f.add(l.resources[size_t(k)]);
			f.add(l.income[size_t(k)]), f.add(l.escrow_rate[size_t(k)]), f.add(l.collected[size_t(k)]);
			f.add(l.tributes[size_t(k)]);
		}
		for (int32_t c : l.resource_cap) f.add(c);
		f.add(l.gather_stamp), f.add(l.known_rares), f.add(l.tribute_sent), f.add(l.tribute_received);
		for (uint8_t b : l.rare_owned) f.add(uint32_t(b));
		for (uint8_t b : l.rare) f.add(uint32_t(b));
		for (int32_t r : l.rares_collected) f.add(r);
		for (const Leader::Deal& d : l.dip) {
			f.add(d.agree), f.add(d.any_offer), f.add(d.treaty);
			for (int32_t k = 0; k < 6; k++) f.add(d.offers[size_t(k)]), f.add(d.dows[size_t(k)]);
		}
		f.add(uint32_t(l.oil_wells.size()));
		for (int16_t o : l.oil_wells) f.add(int32_t(o));
		const ObjectList& L = g.objects[size_t(who)];
		for (int32_t o = 0; o < L.unit_mark; o++) {
			const Unit* u = g.unit(who, o);
			if (!u || !u->alive()) continue;
			f.add(int32_t(u->gather_down)), f.add(int32_t(u->good_obj)), f.add(u->rare), f.add(int32_t(u->doober));
			f.add(int32_t(u->cara)), f.add(int32_t(u->animal_ox));
			for (const Order& o2 : u->orders) {
				if (o2.type == kGather)
					f.add(o2.g_tx), f.add(o2.g_ty), f.add(o2.wait), f.add(int32_t(o2.goto_build)), f.add(int32_t(o2.dist_mod)),
					    f.add(int32_t(o2.been_there));
				else if (o2.type == kTradeRoute)
					f.add(o2.oxx), f.add(o2.whose), f.add(o2.started), f.add(o2.loaded);
			}
		}
		for (int32_t o = kBuildBase; o < L.build_mark; o++) {
			const Build* b = g.build(who, o);
			if (!b || !b->alive()) continue;
			f.add(int32_t(b->gather_down)), f.add(int32_t(b->fort));
		}
		if (who < 8) {
			for (const City& c : g.cities[size_t(who)]) {
				f.add(int32_t(c.trade_val)), f.add(uint32_t(c.granary) | uint32_t(c.lumber_mill) << 8 | uint32_t(c.smelter) << 16);
				for (int32_t t : c.traded_with) f.add(t);
				f.add(uint32_t(c.vans.size()));
			}
			for (const CaravanRec& r : g.caravans[size_t(who)])
				f.add(int32_t(r.city2)), f.add(int32_t(r.city3)), f.add(uint32_t(r.caravan_flags)), f.add(int32_t(r.o));
		}
	}
	f.add(uint32_t(g.farms.size()));
	for (const FarmRec& fr : g.farms) {
		f.add(fr.who), f.add(fr.o), f.add(uint32_t(fr.valid) | uint32_t(fr.farm_type) << 8);
		for (int32_t x = 0; x < 4; x++)
			for (int32_t y = 0; y < 4; y++) {
				float p = fr.percent[size_t(x)][size_t(y)];
				uint32_t bits;
				std::memcpy(&bits, &p, 4);
				f.add(bits), f.add(uint32_t(fr.status[size_t(x)][size_t(y)]));
			}
	}
	f.add(uint32_t(g.hold_doobers.size()));
	for (uint16_t m : g.world.tdata) f.add(uint32_t(m));
	// Unit occupancy bits.
	for (size_t i = 0; i < g.world.wdata.size(); i++) {
		const int32_t b = g.world.wdata[i].block;
		if (b < 0) continue;
		f.add(uint32_t(i));
		const CollBlock& cb = g.world.coll_blocks[size_t(b)];
		for (size_t k = 0; k < 32; k++) f.add(uint32_t(cb.bytes[k]));
	}
	for (const auto& r : g.regions.r) f.add(uint32_t(r.scouted));
	f.add(g.cannon_time_who); f.add(g.cannon_time_stamp); f.add(g.armageddon);
	f.add(g.info.difficulty); f.add(g.info.victory); f.add(g.info.elimination); f.add(g.info.team_style);
	f.add(g.info.game_rules); f.add(g.info.rush_rules); f.add(g.info.tech_cost); f.add(g.info.pop_limit);
	f.add(g.info.starting_resources); f.add(g.info.starting_technology); f.add(g.info.ending_technology);
	f.add(g.ai_speed); f.add(uint32_t(g.ai_off));
	for (auto seat : g.info.start_order) f.add(int32_t(seat));
	f.add(g.info.num_nations); f.add(g.info.num_sides); f.add(uint32_t(g.multiplayer));
	for (auto t : g.info.team) f.add(int32_t(t));
	for (auto d : g.info.player_difficulty) f.add(int32_t(d));
	for (const auto& list : g.objects) {
		for (const auto& u : list.units) {
			if (!u || !u->alive()) continue;
			f.add(u->type); f.add(u->inside_up); f.add(u->inside_up_who);
			for (const auto& o : u->orders) { f.add(o.spell); f.add(o.oxx); f.add(o.whose); }
		}
	}
	for (const auto& armies : g.armies) for (const auto& a : armies) {
		f.add(a.target_who); f.add(a.target_o); f.add(a.x); f.add(a.y); f.add(a.muster_x); f.add(a.muster_y);
	}
	if (g.scripts) for (const auto& file : g.scripts->rt.files) {
		for (const auto& script : file->scripts) {
			f.add_bytes(script.trigger_bits);
			for (const auto& v : script.static_vars) hash_value(f, v);
		}
	}
	return f.h;
}


}
