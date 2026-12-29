// The in-game HUD of ronmap (docs/ui-spec.md section 6, port plan section 8): the IFACEMAINBASE bar with its civ
// skin, the top-of-screen strip, the resource panel (IFACERESOURCES), the selection panel (IFACESELECTED), the command
// card (IFACEOPTIONS), the minimap (IFACEMINIMAP + WorldMap). Positions come from interface.xml through
// engine/assets/iface_layout; drawing goes through ron::backend::UiRenderer (Metal or OpenGL, ui_backend.hpp). The HUD only reads a State snapshot that
// main.mm fills from the simulation's views; it never touches the simulation.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "ui_backend.hpp"

namespace hud {

// A building's production queue entry (BuildView::queue).
struct QueueItem {
	int type = -1;
	int percent = 0;  // progress of the item in production
	std::string name, tex_id;
	int tex_col = 0, tex_row = 0, tex_x = -1, tex_y = -1;
};

// One selected object (a unit or a building).
struct Object {
	bool building = false;
	int32_t who = 0, o = 0, type = 0;
	int hp = 0, max_hp = 0;
	uint8_t rgb[3] = {255, 255, 255};  // owner's team UNIT colour
	std::string name;
	std::string tex_id;  // icon atlas (TEX_UNITS_n / TEX_BUILDINGS_n), "" for none
	int tex_col = 0, tex_row = 0, tex_x = -1, tex_y = -1;
	bool own = false;  // owned by the viewing player
	std::string attack, armor, range;  // formatted combat stats, empty if not shown
	// Buildings: construction progress of an unfinished site (0..100, -1 none), the production queue ([0] in progress).
	int progress = -1;
	bool building_site = false;
	std::string staffing;  // assigned / capacity for an owned gather building
	std::vector<QueueItem> queue;
	bool repeat = false;
};

// Six goods in IFaceMainBase::good_order: food, timber, metal, oil, wealth, knowledge.
struct Resources {
	bool live = false;  // false until the production / economy view API exists (values are placeholders)
	std::array<int, 6> stock{}, rate{};
	int pop = 0, pop_cap = 0, cities = 0, city_limit = 0, commerce_cap = 0;
	int age = 0;
	// Market prices in wealth per lot of 100, by good TypeIndex; can_trade = a market and the buy / sell right.
	std::array<int, 6> buy{}, sell{};
	bool can_trade = false;
	// Infrastructure (draw_infra): workers / limit by good TypeIndex.
	std::array<int, 6> workers{}, worker_limit{};
	// draw_resource: bit 1 << good flashes RED (Console::flash_resource, 8 ticks) / blinks YELLOW (over_cap).
	uint32_t flash = 0, over_cap = 0;
};

// A command-card entry (Options: option, object, grid slot).
struct Option {
	int option = -1;    // OptionIndex
	int object = -1;    // a TypeIndex for TRAIN / RESEARCH, else -1
	int grid_x = -1, grid_y = -1;
	std::string tex_id;
	int tex_col = 0, tex_row = 0, tex_x = -1, tex_y = -1;
	bool enabled = true;
	bool latched = false;  // the targeting mode this option started is active
	std::string iface;  // STANCE / FORM: the n-th IFACETEX of this IFACEOPTIONS list (combat, worker, caster, packer, form)
	int iface_idx = 0;
	bool orange = false;   // setup_button: ORANGE (255,160,0) for on / mixed (AUTO_EXPLORE on, mixed stance or form)
};

struct Blip {
	float x = 0, y = 0;  // world units
	uint8_t rgb[3] = {255, 255, 255};
	int size = 2;
	bool white_rim = false;  // oil has a black centre
};

// A minimap ping (Scene::add_ping / MessageWin::add_event, ui-spec 6.6): world point, the pinging leader's colour, the
// graphic tick it started and whether to use the attack effect.
struct Ping {
	float x = 0, y = 0;
	uint8_t rgb[3] = {255, 255, 255};
	int start_tick = 0, end_tick = 0;
	bool flash = true, attack = false;
};

// One overlapping alpha mask from the attack ping in effects_graphics.xml.
struct AttackPhase {
	std::string texture;
	float start = 1, end = 0;
	uint32_t color = 0xFFFF0000;
	bool fade = true;
};

// One line of the stats panel above the minimap (StatWinEntry2, StatWin::setup_normal_entries @7ecc40): the
// leader's name, age ("Classical Age-Medieval Age" while researching the next age), territory ("37%"), score and
// wonders held (the name gets " (N #ICON46)"). flags bit 0 defeated (data_defeat_size font, struck through in red),
// bit 1 the diplomacy letters column (team_style 0 / 7 / 8 / 11).
struct StatRel {
	std::string text;  // StatWin self_str "*" / allied_str "A" / peace_str "P" / war_str "W"
	uint8_t rgb[3] = {255, 255, 255};  // TeamColor::get_text of that leader
};
struct StatLine {
	int who = -1, flags = 0;
	std::string name, age, age2, territory, score, team_score, econ, econ_team, wonder;
	uint8_t unit[3] = {255, 255, 255}, neon[3] = {255, 255, 255};  // pointer tint (get_unit), gradient tint (get_neon)
	std::vector<StatRel> rel;
};

// A line of the other stats tabs (StatWinEntry, StatWin::add_line @7f0660): white text, right-aligned. flags bit 0
// data_defeat_size, bit 1 the diplomacy letters, bit 2 room for a control-group icon; who >= 0 on tab 7 gets the
// pointer.
struct StatEntry {
	std::string text;
	int who = -1, flags = 0, extra = 0;
	uint8_t unit[3] = {255, 255, 255};
	std::vector<StatRel> rel;
};

// A tooltip (Scene info_first / cost / hotkey / info_text, ui-spec 6.5), in Buffer slot markup.
struct Tip {
	std::string title;               // info_first (slot 1 is the title colour)
	std::string cost, hotkey;        // " (" ... ")" strings, appended to the title when they fit
	std::vector<std::string> lines;  // info_text
};

// The mini library (IFaceMiniLibrary::update_visibility @008145a0): buttons 0..3 = military, civic, commerce,
// science (the next epoch tech of that line), 4 = the age button (the next age). type -1 = no button.
struct MiniLib {
	bool valid = false;
	int type[5] = {-1, -1, -1, -1, -1};
	float progress[5] = {};  // job_counter / train_time while queued at the first library (0 = not queued)
	bool enabled[5] = {};
	int ticks[4] = {};       // LeaderDataEncrypt.epoch[cat]: levels reached
	Option icon[5];          // the type's button texture (tex_id / col / row / x / y)
};

// The library panel (IFaceLibrary, ui-spec 6.8) that replaces the command card for an own finished Library.
// IFaceLibrary::update_visibility @008081e0: per button its type, whether it is drawn (IFaceButton flag 8 no_draw:
// with a 7-age span the panel art already shows unavailable items), enabled, and percent_done / percent_color.
struct LibCell {
	int type = -1;
	bool draw = false, enabled = false;
	float progress = 0;    // 1 = researched
	uint32_t tint = 0;     // percent_color (ORANGE ages, get_tech_color techs)
	Option icon;
};
struct Library {
	bool shown = false;
	LibCell age[7];        // "age" 0..6: CLASSICAL 544 .. INFORMATION 550
	LibCell tech[4][7];    // "tech<cat>" by column (TechTypeData age): cat 0 military, 1 civic, 2 commerce, 3 science
	LibCell cat[5];        // "cat_age" then "cat" 0..3: the available age / tech of that line (research shortcut)
	// The final techs ("jeopardy") view: shown instead of the grid once has_preq(BASE_FINALTYPES) holds, unless
	// game_rules 11 or GameInfo.flags bit 31. "final_jep" 0..3 = types 579..582.
	bool finals = false;
	LibCell fin[4];
	bool partial_span = false;  // GameInfo starting_technology != 0 or ending_technology != 7 (draw_button_underlays)
	// Cell ids: 0..6 ages, 7 + 7 * cat + col techs, 35..39 the category column, 40..43 the final techs.
	static constexpr int kCells = 44;
	const LibCell& cell(int id) const {
		return id < 7 ? age[id] : id < 35 ? tech[(id - 7) / 7][(id - 7) % 7] : id < 40 ? cat[id - 35] : fin[id - 40];
	}
};

struct State {
	float world_w = 1, world_h = 1;  // world units
	// Fog levels for the viewer (0..3) per fog cell; empty = all visible.
	const std::vector<uint8_t>* fog = nullptr;
	int fog_xs = 0, fog_ys = 0;
	std::vector<Blip> blips;
	float view_corners[4] = {0, 0, 0, 0};  // the main view's screen corners (0,0) and (w,h) on z = 0: x0, y0, x1, y1
	bool has_territory = false;  // the "MINIMAP_TERRITORY" texture (owner border colours) is registered
	int territory_xs = 0, territory_ys = 0;
	bool idle_citizen = false;
	bool has_minimap_bg = false;           // the "MINIMAP_BG" texture is registered with the UiRenderer
	std::vector<Object> selection;
	std::vector<Option> options;
	Resources res;
	MiniLib minilib;
	Library library;
	// options_disabled @00817990 / @00806b50 for the selection (0 none, 1 assimilating, 2 / 3 stranded, 4 neutralised,
	// 5 needs a city) and its message: the card (or the library, which then draws as an empty card) shows only it.
	int disabled = 0;
	std::string disabled_msg;
	std::string caption;  // nation name and age
	int frame = 0;        // simulation frame (the clock: 900 frames per minute... 15 per second)
	int viewer = -1, viewer_tribe = -1;  // console->who and its leader's tribe (StatWin::on_spot_move)
	bool paused = false;
	int speed = 2;  // 0 very slow .. 3 very fast
	// The cannon button (IFaceMainBase::update_visibility): 0 hidden (single player or no cannon times), 1 disabled
	// (none left or one running), 2 enabled; cannon_left = the console leader's cannon times for the clock's
	// "  (CT: n)" (-1: cannon times off).
	int cannon = 0, cannon_left = -1;
	int graphic_tick = 0;  // 66 ms wall-clock ticks (blinks)
	// Scenario highlight (ScenarioData hilite_option / hilite_object, IFaceButton::on_redraw): a command-card button whose
	// option (plain option buttons) or object (train / research / build buttons) matches gets the rotating
	// BUTTONHIGHLIGHT circle (GraphicPieces::draw_highlight_circle) drawn by the HUD; `highlight_tex` is its UiRenderer id.
	bool highlight = false;
	int hilite_option = -1, hilite_object = -1;
	std::string highlight_tex;
	std::vector<Ping> pings;
	std::vector<AttackPhase> attack_phases;
	// Options::describe for a command-card button: fills the tip (the HUD has already put the option's NAME / DESC in).
	std::function<void(const Option&, Tip&)> describe;
	// OPTION_MOUSEOVER_OBJECT: the map object under the mouse (UI point), its tip and a stable id; false = none.
	std::function<bool(int, int, Tip&, int&)> object_tip;
	// Options::describe + Scene::set_help_type for a panel spot (option, index): title and help lines; false = none.
	std::function<bool(int, int, Tip&)> panel_tip;
	std::string ping_tex;  // the default ping's alpha mask (UiRenderer id), "" = squares only
	// StatWin (stat_mode 0, draw_normal_stats @7ebd20): the score lines, top first; empty = panel hidden.
	std::vector<StatLine> stats;
	// StatWin tabs 1..8 (StatWin::setup_entries @7ed7b0, on_redraw @7f0e70): the lines, top first; stat_mode the tab.
	std::vector<StatEntry> stat_entries;
	int stat_mode = 0;
};

// StatSpot: a stats panel line (StatWin::on_spot_*_click): option = spot kind (0 leader, 1 control group, 2 building
// type), index = its id, object = 1 for a right click.
enum class ActionKind { None, Option, GlobalOption, MinimapLook, MinimapOrder, SelectIndex, QueueItem, MiniLibToggle, MiniLibResearch, StatSpot, Consumed };
struct Action {
	ActionKind kind = ActionKind::None;
	int option = -1, object = -1, index = -1;
	float wx = 0, wy = 0;
};

class Hud {
public:
	void set_verbosity(int v) { verbosity_ = v; }
	int verbosity() const { return verbosity_; }
	void good_help(int good, Tip& tip, int stock, int rate) const;
	void type_help(const std::string& key, Tip& tip, int number = -1, int number1 = -1) const;
	// Scene::load_help_key for `key` (a "CATEGORY/NAME" key uses NAME) with $NUMBER0 / $NUMBER1 = numbers[0..1].
	bool help_key(const std::string& key, Tip& tip, const int* numbers) const;
	void set_hotkey_text(const std::string& s) const { hotkey_ = s; }
	bool init(const ron::GameFiles& files, const ron::IfaceLayout& layout, std::string& error);
	// Resolves every panel against a ui_w x ui_h screen (called by draw; call it before hit tests on resize).
	void layout(int ui_w, int ui_h);
	void draw(ron::backend::UiRenderer& ui, const State& s);

