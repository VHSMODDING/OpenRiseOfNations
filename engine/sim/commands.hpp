// Player commands for local play (docs/replay-spec.md sections 7-9, docs/orders-spec.md sections 1-2): the issuer
// side (CommandManager::issue_*, add_group) and the executor (CommandPackage::process_*), for the verbs the movement,
// combat and production cores support: GROUP, ATTACK, STANCE, FORM, MOVE_TO, HALT, SWARM_AROUND, DISBAND,
// GATHER_POINT, QUEUE_UP, BUILD, BUILDMASK, UNQUEUE.
//
// Usage per simulation step (frame-spec.md section 2): issue commands any time while frame F is current, then
// CommandManager::process_turn(game) executes them in issue order, then game.do_frame() turns F into F + 1.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "sim/objects.hpp"

namespace ron::sim {

class Game;

// Opcodes (replay-spec.md section 9).
enum class Verb : uint8_t {
	Group = 0, Stance = 2, Form = 3, Attack = 4, SwarmAround = 6, MoveTo = 7, Halt = 12, Disband = 21, GatherPoint = 22,
	QueueUp = 24, Build = 25, BuildMask = 33, Unqueue = 48,
	// garrisons (sim/garrison.hpp)
	Garrison = 20, EjectAll = 26, ComeOut = 49,
	// aircraft (sim/air.hpp)
	LaunchPatrol = 11, Flight = 28,
	// ground patrols and unit masks (sim/patrol.hpp)
	Patrol = 10, UnitMask = 32,
	// transports (sim/transport.hpp)
	SetTransport = 14,
	// guard, follow, attack ground (sim/guard.hpp)
	AttackGround = 9, Follow = 30, Guard = 31,
	// alarms (sim/alarm.hpp)
	Alarm = 27,
	// spells (sim/spells.hpp)
	Spell = 23, StopSpell = 29,
	// economy (docs/economy-spec.md section 11)
	Trade = 17, CityGather = 18, Gather = 19, Treaty = 37, Declare = 38, ClearTributes = 39, ClearAll = 40, Accept = 41, Reject = 42, Tribute = 43,
	DemandTribute = 44, ProposeAttack = 45, Buy = 46, Sell = 47, LeaderOptions = 73,
	// The port's resign (Player::resign @6edcb0 -> leave_game(6) is a network event in the original): a command so
	// that every seat and the replay see it on the same frame.
	Resign = 74,
	// PING (CommandPackage::process_ping @9453f0, type '2'): i32 x, y; allies of the pinger see it on the minimap.
	Ping = 50,
	// The port's chat (the original sends it as a CommandPackage chat entry): `text`, `num` = ChatBox audience
	// (0 = allies / default, 1 = all, 2 = allies, 3 = enemies).
	Chat = 75,
	// PingSplineGenerator::issue_spline @9104f0 (the original sends a SplineDataPacket): the dragged ping path, `text`
	// = the world points packed as little-endian i32 pairs (at most 64), `who` = the pinger. Presentation only.
	Spline = 76,
	// CANNON_TIME (CommandManager::issue_cannon_time @941260, 2 bytes: u8 state 1) -> TurnControl::start_cannon_time.
	CannonTime = 77,
	// The port's drop (Player::drop @6ede80, a network event in the original): the LAN host puts it in the first turn
	// after a client's connection is lost, as that client's seat (`who`), so every remaining peer sees it on one frame.
	Drop = 78,
	// PLAYER_SPEED (CommandManager::issue_player_speed @943100, type 'O', 9 bytes): the issuing seat's eight u8
	// counters since the last one (zoomed-in frames, zoomed-out frames, clicks, hotkeys, minimap clicks, main map
	// clicks, groups formed, groups activated), packed little-endian in `x` (0..3) and `y` (4..7).
	// CommandPackage::process_player_speed @943730 adds them to Game::player_speed.
	PlayerSpeed = 79
};

// One decoded command (the package payload of one verb).
struct Command {
	Verb verb = Verb::Halt;
	// GROUP: i8 who, u16 objects[num] (num == 0 = repeat the last group received from this seat)
	int32_t who = 0;
	std::vector<uint16_t> objects;
	// MOVE_TO: i32 to_x, to_y, set_angle, angle; i8 orders, queued, form, width, disembark
	int32_t x = 0, y = 0, set_angle = 0;
	uint32_t angle = 0;
	int8_t orders = 1, queued = kQueueNew, form = -1, width = -1, disembark = 0;
	// FORM: i32 form, rotate, queued (form in `form32`); STANCE: i32 option
	int32_t form32 = 0, rotate = 0, stance = 0;
	// ATTACK (17 bytes): i32 ox, i32 whom, i32 ignore, queued (QueuePos in `queued`)
	int32_t ox = -1, whom = -1, ignore = 0;
	// SWARM_AROUND (17): i32 ox, i32 whom, queued, i32 orders (OrderType: 6 BUILD_AT, 13 REPAIR, 7 GATHER)
	int32_t order_kind = 6;
	// BUILD (25): i32 x, y, x2, y2, type, queued (x, y above; x2/y2 unused by the executor)
	int32_t x2 = 0, y2 = 0, type = -1;
	// QUEUE_UP (9): i32 type, i32 num. DISBAND (5): i32 all. BUILDMASK (9): i32 mask, i32 set.
	int32_t num = 1, all = 0, mask = 0, set = 0;
	// GATHER_POINT (17): i32 x, y, action, add_to_end
	int32_t action = 0, add_to_end = 0;
	// UNQUEUE (15): i32 who, o, index, i16 uid (who in `who`, o in `ox`, index in `num`)
	uint16_t uid = 0;
	// GATHER (9): i32 ox, queued. CITY_GATHER (9): i32 t (in `type`), queued. TRADE (21): i32 ox, whom, oxx, whose,
	// queued (oxx / whose in `x2` / `y2`). BUY / SELL (13): i32 who, good, flags. TRIBUTE / DEMAND_TRIBUTE (17): i32
	// who, whom, good, amount. CLEAR_TRIBUTES / ACCEPT / REJECT (9): i32 who, whom. LEADER_OPTIONS (33): i32 who,
	// peasants, peasants_wait, buildings, BitMask<32> flags.
	int32_t good = 0, amount = 0, flags = 0, peasants = 0, peasants_wait = 2, buildings = 0;
	uint32_t option_flags = 0;
	std::string text;  // CHAT
};

// CommandPackage: the executor. `group` (the current group set by GROUP) persists across packages.
struct CommandPackage {
	int32_t group = -1;
	// last_objects_received / last_uids_received / last_num_received per seat (for GROUP with num == 0).
	struct Last {
		std::vector<uint16_t> objects, uids;
	};
	std::vector<Last> last = std::vector<Last>(8);

