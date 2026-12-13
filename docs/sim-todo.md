# Simulation TODO triage (2026-12-13)

`grep -rn TODO engine/sim` gave 117 markers before this pass and 86 after it. Of the 31 markers removed:

- 1 was resolved by PR #3: the library queue is handed over when a library closes.
- 2 were fixed in code: building stance types in groups, and the movement `valid_filter` now uses the full port.
- About 15 described work that was already done. They were rewritten to point at the code.
- About 13 were turned into notes. Each one is either a test-only switch the game never sets (the `semaphore`
  balance mode, `ai_speed`), something unknown in the original that has no observable effect (tie rules, radius
  tables, chunk order), or presentation (Doober, Surf, GraphicEvents).

Each remaining marker is in one of the lots below. Line numbers change, so look for the marker text. Lots are listed in
the order they will be worked on.

## Lot 1: targeted spells (15)
- `spells.hpp` Group::action_spell: the targeted path (only self-targeted spells are ported).
- `combat_target.cpp`: SABOTAGE halves spell_time; spies cast BRIBE and commandos cast SABOTAGE on their attacker.
- `construct.cpp`: SpellTypeData::is_castable for DISBAND (666).
- `costs.cpp` has_spell: confirm the decompile's extra conditions.
- `spells.cpp`: the region test of the radius (0x200), LeaderData::get_supply_upgrade, unit-type "spells" (aircraft,
  transport).
- `collision.cpp`: soft collisions during casts 0x28b..0x291, and wait_case for 0x28a (boat transform).
- `econ_gather.cpp`: the civilian spell (COUNT, QUEUE_LAST / QUEUE_FIRST casts).
- `objects.cpp`: decoys and carried production, process_cloak and detected marks.
- `game.cpp`: packers placed unpacked get SpellType::cast_unpack.

## Lot 2: aircraft (11)
- `ai_diplo.cpp` eject_units: strafe order for ejected aircraft (`add_strafe_order` exists in air.hpp).
- `commands.cpp`: Unit::action_unqueue (carrier aircraft).
- `guys.cpp`: carrier launch sequence (trench_angle as a launch counter).
- `script_funcs_mutate.cpp` create_unit: strafe order, flying height, carrier aircraft.
- `combat_orders.cpp`: carriers launch strafes.
- `combat_fight.cpp`: strafing impact slide; anti-air turret angle stepping (4.13.1); air-defence turrets fire from
  Wall::inc_time events (4.13.4, also in `objects.cpp`).
- `combat_death.cpp`: the crash Ammo (Ammo::init_crash: one game_random draw).

## Lot 3: transports and garrisons (8)
- `capture.cpp`: units carried by a captured unit are recreated inside the copy.
- `script_funcs_mutate.cpp`: Group::action_transport(1) for create_unit.
- `combat_orders.cpp`: find_attack_pos for a barge's cargo; adjacent_to for garrisons.
- `construct.cpp`: units carried by a disbanded unit are disbanded too.
- `econ_gather.cpp`: oil platform can_carry(GROUND) for citizens.
- `objects.cpp`: per-frame handling of garrisoned and carried units (come_out checks, guy positions).
- `game.cpp`: scenario containers: inside_down chain, carriers, transports.
- `build.cpp`: dock records (transport, fishing).

## Lot 4: AI armies (10)
- `combat_target.cpp`: the army fast path, and army target / position / angle.
- `movement.cpp`, `combat_orders.cpp`: an army keeping a unit in formation.
- `combat_fight.cpp`: AI-controlled unpack; army target when supplied.
- `groups.cpp`: Army state in go_to_city.
- `ai_army.cpp`: the sort's tie behaviour (12.11.4); LandData.move_rate (12.11.6).
- `econ_income.cpp`: random_personality and the coin flip for non-human seats.

## Lot 5: combat details (13)
- `combat_target.cpp`: health_level should use UnitData::total_damage, which is ported in script_funcs_query.cpp.
  Also: move away through a one-unit temporary group (2.14 step 11).
- `techs.cpp`: the same total_damage walk.
- `combat_orders.cpp`: the movement step of a temporary attack (3.3.3 step 6, 9/8 speed).
- `combat_fight.cpp`: search-table order (4.10), MISSILE start offset (4.18.3), attack-ground range, GroupAttackOrder
  ox tracking, unpacked siege attacks units by ATTACK_GROUND, UNITTYPE_BROADSIDE (no shipped type has it).
- `combat_death.cpp`: the global added while projectiles fly (11.5).
- `guard.cpp`: hold the attack pose by animation category.
- `objects.cpp`: the MODERN_INFANTRY type index (5/4 speed bonus).
- `pathfinder.cpp`: is_supply is virtual (only the UnitData default is modelled).

## Lot 6: economy and trade (13)
- `econ_market.cpp`: the nuke embargo. Nukes are simulated now, but the embargo is always off.
- `construct.cpp`: the city alarm (CITY_ALARM, Group::action_alarm).
- `movement.cpp`: a trade route without a valid partner ends.
- `econ_trade.cpp`: find_good_at filters, the find_unit approximations, and CityData::is_seen (obj_is_seen exists).
- `econ_gather.cpp`: find_any_building for farms, and the vslot 0x60 inside test.
- `guys.cpp`: gatherer bookkeeping in the GATHER walk (@5d9454).
- `collision.cpp`: the GATHER wall checks (2).
- `script_funcs.cpp`: rare goods read other encrypted fields.
- `build_place.cpp`: the fog-cell argument of was_really_seen.

## Lot 7: world, heroes, CtW, scripts (12)
- `script_host.hpp`: **CtW stored ints are not shared between the campaign and its battles** (real bug).
- `script_funcs_mutate.cpp`: the CtW government card (+0x6911).
- `movement.cpp`: CtW hero speed multipliers.
- `construct.cpp`: government-hero healing in Build::process; team_style 2 targets see capitals.
- `econ_income.cpp`: the Heroes list for the CEO.
- `objects.cpp`: the CEO bit in Unit init; the ACTIVE_PING territory reveal (territory now exists).
- `game.cpp`: Leaders::init_production_script and calc_danger before the first frame; region flags 4 / 8;
  Roads::scan_and_kill_stray_roads.
- `capture.cpp`: editor check only while TurnControl is paused.

## Checks after each lot
`ron-regression`, `ron-prod-check`, `ron-sim` europe 3000 frames (self-check), `ron-ctw-check --play 3`, then a
commit authored by VHSMODDING.
