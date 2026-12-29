// The in-game view (terrain, buildings, units, fog, HUD, scenario scripts, the simulation and the LAN lockstep), shared by
// the Mac (Metal) and SDL (OpenGL) editions: it draws through ron::gfx (platform/metal or platform/gl) and reaches the
// window through Host (host.hpp). Method names keep the original Objective-C selectors spelled name_part(...).
#pragma once

#include "assets/strings.hpp"
#include "optionswin.hpp"
#include "savegame.hpp"
#include <functional>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "assets/battlefield.hpp"
#include "assets/bh3.hpp"
#include "assets/bha.hpp"
#include "assets/buildings.hpp"
#include "assets/catalog.hpp"
#include "assets/effects.hpp"
#include "assets/files.hpp"
#include "assets/graphics_txt.hpp"
#include "assets/rules.hpp"
#include "assets/xml.hpp"
#include "assets/pose.hpp"
#include "assets/scenario.hpp"
#include "assets/tga.hpp"
#include "assets/tileset.hpp"
#include "render/dressing.hpp"
#include "render/farms.hpp"
#include "render/fog_overlay.hpp"
#include "render/forest.hpp"
#include "render/rivers.hpp"
#include "render/lighting.hpp"
#include "render/renderstate.hpp"
#include "render/terrain_mesh.hpp"
#include "sim/anim_assets.hpp"
#include "sim/commands.hpp"
#include "sim/game.hpp"
#include "sim/rules.hpp"
#include "sim/rules_xml.hpp"
#include "sim/script_host.hpp"
#include "sim/view.hpp"
#include "assets/cursors.hpp"
#include "assets/iface_layout.hpp"
#include "sim/production.hpp"
#include "hud.hpp"
#include "script_view.hpp"
#include "ctw_battle_win.hpp"
#include "audio.hpp"
#include "sim/script_ui.hpp"
#include "renderer.hpp"
#include "net/ctw_setup.hpp"
#include "net/lan.hpp"
#include "sim/ctw_tactical.hpp"
#include "net/setup.hpp"
#include "mapgen/mapgen.hpp"
#include "ui.hpp"
#include "unit_draw.hpp"
#include "host.hpp"
#include "platform.hpp"

namespace rg = ron::gfx;

// Default unit team colours (TeamColors::init, TEAM_COLOR_UNIT_*), RGB 0..255.
static const uint8_t kUnitTeamColors[9][3] = {{255, 0, 0},   {34, 82, 255},  {255, 0, 255}, {0, 208, 0},   {255, 255, 0},
                                              {0, 255, 255}, {255, 255, 255}, {255, 105, 0}, {255, 255, 255}};

// Default building team colours (TeamColors::init, TEAM_COLOR_BUILD_*), RGB 0..255.
static const uint8_t kBuildTeamColors[9][3] = {{102, 0, 0},   {26, 57, 172}, {128, 0, 128}, {0, 89, 0},     {98, 96, 0},
                                               {0, 92, 108},  {120, 120, 120}, {112, 48, 0}, {255, 255, 255}};

// A loaded building graphic: sprite, depth hull (pre-mapped to building space) and add-on models.
struct BuildAsset {
	const ron::BuildGraphic* graphic = nullptr;
	rg::TexRef sprite;
	int sprite_w = 0, sprite_h = 0;
	std::vector<ron::ColorVertex> hull;  // building space: (-3y, -3x, 3z) of the BH3 rest pose
	std::vector<uint16_t> hull_indices;
	struct Addon {
		std::unique_ptr<ron::BH3Model> model;
		std::unique_ptr<ron::Animation> anim;
		rg::TexRef texture;
		const ron::RenderState* state = nullptr;
	};
	std::vector<Addon> addons;  // BUILD_DEFAULT events, in file order
};

// 3D units are drawn at unit scale x guy_scale (4.8, a global in riseofnations.exe) with the chad's Y mirror.
constexpr float kGuyScale = 4.8f;

struct PlacedUnit {
	int graphic = -1;
	float x = 0, y = 0, angle_deg = 0;
	int team = 1;
};

struct PlacedBuilding {
	std::string name;
	float x = 0, y = 0;
	int team = 1;
	BuildAsset* asset = nullptr;
	int who = -1, o = -1;  // the simulation's building (fog visibility), -1 for --build extras
	int sim_type = -1, sim_age = -1;  // last visible appearance
};

// UnitAnim (CHAR_*) names by value (the PDB enum; re/analysis/types_unitanim.txt), as unit_graphics.xml spells them.
static const char* const kCharNames[] = {
	"CHAR_DEFAULT", "CHAR_IDLE1", "CHAR_IDLE2", "CHAR_IDLE3", "CHAR_GROUP_IDLE1", "CHAR_GROUP_IDLE2",
	"CHAR_GROUP_IDLE3", "CHAR_SLOG", "CHAR_WALK", "CHAR_JOG", "CHAR_ATTACKWALK", "CHAR_ATTACK1", "CHAR_ATTACK2",
	"CHAR_ATTACK3", "CHAR_ATTACKSPECIAL", "CHAR_DEATH_STAB1", "CHAR_DEATH_STAB2", "CHAR_DEATH_SHOT1",
	"CHAR_DEATH_SHOT2", "CHAR_DEATH_SPLODED1", "CHAR_DEATH_SPLODED2", "CHAR_TURN_LEFT", "CHAR_TURN_RIGHT",
	"CHAR_PACK", "CHAR_UNPACK", "CHAR_CHOP_WOOD", "CHAR_WALK_WITH_WOOD", "CHAR_DUMP_WOOD", "CHAR_WALK_TO_WOOD",
	"CHAR_MINE_ORE", "CHAR_WALK_WITH_ORE", "CHAR_DUMP_ORE", "CHAR_WALK_TO_ORE", "CHAR_BUILD", "CHAR_REPAIR",
	"CHAR_SOW", "CHAR_REAP", "CHAR_FARM"};
