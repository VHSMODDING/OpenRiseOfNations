// The scenario editor (ScenarioEditor, scenarioeditor.cpp / ifaceeditor*.cpp in the original; TopMenu "editor").
// The original runs the editor inside the game view: the game is loaded and frozen, IFACEEDITORMODES (interface.xml)
// is the row of mode buttons above a 198-pixel panel (IFACEEDITORMAIN) whose content follows the mode, and Save walks
// the live game into a .scx (ScenarioWrite). Here the same: the scenario is loaded as a game that never steps, with
// the fog off; the panel offers per mode:
// - Select: the normal selection; Delete removes the selected units / buildings (ScenarioEditor::delete_object).
// - Scenario: the file, where Save writes, the camera start (get / set: the current view).
// - Nation: per player its name, nation, colour and human / computer (change_tribe, change_team_color...).
// - Terrain: elevation brushes (raise, lower, flatten, smooth; adjust_elevation) with a size.
// - Units / Buildings: the player that owns what is placed and the type list; a click on the map places one
//   (add_unit / add_build: Objects::init_unit, a finished building through init_build_site + activate).
// - Map, Resources, Diplomacy and Edit Script answer that the port does not have them yet (Tools > Script Editor
//   edits scripts).
// Save writes the user's Scenarios folder (assets/scenario_write.hpp): the players, every unit and building of the
// game, the heights; the scenario's script (.bhs beside the .scx) is copied with it.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

#include "game.hpp"

#include "assets/scenario_write.hpp"
#include "assets/strings.hpp"
#include "savegame.hpp"
#include "sim/animals.hpp"
#include "sim/combat.hpp"
#include "sim/objects.hpp"
#include "sim/production.hpp"
#include "sim/rules_xml.hpp"
#include "sim/view.hpp"

namespace fs = std::filesystem;

namespace {
constexpr int kPanelH = 198, kModesH = 39;
const char* const kModeNames[10] = {"select", "scenario", "nation", "map", "terrain", "units", "buildings", "resources", "diplomacy", "triggers"};
// The team colours of the player slots (an approximation of colors.xml for the editor's swatches).
const uint32_t kSlotColors[10] = {0xFF2050E0, 0xFFE02020, 0xFFE0E020, 0xFF20B020, 0xFF20D0D0, 0xFFD040D0, 0xFFF08020, 0xFFE0E0E0, 0xFF808080, 0xFF604020};
enum Action {
	kNone = 0,
	kMode = 100,      // + mode
	kLoad = 200, kSave, kQuit,
	kPlayer = 300,    // + who
	kTypeBase = 1000, // + list index
	kTypeUp = 400, kTypeDown, kTool = 500,  // + tool
	kBrushDown = 520, kBrushUp,
	kNationPrev = 600, kNationNext = 620, kColorBtn = 640, kHuman = 660, kRename = 680,  // + row
	kDelete = 700, kCamGet, kCamSet, kSaveAs,
};
}  // namespace

bool MapRenderer::startEditor(const std::string& path, std::string* error) {
	if (!_game) {
		if (error) *error = "no game";
		return false;
	}
	_editor = true;
	_edFile = path;
	std::string abs = path;
	if (_files && !_files->resolve(path).empty()) abs = _files->resolve(path);
	_edOriginal = ron::read_file(abs);
	try {
		_edScen = ron::parse_scenario(_edOriginal);
	} catch (const std::exception& e) {
		if (error) *error = e.what();
		return false;
	}
	_edAbs = abs;
	_fogOn = false;
	_paused = true;
	_edMode = 0, _edPlayer = 0, _edType = -1, _edTop = 0, _edTool = 0, _edBrush = 2;
	_edStatus = "Editing " + fs::path(abs).filename().string();
	_edModesXml = _layout ? _layout->find("IFACEEDITORMODES") : nullptr;
	// Snapshot / test hooks: open a mode, save at once.
	if (const char* m = std::getenv("RON_EDITOR_MODE")) editorAction(kMode + std::clamp(std::atoi(m), 0, 9));
	if (const char* tn = std::getenv("RON_EDITOR_TYPE"))
		for (int t : _edTypes)
			if (ron::sim::to_utf8(_game->rules->types[size_t(t)].type_name) == tn) _edType = t;
	if (const char* out = std::getenv("RON_EDITOR_SAVE"); out && *out) {
		std::string err;
		if (saveScenarioAs(out, &err)) std::printf("editor: saved %s\n", out);
		else std::fprintf(stderr, "editor: save failed: %s\n", err.c_str());
	}
	return true;
}

