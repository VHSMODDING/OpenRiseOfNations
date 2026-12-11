// The game statistics screen (AchieveWin, interface.xml ACHIEVEWIN 1024 x 768, achievewin.cpp; re/decomp/achieve),
// shown as _gameMenu 5. AchieveWin::exec @7f6ea0 opens it on the Game tab; Enter / Esc / Close
// (on_key_click @7fa2f0, on_button_clicked @7f9ca0) close it. on_redraw @7fa360: the "back" picture, the main
// border, the "tiny" border around data_rect with a dark fill inside, the misc tiles / points / stretch sprite, the
// blue_bar expander, the ribbon behind the title ("Game Stats: ..." 0x578 + 0x14 * tab, font 20), the
// button_border expander and the blue_background_bar strip.
// Tabs (on_button_redraw @7f9e40): 7 chart tabs (chart_tab_*) and 6 graph tabs (graph_tab_*), one row in front at
// top_row and the other 27 px lower (switch_button_rows @7f2710: the row of the clicked tab comes to the front);
// the current tab uses *_base, 22 px taller; text font 12, white, no shadow.
// Chart pane (AchieveChartPane, ACHIEVEWINCHART): tab 0 draw_game_info @7f3ce0, tabs 1-6 a grid
// (on_redraw @7f6ff0): one column per CATEGORY of achieve_chart_N (headers wrapped, centred above the grid), one row
// per player in sort_players order @7f1fc0 (the local player, the humans, the computers; grouped by team in team
// games): draw_player_info @7f3780 then the values of set_chart_data @7f2c40, the best of each column marked with
// best_in_show in the team's neon colour. Awards: winner #ICON48 (won, not by defeat type 8), MVP #ICON47.
// Graph pane: graph.cpp part below (AchieveGraphPane).
#include "game.hpp"

#include "assets/strings.hpp"
#include "sim/ai.hpp"
#include "sim/objects.hpp"
#include "sim/production.hpp"

namespace {

const ron::XmlElement* top_window(const ron::IfaceLayout& layout, const char* tag) {
	for (const ron::XmlElement& c : layout.root().children) {
		if (ron::iface_tag_is(c, tag)) return &c;
	}
	return nullptr;
}

constexpr uint8_t kNeon[9][3] = {{255, 0, 0},   {70, 100, 255}, {188, 0, 250},   {0, 255, 0},  {255, 255, 0},
                                 {0, 255, 255}, {255, 255, 255}, {255, 128, 0}, {255, 255, 255}};
constexpr uint8_t kIface[9][3] = {{200, 30, 30},  {40, 70, 220},  {150, 20, 200},   {20, 170, 40}, {220, 210, 30},
                                  {20, 200, 200}, {200, 200, 200}, {230, 120, 20}, {200, 200, 200}};

uint32_t neon(int color) {
	const int c = std::clamp(color, 0, 8);
	return 0xFF000000u | uint32_t(kNeon[c][0]) << 16 | uint32_t(kNeon[c][1]) << 8 | kNeon[c][2];
}

std::string clock_text(int secs, bool short_form) {
	char b[32];
	if (short_form) std::snprintf(b, sizeof b, "%d:%02d", secs / 60, secs % 60);  // say_short_timer
	else std::snprintf(b, sizeof b, "%d:%02d:%02d", secs / 3600, (secs / 60) % 60, secs % 60);
	return b;
}

bool at_start(const ron::sim::Leader& L, int32_t t) { return (L.tech_at_start[size_t(t >> 3)] >> (t & 7)) & 1; }

}  // namespace

// AchieveWin::exec: the Game tab, chart row in front.
void MapRenderer::openAchieve(int back) {
	if (!_uiReady || !_layout || !top_window(*_layout, "ACHIEVEWIN")) return;
	_achBack = back;
	_achTab = 0;
	_gameMenu = 5;
	_gmHover = -1, _gmPress = -1;
	_pressing = _boxing = _hudPress = _rightPress = false;
	if (_sviewOn) _sview.play_global("ACHIEVEMENTS_BUTTON", scriptCallbacks());
}

std::vector<MapRenderer::GmItem> MapRenderer::achieveItems() {
	std::vector<GmItem> v;
	const ron::XmlElement* w = _layout ? top_window(*_layout, "ACHIEVEWIN") : nullptr;
	if (!w) return v;
	const ron::StringTables& L = locStrings();
	static const char* const tabs[13] = {"tab_chart_game", "tab_chart_score", "tab_chart_military", "tab_chart_econ",
	                                     "tab_chart_research", "tab_chart_glory", "tab_chart_speed", "tab_graph_score",
	                                     "tab_graph_military", "tab_graph_territory", "tab_graph_resources",
	                                     "tab_graph_tech", "tab_graph_timeline"};
	auto title = [&](const std::string& name) {
		std::string t;
		ron::for_each_element(*w, "BUTTON", [&](const ron::XmlElement& e) {
			if (ron::iface_attr(e, "name") == name) t = ron::iface_attr(e, "title");
		});
		const std::string s = L.lookup_any(t);
		return s.empty() ? t : s;
	};
	for (int i = 0; i < 13; i++) v.push_back({100 + i, title(tabs[i])});
	v.push_back({113, title("close")});
	if (_achTab >= 7)  // the graph legend: 114 + the player
		for (int w : achievePlayers()) v.push_back({114 + w, _game ? _game->leaders[size_t(w)].name : std::string()});
	return v;
}

// AchieveWin::sort_players: the local player, then the humans, then the computers (team games: team by team, the
// local player's team first, then the teams with humans).
std::vector<int> MapRenderer::achievePlayers() {
	namespace sim = ron::sim;
	std::vector<int> out;
	if (!_game) return out;
	const sim::Game& g = *_game;
	const int me = localPlayer();
	auto group = [&](const std::vector<int>& who) {
		std::vector<int> v, h, c;
		for (int i : who) {
			if (i == me) v.push_back(i);
			else if (g.leaders[size_t(i)].flags & sim::leaderflag::kHuman) h.push_back(i);
			else c.push_back(i);
		}
		v.insert(v.end(), h.begin(), h.end());
		v.insert(v.end(), c.begin(), c.end());
		return v;
	};
	std::vector<int> all;
	for (int i = 0; i < 8; i++)
		if (g.leaders[size_t(i)].flags & sim::leaderflag::kValid) all.push_back(i);
	bool teams = false;
	for (int i : all) teams = teams || g.info.team[size_t(i)] >= 0;
	if (!teams) return group(all);
	std::vector<std::vector<int>> mine, humans, others;
	for (int t = -1; t < 8; t++) {
		std::vector<int> m;
		for (int i : all)
			if (g.info.team[size_t(i)] == t) m.push_back(i);
		if (m.empty()) continue;
		if (t < 0) {  // the team-less players each stand alone
			for (int i : m) (i == me ? mine : (g.leaders[size_t(i)].flags & sim::leaderflag::kHuman) ? humans : others).push_back({i});
			continue;
		}
		bool has_me = false, has_human = false;
		for (int i : m) has_me = has_me || i == me, has_human = has_human || (g.leaders[size_t(i)].flags & sim::leaderflag::kHuman);
		(has_me ? mine : has_human ? humans : others).push_back(group(m));
	}
	for (auto* gr : {&mine, &humans, &others})
		for (const auto& m : *gr) out.insert(out.end(), m.begin(), m.end());
	return out;
}

