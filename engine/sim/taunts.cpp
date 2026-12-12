// Chat taunts between allies (Leader::receive_taunt @6b8bf0, process_taunts @6b8ba0, process_taunt @6b8cc0;
// Taunts::check_for_order @9809d0). A numbered taunt sent to a computer ally is queued and answered 60 frames later
// (help requests at once): resources sent, a change of production emphasis or a chat reply for the sender.

#include "sim/taunts.hpp"

#include <algorithm>

#include "sim/ai.hpp"
#include "sim/economy.hpp"
#include "sim/production.hpp"

namespace ron::sim {

namespace {
// Game::teams_locked: every team style but 0, 8 and 11.
bool teams_locked(const Game& g) { return g.info.team_style != 0 && g.info.team_style != 8 && g.info.team_style != 11; }
}  // namespace

int32_t taunt_request_of(const std::string& id) {
	// Taunts::check_for_order: the TAUNT element's id attribute (sound.xml) -> TauntRequest; "" is no request (-1),
	// an unknown id (HELP) is 0 (TAUNT_NONE).
	if (id.empty()) return -1;
	static const struct {
		const char* id;
		int32_t req;
	} kMap[] = {{"NEED_FOOD", 1},    {"NEED_TIMBER", 2},   {"NEED_WEALTH", 3}, {"NEED_METAL", 4}, {"NEED_OIL", 5},
	            {"BUILD_WONDER", 7}, {"BUILD_TROOPS", 8},  {"BUILD_NAVY", 9},  {"BUILD_AIR", 10}, {"BUILD_ECON", 11},
	            {"RUSHING", 12},     {"BOOMING", 13},      {"ATTACK", 14},     {"DEFEND", 15},    {"GUARD", kTauntHelp},
	            {"NEED", 6}};
	for (const auto& m : kMap)
		if (id == m.id) return m.req;
	return 0;
}

void leader_receive_taunt(Game& g, int32_t who, int32_t req, int32_t from) {
	if (req <= 0 || who < 0 || who >= 8 || from < 0 || from >= 8) return;
	Leader& l = g.leaders[size_t(who)];
	if (!(g.leaders[size_t(from)].flags & leaderflag::kActive)) return;
	if ((l.flags & leaderflag::kHuman) || !(l.flags & leaderflag::kActive)) return;
	if (!is_ally(g, who, from) || who == from) return;
	const size_t k = size_t(l.taunt_mark & 7);
	l.taunt_req[k] = req;
	l.taunt_from[k] = from;
	l.taunt_at[k] = req == kTauntHelp ? g.frame : g.frame + 60;
	l.taunt_mark = (l.taunt_mark + 1) & 7;
}

namespace {

// Leader::chat_to_local(msg, to, 2, 1): a chat line from `who` for the console leader `to` (presentation).
void taunt_chat(Game& g, int32_t who, int32_t to, int32_t kind, int32_t loc, int32_t good = -1, int32_t sound = 0) {
	GameEvent e;
	e.frame = g.frame, e.kind = 48, e.who = who, e.other = to, e.style = kind, e.value = loc, e.o = good, e.x = sound;
	g.events.push_back(e);
}

void process_taunt(Game& g, int32_t who, int32_t req, int32_t from) {
	Leader& l = g.leaders[size_t(who)];
	if ((l.flags & leaderflag::kHuman) || !(l.flags & leaderflag::kActive)) return;
	if (from != who && !is_ally(g, who, from)) return;
	if (who == from) return;
	l.taunt_last[size_t(from)] = req;
	l.taunt_last_frame[size_t(from)] = g.frame;
	bool ack = false;
	switch (req) {
		case 1: case 2: case 3: case 4: case 5: {
			using namespace ptype;
			static constexpr int32_t kGood[6] = {0, kFood, kTimber, kWealth, kMetal, kOil};
			const int32_t good = kGood[req];
			if (type_avail(g, who, good, 1) != 4 || type_avail(g, from, good, 1) != 4) return;
			const bool locked = teams_locked(g);
			const int32_t stamp = l.gift_stamp[size_t(from)];
			if ((!locked || is_neutral(g, who)) && stamp != 0 && g.frame - stamp < 4500) {
				taunt_chat(g, who, from, 0, 0xc774);  // "Please ask again later."
				return;
			}
			if (l.bucket[size_t(good)] > 0x95) {
				if (!locked || is_neutral(g, who)) l.gift_stamp[size_t(from)] = g.frame;
				leader_action_clear_all(g, who, from);
				action_offer(g, who, from, good, l.bucket[size_t(good)] / 3);
				action_respond(g, who, from, 1);
				return;
			}
			taunt_chat(g, who, from, 0, 0xc788, good);  // "We do not have any $RESOURCE0 available at the moment."
			return;
		}
		case 6: {  // "Do you need resources?": the scarcest good both can use, answered with its taunt
			int32_t best = 9999, pick = -1;
			for (int32_t t = 0; t < 6; t++) {
				if (type_avail(g, who, t, 1) == 0 || type_avail(g, from, t, 1) == 0 || t == ptype::kKnowledge) continue;
				if (l.bucket[size_t(t)] <= best) best = l.bucket[size_t(t)], pick = t;
			}
			if (pick < 0) return;
			static constexpr int32_t kTaunt[6] = {4, 5, 7, 0, 6, 8};
			if (kTaunt[pick] != 0) taunt_chat(g, who, from, 1, 0xb284, -1, kTaunt[pick]);
			return;
		}
		case 7:
			l.wonder_mod = 1;
			ack = true;
			break;
		case kTauntHelp: ack = true; break;
		case 8:
			l.ground_mod <<= 5, l.sea_mod /= 16, l.air_mod /= 16, l.infra_mod /= 4;
			ack = true;
			break;
		case 9:
			l.ground_mod /= 16, l.sea_mod <<= 5, l.air_mod /= 16, l.infra_mod /= 4;
			ack = true;
			break;
		case 10:
			l.ground_mod /= 16, l.sea_mod /= 16, l.air_mod <<= 5, l.infra_mod /= 4;
			ack = true;
			break;
		case 11:
			l.ground_mod /= 4, l.sea_mod /= 4, l.air_mod /= 4, l.infra_mod <<= 2;
			ack = true;
			break;
		case 12:
			l.ground_mod = l.sea_mod = l.air_mod = 0x200, l.infra_mod = 0x80, l.defense_mod = 0x80, l.pers.raid = 1;
			ack = true;
			break;
		case 13:
			l.ground_mod = l.sea_mod = l.air_mod = 4, l.infra_mod = 0x200, l.defense_mod = 0x80, l.pers.raid = -2;
			ack = true;
			break;
		case 14: l.defense_mod = 0x40, ack = true; break;
		case 15: l.defense_mod = 0x400, ack = true; break;
		default: break;
	}
	// The acknowledgement is drawn from internal_random (presentation): the front end picks the line.
	if (ack && req != kTauntHelp) taunt_chat(g, who, from, 2, 0);
	l.ground_mod = std::clamp(l.ground_mod, 1, 0x8000);
	l.sea_mod = std::clamp(l.sea_mod, 1, 0x8000);
	l.air_mod = std::clamp(l.air_mod, 1, 0x8000);
	l.infra_mod = std::clamp(l.infra_mod, 0x80, 0x8000);
	l.defense_mod = std::clamp(l.defense_mod, 0x10, 0x1000);
}

}  // namespace

void leader_process_taunts(Game& g, int32_t who) {
	if (g.frame == 0) return;
	Leader& l = g.leaders[size_t(who)];
	for (size_t k = 0; k < 8; k++) {
		if (l.taunt_at[k] == g.frame) process_taunt(g, who, l.taunt_req[k], l.taunt_from[k]);
	}
}

}  // namespace ron::sim