// The type lists of the Units / Buildings modes: every loaded type with a name in [kUnits, kEndUnits) (and the gaia
// animals) or [kBuilds, kEndBuilds), sorted by name.
void MapRenderer::editorTypes() {
	namespace sim = ron::sim;
	_edTypes.clear();
	if (!_game || !_game->rules) return;
	const bool units = _edMode == 5;
	const int lo = units ? sim::kUnits : sim::kBuilds, hi = units ? sim::kEndGaia : sim::kEndBuilds;
	for (int t = lo; t < hi && t < int(_game->rules->types.size()); t++) {
		const sim::Type& ty = _game->rules->types[size_t(t)];
		if (!ty.loaded || ty.type_name.empty()) continue;
		_edTypes.push_back(t);
	}
	std::sort(_edTypes.begin(), _edTypes.end(), [this](int a, int b) {
		return ron::sim::to_utf8(_game->rules->types[size_t(a)].name) < ron::sim::to_utf8(_game->rules->types[size_t(b)].name);
	});
}

void MapRenderer::editorRefresh() {
	_curView = ron::sim::make_view(*_game);
	_prevView = _curView;
	indexPrevView();
	syncSimBuildings();
}

std::string MapRenderer::editorTypeName(int t) const {
	if (!_game || t < 0 || t >= int(_game->rules->types.size())) return {};
	const auto& ty = _game->rules->types[size_t(t)];
	return ron::sim::to_utf8(ty.name.empty() ? ty.type_name : ty.name);
}

// ---------------------------------------------------------------- drawing

