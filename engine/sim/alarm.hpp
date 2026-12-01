// Alarms (ALARM, opcode 27 -> Group::action_alarm @70ec30). Units: Group::action_alarm_peasant @6fd980, every
// citizen runs to the nearest friendly building with room (FILTER_CAN_GARRISON). Buildings: each selected city
// toggles its alarm (CITY_ALARM 0x40): on, the city's citizens within its radius garrison into it up to the city's
// capacity; off ("all clear"), those still on their way stop and every building of the city ejects its contents.
// Evidence (local, gitignored): re/decomp/ui-orders/Group_action_alarm@0070ec30.c, Group_action_alarm_peasant@006fd980.c.
#pragma once

#include <cstdint>

namespace ron::sim {

class Game;
struct Group;

void group_action_alarm(Game& g, Group& gr);
void group_action_alarm_peasant(Game& g, Group& gr);

}  // namespace ron::sim