// AchieveChartPane::set_chart_data @7f2c40.
std::vector<int> MapRenderer::achieveData(int tab, int who) {
	namespace sim = ron::sim;
	std::vector<int> v;
	if (!_game || who < 0 || who >= 8) return v;
	const sim::Game& g = *_game;
	const sim::Leader& L = g.leaders[size_t(who)];
	switch (tab) {
		case 1:
			v = {L.score, L.score_upgrades + L.score_attack_units, L.score_combat, L.score_territory,
			     L.score_buildings - L.score_attack_units + L.score_units, L.score_economy, L.score_research, L.score_wonders};
			break;
		case 2:
			v = {L.army_high, L.units_built, L.units_killed, L.units_lost, L.buildings_built, L.buildings_razed,
			     L.buildings_lost, L.cities_built, L.cities_captured, L.cities_lost};
			break;
		case 3:
			for (int k = 0; k < 6; k++) v.push_back(L.collected[size_t(k)]);
			v.push_back(L.resources_controlled);
			v.push_back(L.goody_box_resources);
			v.push_back(L.tribute_sent);
			v.push_back(L.tribute_received);
			break;
		case 4: {
			for (int a = 0; a < 7; a++) {
				const int s = L.age_stamp[size_t(a)];
				v.push_back(s >= 0 ? s / 15 : s);
			}
			int lib = 0, misc = 0, ups = 0;
			for (int t = sim::kAges; t < sim::kEndTechs; t++) {
				if (!sim::has_tech(g, who, t) || !sim::type_eligible(g, who, t, 1) || at_start(L, t)) continue;
				(sim::is_epoch_type(t) ? lib : misc)++;
			}
			for (int t = sim::kUnits; t < sim::kEndUnits; t++)
				if (sim::has_tech(g, who, t) && sim::type_eligible(g, who, t, 1) && !at_start(L, t)) ups++;
			v.push_back(lib), v.push_back(misc), v.push_back(ups);
			break;
		}
		case 5:
			v = {L.peasant_high, L.caravan_high, L.scholar_high, L.city_high,
			     g.world_total_land > 0 ? int(float(L.territory_high) * 100.0f / float(g.world_total_land)) : 0,
			     L.wonders_held, L.forts_built, L.bribes, g.game_over ? int(L.flags & sim::leaderflag::kGameOver) : -1};
			break;
		case 6: {
			// Player speed: the synced counters of the seats playing this leader (process_player_speed).
			const std::array<int32_t, 8>& s = g.player_speed[size_t(who)];
			const int zin = s[kZoomedIn], zout = s[kZoomedOut], clicks = s[kClicks], hotkeys = s[kHotkeys];
			int mins = (L.defeat_stamp ? L.defeat_stamp : g.frame) / 900;
			if (mins < 1) mins = 1;
			const float pin = zin + zout > 0 ? float(zin) * 100.0f / float(zin + zout) : 0.0f;
			v = {(hotkeys + clicks) / mins, hotkeys, clicks, s[kMinimapClicks], s[kMainmapClicks],
			     clicks - s[kMainmapClicks] - s[kMinimapClicks], int(pin), int(100.0f - pin), s[kGroupsFormed],
			     s[kGroupsActivated]};
			break;
		}
		default: break;
	}
	return v;
}

// The 9-piece scroll of the chart pane (large_scroll0..8) and the 3-piece ones (small_scroll / display_border).
static void nine(rg::UiRenderer& ui, const ron::XmlElement& w, const std::string& base, const ron::IfaceRect& r) {
	ron::IfacePiece p[9];
	for (int k = 0; k < 9; k++) p[k] = ron::iface_find_piece(w, base + std::to_string(k));
	if (!p[0].valid()) return;
	const int lw = p[0].width, rw = p[2].width, th = p[0].height, bh = p[6].height;
	const int cx[3] = {r.l, r.l + lw, r.r - rw}, cw[3] = {lw, r.w() - lw - rw, rw};
	const int cy[3] = {r.t, r.t + th, r.b - bh}, ch[3] = {th, r.h() - th - bh, bh};
	for (int y = 0; y < 3; y++)
		for (int x = 0; x < 3; x++) ui.add(p[y * 3 + x], float(cx[x]), float(cy[y]), float(cw[x]), float(ch[y]));
}