	// CommandPackage::process (one command from seat `play`; `play_who` = GameInfo.player[play].who).
	void process(Game& g, const Command& c, int32_t play, int32_t play_who);
};

// CommandManager: the local issuer. Commands are queued in the local package and executed by process_turn.
class CommandManager {
public:
	int32_t play = 0;  // the local seat; in single player its leader is `play_who`
	int32_t play_who = 0;

	// add_group @94bb60: keep alive captains (alive, o < unit_mark, o_up < 0); emits num = 0 when the selection
	// equals the last group sent. Returns false (nothing queued) when no object is valid.
	bool issue_group(const Game& g, const std::vector<int32_t>& objs);
	// issue_* = add_group + the verb. Return false when nothing was issued.
	bool issue_move_to(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y, QueuePos q = kQueueNew,
	                   int32_t form = -1, bool set_angle = false, uint32_t angle = 0, int32_t orders = 1,
	                   int32_t width = -1, bool disembark = false);
	// SET_TRANSPORT (5): i32 flag (in `set`). Options::do_transport / the DISEMBARK pick.
	bool issue_set_transport(const Game& g, const std::vector<int32_t>& objs, bool flag);
	bool issue_stop_spell(const Game& g, const std::vector<int32_t>& objs);
	bool issue_halt(const Game& g, const std::vector<int32_t>& objs);
	// ATTACK: the current group attacks objects[whom][ox] (CommandPackage::process_attack -> Group::action_attack
	// with mandatory 1). `ignore` bits skip siege (4), special (2) and spy-class (1) members.
	bool issue_attack(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q = kQueueNew,
	                  int32_t ignore = 0);
	bool issue_form(const Game& g, const std::vector<int32_t>& objs, int32_t form, int32_t rotate = 0,
	                QueuePos q = kQueueNew);
	bool issue_stance(const Game& g, const std::vector<int32_t>& objs, int32_t stance);
	// Production (docs/production-spec.md section 9). BUILD: the group (citizens) places a site of `type` at (x, y),
	// pays for it and goes to build it (Group::action_build).
	bool issue_build(const Game& g, const std::vector<int32_t>& objs, int32_t type, int32_t x, int32_t y,
	                 QueuePos q = kQueueNew);
	// SWARM_AROUND: workers build (order 6 BUILD_AT) or repair (13 REPAIR) objects[whom][ox].
	bool issue_swarm_around(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, int32_t order,
	                        QueuePos q = kQueueNew);
	// QUEUE_UP: the group's buildings train / research `type`, `num` times (Group::action_queue_up).
	bool issue_queue(const Game& g, const std::vector<int32_t>& buildings, int32_t type, int32_t num = 1);
	// GATHER_POINT: the buildings' rally point (x, y) (x < 0: clear); action 0 move, 1 garrison/work, 2 attack;
	// add_to_end appends a waypoint.
	bool issue_gather_point(const Game& g, const std::vector<int32_t>& buildings, int32_t x, int32_t y, int32_t action = 0,
	                        bool add_to_end = false);
	// DISBAND: units die, unfinished sites are cancelled (refund), finished buildings queue a demolition.
	// LAUNCH_PATROL (x, y, queued) and FLIGHT (ox, whom: airstrike / rebase / recall when ox < 0): planes or their bases.
	bool issue_launch_patrol(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y);
	bool issue_flight(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom);
	// SPELL (21): i32 ox, whom, type, x, y: the group casts spell `type` (Group::action_spell).
	bool issue_spell(const Game& g, const std::vector<int32_t>& objs, int32_t type, int32_t ox = -1, int32_t whom = -1,
	                 int32_t x = 0, int32_t y = 0);
	// PATROL (10): i32 to_x, to_y, i8 queued -> Group::action_patrol. UNITMASK (32): i32 unitmask, set ->
	// Group::action_unitmask (AUTO_EXPLORE 0x100).
	bool issue_patrol(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y, QueuePos q = kQueueNew);
	// ALARM (27, no arguments): citizens take shelter, or the selected cities raise / clear their alarm.
	// ATTACK_GROUND (10): i32 to_x, to_y, i8 queued. FOLLOW / GUARD (13): i32 ox, whom, queued.
	bool issue_attack_ground(const Game& g, const std::vector<int32_t>& objs, int32_t x, int32_t y, QueuePos q = kQueueNew);
	bool issue_follow(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q = kQueueNew);
	bool issue_guard(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q = kQueueNew);
	bool issue_alarm(const Game& g, const std::vector<int32_t>& objs);
	bool issue_unitmask(const Game& g, const std::vector<int32_t>& objs, int32_t mask, bool set);
	bool issue_disband(const Game& g, const std::vector<int32_t>& objs, bool all = false);
	// BUILDMASK: toggles INFINITE (0x40, repeat the queue) or REPEAT_AIR (0x80).
	bool issue_buildmask(const Game& g, const std::vector<int32_t>& buildings, int32_t mask, bool set = true);
	// UNQUEUE (no group): building `o` of the local leader drops queue item `index` (-1 the last; -5 five; <= -10 all).
	bool issue_unqueue(const Game& g, int32_t o, int32_t index = -1);