void MapRenderer::drawEditor() {
	_edButtons.clear();
	const int W = _uiW, H = _uiH;
	const int panelT = H - kPanelH, modesT = panelT - kModesH;
	auto button = [&](const ron::IfaceRect& r, const std::string& title, int action, bool on = false, uint32_t tint = 0) {
		_edButtons.push_back({r, action});
		const bool hover = r.contains(int(_mouse.x), int(_mouse.y));
		const uint32_t fill = on ? 0xFF3050A0 : hover ? 0xFF4A5A80 : 0xFF2A3350;
		_ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), fill);
		_ui.frame(float(r.l), float(r.t), float(r.w()), float(r.h()), 0xFF8090B0);
		if (tint) _ui.fill(float(r.l + 3), float(r.t + 3), 10, float(r.h() - 6), tint);
		_ui.next_layer();
		ron::IfaceRect tr = r;
		if (tint) tr.l += 12;
		_ui.text_centered(_ui.font(11, -1), title, tr, 0xFFFFFFFF, 0xFF000000);
		_ui.next_layer();
	};
	_ui.next_window();
	// IFACEEDITORMODES: the mode buttons and Load / Save / Quit.
	_ui.fill(0, float(modesT), float(W), float(kModesH), 0xE0101820);
	_ui.next_layer();
	if (_edModesXml) {
		for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*_edModesXml, W, kModesH)) {
			if (!ron::iface_tag_is(*l.el, "BUTTON")) continue;
			const std::string n = ron::iface_attr(*l.el, "name");
			std::string title = ron::iface_attr(*l.el, "title");
			const std::string tr = locStrings().lookup_any(title);
			if (!tr.empty()) title = tr;
			int action = kNone;
			for (int m = 0; m < 10; m++)
				if (n == kModeNames[m]) action = kMode + m;
			if (n == "load") action = kLoad;
			if (n == "save") action = kSave;
			if (n == "quit") action = kQuit;
			// IFaceEditorModes: large_button_0..2 as an expander (row 0 normal, row 1 the current mode, 2 pixels down-right).
			const ron::IfaceRect r = l.rect.offset(0, modesT);
			ron::IfacePiece p[3] = {ron::iface_find_piece(*_edModesXml, "large_button_0"), ron::iface_find_piece(*_edModesXml, "large_button_1"),
			                        ron::iface_find_piece(*_edModesXml, "large_button_2")};
			const bool on = action == kMode + _edMode, hover = r.contains(int(_mouse.x), int(_mouse.y));
			if (!p[1].valid()) {
				button(r, title, action, on);
				continue;
			}
			_edButtons.push_back({r, action});
			const int state = on ? 1 : 0;  // two rows in wrapper_pieces_02: blue, then dark (pressed / current)
			(void)hover;
			for (ron::IfacePiece& q : p) q.top += (q.height + 1) * state;
			_ui.expander(p[0], p[1], p[2], r);
			_ui.next_layer();
			_ui.text_centered(_ui.font(12, -1), title, on ? r.offset(2, 2) : r, 0xFFFFFFFF, 0xFF000000);
			_ui.next_layer();
		}
	}
	// IFACEEDITORMAIN: the panel.
	_ui.fill(0, float(panelT), float(W), float(kPanelH), 0xF0182030);
	_ui.next_layer();
	_ui.frame(0, float(panelT), float(W), float(kPanelH), 0xFF6070A0);
	_ui.next_layer();
	const int f12 = _ui.font(12, -1), f11 = _ui.font(11, -1);
	const int x0 = 10, y0 = panelT + 8;
	auto label = [&](const std::string& t, int x, int y, uint32_t c = 0xFFFFFFFF) { _ui.text(f11, t, float(x), float(y), c, 0xFF000000); };
	_ui.text(f12, _edStatus, float(x0), float(modesT - 20), 0xFFFFE080, 0xFF000000);
	const auto& players = _edScen.players;
	auto playerName = [&](int who) {
		for (const auto& p : players)
			if (p.who == who) return p.name.empty() ? strf("Player %d", who + 1) : p.name;
		return strf("Player %d", who + 1);
	};
	switch (_edMode) {
		case 0: {  // Select
			label("Click a unit or building (drag a box for several). Delete removes the selection.", x0, y0);
			std::string sel;
			int n = 0;
			for (const auto& [who, o] : _selected) {
				if (const auto* u = _game->unit(who, o)) {
					if (n++ < 8) sel += editorTypeName(u->type) + " (" + playerName(who) + ")  ";
				}
			}
			for (const auto& [who, o] : _selectedBuilds) {
				if (const auto* b = _game->build(who, o)) {
					if (n++ < 8) sel += editorTypeName(b->type) + " (" + playerName(who) + ")  ";
				}
			}
			label(n ? strf("%d selected: ", n) + sel : std::string("Nothing selected."), x0, y0 + 24, 0xFFC0D0FF);
			button({x0, x0 + 120, y0 + 50, y0 + 74}, "Delete", kDelete);
			break;
		}
		case 1: {  // Scenario
			label("Scenario: " + _edAbs, x0, y0);
			label("Save writes: " + savegame::user_folder("Scenarios") + "/<name>.scx (with its script, if any)", x0, y0 + 20);
			label(strf("Map: %d x %d tiles, tileset %s, %d players", _edScen.terrain.xs, _edScen.terrain.ys, _edScen.terrain.tileset.c_str(),
			           int(_edScen.players.size())),
			      x0, y0 + 40);
			label("Start camera:", x0, y0 + 70);
			button({x0 + 100, x0 + 160, y0 + 66, y0 + 86}, "get", kCamGet);
			button({x0 + 165, x0 + 225, y0 + 66, y0 + 86}, "set", kCamSet);
			button({x0, x0 + 160, y0 + 100, y0 + 126}, "Save As...", kSaveAs);
			break;
		}
		case 2: {  // Nation
			const auto& tribes = _game->rules->tribes;
			int row = 0;
			for (size_t i = 0; i < players.size() && row < 8; i++) {
				const auto& p = players[i];
				if (p.who < 0 || p.who >= 8) continue;
				const int col = row / 4, rr = row % 4;
				const int x = x0 + col * 560, y = y0 + rr * 40;
				label(playerName(p.who), x, y + 4);
				button({x + 150, x + 180, y, y + 22}, "<", kNationPrev + row);
				const std::string tn = p.tribe >= 0 && p.tribe < int(tribes.size()) ? ron::sim::to_utf8(tribes[size_t(p.tribe)].name) : "?";
				label(tn, x + 186, y + 4, 0xFFC0D0FF);
				button({x + 300, x + 330, y, y + 22}, ">", kNationNext + row);
				button({x + 336, x + 406, y, y + 22}, strf("Color %d", p.color + 1), kColorBtn + row, false, kSlotColors[std::clamp(p.color, 0, 9)]);
				button({x + 410, x + 480, y, y + 22}, p.is_human ? "Human" : "Computer", kHuman + row);
				button({x + 484, x + 550, y, y + 22}, "Rename", kRename + row);
				row++;
			}
			break;
		}
		case 4: {  // Terrain
			static const char* const kTools[4] = {"Raise", "Lower", "Flatten", "Smooth"};
			label("Elevation: click or drag on the map.", x0, y0);
			for (int t = 0; t < 4; t++) button({x0 + t * 110, x0 + t * 110 + 100, y0 + 24, y0 + 50}, kTools[t], kTool + t, _edTool == t);
			label(strf("Brush size: %d", _edBrush), x0, y0 + 66);
			button({x0 + 110, x0 + 140, y0 + 62, y0 + 84}, "-", kBrushDown);
			button({x0 + 145, x0 + 175, y0 + 62, y0 + 84}, "+", kBrushUp);
			break;
		}
		case 5:
		case 6: {  // Units / Buildings
			for (int who = 0; who < ron::sim::kNumLeaders; who++) {
				const bool used = who == ron::sim::kGaiaWho || std::any_of(players.begin(), players.end(), [&](const auto& p) { return p.who == who; });
				if (!used) continue;
				const int row = std::min(who, 8);
				const ron::IfaceRect r{x0, x0 + 150, y0 + row * 20, y0 + row * 20 + 18};
				button(r, who == ron::sim::kGaiaWho ? std::string("Gaia") : playerName(who), kPlayer + who, _edPlayer == who, kSlotColors[who]);
			}
			const int gx = x0 + 170, cw = 160, ch = 22;
			const int cols = std::max(1, (W - gx - 50) / cw), rows = std::max(1, (kPanelH - 36) / ch);
			const int per = cols * rows;
			_edTop = std::clamp(_edTop, 0, std::max(0, int(_edTypes.size()) - per));
			for (int i = 0; i < per && _edTop + i < int(_edTypes.size()); i++) {
				const int t = _edTypes[size_t(_edTop + i)];
				const ron::IfaceRect r{gx + (i / rows) * cw, gx + (i / rows) * cw + cw - 4, y0 + (i % rows) * ch, y0 + (i % rows) * ch + ch - 2};
				// Several types share a name (the ages' and nations' versions): those show their TYPENAME.
				std::string name = editorTypeName(t);
				const int k = _edTop + i;
				const bool dup = (k > 0 && editorTypeName(_edTypes[size_t(k - 1)]) == name) ||
				                 (k + 1 < int(_edTypes.size()) && editorTypeName(_edTypes[size_t(k + 1)]) == name);
				if (dup) name = ron::sim::to_utf8(_game->rules->types[size_t(t)].type_name);
				button(r, name, kTypeBase + k, t == _edType);
			}
			button({W - 40, W - 10, y0, y0 + 40}, "^", kTypeUp);
			button({W - 40, W - 10, y0 + 46, y0 + 86}, "v", kTypeDown);
			if (_edType >= 0) label("Placing " + editorTypeName(_edType) + " for " + (_edPlayer == ron::sim::kGaiaWho ? std::string("Gaia") : playerName(_edPlayer)) + ": click on the map, right click to stop.", gx, H - 40, 0xFFC0FFC0);
			break;
		}
		default:
			label(_edMode == 9 ? "Scenario scripts are edited with Tools & Extras > Script Editor (the .bhs beside the .scx)."
			                   : "This part of the scenario editor is not in OpenRiseOfNations yet.",
			      x0, y0);
			break;
	}
}