void MapRenderer::drawAchieve() {
	namespace sim = ron::sim;
	const ron::XmlElement* w = _layout ? top_window(*_layout, "ACHIEVEWIN") : nullptr;
	const ron::XmlElement* cw = _layout ? top_window(*_layout, "ACHIEVEWINCHART") : nullptr;
	if (!w || !cw || !_game) return;
	const ron::StringTables& L = locStrings();
	const int W = 1024, H = 768;
	const int x0 = (_uiW - W) / 2, y0 = (_uiH - H) / 2;
	auto R = [&](const ron::XmlElement& e, const char* tag, const std::string& name, int dx, int dy, int pw, int ph, int nth = 0) {
		ron::IfaceRect r;
		ron::iface_find_rect(e, tag, name, pw, ph, r, nth);
		return r.offset(dx, dy);
	};
	auto WR = [&](const char* tag, const std::string& name) { return R(*w, tag, name, x0, y0, W, H); };
	auto piece = [&](const ron::XmlElement& e, const std::string& name) { return ron::iface_find_piece(e, name); };
	auto exp3 = [&](const ron::XmlElement& e, const std::string& base, const ron::IfaceRect& r) {
		const ron::IfacePiece a = piece(e, base + "0"), b = piece(e, base + "1"), c = piece(e, base + "2");
		if (a.valid()) _ui.expander(a, b, c, r);
	};
	_ui.next_window();
	_ui.fill(0, 0, float(_uiW), float(_uiH), 0xFF000000, rg::UiType::Normal);
	_ui.next_layer();
	// draw_background, draw_main_border.
	if (const ron::IfacePiece back = piece(*w, "back"); back.valid()) _ui.add(back, float(x0), float(y0), float(W), float(H));
	_ui.next_layer();
	_ui.border(ron::iface_find_border(*w, "main"), {x0, x0 + W, y0, y0 + H});
	_ui.next_layer();
	// The data rect: "tiny" border, a dark inside.
	{
		const ron::IfaceRect d = WR("IFACERECT", "data_rect");
		const ron::IfaceBorder tiny = ron::iface_find_border(*w, "tiny");
		_ui.border(tiny, d);
		const int bw = tiny.slot[4].valid() ? tiny.slot[4].height : 3;
		_ui.fill(float(d.l + bw), float(d.t + bw), float(d.w() - 2 * bw), float(d.h() - 2 * bw), 0xC0000000);
	}
	_ui.next_layer();
	// draw_tiled_textures (misc_tile), draw_sprites (STRETCHSPRITE misc), draw_points (misc_point).
	{
		const ron::IfaceRect t = WR("IFACERECT", "misc_tile");
		if (const ron::IfacePiece p = piece(*w, "misc_tile"); p.valid()) _ui.tile(p, t);
		ron::for_each_element(*w, "STRETCHSPRITE", [&](const ron::XmlElement& s) {
			ron::IfaceRect r;
			std::vector<ron::IfacePiece> ps;
			for (const ron::XmlElement& c : s.children) {
				if (ron::iface_tag_is(c, "IFACERECT")) r = {c.get_int("left"), c.get_int("left") + c.get_int("width"), c.get_int("top"), c.get_int("top") + c.get_int("height")};
				else if (ron::iface_tag_is(c, "IFACETEX")) ps.push_back(ron::iface_piece(c));
			}
			if (ps.size() == 3) _ui.expander(ps[0], ps[1], ps[2], r.offset(x0, y0));
		});
		drawMiscPoints(*w, x0, y0, W, H);
	}
	_ui.next_layer();
	exp3(*w, "blue_bar", WR("IFACERECT", "blue_bar"));
	// The title on its ribbon.
	{
		const int tf = _ui.font(20, -1);
		const std::string title = L.translated_at_offset(0x578 + 0x14 * uint32_t(std::clamp(_achTab, 0, 13)));
		const ron::IfaceRect tr = WR("IFACERECT", "title_rect");
		const int tw = _ui.text_width(tf, title);
		const ron::IfaceRect rb{x0 + (W - tw) / 2 - 59, x0 + (W + tw) / 2 + 59, y0 + 20, y0 + 20 + tr.h() + 20};
		exp3(*w, "ribbon", rb);
		_ui.next_layer();
		_ui.text_centered(tf, title, tr, 0xFFFFFFFF, 0xFF000000);
	}
	_ui.next_layer();
	exp3(*w, "button_border", WR("IFACERECT", "button_area_rect"));
	if (const ron::IfacePiece p = piece(*w, "blue_background_bar"); p.valid()) {
		const ron::IfaceRect r = WR("IFACERECT", "blue_background_bar");
		_ui.add(p, float(r.l), float(r.t), float(r.w()), float(r.h()));
	}
	_ui.next_layer();
	const std::vector<GmItem> items = achieveItems();
	_gmRects.assign(items.size(), ron::IfaceRect{});
	// The pane.
	if (_achTab < 7) {
		const int px = x0 + cw->get_int("left"), py = y0 + cw->get_int("top");
		if (_achTab == 0) drawAchieveGame(*cw, px, py);
		else drawAchieveChart(*cw, px, py);
	} else {
		const ron::XmlElement* gw = top_window(*_layout, "ACHIEVEWINGRAPH");
		if (gw) drawAchieveGraph(*gw, x0 + gw->get_int("left"), y0 + gw->get_int("top"));
	}
	_ui.next_layer();
	// The tab buttons (the clicked row in front) and Close.
	static const char* const names[14] = {"tab_chart_game", "tab_chart_score", "tab_chart_military", "tab_chart_econ",
	                                      "tab_chart_research", "tab_chart_glory", "tab_chart_speed", "tab_graph_score",
	                                      "tab_graph_military", "tab_graph_territory", "tab_graph_resources",
	                                      "tab_graph_tech", "tab_graph_timeline", "close"};
	const int topRow = _achTab < 7 ? 0 : 1;
	const ron::IfaceRect rowTop = WR("IFACERECT", "top_row"), rowBottom = WR("IFACERECT", "bottom_row");
	const int bf = _ui.font(12, -1);
	auto drawTab = [&](size_t i) {
		ron::IfaceRect r = WR("BUTTON", names[i]);
		const bool chart = i < 7;
		const int y = (chart == (topRow == 0)) ? rowTop.t : rowBottom.t;
		r = {r.l, r.r, y, y + r.h()};
		_gmRects[i] = r;
		const std::string pre = chart ? "chart_tab" : "graph_tab";
		std::string st = "_normal";
		ron::IfaceRect d = r;
		if (int(i) == _achTab) st = "_base", d.t -= 22;
		else if (_gmPress == int(i)) st = "_down";
		else if (_gmHover == int(i)) st = "_highlight";
		_ui.next_layer();
		if (const ron::IfacePiece p = piece(*w, pre + st); p.valid()) _ui.add(p, float(d.l), float(d.t), float(d.w()), float(d.h()));
		_ui.next_layer();
		_ui.text_centered(bf, items[i].label, r, 0xFFFFFFFF);
	};
	for (size_t i = 0; i < 13; i++)
		if ((i < 7) != (topRow == 0)) drawTab(i);
	for (size_t i = 0; i < 13; i++)
		if ((i < 7) == (topRow == 0)) drawTab(i);
	{
		const ron::IfaceRect r = WR("BUTTON", "close");
		_gmRects[13] = r;
		ron::IfacePiece p[3];
		for (int k = 0; k < 3; k++) p[k] = piece(*w, "small_button" + std::to_string(k));
		// The expander rows: normal, pressed (+height + 1), highlight (-(height + 1)).
		const int dy = _gmPress == 13 ? p[0].height + 1 : _gmHover == 13 ? -(p[0].height + 1) : 0;
		for (auto& q : p) q.top += dy;
		_ui.next_layer();
		if (p[0].valid()) _ui.expander(p[0], p[1], p[2], r);
		_ui.next_layer();
		_ui.text_centered(_ui.font(12, -1), items[13].label, r, 0xFFFFFFFF);
	}
}

