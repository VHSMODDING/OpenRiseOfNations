# Conquer the World (CtW): port specification

The campaign mode: a turn-based strategic map (territories, armies, diplomacy, bonus cards) whose attacks are fought
as ordinary tactical games set up by BHS scripts. Sources: `re/decomp/ctw` (rules classes, `re/jobs/ctw.txt`),
`re/types/ctw.txt` (layouts from the PDB, `re/jobs/ctw_types.txt`), the install's `conquest/` folder.

Port stages:

1. Campaign data (this section): `engine/sim/ctw_campaign.*`, checked by `ron-ctw-check`. **Done 2026-12-11.**
2. Campaign state and turns: ConquestGame (0x14bc), ConquestNode (0xac), ConquestLeader (0x484), ConquestLink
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