constexpr int kNumCharNames = int(sizeof kCharNames / sizeof kCharNames[0]);

// Wall-clock length of one simulation frame at the normal game speed (timings[2], docs/frame-spec.md section 1).
constexpr double kSimFrameMs = 67.0;

// One simulated figure as drawn this display frame (interpolated between the last two simulation frames).
struct SimFigure {
	int graphic = -1, anim = -1;  // unit graphic and clip index into its anims (-1: none)
	float x = 0, y = 0, angle_deg = 0;
	double clip_ms = 0;
	int team = 1;
	float scale = 1;  // set_unit_scale (ScriptPresentation::unit_scale by graphics piece)
	float z = -1, roll_deg = 0, pitch_deg = 0;  // flying units: altitude (-1: on the ground) and attitude
};
// A projectile in flight or stuck in the ground (drawn with its effects_graphics.xml AMMO piece).
struct SimShot {
	std::string ammo;
	float x = 0, y = 0, z = 0, angle_deg = 0, pitch_deg = 0;
};
struct SimUnitDrawn {
	int32_t who = 0, o = 0;
	float x = 0, y = 0;  // the unit's interpolated position (selection)
	int32_t hp = 0, max_hp = 0;
	size_t first = 0, count = 0;  // its figures in _figures
	int32_t type = 0;
	uint16_t uid = 0;
};

static int64_t sim_key(int32_t who, int32_t o, int32_t guy = 0) { return (int64_t(who) << 40) | (int64_t(o) << 16) | guy; }

// GameInfo difficulty (0 easiest .. 5; -1 keeps the default 2), the LAN session of the game being loaded / played
// (null: solo) and the skirmish setup of a solo game.
extern int g_difficulty;
extern std::unique_ptr<ron::net::Lan> g_lan;
extern ron::net::Setup g_setup;
// The Conquer the World campaign whose battle the next game is (sim/ctw_tactical.hpp hooks in MapRenderer::init).
namespace ron::sim { class CtwGame; }
extern ron::sim::CtwGame* g_ctw;
// The app's nested event loop for modal script popups: handles pending input, draws one frame; false when quitting.
extern std::function<bool()> g_pump_frame;
using ron::net::apply_setup;

class MapRenderer {
public:
	int _zoom = 5;
	bool _bloom = true;
	bool _paused = false;
	int _speed = 2;  // timings[] index (frame-spec 1): 0 very slow .. 3 very fast; OPTION_SLOWER / FASTER
	int _cannonSavedSpeed = 0;  // TurnControl.cannon_saved_speed (the speed before the running cannon time)
	// TurnControl::speed_set's line: 3619 "Game Speed: " + game_speeds[speed] (RED, S_GAME_SPEED_CHANGE).
	void speedChanged();
	int _cycleIdx = 0;
	// player_profile.prefs: 0x100 relation colours (OPTION_TOGGLE_FF_COLORS), 4 the stats panel shown with tab
	// stat_mode (0 normal, 1 military, 2 economy, 3 market, 4 library ... 8 wonders): the minimap filters by tab.
	bool _relationColors = false, _statShown = false;
	int _statMode = 0;
	void minimapColor_rgb(int who, int slot, uint8_t rgb[3]);
	bool _fogOn = true;
	bool _advancedMenu = false;  // the "Advanced Menu" pref (bar button advanced_options; settings key AdvancedMenu)
	bool _hudOn = true;
	float _uiScale = 1;
	float _ptToUi = 1;  // window points -> UI pixels (the App's resolution setting)
	// Leaving the game from the game menu or the game-over screen: quit = false returns to the Main Menu.
	std::function<void(bool quit)> onExit;
	// The window (title, mouse, cursors); may be null (headless).
	Host* host = nullptr;
	// ChatBox (OPTION_CHAT*: 0 allies, 1 all, 2 allies, 3 enemies) and the ping spot pick (Options::do_ping).
	bool _chatOpen = false, _pingPick = false;
	uint32_t _keyMods = 0;
	int _chatAudience = 0;
	std::string _chatText;
	void openChat(int audience);
	void testChat(const std::string& text);
	void testPingPath();
	// Snapshot check (RON_CTW_TEST=battle-pointer): the objectives window closed, the hero's pointer up.
	void testCtwCloseObjectives();
	void drawChat();

	MapRenderer() = default;
	MapRenderer(const MapRenderer&) = delete;
	MapRenderer& operator=(const MapRenderer&) = delete;