// Tabs 1-6: the grid.
void MapRenderer::drawAchieveChart(const ron::XmlElement& cw, int px, int py) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const ron::StringTables& L = locStrings();
	const int W = cw.get_int("width"), H = cw.get_int("height");
	const int pad = cw.get_int("grid_padding"), gridH = cw.get_int("grid_height"), headH = cw.get_int("column_header_height");
	auto R = [&](const std::string& name) {
		ron::IfaceRect r;
		ron::iface_find_rect(cw, "IFACERECT", name, W, H, r);
		return r.offset(px, py);
	};
	// The categories of the tab: "%" a percentage, "*" yes / no, the ages and times as clocks (flag 4), lower is
	// better for the ages (flag 1); $GOOD0 / $AGE0 named.
	struct Col {
		std::string label;
		int flags = 0;
	};
	std::vector<Col> cols;
	ron::for_each_element(cw, "CATEGORIES", [&](const ron::XmlElement& c) {
		if (ron::iface_attr(c, "id") != "achieve_chart_" + std::to_string(_achTab)) return;
		int n = 0;
		for (const ron::XmlElement& e : c.children) {
			if (!ron::iface_tag_is(e, "CATEGORY")) continue;
			std::string name = ron::iface_attr(e, "name");
			Col col;
			if (!name.empty() && name[0] == '%') col.flags |= 2, name.erase(0, 1);
			else if (!name.empty() && name[0] == '*') col.flags |= 8, name.erase(0, 1);
			std::string t = L.lookup_any(name);
			if (t.empty()) t = name;
			if (_achTab == 3 && n < 6) {
				if (const size_t k = t.find("$GOOD0"); k != std::string::npos) t.replace(k, 6, sim::to_utf8(g.type(n).display_name));
			} else if (_achTab == 4 && n < 7) {
				t = typeName(sim::kAges + n);
				col.flags |= 5;
			}
			col.label = t;
			cols.push_back(col);
			n++;
		}
	});
	if (cols.empty()) return;
	const std::vector<int> who = achievePlayers();
	// The best value of each column and its ties.
	std::vector<int> best(cols.size()), ties(cols.size(), 1);
	for (size_t c = 0; c < cols.size(); c++) best[c] = (cols[c].flags & 1) ? 0x7fffffff : -1;
	for (int i : who) {
		const std::vector<int> d = achieveData(_achTab, i);
		for (size_t c = 0; c < cols.size() && c < d.size(); c++) {
			if (d[c] < 0) continue;
			if (!(cols[c].flags & 1)) {
				if (d[c] > best[c]) best[c] = d[c];
				else if (d[c] == best[c]) ties[c]++;
			} else if (d[c] < best[c]) best[c] = d[c];
		}
	}
	const std::vector<int> aw = achieveAwards();
	const int f = _ui.font(12, -1);
	const ron::FontMetrics* fm = _ui.font_metrics(f);
	const int lh = fm ? fm->line_height : 14;
	ron::IfaceRect prect = R("player_rect"), drect = R("data_rect");
	prect.l += pad, prect.r += pad, drect.l += pad, drect.r += pad;
	const int n = int(cols.size());
	const int colW = (drect.w() - 10) / n;
	// Column headers (wrapped, bottom-aligned over the grid).
	auto wrap = [&](const std::string& text, int width) {
		std::vector<std::string> lines;
		std::string line, word;
		auto flush = [&]() {
			if (word.empty()) return;
			const std::string cand = line.empty() ? word : line + " " + word;
			if (!line.empty() && _ui.text_width(f, cand) > width) lines.push_back(line), line = word;
			else line = cand;
			word.clear();
		};
		for (char ch : text) {
			if (ch == ' ') flush();
			else word += ch;
		}
		flush();
		if (!line.empty()) lines.push_back(line);
		return lines;
	};
	for (int c = 0; c < n; c++) {
		const int x = drect.l + 5 + c * colW;
		const std::vector<std::string> lines = wrap(cols[size_t(c)].label, colW - 4);
		int y = py + headH - 4 - int(lines.size()) * lh;
		for (const std::string& l : lines) {
			_ui.text_centered(f, l, {x + 2, x + colW, y, y + lh}, 0xFFFFFFFF, 0xFF000000);
			y += lh;
		}
	}
	prect.t += headH, prect.b += headH, drect.t += headH, drect.b += headH;
	const ron::IfaceBorder tiny = ron::iface_find_border(cw, "tiny");
	const ron::IfacePiece star = ron::iface_find_piece(cw, "best_in_show");
	for (int i : who) {
		const std::vector<int> d = achieveData(_achTab, i);
		_ui.next_layer();
		drawAchievePlayer(cw, i, prect, aw[size_t(i)]);
		_ui.fill(float(drect.l), float(drect.t), float(drect.w()), float(drect.h()), 0x80000000);
		_ui.next_layer();
		_ui.border(tiny, drect);
		_ui.next_layer();
		for (int c = 0; c < n && c < int(d.size()); c++) {
			const int v = d[size_t(c)];
			if (v < 0) continue;
			const Col& col = cols[size_t(c)];
			std::string s;
			if (col.flags & 4) s = clock_text(v, v < 3600);
			else if (col.flags & 2) s = std::to_string(v) + " %";
			else if (col.flags & 8) s = L.translated_at_offset(v ? 0x8c : 0xa0);
			else s = std::to_string(v);
			const int x = drect.l + 5 + c * colW;
			if (!(col.flags & 8) && ties[size_t(c)] < g.info.num_players && v == best[size_t(c)] && star.valid()) {
				_ui.add(star, float(x + (colW - star.width) / 2), float(drect.b - star.height / 2), 0, 0,
				        neon(g.leaders[size_t(i)].color));
			}
			_ui.text_centered(f, s, {x + 9, x + colW - 9, drect.t + 5, drect.b - 9}, 0xFFFFFFFF, 0xFF000000);
		}
		prect.t += gridH, prect.b += gridH, drect.t += gridH, drect.b += gridH;
	}
}