	// True if (x, y) (UI pixels) is over a HUD window that takes the mouse; map clicks there must not reach the map.
	bool captures(int x, int y) const;
	Action mouse_down(int x, int y, bool right, const State& s);
	Action mouse_drag(int x, int y, const State& s);
	Action mouse_up(int x, int y, bool right, const State& s);
	void mouse_move(int x, int y) { hover_x_ = x, hover_y_ = y; }
	// Test hook (--hover): hover at (x, y) with the tooltip delay already elapsed.
	void hover_now(int x, int y) { hover_x_ = x, hover_y_ = y, tip_slot_ = -2; }
	int bar_top() const { return base_.t; }
	// The resource panel's bottom edge (screen), MessageWin's anchor (resource panel height + 20).
	int resource_bottom() const { return res_win_.b; }
	// IFaceResources flags (bit 0 market, 1 resources, 2 infra), persisted by the app like player_profile.*_open.
	// IFaceMainBase::opened (OPTION_TOGGLE_IFACE_MAIN 317, the display button): false = the streamlined HUD.
	bool opened() const { return opened_; }
	void set_opened(bool o) { opened_ = o, ui_w_ = -1; }
	int res_flags() const { return res_flags_; }
	void set_res_flags(int f) { res_flags_ = f & 7, ui_w_ = -1; }  // forces layout() to resize the panel
	// IFaceMiniLibrary::minimized, persisted by the app like player_profile.mini_lib_open.
	bool mini_lib_open() const { return minilib_open_; }
	void set_mini_lib_open(bool b) { minilib_open_ = b; }
	// IFaceMain's rectangles by lower-case name (GraphicWinXML::find_rect after client_to_screen): every IFACERECT of
	// IFACEMAINBASE (left_window, mid_window, right_window, ...) plus "minimap" (the map) and the card slots
	// ("butt_XY"). For ScenarioFuncSet::get_iface_rect (get_button_*).
	std::vector<std::pair<std::string, ron::IfaceRect>> named_rects() const;
	// option_info: the OptionIndex whose ENGLISH_NAME matches (case-insensitive), -1 none (highlight_option).
	int option_index(const std::string& english_name) const;
	// The piece of IFACEMAINBASE named `name` (AnimNotice icons from TEX_ALERTS), invalid when absent.
	ron::IfacePiece base_piece(const std::string& name) const;

