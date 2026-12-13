#include "sim/taunts.hpp"
#include "sim/commands.hpp"
#include "sim/ai.hpp"
#include "sim/alarm.hpp"
#include "sim/guard.hpp"
#include "sim/transport.hpp"
#include "sim/patrol.hpp"

#include <cstdio>
#include <cstdlib>
#include "sim/spells.hpp"
#include "sim/air.hpp"
#include "sim/garrison.hpp"
#include "sim/capture.hpp"

#include "sim/combat.hpp"
#include "sim/economy.hpp"
#include "sim/game.hpp"
#include "sim/production.hpp"

namespace ron::sim {

// ---------------------------------------------------------------- executor

void CommandPackage::process(Game& g, const Command& c, int32_t play, int32_t play_who) {
	switch (c.verb) {
	case Verb::Group: {
		// @94a0c0: a GROUP for another leader is ignored and the current group is left unchanged.
		if (c.who != play_who) return;
		const int32_t who = c.who;
		Group tmp;
		group_clear(tmp, -1);
		tmp.id = -1;
		bool added = false;
		auto add_one = [&](int32_t o) {
			Object* ob = g.object(who, o);
			if (!ob || !ob->alive()) return false;
			if (ob->is_unit && o >= g.objects[size_t(who)].unit_mark) return false;
			group_add(g, tmp, o, who, 0, 0);
			added = true;
			if (ob->is_unit) {
				// unit.play = sender seat, down the o_down chain too
				Unit* u = static_cast<Unit*>(ob);
				for (int guard = 0; u && guard < kUnitLimit; guard++) {
					u->play = int8_t(play);
					u = u->o_down >= 0 ? g.unit(who, u->o_down) : nullptr;
				}
			}
			return true;
		};
		Last& L = last[size_t(play & 7)];
		if (!c.objects.empty()) {
			L.objects.clear();
			L.uids.clear();
			for (uint16_t o : c.objects) {
				if (add_one(o)) {
					L.objects.push_back(o);
					L.uids.push_back(g.object(who, o)->uid);
				}
			}
		} else {
			for (size_t k = 0; k < L.objects.size(); k++) {
				const Object* ob = g.object(who, L.objects[k]);
				if (ob && ob->alive() && ob->uid == L.uids[k]) add_one(L.objects[k]);
			}
		}
		group = added ? groups_push_group(g, who, tmp, 1) : -1;
		return;
	}
	case Verb::Stance:
		if (group >= 0) group_action_stance(g, g.groups.g[size_t(group)], c.stance);
		return;
	case Verb::Form:
		if (group >= 0) group_action_form(g, g.groups.g[size_t(group)], c.form32, c.rotate, QueuePos(c.queued));
		return;
	case Verb::MoveTo:
		// process_move_to @9497c0 -> action_move_to(x, y, q, set_angle, angle, orders, 1, form, width, disembark)
		if (group >= 0)
			group_action_move_to(g, g.groups.g[size_t(group)], c.x, c.y, QueuePos(c.queued), c.set_angle != 0, c.angle,
			                     c.orders, 1, c.form, c.width, c.disembark);
		return;
	case Verb::Halt:
		if (group >= 0) group_action_halt(g, g.groups.g[size_t(group)], 0);
		return;
	case Verb::Attack:
		// process_attack -> Group::action_attack(ox, whom, mandatory 1, queued, ignore) (combat-spec 3.3.1)
		if (group >= 0) group_action_attack(g, g.groups.g[size_t(group)], c.ox, c.whom, 1, QueuePos(c.queued), c.ignore);
		return;
	case Verb::SwarmAround: {
		// process_swarm_around @949970: if whom < 0, ox < 0 or the target is alive.
		if (group < 0) return;
		const Object* t = (c.whom >= 0 && c.ox >= 0) ? g.object(c.whom, c.ox) : nullptr;
		if (c.whom < 0 || c.ox < 0 || (t && t->alive()))
			group_action_swarm_around(g, g.groups.g[size_t(group)], c.ox, c.whom, QueuePos(c.queued), c.order_kind, true);
		return;
	}
	case Verb::Disband:
		if (group >= 0) group_action_disband(g, g.groups.g[size_t(group)], c.all);  // @948660
		return;
	case Verb::GatherPoint:
		if (group >= 0) group_action_gather_point(g, g.groups.g[size_t(group)], c.x, c.y, c.action, c.add_to_end);  // @948510
		return;
	case Verb::QueueUp:
		if (group >= 0) group_action_queue_up(g, g.groups.g[size_t(group)], c.type, c.num);  // @948230
		return;
	case Verb::Build:
		if (group >= 0) group_action_build(g, g.groups.g[size_t(group)], c.x, c.y, c.type, QueuePos(c.queued));  // @948110
		return;
	case Verb::Patrol:
		if (group >= 0) group_action_patrol(g, g.groups.g[size_t(group)], c.x, c.y, QueuePos(c.queued));  // @949380
		return;
	case Verb::AttackGround:
		if (group >= 0) group_action_attack_ground(g, g.groups.g[size_t(group)], c.x, c.y, QueuePos(c.queued));  // @9494a0
		return;
	case Verb::Follow:
		if (group >= 0) group_action_follow(g, g.groups.g[size_t(group)], c.ox, c.whom, QueuePos(c.queued));  // @9479c0
		return;
	case Verb::Guard:
		if (group >= 0) group_action_guard(g, g.groups.g[size_t(group)], c.ox, c.whom, QueuePos(c.queued), 0);  // @9478a0
		return;
	case Verb::Alarm:
		if (group >= 0) group_action_alarm(g, g.groups.g[size_t(group)]);  // process_alarm @947ef0
		return;
	case Verb::SetTransport:
		if (group >= 0) group_action_set_transport(g, g.groups.g[size_t(group)], c.set);  // process_set_transport @948f60
		return;
	case Verb::UnitMask:
		if (group >= 0) group_action_unitmask(g, g.groups.g[size_t(group)], uint32_t(c.mask), c.set);  // @947790
		return;
	case Verb::BuildMask:
		if (group >= 0) group_action_buildmask(g, g.groups.g[size_t(group)], c.mask, c.set);  // @947680
		return;
	case Verb::Gather: {
		// process_gather @9488b0: ox < 0, or objects[group owner][ox] valid -> Group::action_gather(ox, queued).
		if (group < 0) return;
		Group& gr = g.groups.g[size_t(group)];
		const Object* t = c.ox >= 0 ? g.object(gr.who, c.ox) : nullptr;
		if (c.ox < 0 || (t && t->alive())) group_action_gather(g, gr, c.ox, QueuePos(c.queued));
		return;
	}
	case Verb::Garrison: {
		// process_garrison @948760: whom < 0, ox < 0, or objects[whom][ox] valid -> Group::action_garrison.
		if (group < 0) return;
		const Object* t = (c.whom >= 0 && c.ox >= 0) ? g.object(c.whom, c.ox) : nullptr;
		if (c.whom < 0 || c.ox < 0 || (t && t->alive())) group_action_garrison(g, g.groups.g[size_t(group)], c.ox, c.whom, QueuePos(c.queued), 0);
		return;
	}
	case Verb::LaunchPatrol:
		// process_launch_patrol @949230 -> Group::action_launch_patrol.
		if (group >= 0) group_action_launch_patrol(g, g.groups.g[size_t(group)], c.x, c.y, QueuePos(c.queued));
		return;
	case Verb::Flight:
		// process_flight @947db0 -> Group::action_flight.
		if (group >= 0) group_action_flight(g, g.groups.g[size_t(group)], c.ox, c.whom);
		return;
	case Verb::Spell: {
		// process_spell @948340: whom < 0, ox < 0, or objects[whom][ox] valid -> Group::action_spell.
		if (group < 0) return;
		const Object* t = (c.whom >= 0 && c.ox >= 0) ? g.object(c.whom, c.ox) : nullptr;
		if (c.whom < 0 || c.ox < 0 || (t && t->alive()))
			group_action_spell(g, g.groups.g[size_t(group)], c.type, c.ox, c.whom, c.x, c.y);
		return;
	}
	case Verb::StopSpell:
		if (group >= 0) group_action_stop_spell(g, g.groups.g[size_t(group)]);  // process_stop_spell @947cc0
		return;
	case Verb::EjectAll:
		// process_eject_all @947fe0 (back_to_work in `all`, eject_o / eject_who in ox / whom).
		if (group >= 0) group_action_eject_all(g, g.groups.g[size_t(group)], c.all, c.who, c.ox, c.whom);
		return;
	case Verb::ComeOut: {
		// process_come_out @9465d0: the unit is valid and its uid matches.
		Unit* u = (c.who >= 0 && c.who < kNumLeaders && c.ox >= 0) ? g.unit(c.who, c.ox) : nullptr;
		if (u && u->alive() && u->uid == c.uid) unit_action_come_out(g, *u);
		return;
	}
	case Verb::CityGather:
		if (group >= 0) group_action_city_gather(g, g.groups.g[size_t(group)], c.type, QueuePos(c.queued));  // @948a10
		return;
	case Verb::Trade: {
		// process_trade @948b20: both endpoints negative or alive.
		if (group < 0) return;
		const Object* a = (c.ox >= 0 && c.whom >= 0) ? g.object(c.whom, c.ox) : nullptr;
		const Object* b = (c.x2 >= 0 && c.y2 >= 0) ? g.object(c.y2, c.x2) : nullptr;
		if ((c.ox < 0 || (a && a->alive())) && (c.x2 < 0 || (b && b->alive())))
			group_action_trade(g, g.groups.g[size_t(group)], c.ox, c.whom, c.x2, c.y2, QueuePos(c.queued));
		return;
	}
	case Verb::Buy:
		action_buy(g, c.who, c.good, c.flags);  // process_buy @946a20
		return;
	case Verb::Sell:
		action_sell(g, c.who, c.good, c.flags);  // process_sell @9468a0
		return;
	case Verb::Tribute:
		action_offer(g, c.who, c.whom, c.good, c.amount);  // process_tribute @946d70
		return;
	case Verb::DemandTribute:
		action_offer(g, c.who, c.whom, c.good, -c.amount);  // process_demand_tribute @946c50
		return;
	case Verb::Treaty:
		if (c.who >= 0 && c.who < 8 && c.whom >= 0 && c.whom < 8) leader_action_treaty(g, c.who, c.whom, c.good);  // process_treaty @9473c0
		return;
	case Verb::Declare:
		if (c.who >= 0 && c.who < 8 && c.whom >= 0 && c.whom < 8) leader_action_declare(g, c.who, c.whom, c.good, 0, 0);  // process_declare @9472b0
		return;
	case Verb::ProposeAttack:  // process_propose_attack -> Leader::action_attack
		if (c.who >= 0 && c.who < 8 && c.whom >= 0 && c.whom < 8 && c.good >= -1 && c.good < 8) leader_action_attack(g, c.who, c.whom, c.good, c.amount);
		return;
	case Verb::ClearAll:
		if (c.who >= 0 && c.who < 8 && c.whom >= 0 && c.whom < 8) leader_action_clear_all(g, c.who, c.whom);  // process_clear_all @9470b0
		return;
	case Verb::ClearTributes:
		action_clear_tributes(g, c.who, c.whom);  // @9471b0
		return;
	case Verb::Accept:
		action_respond(g, c.who, c.whom, 1);  // process_accept @946fb0
		return;
	case Verb::Reject:
		// process_reject @946e90: withdraw an agreement (0), else reject (2).
		if (c.who >= 0 && c.who < 8 && c.whom >= 0 && c.whom < 8)
			action_respond(g, c.who, c.whom, g.leaders[size_t(c.who)].dip[size_t(c.whom)].agree == 1 ? 0 : 2);
		return;
	case Verb::LeaderOptions:
		// process_leader_options @9441d0: store the options, then push changed stances to the units and buildings.
		if (c.who >= 0 && c.who < kNumLeaders) {
			Leader& l = g.leaders[size_t(c.who)];
			const int32_t who = c.who;
			const int32_t old_peasants = l.opt_peasants, old_buildings = l.opt_buildings;
			const uint32_t old_flags = l.options_flags;
			l.opt_peasants = c.peasants;
			l.opt_peasants_wait = c.peasants_wait;
			l.opt_buildings = c.buildings;
			l.options_flags = c.option_flags;
			auto units = [&](auto&& fn) {
				for (int32_t o = 0; o < g.objects[size_t(who)].unit_mark; o++) {
					Unit* u = g.unit(who, o);
					if (u && u->alive()) fn(*u);
				}
			};
			auto builds = [&](int32_t st, int32_t v) {  // Build +0x7e for the buildings of stance type st
				for (int32_t o = kBuildBase; o < g.objects[size_t(who)].build_mark; o++) {
					Build* b = g.build(who, o);
					if (b && b->alive() && build_stance_type(g, b->type) == st) b->stance = int8_t(v);
				}
			};
			if (old_peasants != l.opt_peasants) {  // citizens (0x32 / 0x33) and the worker buildings
				units([&](Unit& u) { if (u.type == ptype::kPeasants || u.type == ptype::kPeasantsKorean) unit_set_stance(g, u, l.opt_peasants); });
				builds(kStanceWorker, l.opt_peasants);
			}
			if (old_buildings != l.opt_buildings) {  // combat units (the stance byte alone) and combat buildings
				units([&](Unit& u) { if (unit_stance_type(*u.ptype) == kStanceCombat) u.stance = int8_t(l.opt_buildings); });
				builds(kStanceCombat, l.opt_buildings);
			}
			if (((old_flags ^ l.options_flags) & 2) != 0) {  // is(0x45): UNIT_CAN_TRANSPORT
				units([&](Unit& u) {
					if (!type_is(*u.ptype, 0x45)) return;
					if (!(l.options_flags & 2)) u.unit_masks &= ~umask::kCanTransport;
					else if (l.flags & 0x700) u.unit_masks |= umask::kCanTransport;
				});
			}
			// Packers (bit 3) and casters (bit 4): stance 1 when the bit is clear.
			for (const auto& [bit, st] : {std::pair<uint32_t, int32_t>{8, kStancePacker}, {0x10, kStanceCaster}}) {
				if (((old_flags ^ l.options_flags) & bit) == 0) continue;
				const int32_t v = (l.options_flags & bit) == 0 ? 1 : 0;
				units([&](Unit& u) { if (unit_stance_type(*u.ptype) == st) unit_set_stance(g, u, v); });
				builds(st, v);
			}
		}
		return;
	case Verb::Ping: {
		GameEvent e;
		e.frame = g.frame, e.kind = 40, e.who = play_who, e.x = c.x, e.y = c.y;
		g.events.push_back(e);
		return;
	}
	case Verb::CannonTime: {
		// TurnControl::start_cannon_time @956500 (every machine, in lockstep): one running at a time (0x11a6c feedback
		// for the issuer), none left (0x11a80); else one charge spent, the cannon time starts (event 43: 0x11a94 for
		// the starter, 0x11aa8 "$NAME0 ..." + notice for the others, S_CANNON_TIME_ACTIVATED, game speed 0).
		const int32_t who = play_who;
		if (who < 0 || who >= kNumLeaders) return;
		if (g.cannon_time_who >= 0) {
			game_message(g, who, 0x11a6c, kMsgFeedback, "INVALID_ORDER");
			return;
		}
		Leader& L = g.leaders[size_t(who)];
		if (L.cannon_times == 0) {
			game_message(g, who, 0x11a80, kMsgFeedback, "INVALID_ORDER");
			return;
		}
		L.cannon_times--;
		g.cannon_time_who = who, g.cannon_time_stamp = g.frame;
		game_notice(g, 43, who, 0);
		return;
	}
	case Verb::PlayerSpeed:
		// process_player_speed @943730: GameInfo.player[play].synced_* += the bytes. Kept per leader here; the stats
		// screen sums the seats of a leader, which gives the same totals.
		if (play_who >= 0 && play_who < kNumLeaders)
			for (int i = 0; i < 8; i++)
				g.player_speed[size_t(play_who)][size_t(i)] += int32_t((uint32_t(i < 4 ? c.x : c.y) >> (8 * (i & 3))) & 0xff);
		return;
	case Verb::Spline: {  // event 42: the ping path (text = packed i32 pairs), shown to the pinger's allies
		GameEvent e;
		e.frame = g.frame, e.kind = 42, e.who = play_who, e.text = c.text;
		g.events.push_back(e);
		return;
	}
	case Verb::Chat: {
		// process_chat @9454f0: the line (x = the taunt number the recipients hear), then Leader::receive_taunt on
		// every leader it reaches (type = the TauntRequest, -1 none; receive_taunt keeps allies only).
		GameEvent e;
		e.frame = g.frame, e.kind = 41, e.who = play_who, e.value = c.num, e.o = c.mask, e.text = c.text, e.x = c.x;
		g.events.push_back(e);
		if (c.type >= 0 && c.num != 3) {
			for (int32_t i = 0; i < 8; i++) {
				if (!(g.leaders[size_t(i)].flags & leaderflag::kValid)) continue;
				if (c.num == 4 && !((c.mask >> i) & 1)) continue;
				leader_receive_taunt(g, i, c.type, play_who);
			}
		}
		return;
	}
	case Verb::Resign:
		// Player::resign: flags |= 0x40, leave_game(6) -> Leader::defeat(6).
		if (c.who >= 0 && c.who < kNumLeaders && c.who == play_who) {
			game_message(g, -1, 0xf104, kMsgRed, "", -2, -5, c.who);  // "$PLAYERNAME0 resigned." for the others
			leader_defeat(g, c.who, 6, -1, 0);
		}
		return;
	case Verb::Drop:
		// Player::drop: "$PLAYERNAME0 dropped." (0xf0f0, RED) for the others, leave_game(7) -> Leader::defeat(7).
		if (c.who >= 0 && c.who < kNumLeaders && c.who == play_who && (g.leaders[size_t(c.who)].flags & leaderflag::kValid)) {
			game_message(g, -1, 0xf0f0, kMsgRed, "", -2, -5, c.who);
			leader_defeat(g, c.who, 7, -1, 0);
		}
		return;
	case Verb::Unqueue: {
		// process_unqueue @9466f0: object (who, o) alive with the matching uid; buildings -> Build::action_unqueue.
		// Units -> Unit::action_unqueue(1) (a carrier's queued plane, refunded).
		Object* ob = g.object(c.who, c.ox);
		if (!ob || !ob->alive() || ob->uid != c.uid) return;
		if (ob->is_unit) return unit_action_unqueue(g, static_cast<Unit&>(*ob), true);
		build_action_unqueue(g, static_cast<Build&>(*ob), c.num);
		return;
	}
	}
}

// ---------------------------------------------------------------- issuer

bool CommandManager::issue_group(const Game& g, const std::vector<int32_t>& objs) {
	const int32_t who = play_who;
	std::vector<uint16_t> keep, uids;
	for (int32_t o : objs) {
		const Object* ob = g.object(who, o);
		if (!ob || !ob->alive()) continue;
		if (ob->is_unit) {
			if (o >= g.objects[size_t(who)].unit_mark) continue;
			if (static_cast<const Unit*>(ob)->o_up >= 0) continue;  // captains only
		}
		keep.push_back(uint16_t(o));
		uids.push_back(ob->uid);
	}
	if (keep.empty()) return false;
	Command c;
	c.verb = Verb::Group;
	c.who = who;
	if (!repeat_groups || !(who == last_sent_who_ && keep == last_sent_ && uids == last_sent_uids_)) c.objects = keep;  // else num = 0
	last_sent_who_ = who;
	last_sent_ = keep;
	last_sent_uids_ = uids;
	local_.push_back(std::move(c));
	return true;
}

bool CommandManager::issue_move_to(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y, QueuePos q,
                                   int32_t form, bool set_angle, uint32_t angle, int32_t orders, int32_t width,
                                   bool disembark) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::MoveTo;
	c.x = x;
	c.y = y;
	c.set_angle = set_angle ? 1 : 0;
	c.angle = angle;
	c.orders = int8_t(orders);
	c.queued = int8_t(q);
	c.form = int8_t(form);
	c.width = int8_t(width);
	c.disembark = disembark ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_halt(const Game& g, const std::vector<int32_t>& objs) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Halt;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_attack(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom,
                                  QueuePos q, int32_t ignore) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Attack;
	c.ox = ox;
	c.whom = whom;
	c.ignore = ignore;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_form(const Game& g, const std::vector<int32_t>& objs, int32_t form, int32_t rotate,
                                QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Form;
	c.form32 = form;
	c.rotate = rotate;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_stance(const Game& g, const std::vector<int32_t>& objs, int32_t stance) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Stance;
	c.stance = stance;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_build(const Game& g, const std::vector<int32_t>& objs, int32_t type, int32_t x, int32_t y,
                                 QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Build;
	c.x = x;
	c.y = y;
	c.x2 = x;
	c.y2 = y;
	c.type = type;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_swarm_around(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom,
                                        int32_t order, QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::SwarmAround;
	c.ox = ox;
	c.whom = whom;
	c.order_kind = order;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_queue(const Game& g, const std::vector<int32_t>& buildings, int32_t type, int32_t num) {
	if (!issue_group(g, buildings)) return false;
	Command c;
	c.verb = Verb::QueueUp;
	c.type = type;
	c.num = num;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_gather_point(const Game& g, const std::vector<int32_t>& buildings, int32_t x, int32_t y,
                                        int32_t action, bool add_to_end) {
	if (!issue_group(g, buildings)) return false;
	Command c;
	c.verb = Verb::GatherPoint;
	c.x = x;
	c.y = y;
	c.action = action;
	c.add_to_end = add_to_end ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_disband(const Game& g, const std::vector<int32_t>& objs, bool all) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Disband;
	c.all = all ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_buildmask(const Game& g, const std::vector<int32_t>& buildings, int32_t mask, bool set) {
	if (!issue_group(g, buildings)) return false;
	Command c;
	c.verb = Verb::BuildMask;
	c.mask = mask;
	c.set = set ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_patrol(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y, QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Patrol;
	c.x = x, c.y = y, c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_attack_ground(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y,
                                         QueuePos q) {
	if (!issue_group(g, objs)) return false;  // @9417a0
	Command c;
	c.verb = Verb::AttackGround;
	c.x = x, c.y = y, c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_follow(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q) {
	if (!issue_group(g, objs)) return false;  // @941e70
	Command c;
	c.verb = Verb::Follow;
	c.ox = ox, c.whom = whom, c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_guard(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q) {
	if (!issue_group(g, objs)) return false;  // @941ed0
	Command c;
	c.verb = Verb::Guard;
	c.ox = ox, c.whom = whom, c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_alarm(const Game& g, const std::vector<int32_t>& objs) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Alarm;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_set_transport(const Game& g, const std::vector<int32_t>& objs, bool flag) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::SetTransport;
	c.set = flag ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_unitmask(const Game& g, const std::vector<int32_t>& objs, int32_t mask, bool set) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::UnitMask;
	c.mask = mask;
	c.set = set ? 1 : 0;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_unqueue(const Game& g, int32_t o, int32_t index) {
	const Object* ob = g.object(play_who, o);
	if (!ob || !ob->alive()) return false;
	Command c;
	c.verb = Verb::Unqueue;
	c.who = play_who;
	c.ox = o;
	c.num = index;
	c.uid = ob->uid;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_garrison(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Garrison;
	c.ox = ox;
	c.whom = whom;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_launch_patrol(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::LaunchPatrol;
	c.x = x;
	c.y = y;
	c.queued = int8_t(kQueueNew);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_flight(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Flight;
	c.ox = ox;
	c.whom = whom;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_spell(const Game& g, const std::vector<int32_t>& objs, int32_t type, int32_t ox,
                                  int32_t whom, int32_t x, int32_t y) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Spell;
	c.type = type;
	c.ox = ox;
	c.whom = whom;
	c.x = x;
	c.y = y;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_stop_spell(const Game& g, const std::vector<int32_t>& objs) {
	if (!issue_group(g, objs)) return false;  // CommandManager::issue_stop_spell @941e30: no payload
	Command c;
	c.verb = Verb::StopSpell;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_eject_all(const Game& g, const std::vector<int32_t>& buildings, bool back_to_work) {
	if (!issue_group(g, buildings)) return false;
	Command c;
	c.verb = Verb::EjectAll;
	c.all = back_to_work ? 1 : 0;
	c.who = play_who;
	c.ox = -1;
	c.whom = -1;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_come_out(const Game& g, int32_t o) {
	const Unit* u = g.unit(play_who, o);
	if (!u || !u->alive()) return false;
	Command c;
	c.verb = Verb::ComeOut;
	c.who = play_who;
	c.ox = o;
	c.uid = u->uid;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_gather(const Game& g, const std::vector<int32_t>& objs, int32_t ox, QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Gather;
	c.ox = ox;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_city_gather(const Game& g, const std::vector<int32_t>& cities, int32_t t, QueuePos q) {
	if (!issue_group(g, cities)) return false;
	Command c;
	c.verb = Verb::CityGather;
	c.type = t;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_trade(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, int32_t oxx,
                                 int32_t whose, QueuePos q) {
	if (!issue_group(g, objs)) return false;
	Command c;
	c.verb = Verb::Trade;
	c.ox = ox;
	c.whom = whom;
	c.x2 = oxx;
	c.y2 = whose;
	c.queued = int8_t(q);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_buy(int32_t good, int32_t flags) {
	Command c;
	c.verb = Verb::Buy;
	c.who = play_who;
	c.good = good;
	c.flags = flags;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_sell(int32_t good, int32_t flags) {
	Command c;
	c.verb = Verb::Sell;
	c.who = play_who;
	c.good = good;
	c.flags = flags;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_tribute(int32_t whom, int32_t good, int32_t amount, bool demand) {
	Command c;
	c.verb = demand ? Verb::DemandTribute : Verb::Tribute;
	c.who = play_who;
	c.whom = whom;
	c.good = good;
	c.amount = amount;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_clear_tributes(int32_t whom) {
	Command c;
	c.verb = Verb::ClearTributes;
	c.who = play_who;
	c.whom = whom;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_treaty(int32_t whom, int32_t treaty, bool declare) {
	Command c;
	c.verb = declare ? Verb::Declare : Verb::Treaty;
	c.who = play_who;
	c.whom = whom;
	c.good = treaty;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_propose_attack(int32_t whom, int32_t whose, int32_t onoff) {
	Command c;
	c.verb = Verb::ProposeAttack;
	c.who = play_who;
	c.whom = whom;
	c.good = whose;
	c.amount = onoff;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_clear_all(int32_t whom) {
	Command c;
	c.verb = Verb::ClearAll;
	c.who = play_who;
	c.whom = whom;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_respond(int32_t whom, bool accept) {
	Command c;
	c.verb = accept ? Verb::Accept : Verb::Reject;
	c.who = play_who;
	c.whom = whom;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_leader_options(int32_t peasants, int32_t peasants_wait, int32_t buildings, uint32_t flags) {
	Command c;
	c.verb = Verb::LeaderOptions;
	c.who = play_who;
	c.peasants = peasants;
	c.peasants_wait = peasants_wait;
	c.buildings = buildings;
	c.option_flags = flags;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_ping(int32_t x, int32_t y) {
	Command c;
	c.verb = Verb::Ping;
	c.x = x, c.y = y;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_spline(const std::vector<std::array<int32_t, 2>>& points) {
	if (points.size() < 2) return false;
	Command c;
	c.verb = Verb::Spline;
	for (size_t i = 0; i < points.size() && i < 64; i++) {
		for (int32_t v : points[i]) {
			for (int b = 0; b < 4; b++) c.text += char(uint8_t(uint32_t(v) >> (8 * b)));
		}
	}
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_cannon_time() {
	// issue_cannon_time @941260: single player says 0x166c (the front end, which knows the game is not LAN); a leader
	// with none left sends nothing (the button is disabled then).
	Command c;
	c.verb = Verb::CannonTime;
	c.num = 1;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_player_speed(const std::array<uint8_t, 8>& accum) {
	Command c;
	c.verb = Verb::PlayerSpeed;
	uint32_t lo = 0, hi = 0;
	for (int i = 0; i < 4; i++) lo |= uint32_t(accum[size_t(i)]) << (8 * i), hi |= uint32_t(accum[size_t(i + 4)]) << (8 * i);
	c.x = int32_t(lo), c.y = int32_t(hi);
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_chat(const std::string& text, int32_t audience, int32_t taunt, int32_t taunt_num) {
	// issue_chat @942b10: trimmed, nothing sent when empty.
	const size_t a = text.find_first_not_of(' '), b = text.find_last_not_of(' ');
	if (a == std::string::npos) return false;
	Command c;
	c.verb = Verb::Chat;
	c.text = text.substr(a, b - a + 1).substr(0, 255);
	c.num = audience;
	c.type = taunt, c.x = taunt_num;
	local_.push_back(c);
	return true;
}

bool CommandManager::issue_resign() {
	Command c;
	c.verb = Verb::Resign;
	c.who = play_who;
	local_.push_back(c);
	return true;
}

void CommandManager::execute(Game& g, int32_t seat, const std::vector<Command>& cmds) {
	for (const Command& c : cmds) {
		recorded.push_back({g.frame, c, seat, seat});
		package_.process(g, c, seat, seat);
	}
}

void CommandManager::process_turn(Game& g) {
	if (sink) {
		if (!local_.empty()) sink(play, std::move(local_));
		local_.clear();
		return;
	}
	for (const Command& c : local_) {
		recorded.push_back({g.frame, c, play, play_who});
		package_.process(g, c, play, play_who);
	}
	local_.clear();
}

void CommandManager::replay(Game& g, const Record& r) {
	recorded.push_back({g.frame, r.cmd, r.play, r.play_who});
	package_.process(g, r.cmd, r.play, r.play_who);
}

}  // namespace ron::sim