// The awards of AchieveChartPane::on_redraw: bit 0 winner (won, not by defeat type 8), bit 1 the MVP (per team in
// team games): combat x 3 - economy / 2 - buildings / 2 + territory + score, x 2 for a winner, x 1.25 for the
// players still in at the end.
std::vector<int> MapRenderer::achieveAwards() {
	namespace sim = ron::sim;
	std::vector<int> a(8, 0);
	if (!_game) return a;
	const sim::Game& g = *_game;
	std::array<int, 9> top{};
	top.fill(1);
	std::vector<int> mvps;
	std::vector<int> mvpTeam;
	for (int i = 0; i < 8; i++) {
		const sim::Leader& Ld = g.leaders[size_t(i)];
		if ((Ld.flags & 0x21) == 0x21 && Ld.defeat_type != 8) a[size_t(i)] |= 1;
		if (!(Ld.flags & sim::leaderflag::kValid)) continue;
		int s = 0;
		if (Ld.score != 0) {
			s = Ld.score_combat * 3 - Ld.score_economy / 2 - Ld.score_buildings / 2 + Ld.score_territory + Ld.score;
			if (Ld.flags & sim::leaderflag::kVictory) s *= 2;
			else if (g.game_over && (Ld.flags & sim::leaderflag::kGameOver)) s = s * 5 / 4;
		}
		const int team = std::max<int>(-1, g.info.team[size_t(i)]) + 1;
		if (s < top[size_t(team)]) continue;
		if (s > top[size_t(team)]) {
			for (size_t k = 0; k < mvps.size();) {
				if (mvpTeam[k] == team) mvps.erase(mvps.begin() + long(k)), mvpTeam.erase(mvpTeam.begin() + long(k));
				else k++;
			}
		}
		top[size_t(team)] = s;
		mvps.push_back(i), mvpTeam.push_back(team);
	}
	for (int i : mvps) a[size_t(i)] |= 2;
	return a;
}

// AchieveChartPane::draw_player_info @7f3780: the team colour (iface, alpha 0x40) inside the "player" border in neon,
// the "tiny" border outside; name (top left, white) and awards (top right), "Team N" (bottom left) and the nation
// (bottom right) in neon. Font 12.
void MapRenderer::drawAchievePlayer(const ron::XmlElement& cw, int who, const ron::IfaceRect& r, int awards) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const sim::Leader& Ld = g.leaders[size_t(who)];
	const int c = std::clamp(Ld.color, 0, 8);
	const ron::IfaceRect in{r.l + 3, r.r - 3, r.t + 3, r.b - 3};
	_ui.fill(float(in.l), float(in.t), float(in.w()), float(in.h()),
	         0x40000000u | uint32_t(kIface[c][0]) << 16 | uint32_t(kIface[c][1]) << 8 | kIface[c][2]);
	_ui.next_layer();
	_ui.border(ron::iface_find_border(cw, "player"), in, neon(c));
	_ui.border(ron::iface_find_border(cw, "tiny"), r);
	_ui.next_layer();
	const int f = _ui.font(12, -1);
	const ron::FontMetrics* fm = _ui.font_metrics(f);
	const int lh = fm ? fm->line_height : 14;
	const ron::IfaceRect t{in.l + 3, in.r - 3, in.t + 3, in.b - 3};
	_ui.text(f, Ld.name, float(t.l), float(t.t), 0xFFFFFFFF, 0xFF000000);
	std::string aw;
	if (awards & 1) aw += "#ICON48";
	if (awards & 2) aw += "#ICON47";
	if (!aw.empty()) {
		const int iw = 20 * ((awards & 1) + ((awards >> 1) & 1));
		rg::UiRenderer::Markup m;
		m.font[0] = f;
		m.icons = &_hud.icons();
		_ui.markup(m, aw, float(t.r - iw), float(t.t));
	}
	const uint32_t nc = neon(c);
	if (g.info.team[size_t(who)] >= 0)
		_ui.text(f, locStrings().translated_at_offset(0x2e4) + std::to_string(g.info.team[size_t(who)] + 1), float(t.l), float(t.b - lh), nc, 0xFF000000);
	std::string nation;
	if (_simRules && Ld.tribe >= 0 && size_t(Ld.tribe) < _simRules->tribes.size()) nation = sim::to_utf8(_simRules->tribes[size_t(Ld.tribe)].name);
	_ui.text(f, nation, float(t.r - _ui.text_width(f, nation)), float(t.b - lh), nc, 0xFF000000);
}

