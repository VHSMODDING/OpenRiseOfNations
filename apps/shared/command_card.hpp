// The command card (Options, docs/ui-spec.md 6.4) shared by the Mac (Metal / AppKit) and SDL (Windows) front ends:
// which buttons the selection shows. Both front ends include their own hud.hpp (same hud::Option / OptionIndex
// values, different renderer) before this header, so the card is built by one piece of code.
#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "sim/air.hpp"
#include "sim/combat.hpp"
#include "sim/game.hpp"
#include "sim/groups.hpp"
#include "sim/guard.hpp"
#include "sim/transport.hpp"
#include "sim/production.hpp"
#include "sim/spells.hpp"

namespace cmdcard {

// Card ids outside the original OptionIndex range (the original computes spell / build option ids).
constexpr int kOptPlaceBuild = 1000;  // a building of the build menu (object = type)
constexpr int kOptSpell = 2000;       // a spell (object = spell type)
constexpr int kOptNext = 65, kOptBack = 66;

struct Ctx {
	const ron::sim::Game* game = nullptr;
	int me = 0;
	const std::vector<std::pair<int, int>>* selected = nullptr;        // (who, o) units
	const std::vector<std::pair<int, int>>* selected_builds = nullptr;  // (who, o) buildings
	int targeting = -1, place_type = -1, build_page = -1, target_spell = -1;
	bool own_air = false;
	bool advanced = false;  // player_profile.prefs bit 2: the "Advanced Menu" extra unit orders
	// The unit's type (the renderer's UnitView), -1 when unknown.
	std::function<int(int who, int o)> unit_type;
	// The icon of unit type t (the renderer's unit graphic).
	std::function<void(int t, int who, hud::Option& op)> unit_icon;
};

inline void type_icon(const ron::sim::Type& T, hud::Option& o) {
	o.tex_id = ron::sim::to_utf8(T.tex.id), o.tex_col = T.tex.col, o.tex_row = T.tex.row;
	o.tex_x = T.tex.x > 0 ? T.tex.x : -1, o.tex_y = T.tex.y > 0 ? T.tex.y : -1;
}

// The spells the selected units of `me` can cast (UnitOut::make_options: SPELL at the spell's GRID_X, row 1).
// Only self-targeted spells are offered (targeted casts are not simulated yet).
inline void add_spells(const Ctx& c, std::vector<hud::Option>& out) {
	const ron::sim::Game& g = *c.game;
	for (int32_t t = ron::sim::kSpells; t < ron::sim::kDeclareWar; t++) {
		const ron::sim::Type& T = g.type(t);
		if (!T.loaded) continue;
		namespace sp = ron::sim::spell;
		if (t != sp::kAmbush && t != sp::kMarch && t != sp::kSupplies && t != sp::kEntrench && t != sp::kBribe &&
		    t != sp::kCounterintel && t != sp::kInformer && t != sp::kSabotage && t != sp::kSniper)
			continue;
		// Options::add's flag (+0xc) is UnitData::is_busy || is_casting(t), merged by AND: the button greys only
		// when every caster is busy or already casting it (stopping goes through the QUEUE key: STOP_SPELL).
		bool any = false, mana = false, free = false;
		for (const auto& [who, o] : *c.selected) {
			if (who != c.me) continue;
			const ron::sim::Unit* u = g.unit(who, o);
			if (!u || !u->alive() || ron::sim::spell_is_castable(g, t, o, who, false) == 0) continue;
			any = true;
			mana = mana || T.mana == 0 || ron::sim::unit_mana_left(g, *u) >= T.mana;
			free = free || (!ron::sim::unit_is_busy(*u) && !ron::sim::unit_is_casting(*u, t));
		}
		if (!any || !ron::sim::leader_has_spell(g, c.me, t)) continue;
		hud::Option o;
		o.option = kOptSpell, o.object = t, o.grid_x = T.grid_x >= 0 ? T.grid_x : 2, o.grid_y = 1;
		o.enabled = free && mana && ron::sim::type_avail(g, c.me, t, 1) != 0;
		o.latched = c.targeting == kOptSpell && c.target_spell == t;
		type_icon(T, o);
		out.push_back(o);
	}
}

inline std::vector<hud::Option> build_options(const Ctx& c) {
	namespace sim = ron::sim;
	std::vector<hud::Option> out;
	if (!c.game) return out;
	const sim::Game& g = *c.game;
	const int me = c.me;
	auto opt = [&](int option, int gx, int gy, bool enabled) {
		hud::Option o;
		o.option = option, o.grid_x = gx, o.grid_y = gy, o.enabled = enabled, o.latched = c.targeting == option;
		out.push_back(o);
		return &out.back();
	};
	if (!c.selected->empty()) {
		bool own = true, citizens = false;
		for (const auto& [who, o] : *c.selected) {
			own = own && who == me;
			const int t = c.unit_type ? c.unit_type(who, o) : -1;
			citizens = citizens || t == sim::ptype::kPeasants || t == sim::ptype::kPeasantsKorean;
		}
		if (c.place_type >= 0 || c.targeting >= 0) {
			opt(hud::kOptCancel, 4, 3, true);
			return out;
		}
		if (c.build_page >= 0 && citizens && own) {
			for (int32_t t = 414; t < 543; t++) {
				const sim::Type& T = g.type(t);
				if (!T.loaded || T.cat != c.build_page) continue;
				if (sim::type_avail(g, me, t, 1) != 4) continue;
				hud::Option* o = opt(kOptPlaceBuild, T.grid_x, T.grid_y, sim::can_pay_cost(g, t, me, -1, -1, 1) > 0);
				o->object = t;
				type_icon(T, *o);
			}
			opt(kOptBack, 2, 3, true);
			opt(kOptNext, 3, 3, true);
			opt(hud::kOptCancel, 4, 3, true);
			return out;
		}
		// UnitOut::make_options @615fc0 over the selected ground units (Options::add merges: enabled if any allows it).
		bool attackers = false, formable = false, explore_any = false, ground = false, landish = false, att_ground = false,
		     att_ground_sea = false;
		// TRANSPORT (1,2): land units that can ever board (disabled below the leader's transport level), and loaded
		// boats (not caravans' fleets without the Advanced Menu); orange while the group may board. DISEMBARK (4,1):
		// loaded boats that do not carry aircraft.
		bool transport_opt = false, transport_ok = false, disembark = false;
		std::vector<int32_t> transport_objs;
		int stance_type = -2, stances[6] = {}, forms[sim::kNumForms] = {};
		for (const auto& [who, o] : *c.selected) {
			const sim::Unit* u = g.unit(who, o);
			if (!u || !u->alive() || sim::unit_is_plane(*u)) continue;
			if (sim::object_ignores_orders(g, o, who)) continue;  // make_options: none for a unit_ignore_orders object
			ground = true;
			{
				const int32_t lvl = sim::leader_transport_level(g.leaders[size_t(who)]);
				const bool ok = lvl >= sim::unit_transport_type(*u);
				if (u->ptype->domain == 0 && sim::unit_can_ever_transport(g, *u)) {
					transport_opt = true, transport_ok = transport_ok || ok;
					transport_objs.push_back(o);
				} else if (u->ptype->domain == 1 && u->inside_down >= 0 && sim::num_aircraft_limit(g, *u) == 0) {
					disembark = true;
					if (c.advanced || !sim::type_is(*u->ptype, sim::ptype::kCara, false)) {
						transport_opt = true, transport_ok = transport_ok || ok;
						transport_objs.push_back(o);
					}
				}
			}
			// UnitOut::make_options: ADVANCE / GUARD for units not of the sea domain (or helicopters, unit_flags
			// 0x20); ATTACK_GROUND for types that can_attack_ground (missiles only while carrying).
			if (u->ptype->domain != 2 || (u->ptype->unit_flags & 0x20)) landish = true;
			if (sim::type_can_attack_ground(g, *u->ptype) &&
			    (!(u->ptype->obj_masks & 0x8000000) || u->inside_down >= 0)) {
				(u->ptype->domain == 2 ? att_ground_sea : att_ground) = true;
			}
			const bool att = u->ptype->attack != 0;
			attackers = attackers || att;
			if (att && (u->type < 50 || u->type > 53)) {
				formable = true;
				if (u->form >= 0 && u->form < sim::kNumForms) forms[u->form]++;
			}
			const bool ex = (u->unit_masks & sim::umask::kAutoExplore) != 0;
			explore_any = explore_any || ex;
			const int st = sim::unit_stance_type(*u->ptype);
			if (st >= 0 && st != sim::kStanceCaster) {
				stance_type = stance_type == -2 || stance_type == st ? st : -1;
				if (st == stance_type && u->stance >= 0 && u->stance < 6) stances[u->stance]++;
			}
		}
		opt(hud::kOptMoveTo, 0, 0, own);
		if (attackers) opt(hud::kOptAttackTo, 1, 0, own);
		if (citizens) {
			opt(hud::kOptBuild, 0, 1, own);
			opt(hud::kOptBuildMilitary, 1, 1, own);
			opt(hud::kOptBuildWonder, 2, 1, own);
			opt(hud::kOptRepair, 3, 1, own);
			opt(hud::kOptAlarmPeasant, 4, 0, own);
		}
		if (ground && c.advanced && landish) {
			opt(hud::kOptAdvance, 2, 0, own);
			opt(hud::kOptGuard, 3, 0, own);
		}
		if (ground && c.advanced && att_ground_sea) opt(hud::kOptAttackGround, 1, 0, own);
		else if (ground && c.advanced && att_ground) opt(hud::kOptAttackGround, 0, 1, own);
		if (ground) {
			if (c.advanced && !citizens) opt(hud::kOptPatrol, 4, 0, own);
			hud::Option* ex = opt(hud::kOptAutoExplore, 0, 2, own);
			ex->orange = explore_any;  // ORANGE: on (or mixed)
			if (c.advanced && stance_type >= 0) {
				static const char* kStanceList[4] = {"combat", "worker", "caster", "packer"};
				int best = 0, kinds = 0;
				for (int s = 0; s < 6; s++) {
					if (stances[s] > stances[best]) best = s;
					if (stances[s] > 0) kinds++;
				}
				hud::Option* so = opt(hud::kOptStance, 2, 2, own);
				so->iface = kStanceList[stance_type], so->iface_idx = best, so->orange = kinds > 1;
			}
			if (c.advanced && formable) {
				int best = 0, kinds = 0;
				for (int f = 0; f < sim::kNumForms; f++) {
					if (forms[f] > forms[best]) best = f;
					if (forms[f] > 0) kinds++;
				}
				hud::Option* fo = opt(hud::kOptForm, 3, 2, own);
				fo->iface = "form", fo->iface_idx = best, fo->orange = kinds > 1;
			}
		}
		if (transport_opt) {
			hud::Option* tr = opt(hud::kOptTransport, 1, 2, own && transport_ok);
			tr->orange = sim::units_can_transport(g, me, transport_objs);  // auto-transport on
		}
		if (disembark) opt(hud::kOptDisembark, 4, 1, own);
		if (own) add_spells(c, out);
		opt(hud::kOptHalt, 0, 3, own);
		opt(hud::kOptGarrison, 1, 3, own);
		if (own) opt(hud::kOptDisband, 4, 3, true);
		if (own && c.own_air) {
			// UnitOut::make_options @616c62: planes that can_attack_ground (missiles only while inside) add
			// ATTACK_GROUND at (1, 0) (air domain).
			bool air_ground = false;
			for (const auto& [who, o] : *c.selected) {
				const sim::Unit* u = g.unit(who, o);
				if (u && u->alive() && sim::unit_is_plane(*u) && sim::type_can_attack_ground(g, *u->ptype) &&
				    !(u->ptype->obj_masks & 0x8000000))
					air_ground = true;
			}
			if (air_ground && c.advanced) opt(hud::kOptAttackGround, 1, 0, true);
			opt(hud::kOptAirstrike, 0, 2, true);
			opt(hud::kOptAirPatrol, 1, 2, true);
			opt(hud::kOptRecall, 2, 2, true);
		}
		return out;
	}
	if (!c.selected_builds->empty()) {
		const auto [who, o] = c.selected_builds->front();
		const sim::Build* b = g.build(who, o);
		if (!b || sim::object_ignores_orders(g, o, who)) return out;  // BuildOut::make_options @629ed0
		const bool own = who == me;
		for (int32_t t = 50; t < 629; t++) {
			if (!g.type(t).loaded) continue;
			const int32_t a = sim::build_can_make(g, *b, t, 1);
			if (a == 0) continue;
			const sim::Type& T = g.type(t);
			const bool unit = sim::is_unit_type(t);
			hud::Option* op = opt(unit && a >= 4 ? hud::kOptTrain : hud::kOptResearch, T.grid_x,
			                      T.grid_y + (unit && a < 4 ? 1 : 0), own && sim::can_pay_cost(g, t, who, -1, o, 1) > 0);
			op->object = t;
			if (unit) {
				if (c.unit_icon) c.unit_icon(t, who, *op);
			} else {
				type_icon(T, *op);
			}
		}
		// BuildOut::make_options: cities ALARM / ALL_CLEAR (4,0); BACK_TO_WORK (1,3), EJECT_ALL (2,3), DISBAND (4,3).
		if (own && (b->flags & sim::objflag::kCity) && b->city >= 0 && size_t(b->city) < g.cities[size_t(who)].size()) {
			const bool alarm = (g.cities[size_t(who)][size_t(b->city)].city_flags & sim::cityflag::kAlarm) != 0;
			opt(alarm ? hud::kOptAllClear : hud::kOptAlarm, 4, 0, true);
		}
		if (own && b->inside_down >= 0 && sim::num_aircraft_limit(g, *b) == 0) {
			opt(hud::kOptBackToWork, 1, 3, true);
			opt(hud::kOptEjectAll, 2, 3, true);  // the garrison comes out
		}
		if (own) opt(hud::kOptDisband, 4, 3, true);
		if (own && sim::num_aircraft_limit(g, *b) > 0) {
			const bool any = b->inside_down >= 0;
			opt(hud::kOptAirstrike, 0, 3, any);
			// Bases holding aircraft that can bomb the ground (Group::action_attack_ground swaps the group for the
			// planes inside). Slot (3, 3): the original's BuildOut placement is not confirmed.
			bool ground_ok = false;
			for (int32_t io = b->inside_down, iw = b->inside_down_who, guard = 0; io >= 0 && guard < 64; guard++) {
				const sim::Unit* p = g.unit(iw, io);
				if (!p) break;
				if (sim::unit_is_plane(*p) && sim::type_can_attack_ground(g, *p->ptype)) ground_ok = true;
				io = p->inside_down, iw = p->inside_down_who;
			}
			if (ground_ok) opt(hud::kOptAttackGround, 3, 3, true);
			opt(hud::kOptAirPatrol, 1, 3, any);
			opt(hud::kOptRecall, 2, 3, true);
		}
	}
	return out;
}

}  // namespace cmdcard
