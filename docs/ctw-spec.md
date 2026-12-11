# Conquer the World (CtW): port specification

The campaign mode: a turn-based strategic map (territories, armies, diplomacy, bonus cards) whose attacks are fought
as ordinary tactical games set up by BHS scripts. Sources: `re/decomp/ctw` (rules classes, `re/jobs/ctw.txt`),
`re/types/ctw.txt` (layouts from the PDB, `re/jobs/ctw_types.txt`), the install's `conquest/` folder.

Port stages:

1. Campaign data (this section): `engine/sim/ctw_campaign.*`, checked by `ron-ctw-check`. **Done 2026-12-11.**
2. Campaign state and turns (2a setup **done 2026-12-11**; 2b scripts, turns, AI, diplomacy, cards **done 2026-12-11**): ConquestGame (0x14bc), ConquestNode (0xac), ConquestLeader (0x484), ConquestLink
   (0xa4), colonies, pieces, news; setup_conquest_game, advance_round, end_turn, AI (plan_strategy,
   run_strategy_script), diplomacy (DiploOffer, do_diplomacy), bonus cards.
3. Battles (3a styles and battle setup, 3b outcome **done 2026-12-11**): setup_scenario* (the tactical game from the strategic state), return_from_scen / process_results.
4. Interface: ConquestWin and its windows (map, invade, negotiate, cards, news, rewards, final).
5. Saves: ConquestSaveGame / ConquestLoadGame, autosaves.

## 1. Campaign data

`conquest/CTW_<name>_Map_01.xml` (5 maps in the install: Alexander, Cold War, Napoleon, New World, World), with
`_strings.xml` / `_info_text.xml` (localised texts, String::lookup sections MAPINFO, COUNTRYNAMES,
VICTORYCONDITIONS) and per-language copies (`.xml.<n>`).

- ROOT attributes: texts (name, desc, intro, intro_image, victory_conditions, voiceover, disclaimer), the script
  files (battle, post_turn, links, diplo_response, diplo_offer, initialization, strategy, post_ai), hero_unit,
  ages (starting_age default 0, ending_age 7, starting_round 0, turns_per_age), flags (allow_vassals,
  allow_continue, allow_wrap, client_state, strategic_nukes, ally_move, free_move, no_patriot, territory_income,
  no_oath_cards, allow_random_nations / _bonuses), map geometry (tex_width / tex_height, map_width / map_height,
  map_scale, camera_*), TEXTURE layers.