// ---------------------------------------------------------------- input

bool MapRenderer::editorMouseDown(Pt p, bool right, uint32_t m) {
	(void)m;
	const int panelT = _uiH - kPanelH, modesT = panelT - kModesH;
	if (p.y >= modesT) {
		if (!right)
			for (const auto& [r, a] : _edButtons)
				if (r.contains(int(p.x), int(p.y))) {
					editorAction(a);
					break;
				}
		return true;
	}
	if (right) {  // stop placing; no orders in the editor
		_edType = -1;
		return true;
	}
	const simd_float2 g = groundAt(toDrawable(p));
	if (_edMode == 4) {
		_edPainting = true;
		editorPaint(g);
		return true;
	}
	if ((_edMode == 5 || _edMode == 6) && _edType >= 0) {
		editorPlace(g);
		return true;
	}
	return false;  // Select: the normal selection
}

void MapRenderer::editorMouseDragged(Pt p) {
	if (_edPainting && _edMode == 4 && p.y < _uiH - kPanelH - kModesH) editorPaint(groundAt(toDrawable(p)));
}

void MapRenderer::editorMouseUp(Pt) { _edPainting = false; }

bool MapRenderer::editorKey(const KeyEvent& e) {
	const uint32_t c = e.ch;
	if (c == 127 || c == NSDeleteFunctionKey) {
		editorAction(kDelete);
		return true;
	}
	if (e.keyCode == 53 || c == 27) {
		_edType = -1;
		return true;
	}
	if (modKey(e.modifierFlags) && c == 's') {
		editorAction(kSaveAs);
		return true;
	}
	// Camera keys (arrows, zoom) go through; the game's hotkeys do not.
	const bool camera = c == NSUpArrowFunctionKey || c == NSDownArrowFunctionKey || c == NSLeftArrowFunctionKey || c == NSRightArrowFunctionKey ||
	                    c == '-' || c == '=' || c == '+' || c == NSPageUpFunctionKey || c == NSPageDownFunctionKey;
	return !camera;
}