	// World <-> minimap (UI pixels), the closed form of WorldMap::init_camera (2:1 diamond, 45 degree yaw).
	bool minimap_to_world(int x, int y, const State& s, float& wx, float& wy) const;
	void world_to_minimap(float wx, float wy, const State& s, float& x, float& y) const;

private:
	struct OptionInfo {
		std::string tex_id, name, english, desc;
		int col = 0, row = 0;
	};
	void draw_bar(ron::backend::UiRenderer& ui, const State& s);
	void draw_display_button(ron::backend::UiRenderer& ui);
	void draw_top_strip(ron::backend::UiRenderer& ui, const State& s);
	void draw_resources(ron::backend::UiRenderer& ui, const State& s);
	void draw_minimap(ron::backend::UiRenderer& ui, const State& s);
	void draw_selected(ron::backend::UiRenderer& ui, const State& s);
	void draw_options(ron::backend::UiRenderer& ui, const State& s);
	void draw_tooltip(ron::backend::UiRenderer& ui, const State& s);
	void draw_stats(ron::backend::UiRenderer& ui, const State& s);
	void draw_stat_entries(ron::backend::UiRenderer& ui, const State& s);
	void draw_mini_library(ron::backend::UiRenderer& ui, const State& s);
	void draw_library(ron::backend::UiRenderer& ui, const State& s);
	void draw_disabled_message(ron::backend::UiRenderer& ui, const std::string& msg, const ron::IfaceRect& r);
	void draw_final_techs(ron::backend::UiRenderer& ui, const State& s);
	// The library cell id under (x, y) (UI pixels, Library::cell ids), -1 none; and a cell's screen rect.
	int library_cell_at(int x, int y, const State& s) const;
	ron::IfaceRect library_cell_rect(int id) const;
	// The progress sweep of a library / mini library button (on_button_redraw): done part tinted at alpha 0xBA, then
	// the bar piece at its edge.
	void draw_progress(ron::backend::UiRenderer& ui, const ron::IfaceRect& r, const ron::IfacePiece& bar, float p, uint32_t tint);
	// The mini library button under (x, y): 0..3 categories, 4 age, 5 toggle; -1 none.
	int minilib_button_at(int x, int y, const State& s) const;
	ron::IfaceRect minilib_button_rect(int id) const;
	void draw_icon_button(ron::backend::UiRenderer& ui, const std::string& tex_id, int col, int row, int tx, int ty, const ron::IfaceRect& r,
	                      int factor, bool small, bool orange = false);
	void draw_health(ron::backend::UiRenderer& ui, const ron::IfaceRect& r, int hp, int max_hp, bool small);
	void hdivider(ron::backend::UiRenderer& ui, int x, int y, int w, bool thick);
	void vdivider(ron::backend::UiRenderer& ui, int x, int y, int h, bool thick);
	int card_slot_at(int x, int y) const;
	int multi_index_at(int x, int y, const State& s) const;
	int queue_index_at(int x, int y, const State& s) const;