// Tab 0 (AchieveChartPane::draw_game_info @7f3ce0): the large scroll with the winner(s) and the MVP(s), and four
// wide scrolls: victory type, high score, map, game time.
void MapRenderer::drawAchieveGame(const ron::XmlElement& cw, int px, int py) {
	namespace sim = ron::sim;
	const sim::Game& g = *_game;
	const ron::StringTables& L = locStrings();
	const int W = cw.get_int("width"), H = cw.get_int("height");
	auto R = [&](const std::string& name) {
		ron::IfaceRect r;
		ron::iface_find_rect(cw, "IFACERECT", name, W, H, r);
		return r.offset(px, py);
	};
	auto s = [&](uint32_t off) { return L.translated_at_offset(off); };
	const int f12 = _ui.font(12, -1), f14 = _ui.font(14, -1), f20 = _ui.font(20, -1);
	const std::vector<int> aw = achieveAwards();
	// The large scroll.
	nine(_ui, cw, "large_scroll", R("large_scroll_rect"));
	_ui.next_layer();
	auto block = [&](int bit, const char* icon, const char* textRect, const char* large, const char* nameRect,
	                 uint32_t one, uint32_t many, uint32_t none) {
		std::vector<int> who;
		for (int i : achievePlayers())
			if (aw[size_t(i)] & bit) who.push_back(i);
		_ui.text_centered(f20, who.empty() ? s(none) : s(who.size() > 1 ? many : one), R(textRect), 0xFFFFFFFF, 0xFF000000);
		const ron::IfaceRect lr = R(large);
		nine(_ui, cw, "display_border", lr);
		if (const ron::IfacePiece p = ron::iface_find_piece(cw, icon); p.valid()) {
			const ron::IfaceRect ir = R(std::string(icon));
			_ui.next_layer();
			_ui.add(p, float(ir.l), float(ir.t));
		}
		_ui.next_layer();
		for (size_t k = 0; k < who.size() && k < 7; k++) {
			ron::IfaceRect nr;
			ron::iface_find_rect(cw, "IFACERECT", std::string(nameRect) + std::to_string(k), W, H, nr);
			nr = nr.offset(px, py);
			_ui.text(f14, g.leaders[size_t(who[k])].name, float(nr.l + 4), float(nr.t + 2), neon(g.leaders[size_t(who[k])].color), 0xFF000000);
		}
	};
	block(1, "winner_icon", "winner_text_rect", "large_winner_rect", "winner_player_name_rect", 0x294, 0x280, 0x2a8);
	block(2, "mvp_icon", "mvp_text_rect", "large_mvp_rect", "mvp_player_name_rect", 0x2d0, 0x2bc, 0x2a8);
	// The four wide scrolls.
	auto wide = [&](const std::string& k, const std::string& icon, const std::string& title, const std::string& text) {
		_ui.next_layer();
		const ron::IfaceRect ws = R(k + "_wide_scroll");
		const ron::IfacePiece a = ron::iface_find_piece(cw, "small_scroll0"), b = ron::iface_find_piece(cw, "small_scroll1"),
		                      c = ron::iface_find_piece(cw, "small_scroll2");
		if (a.valid()) _ui.expander(a, b, c, ws);
		_ui.next_layer();
		const ron::IfaceRect circle = R(k + "_data_circle");
		if (const ron::IfacePiece p = ron::iface_find_piece(cw, icon); p.valid()) _ui.add(p, float(circle.l), float(circle.t));
		_ui.text_centered(f12, title, R(k + "_title"), 0xFFFFFFFF, 0xFF000000);
		_ui.text_centered(f14, text, R(k + "_data_area"), 0xFFFFFFFF, 0xFF000000);
	};
	// Victory type: the winners' victory type (World Government when instant), else the losers' defeat type.
	std::string vt;
	if (g.ctw || g.scripted_rules) vt = s(0xdc);
	else {
		int v = 0, d = -1;
		bool inst = false, instD = false;
		for (int i = 0; i < 8; i++) {
			const sim::Leader& Ld = g.leaders[size_t(i)];
			if ((Ld.flags & 0x21) == 0x21) v = Ld.victory_type, inst = inst || (Ld.flags2 & sim::leaderflag2::kVictoryFlag);
			if ((Ld.flags & 0x41) == 0x41 && d < 0) d = Ld.defeat_type, instD = instD || (Ld.flags2 & sim::leaderflag2::kDefeatFlag);
		}
		switch (v) {
			case 1: vt = s(inst ? 0x118 : 0x12c); break;
			case 2: vt = s(inst ? 0x140 : 0x154); break;
			case 3: vt = s(0x168); break;
			case 4: vt = s(0xf0); break;
			case 5: vt = s(0x17c); break;
			case 6: vt = s(0x190); break;
			default:
				switch (d) {
					case 0: vt = s(0x230); break;
					case 1: case 2: vt = s(instD ? 0x1b8 : 0x1cc); break;
					case 3: vt = s(0x1e0); break;
					case 4: vt = s(0x1f4); break;
					case 6: vt = s(0x208); break;
					case 7: vt = s(0x21c); break;
					case 8: vt = s(0x1a4); break;
					default: vt = s(0x244); break;
				}
		}
	}
	wide("victory_type", "victory_type_icon", s(0x258), vt);
	// High score: the score, " - " and the leader (none on a tie).
	int hs = -1, hw = -1;
	for (int i = 0; i < 8; i++) {
		if (!(g.leaders[size_t(i)].flags & sim::leaderflag::kValid)) continue;
		const int sc = g.leaders[size_t(i)].score;
		if (sc > hs) hs = sc, hw = i;
		else if (sc == hs) hw = -1;
	}
	std::string ht = std::to_string(std::max(hs, 0));
	if (hw >= 0) ht += s(0x104) + g.leaders[size_t(hw)].name;
	wide("high", "high_icon", s(0xf0), ht);
	std::string map = _scenarioArg;
	if (const size_t k = map.find_last_of("/\\:"); k != std::string::npos) map = map.substr(k + 1);
	if (const size_t k = map.rfind('.'); k != std::string::npos) map = map.substr(0, k);
	wide("map", "map_icon", s(0xc8), map);
	wide("time", "time_icon", s(0xb4), clock_text(g.frame / 15, false));
}

// ---------------------------------------------------------------- GraphicWinXML::draw_points @519550
// The n-th IFACETEX "misc_point" drawn at its own size at the n-th IFACEPOINT "misc_point", until either runs out.
// A texture may be `ref="name"` (another IFACETEX of the window). A point is left / top, or measured from the right /
// bottom edge with left_inverse / top_inverse; left / top add the x / y of its POSITIONING groups.
void MapRenderer::drawMiscPoints(const ron::XmlElement& w, int x0, int y0, int pw, int ph) {
	std::vector<const ron::XmlElement*> texs;
	std::vector<std::pair<int, int>> pts;
	auto walk = [&](auto&& self, const ron::XmlElement& e, int ox, int oy) -> void {
		for (const ron::XmlElement& c : e.children) {
			if (ron::iface_attr(c, "name") == "misc_point") {
				if (ron::iface_tag_is(c, "IFACETEX")) texs.push_back(&c);
				else if (ron::iface_tag_is(c, "IFACEPOINT")) {
					// An edge-relative coordinate ignores the group offset (DIPLOWIN: the bottom nubs sit on the panel
					// separators only that way).
					const int x = c.has("left_inverse") ? pw - c.get_int("left_inverse") : ox + c.get_int("left");
					const int y = c.has("top_inverse") ? ph - c.get_int("top_inverse") : oy + c.get_int("top");
					pts.push_back({x, y});
				}
			}
			const bool pos = ron::iface_tag_is(c, "POSITIONING");
			if (pos || ron::iface_tag_is(c, "CRAG")) self(self, c, ox + (pos ? c.get_int("x") : 0), oy + (pos ? c.get_int("y") : 0));
		}
	};
	walk(walk, w, 0, 0);
	auto byName = [&](const std::string& n) {
		const ron::XmlElement* r = nullptr;
		ron::for_each_element(w, "IFACETEX", [&](const ron::XmlElement& e) {
			if (!r && ron::iface_attr(e, "name") == n && ron::iface_attr(e, "ref").empty()) r = &e;
		});
		return r;
	};
	for (size_t i = 0; i < texs.size() && i < pts.size(); i++) {
		const ron::XmlElement* t = texs[i];
		if (const std::string ref = ron::iface_attr(*t, "ref"); !ref.empty()) t = byName(ref);
		if (!t) continue;
		const ron::IfacePiece p = ron::iface_piece(*t);
		if (p.valid()) _ui.add(p, float(x0 + pts[i].first), float(y0 + pts[i].second));
	}
}