bool MapRenderer::modKey(uint32_t m) { return (m & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0; }

void MapRenderer::editorAction(int a) {
	namespace sim = ron::sim;
	if (a >= kMode && a < kMode + 10) {
		_edMode = a - kMode;
		_edType = -1, _edTop = 0;
		if (_edMode == 5 || _edMode == 6) editorTypes();
		return;
	}
	if (a >= kTypeBase) {
		const int i = a - kTypeBase;
		if (i >= 0 && i < int(_edTypes.size())) _edType = _edTypes[size_t(i)] == _edType ? -1 : _edTypes[size_t(i)];
		return;
	}
	if (a >= kTool && a < kTool + 4) {
		_edTool = a - kTool;
		return;
	}
	if (a >= kPlayer && a < kPlayer + 10) {
		_edPlayer = a - kPlayer;
		return;
	}
	auto rowPlayer = [&](int row) -> ron::ScenarioPlayer* {
		int r = 0;
		for (auto& p : _edScen.players) {
			if (p.who < 0 || p.who >= 8) continue;
			if (r++ == row) return &p;
		}
		return nullptr;
	};
	if (a >= kNationPrev && a < kRename + 20) {
		const int base = a >= kRename ? kRename : a >= kHuman ? kHuman : a >= kColorBtn ? kColorBtn : a >= kNationNext ? kNationNext : kNationPrev;
		ron::ScenarioPlayer* p = rowPlayer(a - base);
		if (!p) return;
		const int nt = int(_game->rules->tribes.size());
		if (base == kNationPrev || base == kNationNext) {
			p->tribe = (p->tribe + (base == kNationNext ? 1 : nt - 1)) % std::max(1, nt);
			_game->leaders[size_t(p->who)].tribe = p->tribe;
			_edStatus = "Nation changed (the units keep their look until the scenario is reloaded).";
		} else if (base == kColorBtn) {
			p->color = (p->color + 1) % 9;
			_game->leaders[size_t(p->who)].color = p->color;
			editorRefresh();
		} else if (base == kHuman) {
			p->is_human = p->is_human ? 0 : 4;
		} else if (base == kRename) {
			const int who = p->who;
			_edAsk = [this, who](const std::string& v) {
				for (auto& q : _edScen.players)
					if (q.who == who && !v.empty()) q.name = v, _game->leaders[size_t(who)].name = v;
			};
			_edAskTitle = "Name of " + p->name + ":";
			_edAskValue = p->name;
			if (host) host->text_input(true);
		}
		return;
	}
	switch (a) {
		case kTypeUp: _edTop = std::max(0, _edTop - 7); return;
		case kTypeDown: _edTop += 7; return;
		case kBrushDown: _edBrush = std::max(1, _edBrush - 1); return;
		case kBrushUp: _edBrush = std::min(8, _edBrush + 1); return;
		case kQuit:
			if (onExit) onExit(false);
			return;
		case kLoad:
			prefs::set("MenuScreen", "editor");
			if (onExit) onExit(false);
			return;
		case kCamGet:
			lookAtX_y(float(_edScen.camera_x[0] >= 0 ? _edScen.camera_x[0] : _lookAt.x), float(_edScen.camera_y[0] >= 0 ? _edScen.camera_y[0] : _lookAt.y));
			return;
		case kCamSet:
			_edScen.camera_x.fill(int32_t(_lookAt.x)), _edScen.camera_y.fill(int32_t(_lookAt.y));
			_edStatus = "Start camera set (kept in this session; the header is copied unchanged).";
			return;
		case kDelete: {
			int n = 0;
			for (const auto& [who, o] : _selected)
				if (sim::Unit* u = _game->unit(who, o); u && u->alive()) sim::object_die(*_game, *u, 0, -1, 0.0f), n++;
			for (const auto& [who, o] : _selectedBuilds)
				if (sim::Build* b = _game->build(who, o); b && b->alive()) sim::object_die(*_game, *b, 0, -1, 0.0f), n++;
			_selected.clear(), _selectedBuilds.clear();
			editorRefresh();
			_edStatus = strf("%d object(s) removed", n);
			return;
		}
		case kSave:
		case kSaveAs: {
			std::string base = fs::path(_edAbs).stem().string();
			_edAsk = [this](const std::string& v) {
				if (v.empty()) return;
				std::string n = v;
				if (fs::path(n).extension() != ".scx") n += ".scx";
				const std::string path = (fs::path(savegame::user_folder("Scenarios")) / fs::path(n).filename()).string();
				std::string err;
				if (saveScenarioAs(path, &err)) _edStatus = "Saved " + path;
				else _edStatus = "Save failed: " + err;
			};
			_edAskTitle = "Save the scenario as:";
			_edAskValue = base;
			if (host) host->text_input(true);
			return;
		}
		default: return;
	}
}

// add_unit / add_build: the type for the chosen player at the ground point (buildings snap to their grid in
// init_build_site; a refused spot leaves nothing).
void MapRenderer::editorPlace(simd_float2 g) {
	namespace sim = ron::sim;
	const int who = _edPlayer, t = _edType;
	if (!_game || t < 0) return;
	if (who != sim::kGaiaWho && !(_game->leaders[size_t(who)].flags & sim::leaderflag::kValid)) {
		_edStatus = "That player is not in the scenario.";
		return;
	}
	int32_t o = -1;
	if (_edMode == 5) o = sim::init_unit(*_game, who, t, int32_t(g.x), int32_t(g.y));
	else {
		o = sim::init_build_site(*_game, who, t, int32_t(g.x), int32_t(g.y), false, -1);
		if (o >= 0) sim::build_activate_full(*_game, *_game->build(who, o), false, false, false);
	}
	_edStatus = o >= 0 ? editorTypeName(t) + " placed" : "Cannot place " + editorTypeName(t) + " there.";
	editorRefresh();
}

// adjust_elevation: the vertices within the brush (in tcoords) raised / lowered by 48, flattened to the centre's
// height, or smoothed toward their neighbours' mean; the map edge and water keep their heights.
void MapRenderer::editorPaint(simd_float2 g) {
	if (!_game) return;
	auto& H = _game->heights;
	if (H.vxs <= 0) return;
	const int cx = int(std::lround(g.x / 192.0f)), cy = int(std::lround(g.y / 192.0f));
	const int r = _edBrush * 2;
	if (cx < 0 || cy < 0 || cx >= H.vxs || cy >= H.vys) return;
	const float centre = H.at(cx, cy);
	const std::vector<float> before = H.h;
	for (int y = std::max(1, cy - r); y <= std::min(H.vys - 2, cy + r); y++) {
		for (int x = std::max(1, cx - r); x <= std::min(H.vxs - 2, cx + r); x++) {
			const float d = std::sqrt(float((x - cx) * (x - cx) + (y - cy) * (y - cy)));
			if (d > float(r)) continue;
			const float w = 1.0f - d / float(r + 1);
			float& v = H.h[size_t(y) * size_t(H.vxs) + size_t(x)];
			switch (_edTool) {
				case 0: v += 48.0f * w; break;
				case 1: v = std::max(-200.0f, v - 48.0f * w); break;
				case 2: v += (centre - v) * w; break;
				case 3: {
					const auto at = [&](int xx, int yy) { return before[size_t(yy) * size_t(H.vxs) + size_t(xx)]; };
					const float mean = (at(x - 1, y) + at(x + 1, y) + at(x, y - 1) + at(x, y + 1)) / 4.0f;
					v += (mean - v) * w;
					break;
				}
			}
		}
	}
	_game->heights_changes++;
	refreshTerrainHeights();
}

// ScenarioWrite: the scenario as the game now stands.
bool MapRenderer::saveScenarioAs(const std::string& path, std::string* error) {
	namespace sim = ron::sim;
	if (!_game) return false;
	ron::ScenarioSave s;
	s.players = _edScen.players;
	s.goods = _edScen.goods, s.items = _edScen.items;
	auto tname = [&](int t) { return ron::sim::to_utf8(_game->rules->types[size_t(t)].type_name); };
	for (int who = 0; who < sim::kNumLeaders; who++) {
		const auto& objs = _game->objects[size_t(who)];
		for (int32_t i = 0; i < objs.unit_mark; i++) {
			const sim::Unit* u = _game->unit(who, i);
			if (!u || !u->alive() || u->type < 0) continue;
			// Farm animals (their pen's) and herd animals (their good's) are made again when the scenario loads.
			if (u->animal_ox >= 0) continue;
			if (who == sim::kHerdWho && u->doober >= 0 && size_t(u->doober) < _game->herds.size() && _game->herds[size_t(u->doober)].type == u->type) continue;
			ron::ScenarioUnit su;
			su.who = who, su.o = i, su.type = tname(u->type), su.cx = u->x, su.cy = u->y, su.angle = u->angle, su.dest_angle = u->dest_angle;
			su.stance = u->stance, su.form = u->form, su.damage = u->damage, su.tolerance = u->tolerance, su.mana_burn = u->mana_burn;
			su.o_up = u->o_up, su.o_down = u->o_down;
			if (u->unit_masks & sim::umask::kAiOff) su.masks |= 1;
			if (u->unit_masks & sim::umask::kDecoy) su.masks |= 2;
			if (u->unit_masks & sim::umask::kUnderCover) su.masks |= 4;
			if (u->unit_masks & sim::umask::kPacked) su.masks |= 0x10;
			if (!u->on_map()) su.inside = u->inside_up, su.inside_who = u->inside_up_who;  // garrisoned / carried
			s.units.push_back(su);
		}
		for (int32_t i = sim::kBuildBase; i < objs.build_mark; i++) {
			const sim::Build* b = _game->build(who, i);
			if (!b || !b->alive() || b->type < 0) continue;
			ron::ScenarioBuilding sb;
			sb.who = who, sb.o = i, sb.damage = b->damage, sb.type = tname(b->type), sb.cx = b->x, sb.cy = b->y;
			sb.active = (b->flags & sim::objflag::kActive) != 0;
			sb.city = (b->flags & sim::objflag::kCity) != 0;
			sb.gather_x = -1, sb.gather_y = -1;
			if (sb.city && who < 8 && b->city >= 0 && b->city < int(_game->cities[size_t(who)].size())) {
				const sim::City& c = _game->cities[size_t(who)][size_t(b->city)];
				sb.city_name = c.name;
				sb.city_flags = (c.city_flags & sim::cityflag::kCapital ? 1u : 0u) | (c.city_flags & sim::cityflag::kOriginalCapital ? 2u : 0u);
				sb.founder = c.founder;
			}
			s.buildings.push_back(sb);
		}
	}
	// Cities first (chunk 7 is read before chunk 5).
	std::stable_partition(s.buildings.begin(), s.buildings.end(), [](const ron::ScenarioBuilding& b) { return b.city; });
	s.heights = &_game->heights.h;
	try {
		const ron::Bytes out = ron::write_scenario(_edOriginal, s);
		std::error_code ec;
		fs::create_directories(fs::path(path).parent_path(), ec);
		FILE* f = std::fopen(path.c_str(), "wb");
		if (!f) {
			if (error) *error = "cannot write " + path;
			return false;
		}
		std::fwrite(out.data(), 1, out.size(), f);
		std::fclose(f);
	} catch (const std::exception& e) {
		if (error) *error = e.what();
		return false;
	}
	// The scenario script beside it (Setup::build_game looks for <name>.bhs next to the .scx).
	if (_edScen.scenario_flags & 1) {
		fs::path src = fs::path(_edAbs).replace_extension(".bhs");
		std::error_code ec;
		if (!fs::exists(src, ec) && _files) src = _files->resolve(fs::path(_edFile).replace_extension(".bhs").string());
		const fs::path dst = fs::path(path).replace_extension(".bhs");
		if (!src.empty() && fs::exists(src, ec) && !fs::equivalent(src, dst, ec)) fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
	}
	return true;
}

// The editor's text prompt (rename, save as), drawn over the panel.
void MapRenderer::drawEditorAsk() {
	if (!_edAsk) return;
	const int W = _uiW, H = _uiH;
	const ron::IfaceRect P{W / 2 - 260, W / 2 + 260, H / 2 - 60, H / 2 + 60};
	_ui.next_window();
	_ui.fill(float(P.l), float(P.t), float(P.w()), float(P.h()), 0xF0202840);
	_ui.next_layer();
	_ui.frame(float(P.l), float(P.t), float(P.w()), float(P.h()), 0xFF8090C0);
	_ui.text(_ui.font(14, -1), _edAskTitle, float(P.l + 14), float(P.t + 12), 0xFFFFFFFF, 0xFF000000);
	_ui.fill(float(P.l + 14), float(P.t + 44), float(P.w() - 28), 28, 0xFFF0F0F0);
	_ui.next_layer();
	_ui.text(_ui.font(14, -1), _edAskValue + "_", float(P.l + 20), float(P.t + 49), 0xFF000000);
	_ui.text(_ui.font(11, -1), "Return: OK    Escape: cancel", float(P.l + 14), float(P.b - 22), 0xFFC0C0C0);
}

bool MapRenderer::editorAskKey(const KeyEvent& e) {
	if (!_edAsk) return false;
	const uint32_t c = e.ch;
	if (c == '\r' || c == 3) {
		auto f = _edAsk;
		_edAsk = nullptr;
		if (host) host->text_input(false);
		f(_edAskValue);
	} else if (e.keyCode == 53 || c == 27) {
		_edAsk = nullptr;
		if (host) host->text_input(false);
	} else if ((c == 127 || c == 8) && !_edAskValue.empty()) {
		size_t k = _edAskValue.size() - 1;
		while (k > 0 && (static_cast<unsigned char>(_edAskValue[k]) & 0xC0) == 0x80) k--;
		_edAskValue.erase(k);
	}
	return true;
}