	const ron::IfaceLayout* layout_ = nullptr;
	const ron::XmlElement *base_el_ = nullptr, *res_el_ = nullptr, *sel_el_ = nullptr, *opt_el_ = nullptr, *mini_el_ = nullptr,
	                      *rm_el_ = nullptr, *btn_el_ = nullptr, *ml_el_ = nullptr, *lib_el_ = nullptr;
	std::vector<OptionInfo> option_info_;  // options.xml, by OptionIndex
	std::map<std::string, std::string> help_;  // help.xml ENTRY name -> STRING (BULLET = a new "• " line)
	// Scene::load_help_key @008bd7f0: key, key+MV, key+NV (verbosity 2); false when none exists.
	bool help_key(const std::string& key, Tip& tip) const;
	int verbosity_ = 2;
	mutable std::string hotkey_;  // $HOTKEYSTRING of the help being built
	// A help key for the HUD element under (x, y) (minimap, caps, bar buttons), "" none.
	std::string help_key_at(int x, int y) const;
	int ui_w_ = 0, ui_h_ = 0;
	// Screen rects (UI pixels).
	ron::IfaceRect base_, left_, mid_, right_, minimap_win_, map_, sel_win_, opt_win_, res_win_, display_btn_, cannon_btn_;
	ron::IfaceRect card_[5][4];
	std::vector<ron::IfaceRect> bar_buttons_;  // pause, advanced, ping, diplo, chat, stats (+ help, menu)
	// Resource panel rects (window space).
	bool opened_ = true;
	bool slots_shown_ = true;  // the left / right slots (streamlined: only while GroupData::show_interface)
	int res_flags_ = 2;  // bit 0 market open, bit 1 resources open, bit 2 infra open (market and infra collapsed)
	ron::IfaceRect market_rect_, resource_rect_, infra_rect_;
	int hover_x_ = -1, hover_y_ = -1;
	struct MinimapButton {
		ron::IfaceRect rect;
		ron::IfacePiece tex;
		int option;
	};
	std::vector<MinimapButton> minimap_buttons_;
	int minimap_button_at(int x, int y) const;
	int pressed_minimap_ = -1;
	bool minimap_drag_ = false;
	int pressed_slot_ = -1;
	// StatWin's Spot list, rebuilt each draw: tab 0 / 7 leader lines (kind 0, id = leader), tab 6 groups (1, group),
	// tab 5 upgrade lines (2, the current upgrade type). check_mouse_accept: the panel takes the mouse only there.
	struct StatSpot {
		ron::IfaceRect r;
		int kind = 0, id = -1;
	};
	std::vector<StatSpot> stat_spots_;
	// MouseOver spots of the panels (option, index), rebuilt each draw: STATX 176 (top strip caps 0 / 2, commerce cap
	// 1, infrastructure rows 3..8), GOOD 165 (resource rows), QUEUE 166 (queue buttons, index = slot, object = type),
	// UNIT_INFO 192 (stat cells).
	struct TipSpot {
		ron::IfaceRect r;
		int option = -1, index = -1, object = -1;
	};
	std::vector<TipSpot> tip_spots_;
	int stat_spot_at(int x, int y) const;
	int pressed_res_ = -1;
	bool minilib_open_ = true;
	ron::IfaceRect minilib_win_;  // IFACEMINILIBRARY (screen)
	int pressed_ml_ = -1;
	int pressed_lib_ = -1;  // IFaceResources button id held down (0..2 toggles, 3..8 sell, 9..14 buy)
	// The IFaceResources button under (x, y) (adjust_buttons @00819660 ids), -1 none.
	int res_button_at(int x, int y) const;
	ron::IfaceRect res_button_rect(int id) const;
	const ron::XmlElement* stat_el_ = nullptr;  // STATWIN
public:
	const std::vector<ron::IfacePiece>& icons() const { return icons_; }

private:
	std::vector<ron::IfacePiece> icons_;  // icon_texs.xml (#ICONn = icons_[n - 1])
	int tip_slot_ = -1, tip_since_ = 0;   // MouseOver: the hovered card slot and the graphic tick it started
};

// OptionIndex values (rise.pdb enum; re/analysis/types_ui.txt) used by the card.
enum : int {
	kOptBuild = 0, kOptBuildMilitary = 1, kOptBuildWonder = 2, kOptRepair = 3, kOptPatrol = 8, kOptMoveTo = 9, kOptAttackTo = 10,
	kOptDisband = 15, kOptStance = 17, kOptForm = 19, kOptHalt = 25, kOptGarrison = 26, kOptAlarmPeasant = 27,
	kOptBackToWork = 30, kOptEjectAll = 31, kOptAutoExplore = 33, kOptTrain = 47, kOptResearch = 48, kOptGather = 51,
	kOptAirstrike = 36, kOptAirPatrol = 37, kOptRecall = 46, kOptCancel = 67, kOptGuard = 6, kOptAdvance = 24, kOptAttackGround = 34, kOptTransport = 14, kOptDisembark = 32, kOptAlarm = 28, kOptAllClear = 29,
	kOptBuy = 57, kOptSell = 60,  // object = the good; Shift = x5 (500), Alt = all
	kOptToggleResources = 314, kOptToggleMarket = 315, kOptToggleInfra = 316,
	kOptToggleAdvanced = 128, kOptToggleIfaceMain = 317,
	kOptCannonTime = 154,  // OPTION_CANNON_TIME: the bar's cannon button (LAN games with cannon times)
	kOptDiplo = 163,  // OPTION_DIPLO: the bar's diplo button opens IFaceDiplo  // the bar's advanced_options button (player_profile.prefs bit 2)
};

}  // namespace hud
