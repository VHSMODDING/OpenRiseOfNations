# Heroes, generals and spells

Status: section 1 ported (`engine/sim/heroes.*`); section 2 ported for self-targeted spells, STOP_SPELL and the
AI's hero casts, section 3 for ambush / forced march / restock supplies / entrench / decoys and the armor, attack
and healing auras (`engine/sim/spells.*`, `combat_damage.cpp`, `combat_fight.cpp`); the rest is the work list. Decompiled C is local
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

- STOP_SPELL (opcode 29, no payload) → `Group::action_stop_spell` @6fd7a0 (ported): every live, on-map member whose
  action is CAST_SPELL clears unit_masks 0x4000000, closes its orders, clears its partial path, updates its action
  and resets spell_time. Costs already paid are not refunded. (Wall / gate pieces for types 0x3d / 0x3e / 400:
  presentation.)
- `Unit::think_spellcaster` @5f27a0, hero branch (ported): computer leaders at difficulty >= 2, not decoys. Idle
  (not moving): no decoy of the leader alive and `mana >= mana_burn + mana(0x27a)` → CAST 0x27a. Moving with guys[0]
  avg_speed != 0: when leader flag 0x8000 is clear and an odd `Random::get(0, 0xffff)`, forced march (mana check);
  otherwise ambush when the unit stands in another player's territory (mana check). `add_cast_order(-1, -1, x, y,
  t, QUEUE_FIRST, 0)`; no is_castable / cost test there (do_cast pays or kills the order).
  `Army::use_generals` @6f4c30 (from Army::process every 128 frames): every live hero of the army's groups, the first
  non-zero think_spellcaster ends the walk.

To do: targeted casts (get_range, is_valid_target @6763c0, the move-into-range branch), `is_castable` cases beyond
the FROM test, the spy / special branches of think_spellcaster, use_spies / use_scouts, tribe grafts of FROM.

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

- `cast_create_decoy` @674370 (ported): max = (general_upgrade + 2) * 5, PORUS (0x16f) `* porus_decoys / 256`,
  KUTUZOV (0x176) `* kutosov_decoys / 100`, minus the leader's live decoy captains. Candidates from the last slot
  down: live captains, not decoys, land, attack != 0, not types 0x32..0x35, not caravans, not supply wagons (0x3d),
  not the general, `vector_dist < radius * 192`. Spot: `find_nearby_spot(general's type, general x/y, 0x180, -1, 0,
  0, FILTER_NOT_ME, ...)`; no spot ends the walk. `init_unit` of the candidate's type there; into the general's army
  when it has unit_masks 0x40000; counted types give back control / active / units_built / track_unit_type; each
  member of the chain gets unit_masks 1, mana_burn 0, update_hits / los / speed / armor. Nothing made: the cost comes
  back (vslot 0xd8) and mana_burn -= min(mana_burn, mana).
- Decoy life (`Unit::process`): mana_burn++ each frame; at `decoy_time * (general_upgrade + 2) / 2` the decoy closes
  (vslot 0x150); else on the map in a fog cell an enemy detects, `suffer_attrition(frame % 7 == 0)` (the flag only
  adds the attrition graphic).
- `UnitData::armor` @610160 (ported): a hero itself, or any hero of the leader covering the unit (find_hero, mask 0,
  type -1): `+ general_rally_armor * (upgrade + 1)`, then PTOLEMY 0x16a `ptolemy_armor`, DARIUS 0x16b `darius_armor`,
  WELLINGTON 0x170 `wellington_defense`, BLUCHER 0x175 cavalry (`where` == 0x1ac) `blucher_cav_armor`, MEMNON 0x16c
  for 0x18a `memnon_merc_armor`, 0x164 `thecitizen_armor_bonus`, 0x162 cavalry `themonarch_cav_armor` (each via
  has_general, whose own num_units gate stands for the leader +0x59xx tests).
- `UnitData::attack` @6103c0 (ported, x10 each): Terra Cotta 0x211, 0x164, Obsidian (rare bit 26) for obj masks 0x4000
  and 0x400, Space Program for aircraft (`%`), ALEXANDER 0x166 (+ heavy infantry 0x84), NAPOLEON 0x167 siege,
  PARMENIO 0x168 for 0xe3, PTOLEMY 0x16a for 0x109, SPITAMENES 0x16d for 0xbb, BLUCHER 0x175 cavalry, DJEZZAR 0x172,
  MEMNON 0x16c for 0x18a, 0x162 cavalry.
- `Unit::process_healing` @5e0670 auras (ported): ANTIPATER 0x169 / WELLINGTON 0x170 at `antipater_heal_rate`; gov
  heroes at `french_supply_heal_rate`: 0x161 in allied territory, 0x163 in allied or no territory, 0x165 unless
  unit_masks 0x80 without unit_masks2 0x40000.

- `UnitData::los` @6100c0 (ported in `object_los`): Ptolemy 0x16a for role 0x420, CEO 0x165 for non-siege units.
- Supplies (ported, sim/heroes.*): per-leader list (slot +0, o +2, flag +4, who +5; mark Leader +0x434) kept by
  Unit::init / Unit::close / Unit::set_type for is_supply units. `SupplyData::get_radius` = supply_radius +
  supply_radius_upgrade x SUPPLY_WAGONS_1..3 held + terra_cotta_range (wonder 0x211). `find_supply` = the first live,
  on-map wagon within radius x 192. Used by `process_supply` (no attrition; also DARIUS 0x16b, KUTUZOV 0x176, 0x16e),
  `process_healing` (supply_heal_rate, + french_supply_heal_rate with tribe bonus 10, Versailles 0x218:
  versailles rate alone or (sum) / 4) and `in_supply` (siege recharge).
- `UnitData::get_speed`: siege units x2 near 0x162 (ported).

To do: BuildData::attack (general in a tower).

## 4. Government heroes, spies (to port)

Government heroes (ported): Leader +0xa48 `gov_hero_frame` (-1 never had one; Unit::init stamps the frame, Unit::close
sets `gov_hero_respawn * 15 + frame`). Build::process trains `get_gov_hero` at the SENATE (and at city buildings with
no Senate) when `gov_hero_frame == frame + 1`; Build::activate (SENATE, not loading) and City::assimilate (active
SENATE) train it when `gov_hero_frame >= 0`, none exists (`find_unit(SEARCH_FRIENDLY, -1, 0x20000, FILTER_GOV_HERO
= 23)`) and `gov_hero_frame <= frame`; Build::finished at a SENATE: `gov_hero_frame < 0` -> train, else set_type the
existing hero to the new government's.

Ported 2026-12-04 (`engine/sim/plunder.cpp`):
- `Unit::plunder(o, who, aztec, despot)` @605b00, called by `Object::take_damage` (killer not allied, not splash:
  Aztec attacker with `where` 0x1ab / 0x1ac / 0x1b0 -> aztec; victim CARAVAN 59 / GENERAL 54 / SUPPLYWAGON 63 -> plain;
  else a THEDESPOT / SPITAMENES of the killer covering the victim and `thedespot_unit_plunder` -> despot; then the Inca
  refund to the victim's owner), and by `Object::disband` for an Aztec-damaged unit (unit_masks 0x4000 set by
  take_damage, damage_o / damage_who). Patch >= 9 path: general_plunder (heroes) / caravan_plunder (supply wagons,
  caravans) in wealth; aztec `min((ages + 1) * aztec_slay_bonus, aztec_slay_cap)` + despot `thedespot_unit_plunder`
  go to the scarcest good (`bucket + rnd % 25`, game_random) when larger; non-Aztec amounts x `aztec_plunder` / 100
  for an Aztec killer; ScenarioData::plunder; LeaderData +0x914 plunder scale.
- `Build::plunder(who)` @623660, from `Object::do_damage` (attacker not air, not splash, not allied) and
  `SpellType::cast_disband` (the owner): TypeData plunder value / good (+0x2d4 / +0x2d8); Lakota razing gives none;
  German mines, Tikal temples; a site gives `job_counter_2 / construct_time` of it; else `plunder` % unless the
  owner razes in a city assimilated to him; Aztec raider `+ aztec_plunder` %; THEDESPOT / SPITAMENES share
  `thedespot_plunder` % (slack `(ys / 2 + xs) * 192`); Russian owner keeps the base (`russian_plunder_steal`).
- THECITIZEN (0x164): `Build::process` @61ff27 moves the city's assimilation timer back by
  `thecitizen_assimilation_speed - 1` each frame while has_general(city, 0, 0x164).
- `BuildData::attack` @62e610: tower (0x1b7), fort (0x1bb) or city: + general_building_attack x10 with a GENERAL
  (or graft) inside, obsidian, + antipater_garrison_attack_bonus x10 with ANTIPATER inside.
- Not ported: `cast_assimilate` @671820 and `cast_pilfer` @673e80 (FROM None in the shipped craftrules and no
  is_castable exception: nothing casts them).
- The CtW campaign hero (ConquestGame::hero_type: healing, the 2683 danger warning, the popup at its death) is in
  docs/ctw-spec.md section 4.6.

### Targeted spells (ported 2026-12-04, `engine/sim/spells.cpp`)

- `SpellTypeData::get_range` / `is_valid_target` @6763c0 ported whole (flags 2/4/8/0x10/0x20/0x80/0x100/0x200/0x400 and
  the per-spell rules). Unit +spell_o / spell_uid / spell_who hold the target; a new target resets spell_time.
- Unit::do_cast (targeted): a dead target resolves to its captain, a contained one to its container; THESENATOR bribes
  only in allied territory. Out of range: find_nearby_spot (r0 = slack - 192 + r, r1 = slack - 48 + r, slack =
  big_radius or (xs + ys) * 48) then a QUEUE_FIRST move. In range: the target must be seen; the caster is revealed and
  faces it, cloak blown (0x11000) except flag 0x800 / SNIPER; BRIBE sets unit_masks2 |= 0x60. spell_time counts to
  the job time (sabotage / sniper halved with tribe bonus 9; 10 frames for PAOLI), then spell_cast.
- Casts: COUNTERINTEL kills an enemy (die 2, kill credit) or clears infiltration of own / allied; DOUBLE_AGENT sets
  infiltrated |= 1 << who; SABOTAGE: buildings take max(hits_left / 2, commando minimum) damage, units die;
  BRIBE: units swap team (Leader +0x8f4 bribes), cities only from a departed ally, other buildings on the caster's
  territory swap (build_swap_team). Refunds (cost + mana) when the target is gone or not convertible.
- Spies are not detectors: an enemy spy is only seen (and counter-spied) near a detector (scouts, obj_masks 0x2000000).
- UI: Options::do_spell (spell_flags & 0xe) enters selecting_spot with cursor 0x1f bribe / 0x20 pilfer / 0x21
  counterintel / 0x3b double agent / 0xc sabotage / 4 default; the click (picked_spot -> target_spell) issues SPELL
  with the picked object when is_valid_target passes.
- FILTER_SPELL_TARGET (20, Search::valid_filter @67e385): is_valid_target(f1 = spell, f2 = who), then BRIBE / SNIPER
  need an undamaged target (ObjectData +0x24 damage == 0), COUNTERINTEL any, DOUBLE_AGENT an active building (object vslot 0x4c
  WallData::is_active, flags & 4) whose garrison limit for its owner is > 0 (vslot 0x178 WallData::get_garrison_limit), others none. ObjectsData::find @65c6b0 ported as `objects_find`.
- AI (Unit::think_spellcaster @5f27a0): human special units auto-cast COUNTERINTEL in range; computer cloaked spies
  COUNTERINTEL a friendly target within 5x range, else BRIBE an undamaged enemy combat unit within 5x range; special
  units SNIPE an undamaged enemy combat unit in range, else (r % 3 == 0 or in an army) COUNTERINTEL in range.
  Army::use_spies / use_scouts walk SPY-type / special members.