- COUNTRY (ConquestNode's static part): id, name, tileset, continent, card, rare, wonder, capital, owner, colour
  (red / green / blue, the country-pick texture), value (clamped at 0), tribute, size, nukes, supply_depot,
  priority_target, bounding box and centre in map texels. LINK to / sea: **one-way as written**
  (load_country_data @75d630 adds a link to its own country only; World map: East Scandanavia -> Germany and
  Germany -> France have no way back). An unknown `to` is reported ("Invalid Conquest country link id: ").
- COLONY (RARE type children), CONTINENTS / CONTINENT (barbarian_file per continent), TRIBES / TRIBE (FILE, KEY,
  SKILL, BASE_ARMIES, NO_PROPOSE_ALLY, NO_ELIMINATING, BONUS_CARDS / CARD, UNIQUE_UNIT, END_GAME_IMAGES),
  CONQUESTSTYLES (DEFENSIVE / OFFENSIVE / BARBARIAN / CUSTOM / ESPIONAGE* groups of STYLE: the battle styles),
  BONUSCARDDECK name (the deck, a repeated name is another copy), VALID_NATION, END_GAME_IMAGES, INSTRUCTIONS,
  MINI_MAP_RECT, CONQUESTGRAPHICPIECES (map pieces).
- `./tribes//MAYA.XML` (World map) has a doubled separator, read as one.

`ron-ctw-check <game>`: Alexander 26 countries / 106 links, Cold War 47 / 182, Napoleon 51 / 232 (14 colonies),
New World 32 / 128, World 59 / 218 (2 one-way); every link resolves, every tribe file exists.

## 2. Campaign state and setup (2a)

`engine/sim/ctw_game.*`: CtwGame (ConquestGame), CtwNode (ConquestNode 0xac), CtwLeader (ConquestLeader 0x484,
defaults from ConquestLeader::clear @79c7f0), CtwNodeLink (ConquestLink), CtwPiece (ConquestPiece), CtwColonyState,
CtwCard (ConquestBonusCard: type + variant). The campaign has its own Random (ConquestGame::random), outside lockstep.

- **Rules**: `Data/conquestrules.xml` (init_rules_data @78d460): categories conquest_stances (4), _attitudes (all),
  _bonus_cards (38), _map_styles (9), _game_cats (6), _rankings (10); MIN_NO_ATTACK / DIFFICULTY0..5 val; ARMIES
  min / max_arrival_time. Card data: [0] strategic, [2] in the default deck, [3] tribe card (make_card_list mode 1).
  BUILDINGS_* / RESOURCEBONUS_* / DEFAULT_BUILD_DIFF are battle data (stage 3).
- **Seed**: set_setupwin_data @78e9c0 takes the "seed" pref or timeGetTime; the Random ends equal to it. A player
  tribe of -1 is picked with get(0, 5000) % count among the valid nations. The port seeds first, then runs
  ConquestLeaders::init (in the game it runs earlier, when the conquest window opens, on the previous RNG state).
- **ConquestLeader::init** @79cc40: per tribe slot stance 1, attitude get(0, 5) + ctw_start_attitude - 2 (0 to
  itself), tribute ctw_starting_tribute, everyone met, techs length 4. Without a TRIBE element: skill get(1, 100).
  With one: make_card_list(mode 1), SKILL (empty: get(1, 100); clamped 1..100), NO_ELIMINATING, NO_PROPOSE_ALLY,
  BASE_ARMIES (default 1), BONUS_CARDS / CARD names matched against the card list (every match appended).
  close / clear keep the name (the player's profile name survives). generate_name: LEADERS[seed % count], no draw.
- **make_card_list** @788240 (checked in asm, jump table @788500): ECX list, EDX mode (0 deck: is_in_deck, i.e. the
  BONUSCARDDECK keys or data[2] without a deck; 1: data[3]; 2: all, Oath of Fealty x24 tribes), then `random`
  (metric get(0, 5000) per card, else 0) and `with_wonder` (card 1). Variants: Eureka 0..4, Economic Boom 0..4,
  Elephant 0x105, spies / steal tribute / missionaries / citizens / Schwarzenberg from constants 0xafc / 0xb04 /
  0xb08 / 0xb0c / 0xba0, else -1. ordered_insert @4904f0: before the first metric >= its own; the list's current
  node is the last inserted. Card names (get_name @788d20): the key with `$TRIBE0` (nation name), `$TECHCAT0`
  (tech_cats key; variant 4: internal string 750, empty), `$RES0` (good name), card 14 the number.
- **load_country_data** CountryInfo (0x48): [0] owner, [1] capital, [2] rare, [3] common -1, [4] rate 0, [5] wonder,
  [6] supply_depot, [7] tribute, [8] tileset (tilesets.xml TILESET name, last match), [9] continent (CONTINENT id),
  [10] size clamped 0..7, [11] value >= 0, [12] priority_target, [13] nukes, [15..17] card. "random" values draw
  (rare get(6, 50) != 20, wonder get(0x20e, 0x21f), card index, tribute (get(0,5)+1)*10, tileset); no map uses them.
  **Owners name the global tribes** (rules.xml KEY): the World map's TRIBES slots 11 / 12 have swapped KEYs
  (germans / british) with files in the global order. Countries are indexed in XML order.
- **setup_conquest_game** @7928c0: nodes with one-way links (add_link: distance -1), names, ids, script files,
  ROOT flags, colonies (ConquestColonies::init: tribute default -1, value >= 0). Starting capitals ordered with
  (short)get(0, 1000) (random_nations shuffles them). Node pass: tileset, continent, common, rare (random_bonuses:
  get(6, 50) not 20 / 6 / 31 and age <= 4), tribute, card (random_bonuses: the deck list from its current node),
  wonder, flags 4 (supply depot) / 0x10 (priority), nukes, value. Capital pass: owner = founder, flag 2, capital name
  (get_city_name: CITIES in order, then 5 or 0), Oath of Fealty card unless no_oath_cards, level = size or
  ctw_capital_starting_infra, ConquestLeader::init + generate_name (not the player), an army and nodes_controlled++
  when base_armies > 0, wonder and rare to the leader (random_bonuses: a second rare draw, preq0 <= 0x220),
  supply depot flag cleared. Other owned nodes: transfer_to(owner, -1, 0, setup) (level = size; a supply depot gets an
  army). No valid player: a random starter. turns_no_attack = min_no_attack[difficulty]; the player tribe's
  victory_conditions; BONUSCARDDECK; camera_loc -> return_to_node; assign_bonuses (territory value, base rates from
  the rare's bonus_type / bonus_num, card counts). Then the initialization script (stage 2b).
- transfer_to @7a6a90 and add_army @7ae6a0 are ported (retreat, defeat and move_army since 2b). Setup ends with
  cur_round = starting_round, cur_age = starting_age, initialized, the scripts (section 3.6), then the news cleared.

`ron-ctw-check <game> --setup [seed]`: sets every campaign up and prints the leaders. Seed 1: Alexander 18 of 26
nodes owned (Persia 12, 5 armies), Cold War 46 / 47, Napoleon 51 / 51 (14 colonies), New World 11 / 32, World 24 / 59.
Two cards named by the data do not exist (also in the game): "Oil Economic Boom" (Cold War, oil is not a variant)
and "Eureka" (World; variant 4 gives " Eureka").

## 3. Turns, AI, diplomacy, cards and scripts (2b)

Code: `ctw_world.cpp` (ConquestNode / ConquestPieces / ConquestLeader / ConquestNews), `ctw_ai.cpp` (the AI leader),
`ctw_turn.cpp` (ConquestGame's turn and ConquestWin::post_turn_processing without drawing), `ctw_script.cpp` (the
strategic BigHugeScript run time). `ctw_internal.hpp` lists every ported function with its address; the apps use
`ctw_game.hpp` only.

### 3.1 The presentation seam

The game blocks in `BasePop::exec`; the port asks a synchronous `CtwUi` (`popup`, `pick_card`,
`skip_attack_pref`). Default: yes / OK, the first card, never skip. Every popup is also logged in `CtwGame::log`
(kind, loc offset, arguments, answer). ConquestWin's state that the logic reads is `CtwWinState` (picking_node 1
place armies, 7 remove one, 10 nuke target; invade; nuke_effect; ai_nuke; overrun; ...).

### 3.2 The round

- The player ends the turn with an attack (a battle, stage 3) or `ctw_end_turn` (end_turn @792700: tribute bonus
  min((turns_skipped+1) * ctw_no_attack_bonus, cap), doubled by card 0x14; ret_from_scen = 0).
- `ctw_post_turn_processing` (ConquestWin::post_turn_processing @775830): with no tribe pending, the player's end of
  turn (check_elimination, check_continent_capture, process_moves, the `post_turn` script with num_turns,
  check_income, place_new_armies); then return_from_scen @78f040 one tribe per call. The AI tribes are ordered once
  per round by LinkList ordered_insert with (short)get(0, 0x7fff). Each tribe: resolve its attack
  (resolve_ai_strategy @78b360) or the no-attack bonus, then play_strategic_cards, do_diplomacy, plan_strategy and
  resolve_overrun while it plans. The list empty: assign_bonuses, post_adjust_attitudes, advance_round (ages, end
  of campaign = game_end 3), the `post_ai` script, then the player's turn (ret_from_scen = -1, autosave).
- `ctw_run_ai_phase` loops until the player's turn or a decision: picking_node 1 / 7 / 10, invade (an AI attacks the
  player: the invade window, stage 4; `ctw_player_skip_invasion` meanwhile), nuke_effect, or step_ai without
  next_tribe (the game pauses the AI until the player has placed its armies: `ctw_player_place_army` /
  `ctw_player_remove_army` follow ConquestWin::on_left_click and set next_tribe).
- `ctw_find_available_links` (@794d80): the `links` script (eng_name) first; returning true keeps only the links it
  added (ctw_add_link), else the usual moves / attacks.

### 3.3 The AI leader

plan_strategy @79ea80 is ported as decompiled, quirks included (the enemy pass reads available_links[q] with q the
position in its group). Then do_diplomacy @79e030 (make_ai_offer through the `diplo_offer` script, else war, peace,
alliances; others in a random order), the card choice and use (select_tactical_cards, set_card_targets,
play_strategic_card: every card), place_new_armies @7a1f10 and find_best_army_loc. The strategy script (`strategy`,
eng_name) returns 1 to replace plan_strategy for that tribe.

### 3.4 Diplomacy and offers

Stances (0 war, 1 peace, 2 alliance), vassals (set_vassal / set_not_vassal), attitudes, costs (war, peace, ally,
territory, cards, infrastructure, nukes) and the purchases are in ctw_world.cpp. An AI offer to the player
(ConquestDiploOffer, game_structs.bhs struct, 16 members in declaration order) goes through the `diplo_offer`
script; transfer @742610 clamps both tributes, moves territories (take_card for the first side), colonies and cards;
set_stances @742490 applies offer_type (peace / ally / vassal / war). The `*_diplo.bhs` responses have the one-argument
`diplo_response(ref ConquestDiploOffer)`: the negotiate window's (stage 4).

Talleyrand (card 0x23, play_strategic_card @78f3c0): a popup (0x10000, S_CTW_DIPLO_MESSAGE) whose buttons follow
the stance with the target's owner. BasePop returns the button pressed from 1; `CtwPopup::buttons` carries their
loc offsets and popup() returns that number (0 when it closes without one).

| Stance | Text | Buttons |
|---|---|---|
| war | 0x1c20 (one-turn alliance) | 0x1c34 Ally, 0x1c48 Cancel |
| peace | 0x1c5c (alliance or war) | 0x1c70 Pick a fight!, 0x1c34 Ally, 0x1c48 Cancel |
| ally | 0x1c84 (one-turn war) | 0x1c70 Pick a fight!, 0x1c48 Cancel |

Button 1 allies (at war) or declares war (S_CTW_ALLIANCE / S_CTW_DECLARE_WAR); button 2 at peace allies; both set
talleyrand_diplo_state / _tribe, which the round's end undoes. Cancel (2 at war or allied, 3 at peace) clears them
and keeps the card. A vassal's stance 3 has no text and no button in the original; the port shows 0x1c84 with
Cancel. `ron-ctw-check --talleyrand-test` plays the card on each stance with each button.

### 3.5 The nuclear exchange (Cold War)

ctw_ai_launch_nukes @a01b60 -> shall_we_play_a_game @790be0: each side's nukes (a node per nuke, owner exact), a node
list taken last first (one get(0, 10000) per node, unused), the enemy targets per nuke: a priority target, else any
non-capital territory, else the capital, else none (-1); its nuke count drops. The player with nukes answers
(yes: picking_node 10, targets checked by can_target_nuke @794540: 0 ok, 1 capital not last, 2 not the enemy's,
3 taken) or not (nuke_effect). After the strikes (draw_nuke_effect, 10 s) `ctw_finish_nuke_effect` runs
the_only_move_is_not_to_play @791160: targets become unowned, nuked, without nukes; both sides gone = game_end 4,
else check_allied_victory and the campaign end. Then war between the two, DEFCON 5.

### 3.6 Scripts

One `bhs::Runtime` per game (`CtwScripts`), as the game's global script run time. Setup compiles battle_script_file
(cleared if it fails), post_turn, links, post_ai, then the initialization script and runs `init_script()`.
strategy, diplo_offer and diplo_response compile on first use. Script names and arguments: `init_script()`,
`post_turn(int num_turns)`, `links(string tribe)`, `strategy(string tribe)`, `post_ai()`,
`diplo_offer(ref ConquestDiploOffer)`. Tribes are named by the global tribe's eng_name; territories by node id.
The stdlib random (rand_int...) uses its own Random seeded with the campaign seed (the game's game_random has no game
running on the strategic map). 97 ScenarioFuncSet builtins are implemented from the decompiled bodies (funcs @a01..);
the stock strategic scripts call no other (`victory` appears only in battle scripts).
Notes: `get_num_times_played(type, name)` counts the battles fought per style (`CtwGame::times_played`, filled by
stage 3; 0 before), the Napoleon quests depend on it being 0, not -1. `ctw_give_territory`'s third argument is a
string: the scripts pass 0, i.e. "0", so the card is taken. `popup_choice` with 2 buttons returns 1 for the first,
with 3 the button index. `ctw_game_over(victory[, marginal], title, text)`: game_end 10 / 11 (+2 marginal).

### 3.7 Checks

`ron-ctw-check <game> [map] --setup [seed] --play N`: the player always skips (end_turn), places its armies on its
first free territories, never fights an invasion, targets the first enemy nodes with its nukes. `CTW_LOG=1` prints
each round's news and every popup. Seeds 1, 2, 3, 7, 42, 1234 on the 5 campaigns: no failure, no stall; Alexander,
Napoleon, New World and Cold War reach their end (game_end 3; Cold War as the Soviets: 11, the script's defeat
after the exchange), the World map plays 60 rounds through the 8 ages. Seen in the logs: Napoleon's Directorate
quests, Cold War events, the client-state offer, the nuclear exchange and disarmament.

Not yet (stage 3 / 4): the battles (an AI attack on the player is skipped, the player never attacks), the invade /
negotiate / card / news windows, the taunt drawn from help.xml before an invasion (a campaign Random draw).

## 4. Battles (3)

`engine/sim/ctw_battle.cpp`. Three parts: (a) style choice and the battle's description, (b) process_results,
(c) applying the description to the tactical `sim::Game` (diplomacy, bonuses, rares, scripts, map).

### 4.1 Styles (ConquestStyle, 0x178)

The campaign's CONQUESTSTYLES groups (tag = category key in upper case: OFFENSIVE, DEFENSIVE, BARBARIAN, CUSTOM,
ESPIONAGEUSA, ESPIONAGEUSSR) give one `CtwBattleStyle` each. List attributes are rules.xml list ids
(eliminations, victories, gamestyles, rushrules with `?` = campaign Random get(0xb, 0xd), startingresources,
gamerules, revealmaps, mapsizes). Defaults: probability 100, min_players 2, min/max_victory -1, enemy_override -1
(0 is read as -1). `times_played` lives in the style; `get_num_times_played(cat, id)` returns it, -1 without such
a style.

