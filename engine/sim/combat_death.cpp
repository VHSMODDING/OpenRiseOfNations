// Death, corpses and slot holding (docs/combat-spec.md section 6, docs/frame-spec.md section 8.2): Object::die,
// Unit::close (bookkeeping, uber-chain relink, death animation draws), Object::close, Objects::kill_guy /
// add_death and the DeathObj pool.
#include <algorithm>

#include <cstdio>
#include <cstdlib>

#include "sim/ctw_game.hpp"
#include "sim/combat_internal.hpp"
#include "sim/garrison.hpp"
#include "sim/economy.hpp"
#include "sim/groups.hpp"
#include "sim/guys.hpp"
#include "sim/heroes.hpp"
#include "sim/capture.hpp"
#include "sim/production_internal.hpp"
#include "sim/spells.hpp"
#include "sim/orders.hpp"
#include "sim/pathfinder.hpp"
#include "sim/production.hpp"

namespace ron::sim {

using namespace combat_detail;

namespace {

bool blocks_while_dead(const Object& ob) { return ob.ptype && (ob.ptype->unit_flags & utflag::kBlocksWhileDead); }

// Objects::remove @658980 (also in objects.cpp): lower the mark while the top slot is dead, unheld and unchained.
void objects_remove_units(Game& g, int32_t who) {
	ObjectList& L = g.objects[size_t(who)];
	while (L.unit_mark > 0) {
		const Unit* u = g.unit(who, L.unit_mark - 1);
		if (!u || u->alive() || u->hold_frames != 0 || u->o_up >= 0) break;
		L.unit_mark--;
	}
}
void objects_remove_builds(Game& g, int32_t who) {
	ObjectList& L = g.objects[size_t(who)];
	while (L.build_mark > kBuildBase) {
		const Object* b = g.object(who, L.build_mark - 1);
		if (!b || b->alive() || b->hold_frames != 0) break;
		L.build_mark--;
	}
}

// DeathObj::clear_blocking @8d4ac0: unlink the dead unit and clear the corpse's footprint.
void clear_blocking(Game& g, DeathObj& d) {
	Unit* u = g.unit(d.who, d.o);
	if (!u) return;
	remove_from_world(g, *u);
	const int32_t tx = tcoord_of(d.x), ty = tcoord_of(d.y);
	const int32_t region = g.world.in_t(tx, ty) ? g.world.get_tregion(tx, ty) : -1;
	g.world.stamp_footprint(ucoord_of(d.x), ucoord_of(d.y), u->ptype->new_block_radius, region, false);
}

bool death_blocks(const Game& g, const DeathObj& d) {
	const Unit* u = g.unit(d.who, d.o);
	return u && blocks_while_dead(*u);
}

}  // namespace

// ---------------------------------------------------------------- die / close

// Object::close @647160 (the alive part), and the object leaves its leader's unit_ignore_orders list (entry -1).
void object_close(Game& g, Object& ob, int32_t death) {
	if (g.scen.ignore_orders && ob.who >= 0 && ob.who < 8)
		for (int32_t& x : g.scen.objects_ignoring_orders[size_t(ob.who)])
			if (x == ob.o) x = -1;
	if (ob.alive()) {
		if (!on_map(ob)) {
			if (ob.is_unit) remove_from_inside(g, static_cast<Unit&>(ob));
			remove_from_world(g, ob);
		} else {
			// The occupants: a building ejects them (deferred, also after its death); a transport or an air carrier
			// takes them down with it.
			if (std::getenv("RON_GARRISON_TRACE"))
				std::printf("  f%-5d CLOSE %d:%d inside %d\n", g.frame, ob.who, ob.o, object_num_inside(g, ob, true));
			if (object_num_inside(g, ob, true) != 0) {
				if (!carries_air(g, ob) && !ob.is_unit) object_eject_contents(g, ob, 1, -1, 1);
				else object_kill_contents(g, ob);
			}
			if (death == 0 || !blocks_while_dead(ob)) remove_from_world(g, ob);
		}
		if (ob.is_unit) objects_remove_units(g, ob.who);
		else objects_remove_builds(g, ob.who);
		ob.hold_frames = 30;
	}
	ob.damage = 0;
	ob.flags = 0;
}


void object_die(Game& g, Object& ob, int32_t death, int32_t gpiece, float deg) {
	// @647080
	if (ob.is_unit) unit_close(g, static_cast<Unit&>(ob), death, gpiece, deg);
	else build_close(g, static_cast<Build&>(ob), death);
	int32_t hold = 1;
	if (ob.ptype && raw_max_range(g, *ob.ptype) != 0) {
		// Keep the slot while this shooter's projectiles fly. TODO(combat-spec 11.5): the global added here
		// (@c0a888, "nuke_effect+0x108") is taken as 0.
		for (const Ammo& a : g.ammo) {
			if (!a.in_use() || a.o != ob.o || a.who != ob.who) continue;
			const int32_t v = 0 + 1 + int32_t(a.total_time - a.cur_time);
			hold = std::max(hold, v);
		}
	}
	hold = std::max<int32_t>(hold, ob.hold_frames);
	ob.hold_frames = uint16_t(hold);
}

void unit_die(Game& g, Unit& u, int32_t dt) { object_die(g, u, dt, -1, 0.0f); }

void build_close(Game& g, Build& b, int32_t death) {
	// Build::close @628980 -> Wall::close -> Object::close (production.hpp: queues, gather tiles, cities, wonders).
	build_close_production(g, b, death);
}

void unit_close(Game& g, Unit& u, int32_t death, int32_t gpiece, float deg) {
	// @60ee50
	bool blocked_merchant = false;
	const int32_t who = u.who;
	if (u.alive()) {
		if (who < 9) g.total_units--;
		if (u.unit_masks & umask::kEntrenched) {
			u.unit_masks2 &= ~(umask2::kMarineEntrench | umask2::kAntipaterEntr);
			u.unit_masks &= ~umask::kEntrenched;
		}
		if (who < 8) {
			Leader& l = g.leaders[size_t(who)];
			l.flags |= 0x800000u;  // LEADER_CALC_UNIT_STATS
			// A Kremlin spy (SPY with unit_masks2 0x400, not a decoy) lets the Kremlin train the next one.
			if (u.type == ptype::kSpy && (u.unit_masks2 & 0x400) && !(u.unit_masks & umask::kDecoy) &&
			    has_wonder(g, who, ptype::kKremlin))
				l.flags |= leaderflag::kKremlinSpy;
			// A government hero comes back gov_hero_respawn x 15 frames later (Build::process at the Senate / capital).
			if (u.ptype->unit_flags & 0x4000000) {
				static const int off = constant_offset("gov_hero_respawn");
				l.gov_hero_frame = (off >= 0 ? g.rules->constants.at(uint32_t(off)) : 0) * 15 + g.frame;
			}
		}
		// A carrier's queued fighter-bombers leave the leader's queued count.
		if (u.num_queued != 0 && who < 8) {
			track_queued(g, who, current_upgrade(g, who, ptype::kFighterBomber), -u.num_queued);
			u.num_queued = 0;
		}
		// A plane (not a helicopter) inside a base leaves its launch list.
		if (u.ptype->domain == 2 && !(u.ptype->unit_flags & 0x20) && u.inside_up >= 0) {
			if (Object* c = g.object(u.inside_up_who, u.inside_up)) {
				auto it = std::find(c->launching.begin(), c->launching.end(), int16_t(u.o));
				if (it != c->launching.end()) c->launching.erase(it);
			}
		}
		// (A citizen's held doobers are drawing only.) Lakota (bonus 0x13, lakota_food) citizens, cavalry (0x45) and
		// stable units, and American (0x14, americans_barracks_gather) barracks units but cavalry, make the leader
		// recompute its gathering.
		if (who < 8) {
			const int32_t tt = u.type, where = u.ptype->where;
			if (has_tribe_bonus(g, who, 0x13) && K("lakota_food") != 0 &&
			    (tt == 0x32 || tt == 0x33 || unit_is(g, u, 0x45) || where == 0x1ac))
				g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
			if (has_tribe_bonus(g, who, 0x14) && K("americans_barracks_gather") != 0 && where == 0x1ab && !unit_is(g, u, 0x45))
				g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
		}
		const int32_t t = u.type;
		if (t == 0x3d || t == 0x3e || t == 400) {
			if (who < kNumLeaders) g.leaders[size_t(who)].flags |= leaderflag::kRecompute;
			if (!(u.unit_masks & umask::kPacked) && !unit_is_packing(u)) {
				// An unpacked merchant's 2x2 market block is released; no death animation.
				const int32_t tx = tcoord_of(u.x), ty = tcoord_of(u.y);
				const int32_t cx[4] = {tx, tx - 1, tx, tx - 1}, cy[4] = {ty, ty, ty - 1, ty - 1};
				for (int k = 0; k < 4; k++)
					if (g.world.in_t(cx[k], cy[k])) g.world.set_blocked_at(cx[k], cy[k], false);
				blocked_merchant = true;
			}
		}
		// ---- uber chain (o_up +0x8e, o_down +0x90): the dead member is re-appended at the chain tail so that its
		// slot stays reserved (find_free needs o_up < 0) until the last member dies.
		const int16_t up = u.o_up;
		if (up >= 0) {
			if (Unit* p = g.unit(who, up)) p->o_down = u.o_down;
		}
		bool last = false;
		if (u.o_down < 0) {
			last = up < 0;
		} else {
			Unit* d = g.unit(who, u.o_down);
			if (d) d->o_up = up;
			if (!d || !d->alive()) last = up < 0;
		}
		if (!last && (up >= 0 || u.o_down >= 0)) {
			// Re-append at the tail (LAB_0060f679).
			int32_t tail = u.o;
			for (int32_t n = u.o_down, guard = 0; n >= 0 && guard < kUnitLimit; guard++) {
				tail = n;
				const Unit* q = g.unit(who, n);
				n = q ? q->o_down : -1;
			}
			if (tail == u.o) {
				if (Unit* p = g.unit(who, up)) p->o_down = u.o;
				u.o_down = -1;
				// o_up unchanged
			} else {
				if (Unit* q = g.unit(who, tail)) q->o_down = u.o;
				u.o_down = -1;
				u.o_up = int16_t(tail);
			}
		} else {
			// The last member of the chain: the leader's counters drop (production-spec 6.10: control, active,
			// track_unit_type for counted units; caravans), then every member's links are released. A leader left
			// with no counted unit and no city is defeated (Leader::defeat(0, -1, 0); not in the editor, not with
			// LEADER2_NO_CITY_DEFEAT).
			if (unit_counted_type(g, u)) {
				if (!(u.unit_masks & umask::kDecoy)) {
					g.leaders[size_t(who)].control -= u.ptype->control_cost;
					g.leaders[size_t(who)].active--;
					track_unit_type(g, who, u.type, -1, u.o);
				}
				if (who < 8 && g.leaders[size_t(who)].active == 0 && g.leaders[size_t(who)].city_num == 0 && !g.editor &&
				    !(g.leaders[size_t(who)].flags2 & leaderflag2::kNoCityDefeat))
					leader_defeat(g, who, 0, -1, 0);
			}
			if (u.ptype->unit_flags2 & 8) g.leaders[size_t(who)].caras--;
			// CtW: the campaign's hero leaves the battle; its owner (the console leader) gets the popup 0x11e68 with
			// S_YOUR_CAPITAL_ATTACKED: event 46.
			if (g.ctw && g.ctw_campaign && u.type == g.ctw_campaign->hero_type) game_notice(g, 46, who, u.type, u.o, u.x, u.y);
			for (int32_t n = u.o_down, guard = 0; n >= 0 && guard < kUnitLimit; guard++) {
				Unit* q = g.unit(who, n);
				if (!q) break;
				n = q->o_down;
				q->o_down = -1;
				q->o_up = -1;
			}
			u.o_down = -1;
			u.o_up = -1;
			// Scripted rules / CTW: the scenario tally ScenarioData::units_killed[who][type] (unit_type_killed).
			if ((g.scripted_rules || g.ctw) && !(u.unit_masks & umask::kDecoy) && who < 8 && u.type >= kUnits &&
			    u.type < kUnits + 352)
				g.scen.units_killed[size_t(who)][size_t(u.type - kUnits)]++;
		}
		if (u.hero >= 0 && u.who < 8 && u.ptype && (u.ptype->unit_flags2 & 0x20)) {  // Heroes::close_hero
			heroes_close(g, u.who, u.hero);
			u.hero = -1;
		}
		if (u.supply >= 0 && u.who < 8 && (u.ptype->unit_flags2 & 0x40)) {  // Supplies::close_supply
			supplies_close(g, u.who, u.supply);
			u.supply = -1;
		}
		if (u.special >= 0 && u.who < 8 && (u.ptype->unit_flags2 & 0x10)) {  // Specials::close_special
			specials_close(g, u.who, u.special);
			u.special = -1;
		}
		// aircraft carriers re-anchor their planes' patrol points.
	}
	if (death != 0) {
		if (!blocked_merchant && is_live_unit(u) && u.on_map() && !(u.unit_masks & umask::kDecoy)) {
			const int32_t r1 = g.rng.get(0, 0xffff) & 1;  // @60fae6
			int32_t anim = death * 2 + 13 + r1;
			int32_t alt = int32_t(deg);
			if (death == kDeathScorch) {
				anim = (g.rng.get(0, 0xffff) & 1) + 0x11;  // @60fb24
				alt = 14 - (g.rng.get(0, 0xffff) & 3);     // @60fb42
			}
			auto one = [&](int32_t i) {
				int32_t a = anim;
				if (death == kDeathScorch && g.anims && g.anims->has_scorch(u.guys[size_t(i)].gpiece)) a = alt;
				kill_guy(g, who, u.o, i, int8_t(a), gpiece, deg);
			};
			for (int32_t i = 0; i < u.guy_mark && size_t(i) < u.guys.size(); i++) one(i);
			for (int32_t i = u.ptype->squad_size; size_t(i) < u.guys.size(); i++) one(i);
		} else {
			death = 0;  // (death sound only)
		}
	}
	u.path.clear();
	close_orders(g, u, (u.flags & objflag::kValid) != 0);
	// Caravans::close_caravan (the original closes it in the block above, before close_orders; here after, so the
	// TRADE_ROUTE order's end_trade_route still finds the record's cities).
	if (u.cara >= 0 && u.who < 8) {
		caravans_close(g, u.who, u.cara);
		u.cara = -1;
	}
	clear_partial_path(u);
	object_close(g, u, death);
	u.unit_masks &= ~umask::kDecoy;
}

// ---------------------------------------------------------------- corpses

void kill_guy(Game& g, int32_t who, int32_t o, int32_t guy, int32_t anim, int32_t gpiece, float deg) {
	// @659410
	Unit* u = g.unit(who, o);
	if (!u || size_t(guy) >= u->guys.size()) return;
	const Guy& gy = u->guys[size_t(guy)];
	const Type& gt = g.type(gy.type);
	if (gt.cat == 8) {
		// Aircraft guys crash as an Ammo (Ammo::init_crash @67b800: one game_random draw, a local Random for the
		// drift). TODO(air, combat-spec 4.12): the crash Ammo (Ammo::init_crash) is not ported.
		return;
	}
	if (anim >= 11 && anim <= 20) add_death(g, who, o, guy, anim, gpiece, deg);
	if (gt.domain != kDomainAir && !blocks_while_dead(*u)) {
		const int32_t r = u->ptype->new_block_radius;
		if (r != 0) {
			const int32_t ux = ucoord_of(gy.x), uy = ucoord_of(gy.y);
			int32_t region = -1;
			if (g.world.in_u(ux, uy)) region = g.world.w(ux >> 4, uy >> 4).region;
			g.world.stamp_footprint(ux, uy, r, region, false);
		}
	}
	// (render: death sound, guy removal list)
}

int32_t add_death(Game& g, int32_t who, int32_t o, int32_t guy, int32_t anim, int32_t gpiece, float deg) {
	// @653b60: the first free slot, else the oldest corpse of a type that does not block while dead (slot 0 if
	// every corpse blocks).
	int32_t best_frame = g.frame + 1, best = 0;
	size_t i = 0;
	for (; i < g.deaths.size(); i++) {
		const DeathObj& d = g.deaths[i];
		if (d.valid == 0) break;
		if (!death_blocks(g, d) && d.first_frame < best_frame) {
			best_frame = d.first_frame;
			best = int32_t(i);
		}
	}
	if (i == g.deaths.size()) i = size_t(best);
	int32_t ammo_piece = -1;
	if (gpiece >= 0 && g.anims && gpiece < g.anims->num_ammo() && (g.anims->ammo_flags(gpiece) & ammoflag::kPuncture))
		ammo_piece = gpiece;
	DeathObj& d = g.deaths[i];
	if (d.valid && death_blocks(g, d)) clear_blocking(g, d);
	// DeathObj::init @8d4c60
	const Unit& u = *g.unit(who, o);
	const Guy& gy = u.guys[size_t(guy)];
	d = DeathObj();
	d.who = who;
	d.o = o;
	d.gpiece = gy.gpiece;  // UnitData::get_gpiece(guy, packed) = the guy's piece
	d.ammo_piece = ammo_piece;
	d.deg = deg;
	d.x = gy.x;
	d.y = gy.y;
	d.z = u.ptype->domain == kDomainSea ? 0 : find_data_z(g, d.x, d.y, 0);
	d.angle = gy.angle;
	d.anim = anim;
	d.valid = 1;
	d.cur_frame = 0;
	d.guy = guy < u.ptype->squad_size ? int8_t(-1) : int8_t(guy - u.ptype->squad_size);
	d.skeleton = g.anims && g.anims->has_skeleton(d.gpiece) ? 1 : -1;
	d.first_frame = g.frame;
	if (!g.anims || !g.anims->piece_exists(d.gpiece) || !g.anims->has_packet(d.gpiece)) {
		// No model, or "No Animation Packet Defined": no corpse.
		d.valid = 0;
		if (death_blocks(g, d)) clear_blocking(g, d);
	}
	return int32_t(i);
}

void deaths_inc_time(Game& g) {
	for (DeathObj& d : g.deaths) {
		if (d.valid == 0) continue;
		// DeathObj::inc_time @8d5240
		Unit* u = g.unit(d.who, d.o);
		if (!u) {
			d.valid = 0;
			continue;
		}
		u->hold_frames = uint16_t(u->hold_frames + 1);  // the corpse holds the dead unit's slot
		if (!g.anims || !g.anims->piece_exists(d.gpiece)) {
			d.valid = 0;
			if (blocks_while_dead(*u)) clear_blocking(g, d);
			continue;
		}
		int32_t frames = 0;
		if (!g.anims->has_packet(d.gpiece)) d.valid = 0;
		else frames = g.anims->frames(d.gpiece, d.anim);
		d.cur_frame++;
		int32_t L;
		if (d.skeleton == -1) L = u->ptype->domain == kDomainSea ? frames : frames + 0x87;
		else L = frames + 0x273;
		if (d.cur_frame >= L) d.valid = 0;
		if (blocks_while_dead(*u)) {
			if (d.valid == 0) clear_blocking(g, d);
			else if (u->hold_frames < 30) u->hold_frames = 30;
		}
	}
}

}  // namespace ron::sim