// ---------------------------------------------------------------- the graph history (Achieve::capture_data @7af980)
// Achieve::record_data @7aec50, per valid leader: 0 score, 1 military score (score_attack_units), 2 territory per
// thousand of the world's land, 3 the income (sum of income / 16), 4 technology ((epochs + final techs 579..582 +
// 2 x age) x 5 + 2 x discovered). A sample every _achRate frames (the last sample follows the current frame in
// between); at 1000 samples every other one is dropped and the rate doubles (AchieveData::condense @7af140).
void MapRenderer::recordAchieve() {
	namespace sim = ron::sim;
	if (!_game) return;
	const sim::Game& g = *_game;
	if (!_achTimes.empty() && g.frame < _achTimes.back()) {  // a load: start over
		_achTimes.clear();
		for (auto& p : _achHist)
			for (auto& v : p) v.clear();
		_achRate = 15;
	}
	const bool fresh = _achTimes.empty() || g.frame >= _achNext;
	if (fresh) _achTimes.push_back(g.frame), _achNext = g.frame + _achRate;
	else _achTimes.back() = g.frame;
	for (int who = 0; who < 8; who++) {
		const sim::Leader& L = g.leaders[size_t(who)];
		int32_t d[5] = {};
		if (L.flags & sim::leaderflag::kValid) {
			d[0] = L.score;
			d[1] = L.score_attack_units;
			d[2] = g.world_total_land > 0 ? int32_t(int64_t(L.territory) * 1000 / g.world_total_land) : 0;
			for (int k = 0; k < 6; k++) d[3] += L.income[size_t(k)] / 16;
			int fin = 0;
			for (int t = 579; t <= 582; t++) fin += sim::has_tech(g, who, t) ? 1 : 0;
			d[4] = (L.epochs + fin + L.age * 2) * 5 + L.discovered * 2;
		}
		for (int k = 0; k < 5; k++) {
			auto& v = _achHist[size_t(who)][size_t(k)];
			if (fresh || v.empty()) v.push_back(d[k]);
			else v.back() = d[k];
		}
	}
	if (_achTimes.size() >= 1000) {
		auto halve = [](std::vector<int32_t>& v) {
			size_t j = 0;
			for (size_t i = 0; i < v.size(); i += 2) v[j++] = v[i];
			v.resize(j);
		};
		halve(_achTimes);
		for (auto& p : _achHist)
			for (auto& v : p) halve(v);
		_achRate *= 2;
	}
}