### 4.2 pick_style (cat, water, from, to)

Local Random seeded `seed + to*0x25 + from*0x11` (from < 0: the campaign Random). reinf = supporting armies of
`from` + 1; enemy_reinf = supporting armies of `to` (+1 if `to` is owned and holds an army); allies / enemy allies
from num_allied_supporting_armies minus the tribes on both lists. A style is a candidate when: (default, or cat not
0/1, or [`to` not a capital, level <= ctw_max_infra_special_scen, reinf == enemy_reinf or (1, 0), no allies]),
(has_fought_barbarian or no not_first_time), min_age <= age, and land_only / water_only match. Candidates go in an
ordered list keyed by get(0, 100); if a non-default one exists, the loop drops default styles from the head (one
iteration per entry, as the original). Then the battle script's `battle_override(from, to, player, enemy, turn,
age, terrain, reinf, enemy_reinf, allies, enemy_allies, &info, &sub1, &sub2)` may name a Custom style (category 3).
Espionage categories use the list {cur_espionage_level}.

### 4.3 The battle description (setup_scenario_rules / setup_scenario @7999e0)

`ctw_setup_battle(g, link)` fills `g.battle`: GameInfo rules (start/end technology = age, +1 end if not the last
age; wonderwin 12; game_rules / team_style / reveal 1; set_game_rules: victory 3 score goal, 4 time limit = 8 with
custom_time_limit get(min, max), 7 popwin, 8 econwin), the players (slot 0 = player, flags 7, team 0; slot 1 =
attacker when the player defends; then `players` = additional_opponents[difficulty] + link opponents (+ supporters
for a default style; for the others allied supporters go to allied_punks). `players` excludes the human, so a 1v1
leaves map_size at -1 (the setting's own size); 2-3 give 3, more 4, +1 over sea; the style's map_size wins.
Barbarian slots take the first tribe no slot uses, team 1 if opp_team_together. Tileset: node `to`'s (node
`from`'s for map_style 5 Attacker). `CTW_BATTLES=1 ron-ctw-check --play N` prints the battle of one available link
each round (on a copy, the setup draws from the campaign Random): the five campaigns give their custom scenarios
(Granicus, Montenotte, Amazon...), barbarians on free land and Conquest styles on the World map.

### 4.4 The battle's outcome (process_results @798940) and the flow around it

Before the battle. The player's attack is ConquestIFace's attack button (`ctw_player_attack`):
- check_overrun, then demand_tribute (the defender may pay; no battle);
- pick_style (cat 2 against free land, else 0);
- an overrun is resolved on the map;
- otherwise find_num_player_cards clears the selection (the card window is the interface's), news are cleared
  and the battle is set up.

An AI invasion of the player stops the AI phase with `win.invade`. ConquestInvadeWin then offers two buttons:
- fight (`ctw_player_fight_invasion`): the battle of `g.link`;
- bribe (`ctw_player_bribe_invasion`): demand_tribute with bribe = 1; step_ai = 0 and the round goes on.

After the battle, `ctw_battle_finished(g, CtwBattleResult)` runs process_results, then ConquestWin::exec(1)'s
re-entry:
- ConquestWin::clear: ret_from_scen -1, next_tribe / step_ai / post_turn_proc 0, picking_node -1;
- then ret_from_scen 0, begin_turn 0, find_available_links(attacking_tribe, else the player), and reset_moves when
  the round is under way;
- ctw_run_ai_phase then goes on (resolving_player_attack drops the invader).

process_results(mode: 0 played, 1 victory cheat, 2 loss cheat):
- Always: player_scenarios++, processed_results, the style's times_played++, player_time += ticks (mode 0).
- Espionage (link < 0): a victory raises cur_espionage_level; finished_espionage; the style's bonus card
  {type 14, max -1, amount}; autosave.
- Otherwise:
  - turns_skipped = 0 unless the player defended; has_fought_barbarian against free land.
  - Mode 0 only, before the outcome:
    - The cards selected by both masters are counted in bonus_card_types_played and spent. The first Oath of
      Fealty (type 0x13) stays. The loop walks the selection bits while the list shrinks, as the game does.
    - Wonders that no living player holds any more leave their territory and the first valid leader's list.
    - The battle's cities (flags 0x11, tied to a node) rename that node's capital_name when the target has a
      capital name, the attacker's master is not a barbarian tribe and the city's player is not a supporter.
- Victory, the player defended: the invasion failed (news); need_defensive_bonus; return_to_node = from.
- Victory, the player attacked:
  - The loser is the target's master (its owner if a vassal's capital).
  - The only capital gives the "eliminated" news; another capital gives a popup (0x1ae0).
  - A loser with armies loses the node (transfer_to with the army). A loser with base_armies 0 becomes a vassal:
    retreat, set_vassal, tribute and node card, move_army; a whole continent held adds it to the leader's
    continents and to continents_captured.
  - The style's bonus card goes to the player, and the loser gets new armies.
- Defeat:
  - armageddon reached: game_end 4.
  - Leader 0's defeat_type 10: game_end 9.
  - The player defended: the attacker takes the node (news, transfer, new armies), process_player_armies. Losing
    the founding capital gives game_end 2.
  - The player attacked: the invasion failed, the defender gets ctw_def_victory_bonus. This branch returns before
    the income check.
- Then, if the player defended: check_income of the attacker. In cheat modes, an empty capital_name of `from`
  takes get_city_name.

`CtwBattleResult` is what the tactical game reports:
- victory (player[0].flags & 0x100), ticks, armageddon, defeat_type;
- the style's bonus amount: get_bonus_amt runs the style's bonus script (`int conquest name(ref string text)`,
  e.g. battlebonus.bhs from num_units_built), which needs the battle's ScriptHost (3c);
- wonders destroyed, cities.

`ron-ctw-check --attack --play N`: the player attacks a random available link each turn and fights every invasion;
outcomes come from a local generator (60% / 50%). Seeds 1, 2, 3, 7, 42, 1234 on the 5 campaigns have no failures
and no stalls:
- 5 to 58 battles per campaign, with defenses (21 on the World map, seed 2);
- custom scenarios fought (Granicus, Nile, Riches of Persia);
- campaign ends: game_end 2 (capital lost), 1 (allied victory), 3 (last round).

### 4.5 The tactical game (build_conquest_game @797c40)

`net::ctw_battle_setup(g)` (engine/net/ctw_setup.cpp) turns g.battle into a skirmish `net::Setup`, so that every
front end loads it like any game (`apply_setup`, `ctw_apply_battle_header`, `apply_game_options`, `Game::load`).

- **Map.** The style's custom map (map_style 8: an install .scx, `.\conquest\...` made install-relative), else
  one of ours from mapstyles CONQUESTMAP (CONQUESTMAPSEA over a sea link: the game's map types 0x18 / 0x19).
  - Its tileset is the territory's (node `to`; `from` for map_style 5), the `random:` path's 7th field.
  - Its size is rules mapsizes[map_size], Small when the battle keeps the setting.
  - Its seed is the campaign seed (Map::new_map's).
  - **Approximation:** the game builds the map with Map::new_map, which also places cities by map_style
    (no city / player city / enemy city, build_empire with start_who / start_capital). Ours places every player's
    start the same way (start_town).
- **Players.** Battle slot k = scenario player k, peer 0 plays slot 0, tribes as set up (a barbarian slot plays
  barbarian_tribe).
  - Teams become diplomacy (setup_scenario_diplo: same team allied, else war). A custom map of a non-default style
    keeps its own diplomacy, as the game skips setup_scenario_diplo then.
- **Rules.**
  - Through Setup::Options: resources, reveal, rush, start age, end age, elimination, victory, wonderwin, popwin.
  - Through `ctw_apply_battle_header`: team style, game rules, score goal, time limit, econwin.

`ron-ctw-check --attack --tactical N --play M` builds the first N battles of each campaign and lets the AI play
300 frames of each. On seed 2, 6 battles per campaign (30 tactical games), with no failure:
- the custom scenarios load: Thrace, Halicarnassus, Latium, Montenotte, Lodi, Mantua, Malta, Andes;
- the generated maps use the territories' tilesets: jungle, arctic, steppe, tropical, Dirty.

Still to do (3c continued), the layer the game adds after the map:
- setup_scenario_bonuses (the leader's cards and national techs);
- setup_scenario_rares (rare_conquest);
- the WMD techs 0x26f..0x274 lost between non-allies;
- reveal_buildings;
- setup_reinforcements (arrival times drawn from the campaign Random, then the armies' arrival);
- barbarians (Tribe::set_barbarian with the continent);
- the style's setup / runtime scripts;
- the battle ScriptHost's ctw_* natives on the campaign;
- reading CtwBattleResult back from the game.

### 4.6 The campaign's layer on the battle (sim/ctw_tactical.*)

Order for a front end:
0. `ctw_battle_rules` on the rules copy, then sim::start_game on it.
1. `ctw_begin_battle`: Game::ctw and Game::ctw_campaign; script_host_load then adds general_powers.bhs.
2. Game::load.
3. script_host_load.
4. `ctw_build_battle`:
   - the custom time limit (time_limit 8);
   - setup_scenario_bonuses and setup_scenario_rares for every valid leader;
   - card 0x1b: leaders not allied both ways with its holder lose the WMD techs 0x26f..0x274 and get flags2 0x800;
   - card 0x19: its holder's informers in the enemy buildings;
   - reveal_buildings: set_explored_show_buildings for every valid leader;
   - the battle host gets the campaign's ScenarioFuncSet natives (`ctw_install_battle_natives`):
     - the host's own builtins stay;
     - its campaign stubs (stored values, turn, age, campaign, tribute, times played) now read CtwGame;
   - the style's runtime script becomes the scenario script (setup_scenario_rules: GameInfo.scenario_script, so
     a custom map's own script is not loaded: `ctw_apply_battle_header` clears LOAD_SCRIPT);
   - the setup script is compiled and run once, then compute_all_territory (Setup::build_game).
5. The frames.
6. `ctw_read_battle`:
   - victory: leader 0's victory flags, standing in for GameInfo.player[0].flags & 0x100;
   - ticks; armageddon (get_armageddon <= armageddon); leader 0's defeat_type;
   - get_bonus_amt: the style's bonus script `int name(ref string text)` run in the battle host.
7. `ctw_battle_finished`.

The sim Leader bytes the game tests in build_conquest_game are bonus card counts: +0x68fa, +0x690f and +0x6911
are `num_bonus_cards[4]`, `[0x19]` and `[0x1b]`, since the array starts at +0x68f6. So these steps only act once
setup_scenario_bonuses fills them:
- the rares need no enemy with card 4;
- the WMD loss follows card 0x1b;
- the enemy buildings are seen with card 0x19.

`ron-ctw-check --attack --tactical 8` on seeds 1, 2 and 7 builds 120 battles and plays 300 frames of each, with no
script error. More than 30 different runtime scripts run, among them conquestruntime, skirmishruntime,
guerillaruntime, granicusruntime, mantuaruntime and korearuntime. mapgen no longer inherits LOAD_SCRIPT from the
stock skirmish header, since a generated map has no script.

Known gaps:
- Hideaway ends at frame 1 with a victory: its setup has to create the defender's generals, and its map is the
  game's Map::new_map, which is not ported.
- Ported since:
  - setup_scenario_bonuses, its card part: every computer leader's campaign tribe runs select_tactical_cards,
    which draws from the campaign Random. The parties select for a default style, except against the player on
    the easy levels; the others clear. Each selected card with data[1] counts in num_bonus_cards.
  - setup_scenario_rares: rare_conquest from the tribe's rares and its colonies' rares, unless an enemy holds
    card 4.
  - setup_reinforcements, its campaign part (`ctw_setup_reinforcements`, called last as the game does): ten
    cumulative arrival times drawn from the campaign Random, then one army per neighbour of the target. The
    attacker's side needs available armies there, the defender's side an army.
  - setup_scenario_bonuses, its effects. A card of type 0x18 held (selected or not) opens types 0x105..0x108 to
    the tribe (TypeData tribe_mask). The switch acts on 9 types only; `card.tribe` is the card's argument:
    - 0: racial power `tribe` (conquest_racial_powers). Tribe 9 on a custom map also tops the leader up to 2
      Scouts (create_unit_upgrade at the style's player or ai start). Tribe 0x17 scales the food stock by
      persians_bonus_food.
    - 3 (Eureka): the next ctw_eureka_techs techs of library line `tribe` (0 military 0x23c, 1 civic 0x235,
      2 commerce 0x22e, 3 science 0x227), skipping those held, never past base + 7. Line 4 does all four lines with
      ctw_eureka_all_techs.
    - 4: num_ctw_rate_bonuses[tribe]++.
    - 5: one more start army (ConquestGame::start_add_armies, read by ConquestGame::build_units: not ported).
    - 0xb: the first valid leader that is not an ally gets flags2 0x40.
    - 0xd: the opponent's racial power.
    - 0xe: `tribe` more of each of the 6 goods.
    - 0x11: flags kExploreMap.
    - 0x1f: the next two military techs; on a custom map with a start position, a Barracks, a Stable and a Siege
      Factory placed by create_building_near (radius 0x1e).
    Every other type only counts in num_bonus_cards; the tactical rules read that count.
    Afterwards come the tribe powers' free library techs and despotism, which Leader::init skips in a campaign.
    The tail runs for the player and for the parties that select; the others return before it.
    The internal_strings offsets (0x4bdc Scout, 0x4bf0 Barracks, 0x4c04 Stable, 0x4c18 Siege Factory) count every
    `<STRING>`, self-closed ones included.
  - Card 0x19 (build_conquest_game): its holder's informers are planted (ObjectData +0x3a, `infiltrated`) in the
    buildings of every leader not allied with it both ways. A building qualifies when the Informer spell (0x27f;
    spelltypes + 0x9fc) may target it, its build_flags have 'e' (0x10) but not 'g' (0x40), and it is not a
    Village-class city.
  - Barbarians (`ctw_battle_rules`): ConquestGame::setup_scenario gives the barbarian slots the first tribe no
    player uses, then Tribe::set_barbarian(continent of the target node) sets:
    - barbarian = 1;
    - file = "TRIBES/" + the continent's barbarian_file (conquest map CONTINENT attribute, default
      barbarians.xml), else TRIBES/BARBARIANS.xml;
    - UNIT_CONTINENT, BUILD_CONTINENT and BACKUP_BUILD_CONTINENT;
    - old_name = name, and name = the file's name attribute.
    The front end applies it to the rules it passes to Game::load, before sim::start_game, whose finalize_grafting
    gives the barbarian tribes the grafted units. The original writes the global tribes list and never resets it,
    so a tribe once barbarian stays so for the session. The port starts each battle from clean rules.
- The campaign's armies on the battle map (`sim/ctw_armies.cpp`):
  - ScenarioEditor::add_unit @99c750 (`ctw_editor_add_unit`). It takes the leader in ECX and the type in EDX.
    It makes `num` units near the point, with find_nearby_spot (radius 0xc00 by default, nocheck 1). It stops at
    the first unit with no spot, then pushes a group, which moves (MOVE_TO) to the last unit.
    A land unit on a water wcoord boards its own transport barge (see the end of this section). An aircraft
    (domain 2, not a helicopter) is made alone (`num` is not read) at the point and put inside the leader's own
    nearest base, found with SEARCH_FRIENDLY / FILTER_BASE_TYPE:
    - a missile (UnitType vslot 0x114 is_missile) needs a Missile Silo (0x208, find_building);
    - a fighter-bomber (`is(0x134)`) a Carrier (0x15f, find_unit);
    - any other an Airbase (0x1bf, find_building).
    The base must be the leader's, active (vslot 0x4c) and below num_aircraft_limit; otherwise nothing is made
    (the original adds a RED feedback line: 0xf4d8 no base, 0xf4ec not ours, 0xf500 / 0xf514 / 0xf528 full).
    The plane joins the group, with no push_group and no move. A helicopter takes the general path; each one then
    gets clear_orders, a STRAFE with no target nor base (clear_on_land 1, QUEUE_NEW, not explicit) and its first
    guy 1000 above find_tcoord_z.
  - ConquestGame::build_units @797200, its campaign part (`ctw_build_units`). ctw_build_battle runs it for each
    valid leader, after the cards.
    - The start point is the original's Setup start position; the port uses the leader's capital (its maps do not
      keep start positions).
    - start_add_armies gets one for the attacker, and one for the defender when the target holds an army. Card 5
      adds more.
    - In a default style, each army is the ARMIES units (conquestrules.xml UNIT type / num / min_diff; all of them
      for a human, else down to the difficulty). The units are made one by one, each type `get_graft(current_upgrade)`,
      then grouped, formed and jumped. On a custom map (style 8) the parties' first army comes with the map.
    - For a tribe without gunpowder (ConquestLeader +0x340 `no_gunpowder`), a type with ObjectType mask 0x40 steps
      back to its `from`.
    - The selected bonus cards add their units. The jump table at 0x797bf0 gives each type's unit:

      | Card | Units |
      |---|---|
      | 0x12 | the card's unit, upgraded, times ctw_num_bonus_elephants |
      | 0x13 | 0x168, then 0xe7 times ctw_parmenio_cav |
      | 0x14 | 0x169 |
      | 0x15 | 0x16a |
      | 0x16 | 0x16c |
      | 0x17 | 0x16d, then the grafted horse archers (0xbb) times ctw_spitamenes_archers |
      | 0x18 | 0x16f |
      | 0x1c | spies (0x3a) times ctw_num_bonus_spies |
      | 0x21 | 0x32 times the card's amount |
      | 0x22 | 0x173 |
      | 0x24 | 0x174, then 0x49 times schwarzenberg_commandos |
      | 0x25 | 0x177 |

    - The player's hero (hero_type) comes in a default style without no_hero.
  - The campaign map's geometry. ConquestMap::init_land reads map_tex_width (`tex_width`, an integer) and
    map_width (a float). It sets map_scale = map_width / tex_width; the ROOT's `map_scale` attribute is not read.
    init_countries sets starting_coords_ws = (x, y) × map_scale for each COUNTRY. CtwGame keeps `coords_ws`,
    `map_width` and `map_tex_width`.
  - get_scenario_map_rect @75c3b0, its world-space form, from its disassembly. The rectangle is a square. The
    horizontal distance may go round the map: wrap = map_width - max + min, negated when dx > 0. It is used when
    |dx| > |wrap|.
    - Styles 0..3 and 8 (0x75c5a9) centre the square between a and b, 1.3 × max(|dx|, |dy|) wide. Going round
      the map shifts the centre by map_width when a is east of b.
    - Styles 4, 6 and 7 centre it on b; style 5 centres it on a (one distance wide).
    - The rectangle stores left, right, top and bottom in that order.
  - map_to_wcoord @789c90 calls get_scenario_map_rect(from, to). A point left of the square moves one map width;
    it is then scaled to the battle map (truncated).
  - find_reinforcement_loc @78a3d0, from its disassembly:
    - the reference country is `from` when styles 0..3 and 8 set own_side (the army is the attacker's), `to`
      otherwise for those styles, `to` for 4, 6 and 7, and `from` for 5 (table 0x78a818);
    - the angle is angle_to_degrees(find_angle((c - ref) × 100)). angle_to_degrees @a28e00 is integer-only; 0,
      90, 180 and 270 are nudged by one degree;
    - dest = map_to_wcoord(ref). The army from `from` starts there. Otherwise, with diag = (int)sqrtf(W² + H²),
      slope = (int)(cos × diag) / (int)(sin × diag) and b = (H - y) - (int)(x × slope), each quadrant cuts the line
      against the edges. The original uses the width for both sides.
  - setup_reinforcements @789d70:
    - The draws are unchanged: ten cumulative arrival times, then one army per neighbour of the target. `who` is
      0 for the player's side and 1 for the other; each army gets its place.
    - Default styles then add, for each valid sim leader whose tribe is not a barbarian and is a party holding
      wonder 0x211, an army from the territory with that wonder: `who` is the sim leader, time -1. There is none
      from the target. From the attacker's own territory, the army starts on the nearest map edge.
  - place_reinforcements @798880 (Game::do_frame, after the frame scripts):
    - An army arrives once tick > time. Wonder 0x211's armies (time -1) arrive when their leader's civic epoch
      equals ctw_wonder_min_civics; the test is `==`, as in the original.
    - ReinforcementArmy::place_army @7aa560: if the place is enemy territory, or outside the start regions of
      leaders 0 and 1 (LeaderData +0x9c8, which build_cities sets; here the capital's region), check_edge @7aa400
      walks the edges from the army's own, x then y.
    - The ARMIES units are made there (radius 0x1800) and attack-to (QUEUE_LAST) the destination.
    - Leaders 0 and 1 get their own units on two maps:
      - The New World, tribe 4: 0x86 becomes 0x180 in age 3, else 0x181; 0xbf and 0xc1 become 0xbd or 0xbe;
        0xaa becomes 0xac in age 3, else 0x63.
      - The New World, tribe 9: 0xbc becomes 0xc9 or 0xca.
      - Napoleon, tribe 0xc: 0x62 and 0xac become 0x17a.
      The age is Game::current_age, the highest age of the valid leaders.
    - ScenarioData::reinforcements_arrived[who] is set. A human gets 0x1331c with the territory's name (event 29's
      `arg`) at the place.
  - The map tests use `CtwGame::map_id`, the map ROOT's `name` (load_country_data). The port used to keep the
    file name, which the scripts' get_ctw_campaign() comparisons ("Napoleon", "The New World") never matched.
- The wonders destroyed and the cities (`ctw_read_battle`):
  - Leader +0x6d84 (`ctw_wonders_started`) marks a wonder (0x20e..0x21e) that an AI lays out in a CtW battle
    (Leader::produce_building), which also clears that wonder's conquest_wonders bit. +0x6d70 and +0x6d80 are
    not AI fields: they are the change markers of the two BitMask<17> (conquest_wonders at +0x6d68, data at
    +0x6d74; ctw_wonders_started at +0x6d78, data at +0x6d84).
  - A wonder that a valid leader started and that no valid leader holds in a city at the end (has_wonder & 1) is
    destroyed.
  - The cities with flags 0x11 give their territory's capital name, except the barbarians' (each city owner's
    tribe, as in the original); rename_cities is then set.
- The leaders of the battle (`ctw_setup_scenario_leader`): ConquestGame::setup_scenario_leader @795f50, which
  Leader::init calls in a CtW game after the starting techs and before compute_epoch (the port's
  leader_init_techs, so before the economy reads the flags):
  - leader_flags2 0x80 ("nomad": ctw_nomad_starting_res_x) for a tribe among the link's `supporters` (+0x50), and
    for the extra slots of map styles 2 (who != 0), 3 (who != 1), 6 and 7 (who > 1);
  - 0x1000 (no government hero) with ConquestGame::no_gov_hero;
  - 0x40 (no tribe bonus) for a barbarian tribe; any other gets its campaign wonders.
  - setup_scenario_wonders @796040 (found by the absolute address leaders + 0x6d68 / + 0x6d74): in a default
    style, conquest_wonders gets the tribe's wonders (ConquestLeader +0x394) and those of the colonies it owns
    (+0x44 wonder, +0x50 owner).
- The campaign's wonders in the battle (conquest_wonders):
  - LeaderData::has_wonder returns 2 for one once epoch[1] >= ctw_wonder_min_civics (or 3 with one of its own).
    Every has_wonder effect follows. A few tests read the bits themselves:
    - Build::activate: when a wonder is activated, the Red Fort's free upgrades (fortification, tactics) come
      for the Red Fort itself or for a leader whose campaign holds it (+0x6d75 bit 0);
    - Unit::process_healing: a garrison heals faster in a Red Fort or with has_wonder(0x216) == 2 exactly;
    - Game::retake_capital @594530: has_wonder(Forbidden City 0x213) == 2 doubles the time; 0 halves it when
      the other main leader (1 for 0, else 0) is valid, at war with the leader (its get_diplo == 0) and has it.
  - Leader::gain_tech, a civic epoch reaching ctw_wonder_min_civics (frame != 0): the console leader with any
    campaign wonder gets do_notice(wonder_notice, 0xb338) (event 45); the Space Program reveals the enemy
    (flags 0x800); the Statue of Liberty (with liberty_free_upgrades) gives the unit lines 0x32..0x191 it can
    (ground, or built at an Airbase), as Build::activate does.
- The campaign's hero (ConquestGame::hero_type) in the battle:
  - Unit::process_healing: on the map it heals at unit_heal_rate[0], after Antipater's and before the Iroquois';
  - Object::do_damage: hit while (hits - damage) × 100 / hits < 70, more than 120 frames after the last warning
    (Leader +0x200, which the original stamps for the console leader only), its owner gets 2683 "$GENERAL0 is in
    danger of being killed!" (WHITE, at the hero), do_notice(capital_under_attack_notice) and
    S_YOUR_CAPITAL_ATTACKED (event 9, o2 the hero);
  - Unit::close: its death opens a popup 0x11e68 (wounded and transported from the battlefield) with
    S_YOUR_CAPITAL_ATTACKED for the console leader (event 46).
- The cities a battle founds (City::generate_name, frame >= 1) of a non-barbarian nation take
  ConquestGame::get_city_name (the campaign tribe's CITIES, city_name_mark). The journal's Battle state keeps
  city_name_mark, since the replay does not play the battle.
- Great thinker cards (num_bonus_cards[7]) in the battle: TypeData::get_cost of an age or epoch tech is
  v × 100 / (ctw_great_thinker_discount + 100) per card, and ObjectData::train_time of research
  v × 100 / (ctw_great_thinker_time + 100) per card (after the relics).
- Gaps:
  - the help pointers and ConquestStartWin are ported since 2026-12-12 (apps/shared/ctw_win.cpp,
    apps/shared/ctw_battle_win.*), drawn flat. Differences: pointer distances in map coordinates, lock_scroll
    ignored, HELP_TRIBUTE (bit 11) never shown (no trigger in the exe), and the allies' tribute is paid once
    (the original pays it again each time the window reopens);
  - the front end's flow: see section 5.
- `ron-ctw-check --tactical N --fast-reinforce` brings the reinforcements in at tick 2. It prints the start
  armies' units and each army's place and destination. On seed 7, all five campaigns place them on generated
  and scripted maps: Napoleon's montenotte, lodi and mantua; The New World's yucatan; the Cold War's mexico.
  Every replay matches. In mexico.scx one army enters on water: since 2026-12-11 it comes in transport barges, as
  ScenarioEditor::add_unit does (a barge per unit, the current TRANSPORTBARGE or MERCHANTFLEET for a caravan, placed
  within 0xc00, the unit inside; the barges join the army's group and take its attack-to order).

## 5. The interface (apps/shared/ctw_win.*)

The original draws the campaign on a 3D world map (ConquestWin with the map's TEXTURE tiles, camera and pieces).
The port draws it in 2D:
- The map's country-pick texture (`<map>.png` next to the map XML, each COUNTRY in its red / green / blue) is
  recoloured by each node's master, darker at the borders.
- On top of the map: the army counts, the capitals, the names, and the player's available links as dotted lines.
- A side panel shows the round, the age, the tribute and the territories. With a link chosen, it shows the attack,
  the tactical cards to play, and the battle script's advice (battle_info_text).
- The news shows the campaign's popups.

The window steps the campaign between frames, never while drawing (`FrontEnd::tick`, called by App::frame). It
handles what the campaign waits for (`ctw_waiting`, ConquestWin::exec's order of checks), in this order:
1. Game end: the end text.
2. Offer: an AI offer to the player, through ConquestNegotiateWin. The campaign keeps the offer, its sides swapped
   (`CtwGame::offer`); `ctw_player_answer_offer` applies it (offer_transfer then offer_set_stances).
3. PickNode: picking_node 1 (place an army), 7 (disband an army) or 10 (nuke targets). The player clicks a node.
4. NukeEffect: `ctw_finish_nuke_effect`.
5. Invade (ConquestInvadeWin):
   - fight: `ctw_player_fight_invasion`, then the battle;
   - offer tribute: `ctw_player_bribe_invasion`; if refused, fight or withdraw;
   - withdraw: `ctw_player_skip_invasion`.
6. PlayerTurn:
   - a click on a target picks the link, preferring the selected source node;
   - Attack plays `ctw_player_attack` with the chosen tactical cards. Two cards of a type that does not stack
     (data[4] 0) cannot both be chosen.
   - End Turn plays `ctw_end_turn`.
7. Ai: one `ctw_run_ai_phase(g, 1)` step every few frames.

The campaign's synchronous popups (BasePop::exec) are modal dialogs of the front end. The app's event loop runs
nested frames until a button closes them (g_pump_frame). The text is the translated_strings entry `loc`;
`$NAME<n>` stands for argument n (for example `$NODE0`, `$TRIBE1`).

A battle is a normal game:
1. App::startCtwBattle builds it from `net::ctw_battle_setup` and sets `g_ctw`.
2. MapRenderer::init adds the campaign's layer:
   - `ctw_battle_rules` before start_game;
   - `ctw_apply_battle_header` after apply_setup;
   - `ctw_begin_battle` before Game::load;
   - `ctw_build_battle` after script_host_load.
3. When the player leaves the game, App::finishCtwBattle reads `ctw_read_battle`, applies it
   (`ctw_battle_finished`) and reopens the campaign's window.
4. A battle that cannot be built counts as lost.

The player's map (`sim/ctw_player.cpp`, ConquestWin::on_left_click, ConquestPieces, ConquestNegotiateWin):
- Picking modes (`ctw_player_set_mode`, then `ctw_player_click` on a node whose card_target is set):

  | Mode | Action |
  |---|---|
  | 0 | a strategic card (selected_card) |
  | 2 | build infrastructure |
  | 3 | buy a territory |
  | 4 | buy a vassal |
  | 5 | peace or alliance |
  | 6 | declare war |
  | 8 | negotiate (opens the negotiation) |
  | 9 | build a nuke |

  Modes 1, 7 and 10 (place, disband, nuke target) are the campaign's own picks.
- Armies move by drag and drop. `ctw_can_drop_army` (ConquestNode::can_drop_army) returns:
  - 1: a move, done at the round's end by process_moves (at once with free_move);
  - 2: an attack, which sets attacking_piece and the window's cur_link;
  - -7: not at war, so war is declared first;
  - -8: a tribute agreement, broken by paying bribe_paid × ctw_break_bribe_x;
  - any other negative value: an error string.
  The start button attacks cur_link, or ends the turn when there is none.
- Buttons:
  - buy a card;
  - espionage (Cold War: tribute ≥ ctw_espionage_cost, not at war with the enemy; a battle with style -1);
  - the nuclear key (needs war);
  - the launch (set_war, defcon 5, shall_we_play_a_game, then the nuke targets);
  - build a nuke.
- Negotiation (`ctw_player_propose`): the types follow the stance:

  | Stance | Offers |
  |---|---|
  | war | peace, exchange, vassal (if allow_vassals) |
  | peace | alliance (when the other has base_armies and there are no strategic nukes), exchange, vassal |
  | ally | exchange, vassal |
  | 3 | vassal |

  - Each side gives tribute, at most 3 territories other than the capital, at most 3 colonies, and cards.
  - An exchange that asks nothing shows 0x292c.
  - The campaign's diplo_response_script decides (`diplo_response(ref offer)`). An accepted offer transfers and
    sets the stances; a counter offer (counter_offer 1) is answered with accept or counter.
  - Closing runs check_continent_capture and, with place_armies_on_exit, the new armies.
- Wonder cards (play_strategic_card case 1): the player picks the wonder (`CtwUi::pick_wonder`).

Not ported:
- the 3D map. The 2D map is the port's choice: the original's ConquestWin renders the map's TEXTURE tiles with
  its camera and pieces, which adds no game rule;
- the advisors' and the news' own windows (the news is a list of lines);
- (The Talleyrand popup's buttons are ported: CtwPopup::buttons, see 3.4.)

## 6. Saves (sim/ctw_journal.*)

The campaign logic draws only from the campaign's Random, so a save is a journal of the player's decisions:
- the map file;
- the setup options (nation, difficulty, seed, random flags, name);
- the decisions in order: Attack (link and chosen cards), EndTurn, PlaceArmy, RemoveArmy, NukeTarget, FinishNuke,
  Fight, Bribe, Skip, Offer and Battle (the whole CtwBattleResult). The player's map adds: PickWonder, Mode,
  Click, Drop, BuyCard, Espionage, NukeKey, NukeLaunch, Propose (the offer: two tributes, then its type and six
  lists as strings) and CloseNegotiation. An op's strings follow its integers (a count, then the escaped strings);
  older files without them still read;
- the answer to every popup and card pick, in the order the campaign asked them.

`ctw_replay` runs ctw_setup_game, then applies each decision once `ctw_waiting` is no longer Ai. Until then it runs
the AI phase one step at a time, as the interface does; the journal answers the popups. A popup the journal does
not answer, or an answer with no popup, means the save does not fit the install, and the load fails.

The file is text (`RONCTW 1`, one line per entry, strings %-escaped). It is saved as
`<saves>/<map id> - <nation>.ronctw`: by the Save button, then again after each battle. The campaign screen lists
these saves.

This format is the port's own. The original's ConquestSaveGame writes ConquestGame::walk_data, which is not read.

`ron-ctw-check --play` records its decisions the same way, writes and reads the journal back, and replays it. It
then compares the two campaigns: round, game end, and each tribe's nodes, armies, tribute, cards and owners.