	// Loads the scenario (path relative to the install or absolute). Returns false and sets `error` on failure.
	bool init(const std::string& dir, const std::string& scenarioPath, bool simulate, uint32_t seed, std::string* error);
	// Saved games (savegame.hpp): write the game's start, commands and popup answers; and, right after init with the
	// save's Setup, execute them again up to the saved frame. false (and `error`) on failure or during a LAN game.
	bool saveGame(const std::string& path, std::string* error);
	// RecordGame (docs/replay-spec.md): with the record_games option, the finished game's start and commands are
	// written to the Recorded Games folder ("Playback - <time>.rcx", in our save format without a snapshot) when it
	// is left. Returns the file written, empty when nothing was recorded (option off, a playback, a campaign battle,
	// under 5 seconds).
	std::string writeRecording(std::string* error);
	// Game::run_playback: the recorded commands (every seat's) execute at their frames instead of the local input,
	// with the recorded popup answers and script inputs; the game pauses at the recording's last frame.
	void startPlayback(std::unique_ptr<savegame::Save> s);
	bool playingBack() const { return _playback != nullptr; }
	// EndGameWin::update_visibility: View Playback needs a recording (record_games, not a campaign battle or a
	// playback); wantsPlayback: it was clicked, the app plays the recording once the game is closed.
	bool playbackAvailable() const;
	bool wantsPlayback() const { return _playbackAfterQuit; }
	// The scenario editor (editor.cpp; ScenarioEditor / IFaceEditor* in the original): the scenario loaded paused and
	// unfogged, edited in place (objects, players, terrain heights) and written back with ron::write_scenario.
	bool startEditor(const std::string& path, std::string* error);
	bool editing() const { return _editor; }
	bool editorWantsQuit() const { return _edQuit; }
	bool saveScenarioAs(const std::string& path, std::string* error);
	int simFrame() const { return _game ? _game->frame : 0; }
	uint32_t stateChecksum() { return _game ? netChecksum() : 0; }
	uint32_t scriptChecksum();  // the scripts' objectives and presentation sequence (save / load checks)
	bool resumeFrom(const savegame::Save& s, std::string* error);
	void finishResume();
	void buildTrees_tileset_files(const ron::Terrain& terrain, const ron::Tileset& ts, const ron::GameFiles& files);
	rg::TexRef makeTexture(const ron::Image& img);
	bool placeBuilding_x_y_team(const std::string& name, float x, float y, int team);
	bool placeUnit_x_y_angle_team(const std::string& name, float x, float y, float deg, int team);
	void drawUnitGraphic_anim_ms_x_y_angle_team_encoder(int graphic, int anim, double ms, float x, float y, float deg, int team, rg::Encoder& enc);
	void drawUnitGraphic_anim_ms_x_y_angle_team_scale_encoder(int graphic, int anim, double ms, float x, float y, float deg, int team, float extra, rg::Encoder& enc,
	                                                          float z = -1, float roll = 0, float pitch = 0);
	void encodeUnits(rg::Encoder& enc);
	std::set<std::pair<int32_t, int32_t>> healthBarObjects();
	std::vector<ron::ColorVertex> healthBarVertices(float upp);
	void encodeHealthBars(rg::Encoder& enc);
	bool simulating();
	void indexPrevView();
	void trackUnitDamage();
	ron::Image loadAttritionUnderlay(const ron::GameFiles& files);
	std::vector<ron::ColorVertex> attritionVertices();
	void encodeAttrition(rg::Encoder& enc);
	void stepSimulation(int frames);
	uint32_t netChecksum();
	bool issueMoveWho_objects_x_y(int who, const std::vector<int32_t>& objs, int32_t x, int32_t y);
	simd_float2 groundAt(Pt p);
	bool commandGarrisonAt(Pt p, bool option = false);
	bool commandGatherAt(Pt p, uint32_t m);
	bool commandTradeAt(Pt p, uint32_t m);
	bool commandResourceHintAt(Pt p, uint32_t m);  // execute_at_cursor: citizens on trees / mountain / oil / goods
	bool resourceHintAtGround(simd_float2 g, const std::vector<int32_t>& objs, uint32_t m);
	void transportHint(int32_t x, int32_t y);  // execute_at_cursor: a ground unit sent across water
	void orderFeedback(uint32_t off, const char* sound = "INVALID_ORDER");
	bool merchantHintAt(Pt p);
	bool panelTip(int option, int index, hud::Tip& tip);  // Options::describe + set_help_type for a HUD panel spot
	bool resourceTip(simd_float2 g, hud::Tip& tip, int& id);
	bool borderTip(simd_float2 g, hud::Tip& tip);         // MouseOver::describe_border_info
	bool landTip(simd_float2 g, hud::Tip& tip);           // OPTION_LAND
	bool merchantHintAtGround(simd_float2 g);
	bool rallyOnObjectAt(Pt p, uint32_t m);  // buildings selected: the rally point on the object under the cursor  // execute_at_cursor: merchants / fishermen on a good (true: refused, no order)
	bool validateQueueUp(const std::vector<int32_t>& builds, int32_t t);  // GroupOut::issue_queue_up @708c90
	std::string sayNoWar();  // Game::say_no_war @592b00
	void pingPathAdd(Pt p);  // PingSplineGenerator::add_coord
	std::vector<std::array<int32_t, 2>> _pingPath;  // the dragged ping path (world points)  // MessageWin::add_feedback RED + S_INVALID_ORDER (console-side validations)
	void followTransports();
	std::map<std::pair<int, int>, std::vector<int>> _boatCargo;  // selected barge -> the selected units it carries
	// GUARD on the own or allied unit / building under p (UI points); ATTACK_GROUND at a ground point; ADVANCE
	// (Options::exec OPTION_ADVANCE: an attack-move 0x480 ahead of the selection).
	bool commandGuardAt(Pt p, uint32_t m);
	bool commandDisembarkAt(Pt p, uint32_t m);
	void commandAttackGroundAt(float x, float y, uint32_t m);
	void commandAdvance(uint32_t m);
	// Citizens on an own or allied building: SWARM_AROUND, BUILD_AT for an unfinished site, REPAIR when damaged.
	bool commandRepairAt(Pt p, uint32_t m, bool repair_only);
	bool commandSpellAt(Pt p);                    // Options::picked_spot -> target_spell: the pending targeted spell
	bool commandAirstrikeAt(Pt p);                // FLIGHT at the enemy under the cursor (planes / their bases)
	void commandAirPatrolAt(Pt p);                // LAUNCH_PATROL at the ground point
	std::vector<int32_t> ownAirObjects();         // own selected planes, and own selected bases holding planes
	void commandMoveAt(Pt p, uint32_t m = 0);
	bool commandAttackAt(Pt p);
	bool issueAttackWho_objects_targetWho_target(int who, const std::vector<int32_t>& objs, int tw, int to);
	int graphicForUnit(const ron::sim::UnitView& u);
	int graphicForPiece_fallback(int32_t piece, int fallback);
	int clipFor_anim(int graphic, int anim);
	void updateFog();
	void applyFogToTrees();
	int fogLevelAtX_y(float x, float y);
	void encodeFog(rg::Encoder& enc);
	void buildFigures();
	void rebuildFarmUnderlays();
	void syncSimFarms();
	void encodeWheat(rg::Encoder& enc);
	void placeGood_x_y_files(const std::string& name, float x, float y, const ron::GameFiles& files);
	void encodeGoods(rg::Encoder& enc);
	BuildAsset* buildAsset(const std::string& name);
	void encodeBuildings(rg::Encoder& enc);
	void encodeConstructionOf_graphic_type_at_alpha_encoder(const PlacedBuilding& b, const ron::BuildGraphic& g, int32_t type, simd_float3 L, int alpha, rg::Encoder& enc);
	void encodeScaffoldOf_type_at_half_progress_encoder(const PlacedBuilding& b, int32_t type, simd_float3 L, float h, float p, rg::Encoder& enc);
	void lookAtX_y(float x, float y);
	void hoverNow(int x, int y) { _hud.hover_now(x, y); }  // --hover (snapshots)
	// --click (headless tests): a left click at UI pixels with the HUD state of a drawn frame.
	void testClick(int x, int y) {
		_hudState = makeHudState();
		_hud.layout(_uiW, _uiH);
		uiMouseDown_right_modifiers_clicks(Pt(x, y), false, 0, 1);
		uiMouseUp_right_modifiers(Pt(x, y), false, 0);
	}
	// --tech T (headless tests): the local player gains tech T (gain_tech, no notification).
	void testGrantTech(int32_t t);
	void testSetEndTech(int32_t n);
	int32_t testSpawnUnit(int32_t who, int32_t type, int32_t x, int32_t y);
	int32_t testSpawnBuild(int32_t who, int32_t type, int32_t x, int32_t y);
	// --stock N (headless tests): the local player's six goods set to N.
	void testSetStock(int32_t n);
	simd_float2 screenOf(simd_float3 p);
	void selectAll();
	void selectInRect_add(UiRect r, bool add);
	void encodeSelection(rg::Encoder& enc);
	void scrollByPixelsX_y(float dx, float dy);
	void handleKey(const KeyEvent& event);
	void textInput(const std::string& utf8);  // typed text (the chat box, the options window)
	void updateTitle();
	// Renders a frame of dw x dh drawable pixels into `out` (rg::window_output() = the window).
	void renderInto(int dw, int dh, const rg::Output& out);
	// One window frame: clock, simulation steps, audio, render (drawable size dw x dh; points = drawable / uiScale).
	void drawFrame(int dw, int dh);
	void advanceFarmsTo(uint32_t frame);
	bool snapshotTo_width_height_scale(const std::string& path, int w, int h, float scale);
	Sz drawSize();
	void renderMinimapBackground();
	void updateMinimapFog();
	std::string buildingGraphicForType_who(int32_t type, int32_t who);
	void syncSimBuildings();
	const ron::sim::UnitView* unitView_o(int32_t who, int32_t o);
	const ron::sim::BuildView* buildView_o(int32_t who, int32_t o);
	std::string typeName(int32_t t);
	std::string staffing(int who, int o);
	void describeType(int type, hud::Tip& tip);
	void unitIcon_who_o_into_col_row_x_y(int32_t type, int32_t who, int32_t o, std::string& tex, int& col, int& row, int& tx, int& ty);
	int localPlayer();
	std::vector<hud::Option> hudOptions();
	hud::State makeHudState();
	void encodeHud_width_height(rg::Encoder& enc, size_t w, size_t h);
	struct GmItem {
		int id;  // MainMenu::go item ids: 0 return, 1 options, 2 save, 3 load, 4 resign, 5 stats, 6 tips, 9 quit;
		         // the game-over window (EndGameWin): 23 examine_map, 24 achievements, 25 view_playback, 20 quit
		std::string label;
	};
	std::vector<GmItem> gameMenuItems();
	// Options & Profiles in the game (_gameMenu == 3; optionswin.hpp) and the settings it drives.
	void openOptions();
	void applyOptions();
	void sendLeaderOptions();
	void showTip(int step);
	void openGameMenu(int kind);
	void drawGameMenu();
	int gameMenuAt(Pt p);
	void gameMenuChoose(int i);
	void gameMenuKey(const KeyEvent& e);
	// The game-over window (endgame.cpp): EndGameWin mode 0 victory / 1 defeat / 2 Armageddon.
	void openEndGame();
	void drawEndGame();
	std::string endGameText();
	int _egMode = 0, _egVictory = 0, _egDefeat = -1;
	bool _egInstantV = false, _egInstantD = false, _egTeam = false;
	// The game statistics screen (achieve.cpp): AchieveWin as _gameMenu 5; items 100..112 the tabs, 113 Close.
	void openAchieve(int back);
	std::vector<GmItem> achieveItems();
	std::vector<int> achievePlayers();
	std::vector<int> achieveData(int tab, int who);
	std::vector<int> achieveAwards();
	void drawAchieve();
	void drawAchieveChart(const ron::XmlElement& cw, int px, int py);
	void drawAchievePlayer(const ron::XmlElement& cw, int who, const ron::IfaceRect& r, int awards);
	void drawAchieveGame(const ron::XmlElement& cw, int px, int py);
	void drawAchieveGraph(const ron::XmlElement& gw, int px, int py);
	void drawMiscPoints(const ron::XmlElement& w, int x0, int y0, int pw, int ph);
	void recordAchieve();
	int _achTab = 0, _achBack = 0;
	uint32_t _achHidden = 0;  // AchieveGraphPane::display_who, inverted (bit per player)
	// The player-speed counters (Achieve: hotkeys, clicks, ... ; synced in the original, local here).
	// Player::accum_* (u8, wrapping): the local seat's speed counters since the last PLAYER_SPEED command
	// (CommandManager::issue_player_speed, sent when frame & 7 == the seat). The totals are Game::player_speed.
	enum SpeedCounter { kZoomedIn, kZoomedOut, kClicks, kHotkeys, kMinimapClicks, kMainmapClicks, kGroupsFormed,
		                kGroupsActivated };
	std::array<uint8_t, 8> _playerSpeed{};
	// Achieve::capture_data: a sample every _achRate frames (score, military, territory, resources, tech), halved at
	// 1000 samples. UI-side: read from the sim after each frame, never written back.
	std::vector<int32_t> _achTimes;
	std::array<std::array<std::vector<int32_t>, 5>, 8> _achHist;
	int _achRate = 15, _achNext = 0;  // the sampling period and the frame of the next new sample
	// The diplomacy window (diplo.cpp).
	void openDiplo();
	void testOpenDiplo() { _diploPending = true; }
	void drawDiplo();
	bool diploRowShown(int who);
	int diploAt(Pt p, int* who);
	void diploClick(int id, int who, uint32_t mods = 0);
	void drawDiploNeg(const ron::XmlElement& w, int x0, int y0);
	void startPlacement(int type);
	void previewPlacementAtWorldX_y(float x, float y);
	void encodeFootprint(rg::Encoder& enc);
	void placeAt_modifiers(Pt p, uint32_t m);
	void placeAtWorldX_y_modifiers(float wx, float wy, uint32_t m);
	void issueAs_block(int who, const std::function<bool()>& issue);
	std::vector<int32_t> ownSelectedUnits();
	std::vector<int32_t> ownSelectedBuilds();
	void runOption_object_modifiers(int option, int object, uint32_t m);
	void handleHudAction_modifiers(const hud::Action& a, uint32_t m);
	void selectionChanged();
	// kind: the MOVE_TO `orders` byte (1 MOVE_TO, 2 ATTACK_TO); 0 = PATROL (opcode 10).
	void orderAtWorldX_y_modifiers(float x, float y, uint32_t m, int kind = 1);
	Pt toDrawable(Pt p);
	simd_float2 uiPointOfUnit(const SimUnitDrawn& d);
	simd_float2 uiPointOfBuilding(const PlacedBuilding& b);
	bool buildingVisible(const PlacedBuilding& b);
	bool selectWho_objects_buildings(int who, const std::vector<int32_t>& objs, bool builds);
	void setBuildPage(int page);
	void queueWho_building_type_count(int who, int o, int type, int n);
	void setLocalPlayer(int who);
	int pickAt_who_o_type(Pt p, int32_t& who, int32_t& o, int32_t& type);
	void clickSelectAt_modifiers_double(Pt p, uint32_t m, bool dbl);
	void boxSelect_modifiers(UiRect r, uint32_t m);
	void uiMouseDown_right_modifiers_clicks(Pt p, bool right, uint32_t m, long clicks);
	void uiMouseDragged_right_delta(Pt p, bool right, Pt d);
	void uiMouseUp_right_modifiers(Pt p, bool right, uint32_t m);
	void uiMouseMoved(Pt p);
	void zoomBy_toward(int d, Pt p);
	void uiScrollWheel_at(const ScrollEvent& e, Pt p);
	void uiMagnify_at(float amount, Pt p);
	void edgeScroll(double dtMs);
	bool handleGroupKey(const KeyEvent& e);
	// KeyMap defaults (apps/shared/keymap_table.hpp, Console::exec_keymap): true when the key ran an option.
	bool handleHotkey(const KeyEvent& e);
	bool runGlobalOption_param(int option, int param);
	// OPTION_CYCLE_* / NOZOOM_* / ALL_* (kind: 0 idle citizens, 1 idle military, 2 generals, 3 scouts, 4 spies,
	// 5 patriots, 6 busy citizens; 100 + TypeIndex: buildings of that line). how: 0 cycle + centre, 1 no zoom, 2 all.
	void cycleSelect_how(int kind, int how);
	double simFrameMs() const;
	const ron::sim::ScriptPresentation* pres();
	bool hudVisible();
	void setUiWidth_height_scale(int w, int h, float scale);
	void setScriptLog(bool on);
	void setMouseInside(bool inside);
	void testPopup(const char* text);
	void setCursorWorldX_y(float x, float y);
	void runCardOption_object(int option, int object);
	void startInteractive();
	void scriptKey_down(const KeyEvent& e, bool down);
	void scriptFlags(uint32_t m);
	int pageOfType(int t);
	void fillScriptInput();
	scriptview::Env scriptEnv();
	scriptview::Callbacks scriptCallbacks();
	void consumeScript();
	void logScript(const ron::sim::ScriptPresentation& p);
	void layoutScriptView();
	void cameraRequest_x_y_zoom(int kind, int x, int y, int zoom);
	void cameraStep(double dtMs);
	int runPopupLive(const ron::sim::ScriptEvent& e);
	int runPopup(const ron::sim::ScriptEvent& e);
	bool modalMouse_up(Pt p, bool up);
	void encodeFlags(rg::Encoder& enc);
	void encodeAnnounce(rg::Encoder& enc);
	void* cursorAt(Pt p);  // the platform cursor for the point (Host::game_cursor)

private:
	rg::StateCache _states;
	rg::StateCache _overlayStates;  // post-tonemap overlays on the BGRA8 output (no depth)
	rg::PostProcess _post;
	rg::SceneTargets _targets;
	ron::RenderState _landState, _waterState, _treeState;
	rg::BufRef _treeVB;
	rg::BufRef _treeIB[ron::kTreeSlots];
	size_t _treeCount[ron::kTreeSlots];
	rg::TexRef _treeTex[ron::kTreeSlots];
	// Trees under fog (RTreeData::adjust_tree_colors, fog-spec 9.3): hidden in unexplored cells, darkened where not seen.
	std::vector<ron::ColorVertex> _treeVerts;                // lit colours as built
	std::vector<uint32_t> _treeFirstVert;                    // per tree, + one end entry
	std::vector<int32_t> _treeFogCell;                       // per tree: fy * fog_xs + fx
	std::vector<uint32_t> _treeTris[ron::kTreeSlots];        // all triangles (3 indices each)
	std::vector<uint32_t> _treeTriTree[ron::kTreeSlots];     // the tree of each triangle
	std::vector<uint8_t> _treeLevel;                         // the fog level each tree was last drawn with

