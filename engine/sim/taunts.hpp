// Chat taunts between allies (Leader::receive_taunt / process_taunts / process_taunt, Taunts::check_for_order).
#pragma once

#include <cstdint>
#include <string>

#include "sim/game.hpp"

namespace ron::sim {

constexpr int32_t kTauntHelp = 0x10;  // TauntRequest TAUNT_HELP (sound.xml id "GUARD"): answered at once

// Taunts::check_for_order: the TauntRequest of a TAUNT id attribute (-1 none, 0 an id the AI ignores).
int32_t taunt_request_of(const std::string& id);
// Leader::receive_taunt on `who`: a request from the ally `from` is queued (8 slots) for 60 frames (help: this frame).
void leader_receive_taunt(Game& g, int32_t who, int32_t req, int32_t from);
// Leader::process_taunts: the queued requests due this frame. Answers are GameEvent 48 (who = the computer ally,
// other = the asker, style 0 a loc line `value` ($RESOURCE0 = good `o`), 1 the taunt `x` as ": " + its text, 2 a
// random acknowledgement chosen by the front end).
void leader_process_taunts(Game& g, int32_t who);

}  // namespace ron::sim