	// Garrisons. GARRISON: the group's units go inside building ox of leader whom. EJECTALL: the group's buildings
	// (or, with eject_o >= 0, building eject_o of eject_who) let their units out. COME_OUT: one garrisoned unit leaves.
	bool issue_garrison(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, QueuePos q = kQueueNew);
	bool issue_eject_all(const Game& g, const std::vector<int32_t>& buildings, bool back_to_work = false);
	bool issue_come_out(const Game& g, int32_t o);

	// Economy (docs/economy-spec.md section 11).
	// GATHER: the group's workers go to work at the gather building `ox` (nearest own gather building to it).
	bool issue_gather(const Game& g, const std::vector<int32_t>& objs, int32_t ox, QueuePos q = kQueueNew);
	// CITY_GATHER: the group's cities send new workers to their buildings of type t (t < 0: farm / woodcutter / mine).
	bool issue_city_gather(const Game& g, const std::vector<int32_t>& cities, int32_t t, QueuePos q = kQueueNew);
	// TRADE: caravans run a route from city building ox (whom) to oxx (whose); oxx < 0 picks the best partner.
	bool issue_trade(const Game& g, const std::vector<int32_t>& objs, int32_t ox, int32_t whom, int32_t oxx = -1,
	                 int32_t whose = -1, QueuePos q = kQueueNew);
	// BUY / SELL lots of 100 of `good` (flags 1: x5, 4: x10 (buy), 2: all) for the local leader.
	bool issue_buy(int32_t good, int32_t flags = 0);
	bool issue_sell(int32_t good, int32_t flags = 0);
	// TRIBUTE (amount > 0 given) / DEMAND_TRIBUTE (asked), CLEAR_TRIBUTES, ACCEPT / REJECT with leader whom.
	bool issue_tribute(int32_t whom, int32_t good, int32_t amount, bool demand = false);
	bool issue_clear_tributes(int32_t whom);
	// TREATY / DECLARE (13): i32 who, whom, treaty (in `good`): propose a treaty, declare war. CLEAR_ALL (9): who, whom.
	bool issue_treaty(int32_t whom, int32_t treaty, bool declare);
	bool issue_clear_all(int32_t whom);
	// PROPOSE_ATTACK (17): i32 who, whom, whose (in `good`), onoff (in `amount`): a mutual attack on leader `whose`.
	bool issue_propose_attack(int32_t whom, int32_t whose, int32_t onoff);
	bool issue_respond(int32_t whom, bool accept);
	// LEADER_OPTIONS: the auto-gather delay (peasants 0..5), the caravan delay and the building option.
	bool issue_leader_options(int32_t peasants, int32_t peasants_wait, int32_t buildings, uint32_t flags);
	bool issue_ping(int32_t x, int32_t y);
	// taunt: the TauntRequest (Taunts::check_for_order, -1 none); taunt_num: the taunt the recipients hear (0 none).
	bool issue_chat(const std::string& text, int32_t audience, int32_t taunt = -1, int32_t taunt_num = 0);
	bool issue_spline(const std::vector<std::array<int32_t, 2>>& points);
	bool issue_cannon_time();
	bool issue_player_speed(const std::array<uint8_t, 8>& accum);
	void set_last_chat_mask(int32_t mask) {  // audience 4: the recipients' bit mask
		if (!local_.empty() && local_.back().verb == Verb::Chat) local_.back().mask = mask;
	}
	bool issue_resign();  // the seat's leader resigns (defeat type 6)

	// CommandManager::process_turn @93ef10 (solo): execute the local package in order and record it.
	void process_turn(Game& g);

	// Lockstep (net/lan.hpp): when `sink` is set, process_turn hands the queued commands to it (with the issuing
	// seat) instead of executing them; the TURN is executed later, on every peer, with execute(). `repeat_groups`
	// false always sends the full GROUP (no num == 0 shortcut).
	std::function<void(int32_t play, std::vector<Command>&& cmds)> sink;
	bool repeat_groups = true;
	void execute(Game& g, int32_t seat, const std::vector<Command>& cmds);

	struct Record {
		int32_t frame = 0;
		Command cmd;
		int32_t play = 0, play_who = 0;  // the seat that issued it (CommandPackage::process arguments)
	};
	std::vector<Record> recorded;  // everything executed, with the frame it was recorded at
	// Executes a recorded command again (save games): as process_turn / execute did, and records it.
	void replay(Game& g, const Record& r);

private:
	CommandPackage package_;
	std::vector<Command> local_;
	std::vector<uint16_t> last_sent_;
	std::vector<uint16_t> last_sent_uids_;
	int32_t last_sent_who_ = -1;
};

}  // namespace ron::sim
