# Heroes, generals and spells

Status: section 1 ported (`engine/sim/heroes.*`); section 2 ported for self-targeted spells and section 3 for
ambush / forced march / restock supplies (`engine/sim/spells.*`); the rest is the work list. Decompiled C is local
only (`re/decomp/heroes*`, regenerated with `re/jobs/heroes*.txt`).

## 1. The Heroes list

- Every unit whose type has `unit_flags2 & 0x20` (is_hero) gets a record at `Unit::init` @612100
  (`Heroes::init_hero` @73a330); the slot goes to Unit +0x86. A government hero (`unit_flags & 0x4000000`) also stamps
  LeaderData +0xa48 (gov_hero_frame) with the current frame.
- Record (Hero = Caster + HeroData, 0x30): +0x04 Array<ActiveSpell> (12 bytes: type, start, end frame), +0x24 slot,
  +0x26 unit o, +0x28 bit 1 in use, +0x29 who. Per-leader list `heroes.lists[who]`; high-water mark LeaderData +0x420.
- init_hero: first unused slot below the mark; else slot `mark` if the list already has it; else append. The mark
  becomes max(mark, slot + 1). close_hero @73a480 (from `Unit::close` @60ee50): ends the running spells
  (`Caster::process_spells(o, who, all=1)`), clears the flag, who = -1, o = -1, lowers the mark over trailing free slots.
- `LeaderData::get_general_upgrade` @6e0830: count of techs 773..775 (GENERALS_UPGRADE_1..3) held.
- `HeroData::get_radius` @739e50 (tiles): `general_radius * (upgrade + 3) / 2`; PARMENIO (0x168) `* parmenio_radius_adjust
  / 256`; WELLINGTON (0x170) `* wellington_radius / 100`; KUTUZOV (0x176) `* kutosov_radius / 100`; wonder 0x211
  (Terra Cotta) `+ terra_cotta_range`; strict gov heroes 0x160/0x162/0x164 `+ mil_patriot_radius_bonus`,
  0x161/0x163/0x165 `+ econ_patriot_radius_bonus`.
- `HeroesData::find_hero(x, y, who, mask, type, slack)` @73a1b0: slots 0..mark-1 in order; in use, unit live and on
  the map, `is(type)` when type >= 0, `vector_dist(hero - point) - slack <= radius * 192`, and `unit_masks & mask` when
  mask != 0 → the hero's o. Else -1.
- `ObjectData::has_general(mask, type)` @646b00: a live hero unit matching mask and type answers its own o. Otherwise
  slack = (x_size + y_size) * 96 for buildings, 0 for units; if type >= 0 and the leader owns no unit of that type
  (num_units, LeaderData +0x56fe + type*2) → -1; else find_hero at the object. `LeaderData::has_general` @6e1050: same
  gate, then find_hero.
- Callers (Callers.java): get_damage, is_valid_target, speed / get_speed, capture_city (THEDESPOT 0x160 /
  SPITAMENES 0x16d plunder), train_time, process_supply, process_healing, do_move, do_group_move, do_cast, get_job_time,
  max_range, los, armor, attack, Build::process, construct_time, cast_bribe; find_hero directly: plunder, speed,
  armor, WallData::armor, take_damage.

## 2. Spells

Ported (`sim/spells.cpp`):
- SPELL (opcode 23: ox, whom, type, x, y) → `Group::action_spell` @6fe1a0. Self-targeted path: with craft flag m
  (0x1000, "use craft as group") and leader option bit 1 clear, only the member with the most `mana_left` among
  castable, not-already-casting members casts. Per caster: `is_castable` != 0; mana check
  `min(mana, mana_left + mana of a CAST_SPELL in progress) >= spell mana`; casting cost payable (vslot 0x84); not
  `is_casting`; spell_time = 0; `add_cast_order` QUEUE_NEW, or with flag g (0x40) kill the leading CAST_SPELL orders
  and QUEUE_FIRST (the current move continues afterwards).
- `Unit::do_cast` @5ebfe0, self path: first frame `pay_cast_costs` @676c40 (COST2 + `mana_burn += mana`; failure
  kills the order); heroes play ATTACK1 (ambush) / ATTACK2 (march) / ATTACK3 (0x279) with p3 0, others DEFAULT;
  `spell_time++` until `get_job_time`; then spell_time = 0, `SpellType::cast`, kill the order.