// ---------------------------------------------------------------- AchieveGraphPane::on_redraw @7f86f0
// Tabs 7..12 (graph 0 score .. 4 technology, 5 timeline). Vertical lines and time labels (say_timer) at a step from
// the game length; horizontal lines and value labels (tab 2 in percent) except for the technology and timeline tabs;
// one line per shown player in the team colour (line_thickness); the age icons (age<n>_tex) where each age was
// reached; on the timeline the event icons (and won / resigned / disconnected / eliminated on every tab); the legend:
// check / uncheck and the player's name per player at graph_rect.left - 15, in the team's text colour, which a click
// toggles (display_who).
void MapRenderer::drawAchieveGraph(const ron::XmlElement& gw, int px, int py) {
	namespace sim = ron::sim;
	if (!_game) return;
	const sim::Game& g = *_game;
	const int tab = _achTab - 7;
	const size_t n = _achTimes.size();
	if (tab < 0 || n == 0) return;
	ron::IfaceRect gr;
	ron::iface_find_rect(gw, "IFACERECT", "graph_rect", gw.get_int("width"), gw.get_int("height"), gr);
	gr = gr.offset(px, py);
	int lox = 44, loy = 15;
	for (const ron::XmlElement& c : gw.children)
		if (ron::iface_tag_is(c, "IFACEPOINT") && ron::iface_attr(c, "name") == "label_offset") lox = c.get_int("left"), loy = c.get_int("top");
	const int thick = std::max(1, gw.get_int("line_thickness", 2));
	const int maxDivs = std::max(1, gw.get_int("max_vert_divs", 12));
	const std::vector<int> who = achievePlayers();
	auto shown = [&](int w) { return !(_achHidden >> w & 1); };
	// recalc_bounds: 0 to the highest shown value, in at most max_vert_divs steps of 1, 2 or 5 x 10^k.
	int lo = 0, hi = 1, scale = 1;
	if (tab == 5) {
		hi = int(who.size()) + 1;
	} else {
		for (int w : who)
			if (shown(w))
				for (int v : _achHist[size_t(w)][size_t(tab)]) hi = std::max(hi, v);
		for (int64_t s = 1;; s *= 10) {
			if (s * maxDivs >= hi) { scale = int(s); break; }
			if (2 * s * maxDivs >= hi) { scale = int(2 * s); break; }
			if (5 * s * maxDivs >= hi) { scale = int(5 * s); break; }
		}
		hi = (hi + scale - 1) / scale * scale;
	}
	const float sy = float(gr.h()) / float(hi - lo), dx = float(gr.w()) / float(n);
	const float yinc = float(scale) * sy;
	const int f = _ui.font(12, -1);
	const ron::FontMetrics* fm = _ui.font_metrics(f);
	const int lh = fm ? fm->line_height : 14;
	auto vline = [&](float x, uint32_t c) { _ui.fill(x - 1, float(gr.t), 2, float(gr.h()), c); };
	auto hline = [&](float y, uint32_t c) { _ui.fill(float(gr.l), y - 1, float(gr.w()), 2, c); };
	// Time: a mark at each step.
	{
		const int secs = _achTimes.back() / 15;
		const int step = secs < 1 ? 1 : secs < 15 ? 5 : secs < 20 ? 10 : secs < 30 ? 15 : secs < 300 ? 30 : secs < 900 ? 60
		                 : secs < 1800 ? 300 : secs < 3600 ? 900 : 1800;
		int next = 0, mark = 0;
		float x = float(gr.l);
		for (size_t i = 0; i < n; i++, x += dx) {
			if (_achTimes[i] < next) continue;
			const std::string s = clock_text(mark, true);
			const int tw = _ui.text_width(f, s);
			if (x + float(tw) < float(gr.r)) {
				_ui.text(f, s, x - float(tw / 2), float(gr.b + loy - lh / 2), 0xFFFFFFFF, 0xFF000000);
				vline(x, 0xFF808080);
			}
			mark += step;
			next += step * 15;
		}
		vline(float(gr.r), 0xFF808080);
	}
	if (tab != 4 && tab != 5) {
		int v = lo;
		for (float y = float(gr.b); y >= float(gr.t) - 0.5f; y -= yinc, v += scale) {
			const std::string s = tab == 2 ? std::to_string(v / 10) + "%" : std::to_string(v);
			_ui.text(f, s, float(gr.l - lox), y - float(lh / 2), 0xFFFFFFFF, 0xFF000000);
			hline(y, 0xFF808080);
		}
		hline(float(gr.t), 0xFF808080);
	}
	_ui.next_layer();
	// The lines (the local player's on top).
	const int me = localPlayer();
	auto value = [&](int w, size_t i, int lane) { return tab == 5 ? lane : _achHist[size_t(w)][size_t(tab)][i]; };
	auto pt = [&](int w, size_t i, int lane) {
		return std::pair<float, float>{float(gr.l) + float(i) * dx, float(gr.b) - float(value(w, i, lane) - lo) * sy};
	};
	auto teamColor = [&](int w) {
		const int c = std::clamp(g.leaders[size_t(w)].color, 0, 8);
		return 0xFF000000u | uint32_t(kIface[c][0]) << 16 | uint32_t(kIface[c][1]) << 8 | kIface[c][2];
	};
	auto drawLine = [&](int w, int lane) {
		const uint32_t c = teamColor(w);
		for (size_t i = 0; i + 1 < n; i++) {
			const auto [x1, y1] = pt(w, i, lane);
			const auto [x2, y2] = pt(w, i + 1, lane);
			const float ddx = x2 - x1, ddy = y2 - y1, len = std::sqrt(ddx * ddx + ddy * ddy);
			if (len <= 0) continue;
			const float nx = -ddy / len * float(thick) * 0.5f, ny = ddx / len * float(thick) * 0.5f;
			const float xy[8] = {x1 + nx, y1 + ny, x2 + nx, y2 + ny, x2 - nx, y2 - ny, x1 - nx, y1 - ny};
			const float uv[8] = {};
			_ui.add_quad("", xy, uv, c, rg::UiType::ColorBlend, true);
		}
	};
	auto laneOf = [&](size_t k) { return int(who.size() - k); };
	for (size_t k = 0; k < who.size(); k++)
		if (who[k] != me && shown(who[k])) drawLine(who[k], laneOf(k));
	for (size_t k = 0; k < who.size(); k++)
		if (who[k] == me && shown(who[k])) drawLine(who[k], laneOf(k));
	_ui.next_layer();
	// Ages and events on the lines.
	auto tex = [&](const std::string& name) {
		const ron::XmlElement* e = ron::iface_child(gw, "IFACETEX", name);
		return e ? ron::iface_piece(*e) : ron::IfacePiece{};
	};
	auto icon = [&](const ron::IfacePiece& p, float x, float y) {
		if (p.valid()) _ui.add(p, x - float(p.width / 2), y - float(p.height / 2));
	};
	auto sampleAt = [&](int32_t frame) {
		size_t i = 0;
		while (i + 1 < n && _achTimes[i] < frame) i++;
		return i;
	};
	static const char* const kEvents[14] = {"battle_victory", "battle_defeat", "battle_tie", "wonder", "city_founded",
	                                        "city_captured", "city_lost", "nuke_explosion", "timer_start", "timer_stop",
	                                        "won", "resigned", "disconnected", "eliminated"};
	for (size_t k = 0; k < who.size(); k++) {
		const int w = who[k];
		if (!shown(w)) continue;
		const sim::Leader& L = g.leaders[size_t(w)];
		for (int a = 0; a < 7; a++) {
			const int s = L.age_stamp[size_t(a)];
			if (s < 0 || s > _achTimes.back() || (s == 0 && a > 0)) continue;
			const auto [x, y] = pt(w, sampleAt(s), laneOf(k));
			icon(tex("age" + std::to_string(a + 2) + "_tex"), x, y);
		}
		// The achieve events, from the sim's event log (Achieve::add_event's callers: Leader::victory / defeat,
		// Cities::capture_city, Build::activate; event 47 for the battles, nukes and victory clocks).
		for (const sim::GameEvent& e : g.events) {
			int kind = -1;
			if (e.kind == 1 && e.who == w) kind = 5;
			else if (e.kind == 1 && e.other == w) kind = 6;
			else if (e.kind == 2 && e.who == w) kind = e.value == 6 ? 11 : e.value == 7 ? 12 : 13;
			else if (e.kind == 3 && e.who == w) kind = 10;
			else if (e.kind == 22 && e.who == w && e.value == 1) kind = 4;
			else if (e.kind == 22 && e.who == w && (e.value == 3 || e.value == 4)) kind = 3;
			else if (e.kind == 47 && e.who == w && e.value >= 0 && e.value < 14) kind = e.value;
			if (kind < 0 || (tab != 5 && kind < 10) || e.frame > _achTimes.back()) continue;
			const auto [x, y] = pt(w, sampleAt(e.frame), laneOf(k));
			icon(tex(kEvents[kind]), x, y);
		}
	}
	_ui.next_layer();
	// The legend.
	{
		int y = gr.t + 12;
		const int x = gr.l - 15;
		for (size_t k = 0; k < who.size(); k++) {
			const int w = who[k];
			const ron::IfacePiece p = tex(shown(w) ? "check" : "uncheck");
			if (!p.valid()) break;
			const uint32_t c = neon(g.leaders[size_t(w)].color);
			_ui.add(p, float(x), float(y), 0, 0, c);
			const int ty = y + (lh < p.height ? (p.height - lh) / 2 : 0);
			const std::string name = g.leaders[size_t(w)].name;
			_ui.text(f, name, float(x + p.width), float(ty), c, 0xFF000000);
			const ron::IfaceRect hit{x, x + p.width + _ui.text_width(f, name), y, y + std::max(lh, p.height)};
			if (_gmRects.size() > 14 + k) _gmRects[14 + k] = hit;
			y += std::max(lh, p.height);
		}
	}
}