	std::string _title;
	ron::TerrainMesh _mesh;
	rg::BufRef _landVB, _waterVB, _waterIB;
	std::vector<rg::BufRef> _bucketIB;
	std::vector<rg::TexRef> _bucketTex;
	struct TransitionDraw {
		rg::BufRef vb, ib;
		size_t count;
		rg::TexRef texture, mask;
		bool ocean;
	};
	std::vector<TransitionDraw> _transitions;
	rg::TexRef _coral;
	rg::BufRef _floorVB, _floorIB;
	struct MeshDraw {
		rg::BufRef vb, ib;
		size_t count;
		rg::TexRef tex0, tex1, tex0b, tex1b;  // b: the second draw (mountains)
	};
	std::vector<MeshDraw> _mountainDraws, _dooberDraws;
	MeshDraw _snowcapDraw;
	MeshDraw _farmUnderlays[2];  // "wheatfarm" and "pigfarm" ground (Weathering Underlay)
	std::vector<ron::Farm> _farms;
	ron::FarmParams _farmParams;
	rg::TexRef _farmTex;
	uint32_t _farmFrame, _farmSeed;
	// With the simulation, farms come from Game::farms (growth, type, construction): the sim's (who, o) per _farms entry.
	std::vector<std::pair<int32_t, int32_t>> _farmKeys;
	rg::TexRef _farmUnderTex[2];
	ron::WheatMesh _wheat;
	std::vector<MeshDraw> _troughDraws;
	MeshDraw _riverWaterDraw;
	rg::TexRef _floorTex;
	rg::TexRef _white;
	simd_float3 _lookAt;

