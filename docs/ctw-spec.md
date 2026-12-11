# Conquer the World (CtW): port specification

The campaign mode: a turn-based strategic map (territories, armies, diplomacy, bonus cards) whose attacks are fought
as ordinary tactical games set up by BHS scripts. Sources: `re/decomp/ctw` (rules classes, `re/jobs/ctw.txt`),
`re/types/ctw.txt` (layouts from the PDB, `re/jobs/ctw_types.txt`), the install's `conquest/` folder.

Port stages:

1. Campaign data (this section): `engine/sim/ctw_campaign.*`, checked by `ron-ctw-check`. **Done 2026-12-11.**
2. Campaign state and turns (2a setup **done 2026-12-11**; 2b scripts, turns, AI, diplomacy, cards): ConquestGame (0x14bc), ConquestNode (0xac), ConquestLeader (0x484), ConquestLink
   (0xa4), colonies, pieces, news; setup_conquest_game, advance_round, end_turn, AI (plan_strategy,
   run_strategy_script), diplomacy (DiploOffer, do_diplomacy), bonus cards.
3. Battles: setup_scenario* (the tactical game from the strategic state), return_from_scen / process_results.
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
- transfer_to @7a6a90 and add_army @7ae6a0 are ported; retreat, defeat and move_army (turn logic) are reported as
  not ported when reached (never during setup).

`ron-ctw-check <game> --setup [seed]`: sets every campaign up and prints the leaders. Seed 1: Alexander 18 of 26
nodes owned (Persia 12, 5 armies), Cold War 46 / 47, Napoleon 51 / 51 (14 colonies), New World 11 / 32, World 24 / 59.
Two cards named by the data do not exist (also in the game): "Oil Economic Boom" (Cold War, oil is not a variant)
and "Eureka" (World; variant 4 gives " Eureka").