- `UnitData::mana` @609a50: type mana; aircraft with SPACE_PROGRAM (0x21e) `* (100 + space_air_range) / 100`;
  French (tribe bonus 10) strict GENERAL `* (100 + french_special_craft) / 100`; supply wagons x(supply upgrade+1)
  (TODO). `mana_left` = max(0, mana - mana_burn) (Unit +0x96). Unit +0x98 = spell_time.
- Regeneration (Unit::process @610.., casters only, decoys excluded): mana_burn != 0, not a supply wagon unless gov
  hero, `unit_masks & 0x2a000 == 0`; rate 2, French strict GENERAL 4; tech 0x301 SPIES_GENERALS_RECOVER_CRAFT and
  strict GENERAL / SPY (0x3a) x2; MEMNON (0x16c) `* memnon_regen_rate / 256`; per frame
  `min(mana_burn, ((frame & 1) + rate) / 2)`.
- `Caster::process_spells` @739ad0 (every frame from Unit::process for heroes; `all` from close_hero), last to
  first: expired (end < frame) or all → ambush clears unit_masks 0x2800, march 0x8000 (records stay), others are
  removed; then `Leader::verify_spell_flags` @6ce190 drops leader flags 0x4000 / 0x8000 when no hero still has
  0x2000 / 0x8000.
- `get_job_time` @675800: ENTRENCH French `* french_entrench / 100`, ANTIPATER (0x169) `* antipater_entrench_rate /
  256`; BRIBE / 0x27f halved with tech 0x304 SPIES_CRAFT_FASTER; pack / sabotage terms TODO.

To do: targeted casts (get_range, is_valid_target @6763c0, the move-into-range branch), STOP_SPELL (opcode 29),
`is_castable` cases beyond the FROM test, `think_spellcaster` (AI casts), tribe grafts of FROM.

`CommandPackage::process_spell` @948340 → `Group::action_spell` @6fe1a0 → CAST_SPELL order → `Unit::do_cast` @5ebfe0
→ `SpellType::cast` @676ce0 (switch on type: 0x275 bribe … 0x29a disband). `Caster::process_spells` @739ad0 expires
spells each frame (ambush 0x27b clears unit_masks 0x2800, march 0x27c clears 0x8000, then verify_spell_flags).
Validity: `SpellTypeData::is_castable` @675bc0, `is_valid_target` @6763c0, `get_job_time` @675800, `get_range` @676a80.

## 3. Generals' spells and auras

- `cast_ambush` @671610: length `duration + general_upgrade * duration_upgrade` (frames), PARMENIO
  `* parmenio_ambush_time / 256`; ActiveSpell {0x27b, frame, frame + len}; unit_masks |= 0x2800; leader flags |= 0x4000.
- `cast_march` @671500: same length without Parmenio; unit_masks |= 0x8000; leader flags |= 0x8000.
- `cast_supplies` @6714c0: mana_burn = 0. `cast_rally` @671600: empty.
- Forced march speed (`UnitData::speed` @60aae0): leader flag 0x8000 and (the unit is a marching hero, or
  find_hero(mask 0x8000, slack (x_size + y_size) * 96 for buildings)) → `v = forced_march_speed * unit_move_speed`,
  ALEXANDER-type (0x166 / 0x167, on hero or unit) `* alexander_forced_march_speed / 256`; speed = max(v, myspeed).
  Checked: cemicrowars, Riflemen next to a marching General cover 5163 instead of 4329 units in 140 frames.

- `cast_entrench` @672820 (ported, approximations noted in spells.cpp): own captains with obj mask 0x20, attack != 0,
  role 0x10000, `attack_dist(general) <= radius * 192`, idle, no enemy combat unit within 0x600
  (find_unit flags 0x2000, FILTER_COMBAT), on allied territory unless the general is ANTIPATER (0x169); every member
  of the uber chain keeps its ATTACK target, clears its orders, re-adds the attack, gets unit_masks 0x2000000
  (ANTIPATER also unit_masks2 0x1000) and trench_angle = angle. Candidates: slot-order scan instead of
  Objects::find_units (the same-region flag is TODO); semaphore byte2 0x10 taken as clear. Checked on cemicrowars:
  refused (no territory there), and with the territory test bypassed 14 squads / 42 units dig in.

To do: decoy 0x27a,
the other aura terms (armor rally, attack, LOS, healing, supply, siege speed 0x162).

## 4. Government heroes, spies (to port)

Government hero spawn / respawn (`gov_hero_respawn`, SENATE), plunder (`Unit::plunder` @605b00, `Build::plunder`
@623660), THECITIZEN assimilation (cast_assimilate), spies (bribe, pilfer, counterintel, double agent, sabotage).