	std::unique_ptr<ron::GameFiles> _files;
	ron::Terrain _terrain;
	ron::BuildCatalog _builds;
	ron::SceneLighting _lighting;
	float _terrainLight[3];
	ron::AmmoCatalog _ammo;
	std::map<std::string, std::unique_ptr<BuildAsset>> _buildAssets;
	// Construction (docs/buildings-spec.md section 6): underlay sprites and 3D scaffold pieces.
	std::vector<ron::ConstructionSprite> _constructSprites;
	std::map<size_t, rg::TexRef> _constructTex;
	std::map<size_t, int> _constructW, _constructH;
	ron::ScaffoldSet _scaffolds;
	struct ScaffoldModel {
		std::unique_ptr<ron::BH3Model> model;
		std::unique_ptr<ron::Animation> anim;
		rg::TexRef texture;
		const ron::RenderState* state = nullptr;
	};
	std::map<const ron::ScaffoldPiece*, std::unique_ptr<ScaffoldModel>> _scaffoldModels;
	std::vector<PlacedBuilding> _placed;
	rg::UnitDrawer _units;
	std::vector<PlacedUnit> _placedUnits;
	struct GoodAsset {
		std::unique_ptr<ron::BH3Model> model;
		std::unique_ptr<ron::Animation> anim;
		rg::TexRef texture;
		rg::BufRef indices;
		std::vector<ron::PosedVertex> posed;
	};
	std::map<std::string, std::unique_ptr<GoodAsset>> _goodAssets;  // by GOOD name; null without a 3D model
	struct PlacedGood {
		GoodAsset* asset;
		float x, y;
	};
	std::vector<PlacedGood> _placedGoods;
	// NukeOut (Nuke::draw / draw_underlays, re/decomp/nuke): impacts from GameEvent 21; models and textures of art/.
	struct NukeImpact {
		int frame;
		float x, y, r;
	};
	std::vector<NukeImpact> _nukeImpacts;
	struct NukeModel {
		std::unique_ptr<ron::BH3Model> model;
		rg::TexRef texture;
		rg::BufRef indices;
		std::vector<ron::PosedVertex> posed;
	};
	std::map<std::string, std::unique_ptr<NukeModel>> _nukeModels;
	std::map<std::string, rg::TexRef> _nukeTex;
	NukeModel* nukeModel(const std::string& bh3, const std::string& tga);
	void encodeNukes(rg::Encoder& enc);
	void encodeNukeUnderlays(rg::Encoder& enc);
	// Simulation (engine/sim): the scenario's units. Static _placedUnits keep turrets, farm animals and --unit extras.
	std::unique_ptr<ron::sim::Rules> _simRules;
	std::unique_ptr<ron::sim::AssetAnimSource> _art;  // animation lengths and graphics pieces (docs/anim-spec.md)
	std::unique_ptr<ron::sim::Game> _game;
public:
	ron::sim::Game* simGame() { return _game.get(); }
private:
	std::unordered_map<int32_t, int> _pieceGraphic;    // gpiece -> unit graphic (-1: unknown)
	ron::sim::CommandManager _cm;
	std::vector<ron::sim::Command> _netLocal;  // LAN: issued since the last submit
	int32_t _netSent;
	bool _netWaiting;
	ron::sim::GameView _prevView, _curView;
	std::unordered_map<int64_t, size_t> _prevIndex;  // sim_key(who, o) -> index in _prevView.units
	struct DamageFlash { uint16_t uid = 0; int until = 0, attrition_until = 0; };
	rg::TexRef _attritionTex;
	const ron::RenderState* _attritionState = nullptr;
	std::unordered_map<int64_t, DamageFlash> _damageFlashes;
	std::map<std::pair<int, int>, int> _scenarioGraphic;  // (who, o) -> unit graphic from the scenario resolution
	std::map<int32_t, int> _typeGraphic;                 // sim type -> fallback graphic (units created in game)
	std::map<std::pair<int, int>, int> _clipIndex;       // (graphic, CHAR_*) -> clip index
	struct ClipClock {
		int anim = -1;
		double start_ms = 0;
	};
	std::unordered_map<int64_t, ClipClock> _clipClocks;  // per figure: when its current animation started
	double _simMs;                                       // wall-clock time since the last simulation step
	bool _simEnabled;
	uint32_t _simSeed;
	std::vector<SimFigure> _figures;
	// Fog of war (docs/fog-spec.md 9): levels for the local player per fog cell, the draped overlay and its ramp.
	ron::FogOverlay _fog;
	std::vector<uint8_t> _fogLevels;
	rg::BufRef _fogVB, _fogIB;
	rg::TexRef _fogTex;
	bool _fogUploaded;
	ron::sim::FogView _fogView;
	std::vector<SimUnitDrawn> _drawnUnits;
	std::vector<SimShot> _shots;
	std::vector<std::pair<int32_t, int32_t>> _selected;  // (who, o) of selected simulated units
	simd_float3 _startCamera;
	bool _hasStartCamera;
	double _timeMs, _lastFrame;
	// Interface (docs/ui-spec.md, docs/ui-port.md).
	std::unique_ptr<ron::IfaceLayout> _layout;
	rg::UiRenderer _ui;
	hud::Hud _hud;
	rg::TexRef _miniBG, _miniFog, _miniTerritory;
	std::vector<int8_t> _miniTerritoryOwners;  // world.w(wx, wy).who per wcoord, last uploaded
	void updateMinimapTerritory();
	std::vector<uint8_t> _miniFogLevels;
	std::vector<simd_float2> _treeXY;
	std::vector<std::pair<int32_t, int32_t>> _selectedBuilds;  // selected buildings (never mixed with units)
	int _uiW, _uiH;
	hud::State _hudState;  // the last state handed to the HUD (input hit tests use it)
	// Mouse (UI pixels).
	Pt _press, _mouse;
	double _pressMs;
	bool _pressing, _boxing, _hudPress, _rightPress, _rightDragged;
	uint32_t _pressMods;
	// Command modes.
	int _targeting;  // OptionIndex of a pending target mode (MOVE_TO / ATTACK_TO), -1 none
	int _buildPage;  // -1 unit orders; 0 civic, 1 military, 2 wonders (Options::set_mode BUILD_OPTIONS)
	int _targetSpell = -1;  // spell type of a pending kOptSpell target mode (Options::do_spell selecting_spot)
	int _placeType;  // building being placed, -1 none (docs/ui-spec.md 4.5)
	bool _ghostValid;
	float _ghostX, _ghostY;
	int32_t _ghostBlocked;
	// Control groups: seat-local until the simulation has the HOTKEY command (TODO(hotkey): replay-spec #34).
	struct ControlGroup {
		std::vector<std::pair<int32_t, int32_t>> units, builds;
		bool bookmark = false;
		simd_float3 at{};
		int zoom = 5;
	};
	ControlGroup _groups[10];
	int _lastGroupKey;
	double _lastGroupMs;
	float _magnify;
	long _pressClicks;
	double _drawW, _drawH;  // the drawable size of the frame being rendered
	// Scenario scripts (docs/ui-port.md "Script UI"): the presentation consumer, audio, the seat-local input.
	scriptview::View _sview;
	CtwBattleWin _ctwWin;  // CtW: the Battle Objectives window and the hero / general pointers
	bool _ctwPointerPending = false;  // the pointer follows the window once it closes
	bool _sviewOn;
	std::unique_ptr<ron::audio::Audio> _audio;
	bool _headless;  // no window (snapshots, harness runs): a virtual clock of one frame per step, no audio
	bool _scriptLog;
	uint64_t _logSeq;
	size_t _logObjectives;
	std::vector<std::pair<std::string, int>> _logDone;
	struct CameraPan {  // Camera pan_to / to_zoom_level state, advanced by check_zoom steps
		int panning = 0, to_x = 0, to_y = 0, from_x = 0, from_y = 0;
		bool zooming = false;
		int to_zoom = 5;
	} _pan;
	double _camAccumMs;
	int _hiliteOverride;  // highlight_option(name) resolved through option_info, -1 none
	std::array<uint8_t, 256> _keys;  // Game::keystate by virtual key (bit 7 down)
	// Console::flash_resource_stamp / flash_resource_flags (LeaderOut::warn_resources): graphic tick and goods.
	int _flashStamp = 0;
	uint32_t _flashFlags = 0;
	void warnResources(int32_t type, int32_t bo);
	uint32_t _pendingWarnings;       // ScenarioData::user_warnings bits raised by the card since the last frame
	bool _mouseInside;
	bool _inPopup;
	int _popupResult;
	size_t _gameEventsSeen;
	// Terraforming (sim heights_changes): the land / transition vertices take the sim's heights again.
	uint32_t _heightsSeen = 0;
	void refreshTerrainHeights();
	std::string _scenarioArg;                       // the scenario path init was given (saves)
	std::vector<savegame::Save::Popup> _popupLog;   // script popup answers so far (saves)
	std::vector<savegame::Save::Popup> _replayPopups;  // answers to give back while resuming
	size_t _replayPopupNext = 0;
	std::vector<savegame::Save::Input> _inputLog;  // what scripts read of the interface, by change (saves)
	std::vector<savegame::Save::Look> _lookLog;    // is_on_screen answers so far (saves)
	std::vector<uint8_t> _inputState;              // the last recorded (or replayed) interface state
	const savegame::Save* _replaySave = nullptr;    // while resuming: the inputs and answers to give back
	size_t _replayInputNext = 0, _replayLookNext = 0;
	void replayScriptInput();
	bool _replaying = false;
	std::unique_ptr<savegame::Save> _playback;  // the recorded game being played back (startPlayback)
	size_t _playbackNext = 0;
	bool _playbackEnded = false, _playbackAfterQuit = false;
	// The scenario editor (editor.cpp).
	bool _editor = false, _edQuit = false, _edPainting = false;
	int _edMode = 0, _edPlayer = 0, _edType = -1, _edTop = 0, _edTool = 0, _edBrush = 2;
	std::string _edFile, _edAbs, _edStatus;
	ron::Bytes _edOriginal;
	ron::Scenario _edScen;
	std::vector<std::pair<ron::IfaceRect, int>> _edButtons;
	std::vector<int> _edTypes;
	const ron::XmlElement* _edModesXml = nullptr;
	std::function<void(const std::string&)> _edAsk;
	std::string _edAskTitle, _edAskValue;
	void editorTypes();
	void editorRefresh();
	std::string editorTypeName(int t) const;
	void drawEditor();
	void drawEditorAsk();
	bool editorMouseDown(Pt p, bool right, uint32_t m);
	void editorMouseDragged(Pt p);
	void editorMouseUp(Pt p);
	bool editorKey(const KeyEvent& e);
	bool editorAskKey(const KeyEvent& e);
	static bool modKey(uint32_t m);
	void editorAction(int a);
	void editorPlace(simd_float2 g);
	void editorPaint(simd_float2 g);
	savegame::Save makeSave(bool snapshot);
	std::unique_ptr<ron::StringTables> _loc;  // translated_strings.xml (English), loaded on first use
	const ron::StringTables& locStrings();
	void fillStatLines(std::vector<hud::StatLine>& out);  // StatWin::setup_normal_entries
	void fillStatEntries(std::vector<hud::StatEntry>& out);  // StatWin::setup_entries, tabs 1..8
	void fillStatEconomy(std::vector<hud::StatEntry>& out);  // tabs 1..5
	void fillStatGroups(std::vector<hud::StatEntry>& out);   // tab 6
	std::pair<std::string, int> groupName(int n);            // HotKeyGroupOut::update_name: name, statwin icon
	// Set by techMessage / eventMessage: the SoundGlobal key to play ("" none) and the message's world location
	// (MessageWin::add_message with a location also calls add_event: minimap ping + ANNOUNCE_CIRCLE), -1 none.
	std::string _msgSound;
	std::string _notice;  // the AnimNotice image of the line being built (IFaceMainBase::do_notice), empty for none
	void showNotice(const std::string& text, const scriptview::Env& env);
	void messageExtras(uint32_t color, const scriptview::Env& env, const scriptview::Callbacks& cb);
	int _msgX = -1, _msgY = -1;
	std::string eventMessage(const ron::sim::GameEvent& ev, uint32_t& color, int& ticks, bool& blink, const scriptview::Env& env);
	void confirmDeclare(int whom);
	std::string eventMessage2(const ron::sim::GameEvent& ev, uint32_t& color, int& ticks, const scriptview::Env& env);
	// GameEvent 29 (sim::game_message) and 7 (building captured): the line, feedback, text bubble, ping and sound.
	void gameMessage(const ron::sim::GameEvent& ev, const scriptview::Env& env, const scriptview::Callbacks& cb);
	std::string _pendingLine;
	uint32_t _pendingColor = 0;
	std::string techMessage(const ron::sim::GameEvent& ev, uint32_t& color, const scriptview::Env& env);
	// The game menu (MainMenuBase in interface.xml MAINMENU look): 0 closed, 1 Esc menu, 2 game over.
	int _gameMenu;  // 0 none, 1 the game menu, 2 game over, 3 the options window, 4 a tip
	std::unique_ptr<OptionsWin> _opts;
	int _tip = -1;
	std::vector<std::string> _tips;
	bool _diploOn = false, _diploPending = false;
	int _diploPress = -1;
	int _diploWhom = -1;
	bool _diploReject = false;  // IFaceDiploNeg::reject_concept != 0: clear answers their proposal  // the negotiation window's leader (IFaceDiploNeg::whom), -1 the player list
	struct DiploHit {
		ron::IfaceRect rect;
		int id, who;
	};
	std::vector<DiploHit> _diploHits;
	// Chat: the per-leader chat state of the diplomacy list (Leader chat_set: 0 normal, 1 in the custom "Chat"
	// audience, 2 ignored: their chat and pings are not shown), the received lines (the diplomacy STRINGBOX).
	int _chatState[8] = {};
	struct ChatLine {
		std::string text;
		uint32_t color;
	};
	std::vector<ChatLine> _chatLog;
	// Data/sound.xml TAUNTS (Taunts::init): index (the number typed in chat), id (the AI request), STRING, file.
	struct TauntEntry {
		int index = -1;
		std::string id, text, file;
	};
	std::vector<TauntEntry> _taunts;
	bool _tauntsLoaded = false;
	const TauntEntry* taunt(int index);
	void playTaunt(int index);  // Taunts::play (OPTION allow_taunts, taunt_volume)
	void sendChat(int audience);
	// Console::chat_flood_protection @7cb920 (multiplayer only): chats, pings and ping paths share one budget.
	bool chatFlooded();
	bool chatFloodedMessage();  // LeaderOut::issue_chat: the RED "FLOOD PROTECTION" line (0xb298) + S_INVALID_ORDER
	uint32_t _floodProtection = 0, _chatCount = 0, _lastChat = 0, _flooded = 0;
	bool _floodTest = false;  // RON_FLOOD_TEST: as in a LAN game (headless check)
	void drawDiploChat(const ron::XmlElement& w, int x0, int y0, uint32_t caption);
	std::vector<ron::IfaceRect> _gmRects;
	int _gmHover, _gmPress;
	double _overMs;  // when the local game-over was first seen (-1 not yet)
	bool _overOffered;
	bool _uiReady;
};
