#define _USE_MATH_DEFINES
#include "hud.hpp"
#include "assets/strings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "assets/xml.hpp"

using ron::IfaceBorder;
using ron::IfacePiece;
using ron::IfaceRect;
using ron::backend::UiRenderer;
using ron::backend::UiType;
using ron::backend::argb;
using ron::backend::argb;
using ron::backend::rgb;

namespace hud {

namespace {

constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
constexpr uint32_t kGrey = rgb(160, 160, 160), kRed = rgb(255, 0, 0), kYellow = rgb(255, 255, 0), kGreen = rgb(0, 255, 0);
constexpr uint32_t kPlate = rgb(50, 50, 50);  // IFaceResources::draw_back's normal colour

IfaceRect rect_in(const ron::XmlElement& win, const char* tag, const std::string& name, int pw, int ph, int nth = 0) {
	IfaceRect r;
	ron::iface_find_rect(win, tag, name, pw, ph, r, nth);
	return r;
}

IfaceRect unite(const IfaceRect& a, const IfaceRect& b) {
	return {std::min(a.l, b.l), std::max(a.r, b.r), std::min(a.t, b.t), std::max(a.b, b.b)};
}

// IFaceButton icon cell (section 6.4): (tex_x, tex_y) when both >= 0, else 62 * col, 40 * row; 61 x 39.
IfacePiece icon_piece(const std::string& tex_id, int col, int row, int tx, int ty, bool small) {
	IfacePiece p;
	p.texture = tex_id;
	if (tx >= 0 && ty >= 0) p.left = tx, p.top = ty;
	else p.left = (small ? 31 : 62) * col, p.top = (small ? 20 : 40) * row;
	p.width = small ? 30 : 61;
	p.height = small ? 19 : 39;
	return p;
}

std::string clock_text(int frames) {
	// say_timer: H:MM:SS of game time (15 simulation frames per second at normal speed).
	const int s = frames / 15;
	char buf[32];
	std::snprintf(buf, sizeof buf, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
	return buf;
}

}  // namespace

bool Hud::init(const ron::GameFiles& files, const ron::IfaceLayout& layout, std::string& error) {
	layout_ = &layout;
	base_el_ = layout.find("IFACEMAINBASE");
	res_el_ = layout.find("IFACERESOURCES");
	sel_el_ = layout.find("IFACESELECTED");
	opt_el_ = layout.find("IFACEOPTIONS");
	mini_el_ = layout.find("IFACEMINIMAP");
	rm_el_ = layout.find("IFACERENDERMANAGER");
	btn_el_ = layout.find("IFACEBUTTONCLASS");
	ml_el_ = layout.find("IFACEMINILIBRARY");
	lib_el_ = layout.find("IFACELIBRARY");
	stat_el_ = layout.find("STATWIN");
	if (!base_el_ || !res_el_ || !sel_el_ || !opt_el_ || !mini_el_ || !rm_el_ || !btn_el_) {
		error = "interface.xml lacks a HUD window";
		return false;
	}
	// options.xml: one OPTION per OptionIndex, with its command-card icon.
	const ron::XmlElement doc = ron::parse_xml(ron::read_localised(files, "options.xml", ron::current_language()));
	ron::for_each_element(doc, "OPTION", [&](const ron::XmlElement& e) {
		OptionInfo o;
		o.tex_id = e.get("tex_id");
		o.col = e.get_int("tex_col");
		o.row = e.get_int("tex_row");
		if (const ron::XmlElement* n = e.child("NAME")) o.name = n->get("#text");
		if (const ron::XmlElement* n = e.child("ENGLISH_NAME")) o.english = n->get("#text");
		if (const ron::XmlElement* n = e.child("DESC")) o.desc = n->get("#text");
		option_info_.push_back(o);
	});
	// help.xml: ENTRY name -> STRING, mixed content kept in order (<BULLET/> starts a bulleted line).
	{
		const std::string t = ron::read_localised(files, "help.xml", ron::current_language());
		// Keep scoped copies for type tips: later interface entries reuse MARKET, LIBRARY and TRANSPORT.
		const size_t buildings = t.find("<BUILDINGS>"), buildings_end = t.find("</BUILDINGS>");
		const size_t units = t.find("<UNITS>"), units_end = t.find("</UNITS>");
		const size_t spells = t.find("<SPELLS>"), spells_end = t.find("</SPELLS>");
		const size_t goods = t.find("<GOODS>"), goods_end = t.find("</GOODS>");
		const size_t library = t.find("<LIBRARY>"), library_end = t.find("</LIBRARY>");
		size_t i = 0;
		while ((i = t.find("<ENTRY name=\"", i)) != std::string::npos) {
			const size_t n0 = i + 13, n1 = t.find('"', n0);
			const size_t s0 = t.find("<STRING>", n1), e0 = t.find("</ENTRY>", n1);
			if (n1 == std::string::npos || s0 == std::string::npos || s0 > e0) { i = n1; continue; }
			const size_t s1 = t.find("</STRING>", s0);
			std::string raw = t.substr(s0 + 8, s1 - s0 - 8), out;
			bool space = false;
			for (size_t k = 0; k < raw.size(); k++) {
				if (raw[k] == '<') {
					const size_t gt = raw.find('>', k);
					const std::string tag = raw.substr(k, gt - k + 1);
					if (tag.rfind("<BULLET", 0) == 0) {
						while (!out.empty() && out.back() == ' ') out.pop_back();
						if (!out.empty()) out += '\n';
						out += "\xE2\x80\xA2 ";
						space = false;
					} else if (tag.rfind("<SPACE", 0) == 0) {
						out += ' ';
					}
					k = gt;
					continue;
				}
				const char c = raw[k];
				if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
					space = true;
					continue;
				}
				if (space && !out.empty() && out.back() != '\n' && out.back() != ' ') out += ' ';
				space = false;
				out += c;
			}
			const std::string key = t.substr(n0, n1 - n0);
			help_[key] = out;
			if (i > buildings && i < buildings_end) help_["BUILDINGS/" + key] = out;
			if (i > units && i < units_end) help_["UNITS/" + key] = out;
			if (i > spells && i < spells_end) help_["SPELLS/" + key] = out;
			if (i > goods && i < goods_end) help_["GOODS/" + key] = out;
			if (i > library && i < library_end) help_["LIBRARY/" + key] = out;
			i = s1;
		}
	}
	// icon_texs.xml: the inline #ICONn pieces (Buffer::init_icon_texs @005112d0).
	const ron::XmlElement icons = ron::parse_xml(files.read_text("Data/icon_texs.xml"));
	ron::for_each_element(icons, "IFACETEX", [&](const ron::XmlElement& e) { icons_.push_back(ron::iface_piece(e)); });
	return true;
}

void Hud::layout(int w, int h) {
	if (w == ui_w_ && h == ui_h_) return;
	ui_w_ = w, ui_h_ = h;
	base_ = ron::resolve_iface_rect(*base_el_, w, h);
	const int bw = base_.w(), bh = base_.h();
	left_ = rect_in(*base_el_, "IFACERECT", "left_window", bw, bh).offset(base_.l, base_.t);
	mid_ = rect_in(*base_el_, "IFACERECT", "mid_window", bw, bh).offset(base_.l, base_.t);
	right_ = rect_in(*base_el_, "IFACERECT", "right_window", bw, bh).offset(base_.l, base_.t);
	if (!opened_) {
		// update_visibility, streamlined: the mid window (minimap) moves to the right end of the right slot's rect,
		// the right slot to x = left slot's right edge, narrowed by the mid window (362 px at 1024).
		const int mw = mid_.w(), rr = right_.r;
		mid_.l = rr - mw, mid_.r = rr;
		right_.l = left_.r, right_.r = rr - mw;
	}
	bar_buttons_.clear();
	for (const char* n : {"pause", "advanced_options", "ping", "diplo", "chat", "stats"}) {
		bar_buttons_.push_back(rect_in(*base_el_, "BUTTON", n, bw, bh).offset(base_.l, base_.t));
	}
	display_btn_ = rect_in(*base_el_, "BUTTON", "display", bw, bh).offset(base_.l, base_.t);
	cannon_btn_ = rect_in(*base_el_, "BUTTON", "cannon", bw, bh).offset(base_.l, base_.t);
	// Help and menu buttons sit on the top strip (screen coordinates, resolved against the HUD width).
	bar_buttons_.push_back(rect_in(*base_el_, "IFACERECT", "help_button", bw, bh));
	bar_buttons_.push_back(rect_in(*base_el_, "IFACERECT", "menu_button", bw, bh));
	minimap_win_ = ron::resolve_iface_rect(*mini_el_, mid_.w(), mid_.h()).offset(mid_.l, mid_.t);
	if (ml_el_) minilib_win_ = ron::resolve_iface_rect(*ml_el_, w, h);  // top level, centred, top 25
	map_ = rect_in(*mini_el_, "IFACERECT", "map", minimap_win_.w(), minimap_win_.h()).offset(minimap_win_.l, minimap_win_.t);
	// IFaceMinimap (ui-spec 6.6): the controls overlap the corners of the rectangular map.
	minimap_buttons_.clear();
	static const struct { const char* name; int option; } buttons[] = {
	    {"cycle_military", 97}, {"cycle_general", 98}, {"objectives", 93}, {"cycle_peasant", 95}};
	for (const auto& button : buttons) {
		const ron::XmlElement* e = ron::iface_child(*mini_el_, "BUTTON", button.name);
		const ron::XmlElement* t = e ? ron::iface_child(*e, "IFACETEX", "tex") : nullptr;
		if (!t) continue;
		const IfaceRect rc = ron::resolve_iface_rect(*e, minimap_win_.w(), minimap_win_.h()).offset(minimap_win_.l, minimap_win_.t);
		minimap_buttons_.push_back({rc, ron::iface_piece(*t), button.option});
	}
	sel_win_ = ron::resolve_iface_rect(*sel_el_, right_.w(), right_.h()).offset(right_.l, right_.t);
	opt_win_ = ron::resolve_iface_rect(*opt_el_, left_.w(), left_.h()).offset(left_.l, left_.t);
	for (int x = 0; x < 5; x++) {
		for (int y = 0; y < 4; y++) {
			card_[x][y] = rect_in(*opt_el_, "BUTTON", "butt_" + std::to_string(x) + std::to_string(y), opt_win_.w(), opt_win_.h())
			                  .offset(opt_win_.l, opt_win_.t);
		}
	}
	// IFaceResources::adjust_rects @00819a90 with six goods (four market goods).
	const ron::XmlElement& r = *res_el_;
	const IfaceRect title = rect_in(r, "IFACERECT", "market_title_rect", w, h);
	const IfaceRect sell = rect_in(r, "IFACERECT", "market_sell_rect", w, h);
	IfaceRect m[2] = {rect_in(r, "IFACERECT", "market_rect0", w, h), rect_in(r, "IFACERECT", "market_rect1", w, h)};
	IfaceRect rs[2] = {rect_in(r, "IFACERECT", "resource_rect0", w, h), rect_in(r, "IFACERECT", "resource_rect1", w, h)};
	IfaceRect in[2] = {rect_in(r, "IFACERECT", "infra_rect0", w, h), rect_in(r, "IFACERECT", "infra_rect1", w, h)};
	const int head = m[0].t + 12 + title.h();
	const int pitch = sell.h() + 3;
	rs[1].b = pitch * 6 - 3 + head;
	m[0].b = m[1].b = pitch * 4 - 3 + head;
	in[0].b = in[1].b = rs[1].b;
	const int f = res_flags_;
	for (IfaceRect& x : rs) {
		const int d = (f & 2) ? m[(f & 3) == 3].r - x.l - 1 : -x.l;
		x.l += d, x.r += d;
	}
	for (IfaceRect& x : in) {
		const int d = rs[(f >> 1) & 1].r - x.l - 1;
		x.l += d, x.r += d;
	}
	market_rect_ = m[(f & 3) == 3];
	resource_rect_ = rs[(f >> 1) & 1];
	infra_rect_ = in[(f & 6) == 6];
	res_win_ = unite(unite(market_rect_, resource_rect_), infra_rect_);
}

std::vector<std::pair<std::string, IfaceRect>> Hud::named_rects() const {
	std::vector<std::pair<std::string, IfaceRect>> out;
	const int bw = base_.w(), bh = base_.h();
	for (const ron::XmlElement& c : base_el_->children) {
		if (c.name != "IFACERECT" || c.get("name").empty()) continue;
		std::string n = ron::to_lower(c.get("name"));
		// IFACERECTs inside POSITIONING groups (the streamlined mode) are skipped: the first match is the opened mode's.
		bool seen = false;
		for (const auto& kv : out) seen = seen || kv.first == n;
		if (seen) continue;
		IfaceRect r = rect_in(*base_el_, "IFACERECT", c.get("name"), bw, bh);
		// The top-strip rectangles are drawn at the top of the screen (see layout); the rest sit in the bar.
		if (n != "help_button" && n != "menu_button" && n != "cap_area" && n != "pop_cap" && n != "city_cap") r = r.offset(base_.l, base_.t);
		out.push_back({n, r});
	}
	out.push_back({"minimap", map_});
	for (int x = 0; x < 5; x++) {
		for (int y = 0; y < 4; y++) out.push_back({"butt_" + std::to_string(x) + std::to_string(y), card_[x][y]});
	}
	return out;
}

int Hud::option_index(const std::string& english_name) const {
	const std::string want = ron::to_lower(english_name);
	for (size_t i = 0; i < option_info_.size(); i++) {
		if (ron::to_lower(option_info_[i].english) == want) return int(i);
	}
	return -1;
}

ron::IfacePiece Hud::base_piece(const std::string& name) const { return ron::iface_find_piece(*base_el_, name); }

int Hud::stat_spot_at(int x, int y) const {
	for (size_t i = 0; i < stat_spots_.size(); i++)
		if (stat_spots_[i].r.contains(x, y)) return int(i);
	return -1;
}

bool Hud::captures(int x, int y) const {
	if (stat_spot_at(x, y) >= 0) return true;
	for (const IfaceRect* r : {&mid_, &display_btn_, &res_win_}) {
		if (r->contains(x, y)) return true;
	}
	if (slots_shown_ && (left_.contains(x, y) || right_.contains(x, y))) return true;
	if (ml_el_ && minilib_button_rect(5).contains(x, y)) return true;
	if (ml_el_ && minilib_open_) {
		IfaceRect back = minilib_win_;
		back.b = back.t + ron::iface_find_piece(*ml_el_, "back").height;
		if (back.contains(x, y)) return true;
	}
	for (size_t i = 0; i < bar_buttons_.size(); i++) {
		if ((opened_ || i >= 6) && bar_buttons_[i].contains(x, y)) return true;  // the bar buttons hide when streamlined
	}
	const IfaceRect cap = rect_in(*base_el_, "IFACERECT", "cap_area", base_.w(), base_.h());
	if (cap.contains(x, y)) return true;
	const int cx = (ui_w_ - 420) / 2;
	return x >= cx && x < cx + 420 && y >= 0 && y < 25;  // the caption plate (tribe / age spots)
}

// ---------------------------------------------------------------- minimap mapping

void Hud::world_to_minimap(float wx, float wy, const State& s, float& x, float& y) const {
	const float u = (wx - s.world_w / 2) / s.world_w, v = (wy - s.world_h / 2) / s.world_h;
	x = float(map_.l) + float(map_.w()) / 2 * (1 + 1.003f * (u - v));
	y = float(map_.t) + float(map_.h()) / 2 * (1 + 1.003f * (u + v));
}

bool Hud::minimap_to_world(int x, int y, const State& s, float& wx, float& wy) const {
	const float a = (float(x - map_.l) / (float(map_.w()) / 2) - 1) / 1.003f;  // u - v
	const float b = (float(y - map_.t) / (float(map_.h()) / 2) - 1) / 1.003f;  // u + v
	const float u = (a + b) / 2, v = (b - a) / 2;
	wx = std::clamp((u + 0.5f) * s.world_w, 0.0f, s.world_w - 1);
	wy = std::clamp((v + 0.5f) * s.world_h, 0.0f, s.world_h - 1);
	return map_.contains(x, y);
}

// ---------------------------------------------------------------- drawing helpers

void Hud::hdivider(UiRenderer& ui, int x, int y, int w, bool thick) {
	// draw_horiz_divider @0051cf80: the bar tiled (NORMAL), then the end tees.
	const ron::InterfaceTxt& t = ui.interface_txt();
	const IfacePiece bar = t.piece("IFACERENDERMANAGER", thick ? "THICK_HORIZ_BAR" : "THIN_HORIZ_BAR");
	ui.tile(bar, {x, x + w, y, y + bar.height}, kWhite, UiType::Normal);
	const IfacePiece l = t.piece("IFACERENDERMANAGER", thick ? "THICK_TEE[3]" : "THIN_TEE[3]");
	const IfacePiece r = t.piece("IFACERENDERMANAGER", thick ? "THICK_TEE[1]" : "THIN_TEE[1]");
	ui.add(l, float(x - l.width), float(y + (bar.height - l.height) / 2));
	ui.add(r, float(x + w), float(y + (bar.height - r.height) / 2));
}

void Hud::vdivider(UiRenderer& ui, int x, int y, int h, bool thick) {
	const ron::InterfaceTxt& t = ui.interface_txt();
	const IfacePiece bar = t.piece("IFACERENDERMANAGER", thick ? "THICK_VERT_BAR" : "THIN_VERT_BAR");
	ui.tile(bar, {x, x + bar.width, y, y + h}, kWhite, UiType::Normal);
	const IfacePiece top = t.piece("IFACERENDERMANAGER", thick ? "THICK_TEE[0]" : "THIN_TEE[0]");
	const IfacePiece bot = t.piece("IFACERENDERMANAGER", thick ? "THICK_TEE[2]" : "THIN_TEE[2]");
	ui.add(top, float(x + (bar.width - top.width) / 2), float(y - top.height));
	ui.add(bot, float(x + (bar.width - bot.width) / 2), float(y + h));
}

// IFaceButton::on_redraw @007fc730 for an icon button: the cell stretched with HIGHLIGHT (x2) in grey `factor`, then the
// frame overlay (def_overlay_texs0, ALPHA, same colour).
void Hud::draw_icon_button(UiRenderer& ui, const std::string& tex_id, int col, int row, int tx, int ty, const IfaceRect& r, int factor,
                           bool small, bool orange) {
	const uint32_t c = orange ? rgb(factor, factor * 160 / 255, 0) : rgb(factor, factor, factor);
	if (!tex_id.empty()) ui.add(icon_piece(tex_id, col, row, tx, ty, small), float(r.l), float(r.t), float(r.w()), float(r.h()), c, UiType::Highlight);
	if (!small) ui.add(ron::iface_find_piece(*btn_el_, "def_overlay_texs0"), float(r.l), float(r.t), float(r.w()), float(r.h()), c);
}

// The object button's health bar: inset 3 px left, right and bottom, 5 px tall (2 for small icons); black background,
// fill by ObjectData::health_level (>= 90 % green, 25..90 % yellow, < 25 % red).
void Hud::draw_health(UiRenderer& ui, const IfaceRect& r, int hp, int max_hp, bool small) {
	if (max_hp <= 0) return;
	const int h = small ? 2 : 5;
	const float x = float(r.l + 3), y = float(r.b - 3 - h), w = float(r.w() - 6);
	ui.fill(x, y, w, float(h), kBlack);
	const int pct = hp * 100 / max_hp;
	const uint32_t c = pct >= 90 ? kGreen : pct >= 25 ? kYellow : kRed;
	const float fw = (w - 2) * std::clamp(float(hp) / float(max_hp), 0.0f, 1.0f);
	if (small) ui.fill(x, y, w * float(hp) / float(max_hp), float(h), c);
	else ui.fill(x + 1, y + 1, fw, float(h - 2), c);
}

// ---------------------------------------------------------------- panels

void Hud::draw(UiRenderer& ui, const State& s) {
	tip_spots_.clear();
	layout(ui.width(), ui.height());
	slots_shown_ = opened_ || !s.selection.empty();  // GroupData::show_interface (own selection; build mode implies one)
	ui.depth = 0;
	draw_bar(ui, s);
	ui.next_window();
	draw_minimap(ui, s);
	draw_display_button(ui);  // over the minimap frame when streamlined
	ui.next_window();
	draw_stats(ui, s);
	ui.next_window();
	draw_selected(ui, s);
	ui.next_window();
	draw_options(ui, s);
	ui.next_window();
	draw_top_strip(ui, s);
	ui.next_window();
	draw_resources(ui, s);
	ui.next_window();
	draw_mini_library(ui, s);
	ui.next_window();
	draw_tooltip(ui, s);
}

bool Hud::help_key(const std::string& key, Tip& tip, const int* numbers) const {
	const size_t slash = key.rfind('/');
	const size_t n0 = tip.lines.size();
	const bool any = help_key(slash == std::string::npos ? key : key.substr(slash + 1), tip);
	for (size_t i = n0; numbers && i < tip.lines.size(); i++) {
		std::string& l = tip.lines[i];
		for (int k = 0; k < 2; k++) {
			const std::string tag = "$NUMBER" + std::to_string(k);
			for (size_t p; (p = l.find(tag)) != std::string::npos;) l.replace(p, tag.size(), std::to_string(numbers[k]));
		}
	}
	return any;
}

// GOODS/<key> explains collection. The verbose example uses the same stock and rate as the row.
void Hud::good_help(int good, Tip& tip, int stock, int rate) const {
	static const char* keys[6] = {"FOOD", "TIMBER", "WEALTH", "KNOWLEDGE", "METAL", "OIL"};
	if (good < 0 || good >= 6) return;
	Tip body;
	if (!help_key(std::string("GOODS/") + keys[good], body)) return;
	for (std::string& line : body.lines) {
		for (size_t p; (p = line.find("$NUMBER0")) != std::string::npos;) line.replace(p, 8, std::to_string(stock));
		for (size_t p; (p = line.find("$STRING0")) != std::string::npos;) {
			line.replace(p, 8, std::to_string(rate));
			if (rate <= 0 && p > 0 && line[p - 1] == '+') line.erase(p - 1, 1);
		}
		if (line.find('$') == std::string::npos) tip.lines.push_back(std::move(line));
	}
}

// Reuse the normal detail levels and markup. Some bullets (e.g. wonder effects) need
// additional values from the simulation. Keep the other bullets, never show raw tokens.
void Hud::type_help(const std::string& key, Tip& tip, int number, int number1) const {
	Tip body;
	if (!help_key(key, body)) return;
	for (std::string& line : body.lines) {
		for (int k = 0; k < 2; ++k) {
			const int value = k == 0 ? number : number1;
			if (value < 0) continue;
			const std::string token = "$NUMBER" + std::to_string(k);
			for (size_t p; (p = line.find(token)) != std::string::npos;) line.replace(p, token.size(), std::to_string(value));
		}
		if (line.find('$') == std::string::npos) tip.lines.push_back(std::move(line));
	}
}

bool Hud::help_key(const std::string& key, Tip& tip) const {
	bool any = false;
	// Scene::load_help_key @8bd7f0: the key, then key+LV (verbosity < 2) or key+MV, then key+NV (< 3) or key+V.
	// Verbosity 0 (Options > Game > Help Message Detail "None") shows no help text.
	if (verbosity_ <= 0) return false;
	for (const std::string& k : {key, key + (verbosity_ < 2 ? "LV" : "MV"), key + (verbosity_ < 3 ? "NV" : "V")}) {
		auto it = help_.find(k);
		if (it == help_.end()) continue;
		std::string text = it->second;
		for (size_t p; (p = text.find("$HOTKEYSTRING")) != std::string::npos;) text.replace(p, 13, hotkey_);
		size_t a = 0;
		while (a <= text.size()) {
			size_t b = text.find('\n', a);
			if (b == std::string::npos) b = text.size();
			if (b > a) tip.lines.push_back(text.substr(a, b - a));
			a = b + 1;
		}
		any = true;
	}
	return any;
}

std::string Hud::help_key_at(int x, int y) const {
	if (map_.contains(x, y)) return "IFACEMINIMAP_MOUSEOVER";
	if (display_btn_.contains(x, y)) return "MAIN";
	const int bw = base_.w(), bh = base_.h();
	static const char* bar[8] = {"PAUSE", "TOGGLEADVANCED", "PING", "DIPLO", "CHAT", "STATS", "TOGGLEHELP", "MENU"};
	for (size_t i = 0; i < bar_buttons_.size() && i < 8; i++) {
		if ((opened_ || i >= 6) && bar_buttons_[i].contains(x, y)) return bar[i];
	}
	return "";
}

// Scene::prepare_mouseover_text @008b9520 / render_mouseover_text @008bda80 for the command card: after 2 still ticks
// over a button, a box at x 10 above the HUD (bottom = height - 4 - 198), as wide as its widest line (at most half the
// screen), on the black-tinted scroll plate, in the helpbox_size1..5 slots.
void Hud::draw_tooltip(UiRenderer& ui, const State& s) {
	int slot = s.selection.empty() || s.library.shown ? -1 : card_slot_at(hover_x_, hover_y_);
	const Option* op = nullptr;
	for (const Option& o : s.options) {
		if (slot >= 0 && o.grid_x * 4 + o.grid_y == slot) op = &o;
	}
	// Resource panel buttons (IFaceResources::on_button_move @0081b720): toggles 315 / 314 / 316, sell 60 and buy 57
	// with the row's good as the object.
	Option res_op;
	if (!op) {
		const int id = minimap_button_at(hover_x_, hover_y_);
		if (id >= 0) {
			res_op.option = id;
			op = &res_op;
			slot = 400 + id;
		}
	}
	if (!op) {
		// IFaceLibrary::on_button_move @008079c0: RESEARCH with the button's type.
		const int id = library_cell_at(hover_x_, hover_y_, s);
		if (id >= 0) {
			res_op.option = kOptResearch;
			res_op.object = s.library.cell(id).type;
			op = &res_op;
			slot = 300 + id;
		}
	}
	if (!op) {
		// IFaceMiniLibrary::on_button_move: the button's research (RESEARCH with its type).
		const int id = minilib_button_at(hover_x_, hover_y_, s);
		if (id >= 0 && id < 5 && s.minilib.type[id] >= 0) {
			res_op.option = kOptResearch;
			res_op.object = s.minilib.type[id];
			op = &res_op;
			slot = 200 + id;
		}
	}
	if (!op) {
		const int id = res_button_at(hover_x_, hover_y_);
		if (id >= 0) {
			static const int goods[4] = {0, 1, 4, 5};
			static const int toggles[3] = {kOptToggleMarket, kOptToggleResources, kOptToggleInfra};
			if (id < 3) {
				res_op.option = toggles[id];
			} else {
				res_op.option = id < 9 ? kOptSell : kOptBuy;
				res_op.object = goods[(id < 9 ? id - 3 : id - 9)];
			}
			op = &res_op;
			slot = 100 + id;
		}
	}
	Tip ptip;
	bool panel = false;
	if (!op) {
		// Panel spots: QUEUE goes through the option path (title = the item, line = the option's DESC); the others
		// are filled by panel_tip (Options::describe's title + Scene::set_help_type's help key).
		for (const TipSpot& t : tip_spots_) {
			if (!t.r.contains(hover_x_, hover_y_)) continue;
			if (t.option == 166) {
				res_op.option = 166, res_op.object = t.object;
				op = &res_op;
				slot = 800 + t.index;
			} else if (s.panel_tip && s.panel_tip(t.option, t.index, ptip)) {
				panel = true;
				slot = 900 + t.option * 64 + t.index;
			}
			break;
		}
	}
	if (!op && !panel) {
		// StatWin::on_spot_move @7f0b60: a leader line is OPTION_TRIBE (180) with the viewer's tribe for the viewer,
		// else OPTION_DIPLO (163) with that leader.
		const int sp = stat_spot_at(hover_x_, hover_y_);
		if (sp >= 0 && stat_spots_[size_t(sp)].kind == 0) {
			const int who = stat_spots_[size_t(sp)].id;
			res_op.option = who == s.viewer ? 180 : kOptDiplo;
			res_op.object = who == s.viewer ? s.viewer_tribe : who;
			op = &res_op;
			slot = 600 + who;
		}
	}
	// Help keys (MouseOver type 0x4000) over HUD elements, then the map object under the mouse.
	Tip tip;
	int wait = 2;  // MouseOver::describe: objects wait 3 ticks after the hover starts
	if (panel) tip = std::move(ptip);
	if (!op && !panel) {
		const std::string key = help_key_at(hover_x_, hover_y_);
		if (!key.empty() && help_key(key, tip)) {
			slot = 500 + int(std::hash<std::string>()(key) % 1000);
		} else if (s.object_tip && !captures(hover_x_, hover_y_)) {
			int id = 0;
			if (s.object_tip(hover_x_, hover_y_, tip, id)) slot = 2000 + (id & 0x3fffffff), wait = 3;
		}
		if (tip.title.empty() && tip.lines.empty()) {
			if (tip_slot_ != -2) tip_slot_ = -1;  // keep a pending hover_now until something is under it
			return;
		}
	}
	if (tip_slot_ == -2) tip_slot_ = slot, tip_since_ = s.graphic_tick - wait;  // hover_now
	if (slot != tip_slot_) tip_slot_ = slot, tip_since_ = s.graphic_tick;
	if (s.graphic_tick - tip_since_ < wait) return;
	if (op) {
		if (op->option >= 0 && size_t(op->option) < option_info_.size()) {
			const OptionInfo& oi = option_info_[size_t(op->option)];
			tip.title = "{" + oi.name + "}";
			if (!oi.desc.empty()) tip.lines.push_back(oi.desc);
		}
		if (s.describe) s.describe(*op, tip);
	}
	if (tip.title.empty() && tip.lines.empty()) return;
	ron::backend::UiRenderer::Markup m;
	static const char* kTags[5] = {"helpbox_size1", "helpbox_size2", "helpbox_size3", "helpbox_size4", "helpbox_size5"};
	static const uint32_t kColors[5] = {rgb(190, 190, 190), kWhite, rgb(255, 0, 0), kWhite, rgb(0, 128, 0)};
	for (int i = 0; i < 5; i++) {
		m.font[i] = ui.font_tag(kTags[i]);
		if (m.font[i] < 0) m.font[i] = ui.font(ui_w_ >= 1280 ? 14 : 12, ron::kFontBold | (i >= 3 ? ron::kFontItalic : 0));
		m.color[i] = kColors[i];
	}
	m.font[5] = m.font[0], m.color[5] = m.color[0];
	m.shadow = kBlack;
	m.icons = &icons_;
	const int max_w = ui_w_ / 2;  // help_box_width
	std::vector<std::string> lines;
	const std::string tail = tip.cost + tip.hotkey;
	if (tip.title.empty()) {
		// help keys carry their own "{TITLE}: body" markup
	} else if (ui.markup_width(m, tip.title + tail) <= max_w - 5) {
		lines.push_back(tip.title + tail);
	} else {
		lines.push_back(tip.title);
		if (!tail.empty()) lines.push_back(tail);
	}
	if (!tip.lines.empty() && !tip.title.empty()) lines.push_back("");
	for (const std::string& l : tip.lines) {
		// Word wrap to the box width.
		std::string cur;
		size_t i = 0;
		while (i <= l.size()) {
			size_t j = l.find(' ', i);
			if (j == std::string::npos) j = l.size();
			const std::string word = l.substr(i, j - i);
			const std::string next = cur.empty() ? word : cur + " " + word;
			if (!cur.empty() && ui.markup_width(m, next) > max_w) {
				lines.push_back(cur);
				cur = word;
			} else {
				cur = next;
			}
			i = j + 1;
		}
		lines.push_back(cur);
	}
	const ron::FontMetrics* fm = ui.font_metrics(m.font[0]);
	const int lh = fm ? fm->font_height : 14;
	int w = 0;
	for (const std::string& l : lines) w = std::max(w, ui.markup_width(m, l));
	w = std::min(w, max_w);
	const int h = lh * int(lines.size());
	const int bottom = ui_h_ - 4 - 198, x = 10, top = bottom - h;
	ui.scroll(*rm_el_, {x - 8, x + w + 8, top - 4, bottom + 4}, kBlack);  // scroll_pad 8 / 4
	ui.next_layer();
	for (size_t i = 0; i < lines.size(); i++) ui.markup(m, lines[i], float(x), float(top + lh * int(i)));
}

// IFaceMainBase::on_redraw @00811600 (opened) and on_window_redraw @00811b60.
void Hud::draw_bar(UiRenderer& ui, const State& s) {
	const ron::XmlElement& b = *base_el_;
	const int bw = base_.w(), bh = base_.h();
	const bool card_visible = !s.selection.empty();
	// Slot backgrounds (on_window_redraw): the left slot only when none of its panels shows, the right slot when opened.
	const IfacePiece back = ron::iface_find_piece(b, "back");
	if (slots_shown_ && !card_visible) {
		ui.tile(back, left_, kWhite, UiType::Normal);
		ui.border(ron::iface_find_border(b, "back"), left_);
	}
	if (opened_) ui.tile(back, right_, kWhite, UiType::Normal);
	ui.next_layer();
	// The bar across the top 34 px: over the left slot when it shows, across the whole HUD when opened; then the clock.
	const IfacePiece bar = ron::iface_find_piece(b, "bar");
	if (opened_) ui.tile(bar, {base_.l, base_.r, base_.t, base_.t + 34});
	else if (slots_shown_) ui.tile(bar, {left_.l, left_.r, base_.t, base_.t + 34});
	ui.next_layer();
	if (opened_) {
		const IfaceRect timer = rect_in(b, "IFACERECT", "timer_area2", bw, bh).offset(base_.l, base_.t);
		ui.add(ron::iface_find_piece(b, "time_back"), float(timer.l), float(timer.t), float(timer.w()), float(timer.h()), kWhite, UiType::Normal);
		// draw_button_row_area: "<speed>: H:MM:SS", font clock_size, white with a 1,1 black shadow; blinks off while paused.
		static const char* const speeds[4] = {"Very Slow", "Slow", "Normal", "Fast"};
		const int f = ui.font_tag("clock_size");
		if (!(s.paused && (s.graphic_tick & 8)))
			ui.text_centered(f, std::string(s.paused ? "Paused" : speeds[std::clamp(s.speed, 0, 3)]) + ": " + clock_text(s.frame) +
			                        (s.cannon_left >= 0 ? "  (CT: " + std::to_string(s.cannon_left) + ")" : std::string()),
			                    timer, kWhite, kBlack);
	}
	// Frame edges (tile_random): the left edge with the left slot; streamlined, the bottom edge under the left slot
	// and the end cap at its right edge; opened, the bottom and right edges.
	if (slots_shown_) ui.tile(ron::iface_find_piece(b, "left_tile"), rect_in(b, "IFACERECT", "left_tile", bw, bh).offset(base_.l, base_.t));
	if (!opened_) {
		if (slots_shown_) {
			ui.tile(ron::iface_find_piece(b, "left_tile_only"), rect_in(b, "IFACERECT", "left_tile_only", bw, bh).offset(base_.l, base_.t));
			const IfacePiece cap = ron::iface_find_piece(b, "streamlined_end_cap");
			ui.add(cap, float(left_.r), float(base_.b - cap.height));
		}
	} else {
		for (int i = 0; i < 2; i++) {
			ui.tile(ron::iface_find_piece(b, "right_tile", i), rect_in(b, "IFACERECT", "right_tile", bw, bh, i).offset(base_.l, base_.t));
		}
		// Bar buttons: their tex at native size (attached buttons: visible only when opened).
		const char* names[6] = {"pause", "advanced_options", "ping", "diplo", "chat", "stats"};
		for (int i = 0; i < 6; i++) {
			const ron::XmlElement* e = ron::iface_child(b, "BUTTON", names[i]);
			if (!e) continue;
			const ron::XmlElement* t = ron::iface_child(*e, "IFACETEX", "tex");
			if (t) ui.add(ron::iface_piece(*t), float(bar_buttons_[size_t(i)].l), float(bar_buttons_[size_t(i)].t));
		}
		// The cannon button (attached: opened only), greyed when disabled.
		if (s.cannon > 0) {
			if (const ron::XmlElement* e = ron::iface_child(b, "BUTTON", "cannon"))
				if (const ron::XmlElement* t = ron::iface_child(*e, "IFACETEX", "tex"))
					ui.add(ron::iface_piece(*t), float(cannon_btn_.l), float(cannon_btn_.t), 0, 0, s.cannon == 2 ? kWhite : 0xFF707070u);
		}
	}
	ui.next_layer();
}

void Hud::draw_display_button(UiRenderer& ui) {
	const ron::XmlElement& b = *base_el_;
	// The display (collapse) button: a vertical 3-slice with three arrows in the middle (on_button_redraw @00811020),
	// pointing right when opened, left when streamlined.
	ui.vexpander(ron::iface_find_piece(b, "collapse_button_up0"), ron::iface_find_piece(b, "collapse_button_up1"),
	             ron::iface_find_piece(b, "collapse_button_up2"), display_btn_);
	const IfacePiece arrow = ron::iface_find_piece(b, opened_ ? "collapse_button_arrow_right" : "collapse_button_arrow_left");
	const int ay = display_btn_.t + (display_btn_.h() - 3 * arrow.height - 4) / 2;
	for (int k = 0; k < 3; k++) {
		ui.add(arrow, float(display_btn_.l + (display_btn_.w() - arrow.width) / 2), float(ay + k * (arrow.height + 2)));
	}
	ui.next_layer();
}

// The top-of-screen strip: caption, cap area (pop cap, city cap), help and menu buttons.
void Hud::draw_top_strip(UiRenderer& ui, const State& s) {
	const ron::XmlElement& b = *base_el_;
	const int bw = base_.w(), bh = base_.h();
	// draw_caption @0080f360: 105 + 10 x 21 + 105 = 420 px, centred; nation and age, 14 px, (212,212,212).
	const int cx = (ui_w_ - 420) / 2;
	const IfacePiece mid = ron::iface_find_piece(b, "caption_ends_mid");
	ui.add(ron::iface_find_piece(b, "caption_ends_left"), float(cx), 0);
	for (int k = 0; k < 10; k++) ui.add(mid, float(cx + 105 + k * 21), 0);
	ui.add(ron::iface_find_piece(b, "caption_ends_right"), float(cx + 315), 0);
	ui.next_layer();
	ui.text_centered(ui.font(14), s.caption, {cx, cx + 420, -2, 23}, rgb(212, 212, 212));
	// draw_cap_area @00810370: border3 around the cap area and around help + menu (inset -4).
	const IfaceRect cap = rect_in(b, "IFACERECT", "cap_area", bw, bh);
	const IfaceRect help = rect_in(b, "IFACERECT", "help_button", bw, bh), menu = rect_in(b, "IFACERECT", "menu_button", bw, bh);
	const IfaceBorder border3 = ron::iface_find_border(*rm_el_, "border3");
	ui.border(border3, cap);
	const IfaceRect hm = unite(help, menu);
	ui.border(border3, {hm.l - 4, hm.r + 4, hm.t - 4, hm.b + 4});
	ui.next_layer();
	ui.add(ron::iface_find_piece(b, "help_button"), float(help.l), float(help.t), float(help.w()), float(help.h()));
	ui.add(ron::iface_find_piece(b, "menu_button"), float(menu.l), float(menu.t), float(menu.w()), float(menu.h()));
	// draw_pop_cap @0080ff90 / draw_city_cap @0080fbe0: plate, icon scaled to the rect height, "a/b" in digit set 0.
	auto plate = [&](const IfaceRect& r, uint32_t c) {
		ui.expander(ron::iface_find_piece(*res_el_, "resource_item_tex0"), ron::iface_find_piece(*res_el_, "resource_item_tex1"),
		            ron::iface_find_piece(*res_el_, "resource_item_tex2"), r, c, UiType::Highlight);
	};
	auto capbox = [&](const char* name, const std::string& text, bool red, int statx) {
		const IfaceRect r = rect_in(b, "IFACERECT", name, bw, bh);
		tip_spots_.push_back({r, 176, statx});  // Spot OPTION_STATX (0 pop cap, 2 city cap)
		plate(r, red ? kRed : kPlate);
		ui.next_layer();
		const IfacePiece icon = ron::iface_find_piece(b, name);
		const int iw = icon.height > 0 ? icon.width * r.h() / icon.height : 0;
		ui.add(icon, float(r.l), float(r.t), float(iw), float(r.h()), kWhite, UiType::Normal);
		const int tw = ui.digits_width(text, 0);
		ui.write_digits(text, float(r.l + iw + (r.w() - iw - tw) / 2), float(r.t + (r.h() - ui.digits_height(0)) / 2), kWhite, 0);
		ui.next_layer();
	};
	const bool pop_limit = s.res.live && s.res.pop_cap > 0 && s.res.pop >= s.res.pop_cap;
	capbox("pop_cap", std::to_string(s.res.pop) + "/" + std::to_string(s.res.pop_cap), pop_limit && (s.graphic_tick & 8), 0);
	capbox("city_cap", std::to_string(s.res.cities) + "/" + std::to_string(s.res.city_limit), false, 2);
}

// IFaceResources::on_redraw @0081b3b0: market | resources | infrastructure.
void Hud::draw_resources(UiRenderer& ui, const State& s) {
	const ron::XmlElement& r = *res_el_;
	const int w = ui_w_, h = ui_h_;
	IfaceBorder bd;
	for (int i = 0; i < 4; i++) {
		bd.slot[i] = ron::iface_find_piece(r, "corner_tex" + std::to_string(i));
		bd.slot[4 + i] = ron::iface_find_piece(r, "side_tex" + std::to_string(i));
	}
	auto plate = [&](const IfaceRect& rc, uint32_t c) {
		ui.expander(ron::iface_find_piece(r, "resource_item_tex0"), ron::iface_find_piece(r, "resource_item_tex1"),
		            ron::iface_find_piece(r, "resource_item_tex2"), rc, c, UiType::Highlight);
	};
	// A vertical toggle (on_button_redraw @0081af70): top / tiled middle / bottom, arrows down the middle.
	auto vtoggle = [&](const IfaceRect& rc, bool open) {
		const IfacePiece top = ron::iface_find_piece(r, "top_vert_button_tex0"), bot = ron::iface_find_piece(r, "bottom_vert_button_tex0");
		ui.add(top, float(rc.l), float(rc.t));
		ui.tile(ron::iface_find_piece(r, "mid_vert_button_tex0"), {rc.l, rc.l + top.width, rc.t + top.height, rc.b - bot.height}, kWhite,
		        UiType::Normal);
		ui.add(bot, float(rc.l), float(rc.b - bot.height));
		const IfacePiece a = ron::iface_find_piece(r, open ? "left_arrow_tex" : "right_arrow_tex");
		const int ay = rc.t + (rc.h() - 3 * a.height - 4) / 2;
		for (int k = 0; k < 3; k++) ui.add(a, float(rc.l + (rc.w() - a.width) / 2), float(ay + k * (a.height + 2)));
	};
	// Market (draw_market_area @00818f20): toggle, then when open the buy | sell title and a button pair per market good.
	ui.border(bd, {market_rect_.l + 1, market_rect_.r - 1, market_rect_.t + 1, market_rect_.b - 1});
	vtoggle(res_button_rect(0), (res_flags_ & 3) == 3);
	if ((res_flags_ & 3) == 3) {
		const IfaceRect m = market_rect_;
		const IfaceRect title = rect_in(r, "IFACERECT", "market_title_rect", w, h).offset(m.l, m.t);
		const IfaceRect buy0 = rect_in(r, "IFACERECT", "market_buy_rect", w, h).offset(m.l, m.t);
		const IfaceRect sell0 = rect_in(r, "IFACERECT", "market_sell_rect", w, h).offset(m.l, m.t);
		ui.next_layer();
		plate(title, kPlate);
		ui.next_layer();
		const int f = ui.font(14);
		const int mid = (buy0.r + sell0.l) / 2;
		auto label = [&](int opt) { return opt < int(option_info_.size()) ? option_info_[size_t(opt)].name : std::string(); };
		ui.text_centered(f, label(kOptBuy), {title.l, mid, title.t, title.b}, kGrey);
		ui.text_centered(f, label(kOptSell), {mid, title.r, title.t, title.b}, kGrey);
		hdivider(ui, title.l, title.b, title.w(), true);
		const int pitch = buy0.h() + 3;
		vdivider(ui, mid - 1, buy0.t, pitch * 4 - 3, false);
		// draw_market_button @00817ba0: 3-slice (pressed: tex1x, content +1,+1), HIGHLIGHT, tint sell 0x007B9B /
		// buy 0x006C1E, x2/3 disabled; the price in digit set 1, white (grey disabled).
		static const int goods[4] = {0, 1, 4, 5};  // food, timber, metal, oil
		for (int i = 0; i < 4; i++) {
			const int good = goods[i];
			for (int sell = 0; sell < 2; sell++) {
				const int id = (sell ? 3 : 9) + i;
				const IfaceRect b = res_button_rect(id);
				const int price = sell ? s.res.sell[size_t(good)] : s.res.buy[size_t(good)];
				const bool on = s.res.live && s.res.can_trade &&
				                (sell ? s.res.stock[size_t(good)] >= 100 : s.res.stock[2] >= price);
				const bool down = pressed_res_ == id && b.contains(hover_x_, hover_y_);
				uint32_t c = sell ? 0x007B9B : 0x006C1E;
				if (!on) c = (((c >> 16 & 255) * 2 / 3) << 16) | (((c >> 8 & 255) * 2 / 3) << 8) | ((c & 255) * 2 / 3);
				c |= 0xFF000000;
				const std::string t = down ? "market_button_tex1" : "market_button_tex0";
				ui.next_layer();
				ui.expander(ron::iface_find_piece(r, t + "0"), ron::iface_find_piece(r, t + "1"), ron::iface_find_piece(r, t + "2"), b, c,
				            UiType::Highlight);
				ui.next_layer();
				// update_visibility @0081ba60 sets the price to -1 without a market or the buy / sell right: no digits.
				if (!s.res.live || !s.res.can_trade) continue;
				const std::string d = std::to_string(price);
				const int o = down ? 1 : 0;
				ui.write_digits(d, float(b.l + (b.w() - ui.digits_width(d, 1)) / 2 + o), float(b.t + (b.h() - ui.digits_height(1)) / 2 + o),
				                on ? kWhite : kGrey, 1);
			}
			if (i < 3) hdivider(ui, buy0.l, buy0.b + pitch * i, sell0.r - buy0.l, false);
		}
	}
	ui.next_layer();
	// Resources (draw_resource_area @00818cc0).
	const IfaceRect a = resource_rect_;
	ui.border(bd, {a.l + 1, a.r - 1, a.t + 1, a.b - 1});
	const IfaceRect btn = rect_in(r, "IFACERECT", "resource_button_rect1", w, h);
	vdivider(ui, a.l + btn.r, a.t + btn.t, btn.h(), true);
	const IfaceRect caprc = rect_in(r, "IFACERECT", "resource_cap_rect", w, h).offset(a.l, a.t);
	ui.next_layer();
	{
		// draw_cap @00819370: plate, cap icon at height - 2, "+N" in green (N = min resource_cap / 16).
		tip_spots_.push_back({caprc, 176, 1});  // OPTION_STATX 1 (commerce cap)
		plate(caprc, kPlate);
		ui.next_layer();
		const IfacePiece icon = ron::iface_find_piece(r, "cap_tex");
		const int ih = caprc.h() - 2, iw = icon.width * ih / std::max(1, icon.height);
		ui.add(icon, float(caprc.l + 1), float(caprc.t + 1), float(iw), float(ih));
		const std::string t = "+" + std::to_string(s.res.commerce_cap);
		ui.write_digits(t, float(caprc.l + 1 + iw + (caprc.w() - 1 - iw - ui.digits_width(t, 0)) / 2),
		                float(caprc.t + (caprc.h() - ui.digits_height(0)) / 2), kGreen, 0);
	}
	// The toggle button with its arrow.
	{
		const IfaceRect b = btn.offset(a.l, a.t);
		ui.add(ron::iface_find_piece(r, "resource_button_tex"), float(b.l), float(b.t));
		const IfacePiece arrow = ron::iface_find_piece(r, (res_flags_ & 2) ? "up_arrow_tex" : "down_arrow_tex");
		ui.add(arrow, float(b.l + (b.w() - arrow.width) / 2), float(b.t + (b.h() - arrow.height) / 2));
	}
	if (res_flags_ & 2) {
		const IfaceRect u = unite(btn, rect_in(r, "IFACERECT", "resource_cap_rect", w, h));
		hdivider(ui, a.l + u.l, a.t + u.b, u.w(), true);
		IfaceRect row = rect_in(r, "IFACERECT", "resource_item_rect", w, h).offset(a.l, a.t);
		static const int order[6] = {0, 1, 4, 5, 2, 3};  // good_order: food, timber, metal, oil, wealth, knowledge
		const IfacePiece first = ron::iface_find_piece(r, "first_good_tex");
		for (int i = 0; i < 6; i++) {
			const int good = order[i];
			// draw_resource @00818840: plate, icon (first_good_tex + 25 * good) at x + 1, stockpile at x + 29 in digit
			// set 0, then "/" and "+rate" in grey.
			// RED for 8 ticks after a failed order (Console::flash_resource), else YELLOW blinking while over cap; the
			// text turns black on either.
			const bool red = (s.res.flash >> good) & 1;
			const bool yellow = !red && ((s.res.over_cap >> good) & 1) && !(s.graphic_tick & 8);
			const bool hi = red || yellow;
			tip_spots_.push_back({row, 165, good});  // on_spot_move: MouseOver type 0x200, OPTION_GOOD with the good
			ui.next_layer();
			plate(row, red ? kRed : yellow ? kYellow : kPlate);
			ui.next_layer();
			IfacePiece icon = first;
			icon.left += (first.width + 4) * good;
			ui.add(icon, float(row.l + 1), float(row.t + (row.h() - icon.height) / 2));
			const int dy = row.t + (icon.height - ui.digits_height(0)) / 2 - 1;
			int x = row.l + 1 + icon.width + 7;
			x += ui.write_digits(std::to_string(s.res.stock[size_t(good)]), float(x), float(dy), hi ? kBlack : kWhite, 0);
			x += ui.write_digits("/", float(x), float(dy), hi ? kBlack : kGrey, 0);
			const int rate = s.res.rate[size_t(good)];
			ui.write_digits(rate > 0 ? "+" + std::to_string(rate) : std::to_string(rate), float(x), float(dy), hi ? kBlack : kGrey, 0);
			if (i < 5) hdivider(ui, row.l, row.b, row.w(), false);
			row = row.offset(0, row.h() + 3);
		}
	}
	ui.next_layer();
	// Infrastructure (draw_infra_area @00818270): toggle at the right; when open a thin divider left of it and a row
	// per good (draw_infra @00817f30): plate, first_good_cap_tex + 20 * good, "workers" white, "/limit" grey.
	ui.border(bd, {infra_rect_.l + 1, infra_rect_.r - 1, infra_rect_.t + 1, infra_rect_.b - 1});
	vtoggle(res_button_rect(2), (res_flags_ & 6) == 6);
	if ((res_flags_ & 6) == 6) {
		const IfaceRect in = infra_rect_;
		const IfaceRect tb = rect_in(r, "IFACERECT", "infra_button_rect1", w, h).offset(in.l, in.t);
		vdivider(ui, tb.l - 3, in.t + 1, in.h() - 2, true);
		IfaceRect row = rect_in(r, "IFACERECT", "infra_item_rect", w, h).offset(in.l, in.t);
		static const int order[6] = {0, 1, 4, 5, 2, 3};  // good_order
		const IfacePiece first = ron::iface_find_piece(r, "first_good_cap_tex");
		static const int statx[6] = {4, 5, 3, 7, 6, 8};  // spot ids by good: farmers, woodcutters, caravans, scholars, miners, oil
		for (int i = 0; i < 6; i++) {
			const int good = order[i];
			tip_spots_.push_back({row, 176, statx[good]});
			ui.next_layer();
			plate(row, kPlate);
			ui.next_layer();
			IfacePiece icon = first;
			icon.left += (first.width + 1) * good;
			ui.add(icon, float(row.l), float(row.t + (row.h() - icon.height) / 2));
			const int dy = row.t + (row.h() - ui.digits_height(0)) / 2;
			int x = row.l + icon.width + 2;
			x += ui.write_digits(std::to_string(s.res.workers[size_t(good)]), float(x), float(dy), kWhite, 0);
			x += ui.write_digits("/", float(x), float(dy), kGrey, 0);
			ui.write_digits(std::to_string(s.res.worker_limit[size_t(good)]), float(x), float(dy), kGrey, 0);
			if (i < 5) hdivider(ui, row.l, row.b, row.w(), false);
			row = row.offset(0, row.h() + 3);
		}
	}
	ui.next_layer();
}

void Hud::draw_progress(UiRenderer& ui, const IfaceRect& r, const IfacePiece& bar, float p, uint32_t tint) {
	if (p <= 0) return;
	const uint32_t dim = (tint & 0x00FFFFFF) | 0xBA000000;
	if (p >= 1) {
		ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), dim);
		return;
	}
	const int x = int(float(r.w() + bar.width) * p);
	if (x < bar.width) {
		ui.add_sub(bar, float(bar.width - x), 0, float(x), float(bar.height), float(r.l), float(r.t), float(x), float(r.h()), dim, UiType::Alpha);
	} else {
		if (x - bar.width > 0) ui.fill(float(r.l), float(r.t), float(x - bar.width), float(r.h()), dim);
		const int vis = std::min(bar.width, r.w() - (x - bar.width));
		ui.add_sub(bar, 0, 0, float(vis), float(bar.height), float(r.l + x - bar.width), float(r.t), float(vis), float(r.h()),
		           tint | 0xFF000000, UiType::Alpha);
	}
}

// IFaceLibrary (interface.xml IFACELIBRARY "main", 319 x 168 at the left window's origin) buttons by Library::cell id.
IfaceRect Hud::library_cell_rect(int id) const {
	const ron::XmlElement& e = *lib_el_;
	const int w = left_.w(), h = left_.h();
	IfaceRect r;
	if (id < 7) r = rect_in(e, "BUTTON", "age", w, h, id);
	else if (id < 35) r = rect_in(e, "BUTTON", "tech" + std::to_string((id - 7) / 7), w, h, (id - 7) % 7);
	else if (id == 35) r = rect_in(e, "BUTTON", "cat_age", w, h);
	else if (id < 40) r = rect_in(e, "BUTTON", "cat", w, h, id - 36);
	else r = rect_in(e, "BUTTON", "final_jep", w, h, id - 40);
	return r.offset(left_.l, left_.t);
}

int Hud::library_cell_at(int x, int y, const State& s) const {
	if (!lib_el_ || !s.library.shown || !left_.contains(x, y)) return -1;
	for (int id = 0; id < Library::kCells; id++) {
		const LibCell& c = s.library.cell(id);
		if (c.type >= 0 && library_cell_rect(id).contains(x, y)) return id;
	}
	return -1;
}

// IFaceLibrary::on_redraw @008071d0 (back) and on_button_redraw
// @00807b00 (the button, unless no_draw; age_overlay / cat_overlay; then the progress sweep in percent_color).
void Hud::draw_library(UiRenderer& ui, const State& s) {
	const ron::XmlElement& e = *lib_el_;
	if (s.library.finals) {
		draw_final_techs(ui, s);
		return;
	}
	// (IFACEOPTIONS' misc_tile / misc / blank_button pieces belong to on_redraw's disabled branch: Hud::draw_options.)
	ui.add(ron::iface_find_piece(e, "back"), float(left_.l), float(left_.t));
	ui.next_layer();
	if (s.library.partial_span) {
		// draw_button_underlays @00806960: under each visible age button, its 46x39 strip of age_underlay (the piece
		// moved right by (width + 1) per age), at the button's rect - (5, 1); the first loses 4 px on the left, the
		// last 4 px on the right.
		const IfacePiece u = ron::iface_find_piece(e, "age_underlay");
		for (int i = 0; i < 7; i++) {
			if (s.library.age[i].type < 0) continue;
			const IfaceRect r = library_cell_rect(i);
			IfacePiece p = u;
			const int dx = (u.width + 1) * i;
			p.left += dx;
			float x = float(r.l - 5), w = float(u.width);
			if (i == 0) p.left += 4, p.width -= 4, x += 4, w -= 4;
			if (i == 6) p.width -= 4, w -= 4;
			ui.add(p, x, float(r.t - 1), w, float(u.height));
		}
		ui.next_layer();
	}
	// The category column's own art (BUTTON cat_age / cat > IFACETEX tex).
	auto button_tex = [&](const std::string& name, int nth) {
		int k = 0;
		for (const ron::XmlElement& c : e.children) {
			if (c.name != "BUTTON" || c.get("name") != name) continue;
			if (k++ == nth) return ron::iface_find_piece(c, "tex");
		}
		return IfacePiece{};
	};
	for (int id = 0; id < 40; id++) {
		const LibCell& c = s.library.cell(id);
		const IfaceRect r = library_cell_rect(id);
		const bool hover = r.contains(hover_x_, hover_y_);
		const bool held = pressed_lib_ == id && hover;
		const int factor = !c.enabled ? 0x40 : held ? 0x80 : hover ? 0xa4 : 0x80;
		const uint32_t col = rgb(factor, factor, factor);
		const bool age_like = id < 7 || id == 35;
		const IfacePiece overlay = ron::iface_find_piece(e, std::string(age_like ? "age_overlay" : "cat_overlay") + (held ? "1" : "0"));
		ui.next_layer();
		if (id >= 35) {
			ui.add(button_tex(id == 35 ? "cat_age" : "cat", id == 35 ? 0 : id - 36), float(r.l), float(r.t), float(r.w()), float(r.h()), col,
			       UiType::Highlight);
			if (c.type >= 0) ui.add(overlay, float(r.l), float(r.t), float(r.w()), float(r.h()), col);
			continue;
		}
		if (c.type < 0 || !c.draw) continue;
		ui.add(icon_piece(c.icon.tex_id, c.icon.tex_col, c.icon.tex_row, c.icon.tex_x, c.icon.tex_y, false), float(r.l), float(r.t), float(r.w()),
		       float(r.h()), col, UiType::Highlight);
		ui.add(overlay, float(r.l), float(r.t), float(r.w()), float(r.h()), col);
		if (c.progress > 0) {
			ui.next_layer();
			draw_progress(ui, r, ron::iface_find_piece(e, id < 7 ? "age_progress" : "tech_progress"), c.progress, c.tint);
		}
	}
	ui.next_layer();
}

// The final techs view: IFaceLibrary::on_redraw @008071d0 draws only jep_back0; on_button_redraw @00807b00 per
// "final_jep" button i (type 579 + i), rects relative to the button:
// - researched: jep_tech_button i lit (the row under it: top + height + 1), jep_star, jep_overlay i at
//   jep_overlay_complete;
// - being researched: lit button, jep_overlay i at jep_overlay, jep_bar i, jep_bar_fill cut to the progress and
//   tinted HOT_RED / CYAN / GREEN / YELLOW by i;
// - available: lit button and jep_overlay i at jep_overlay;
// - disabled: the unlit button only under the mouse (passover), else nothing (the back shows it).
void Hud::draw_final_techs(UiRenderer& ui, const State& s) {
	const ron::XmlElement& e = *lib_el_;
	const int w = left_.w(), h = left_.h();
	ui.add(ron::iface_find_piece(e, "jep_back0"), float(left_.l), float(left_.t));
	static const uint32_t kTint[4] = {0xFFFF6464, 0xFF00FFFF, 0xFF00FF00, 0xFFFFFF00};
	auto at = [&](const char* name, const IfaceRect& b) {
		const IfaceRect r = rect_in(e, "IFACERECT", name, w, h);
		return IfaceRect{b.l + r.l, b.l + r.r, b.t + r.t, b.t + r.b};
	};
	for (int i = 0; i < 4; i++) {
		const LibCell& c = s.library.fin[i];
		if (c.type < 0) continue;
		const IfaceRect b = library_cell_rect(40 + i);
		IfacePiece btn = ron::iface_find_piece(e, "jep_tech_button", i);
		const IfacePiece overlay = ron::iface_find_piece(e, "jep_overlay", i);
		const bool researching = c.progress > 0 && c.progress < 1;
		ui.next_layer();
		if (c.progress < 1 && !researching && !c.enabled) {
			if (b.contains(hover_x_, hover_y_)) ui.add(btn, float(b.l), float(b.t));
			continue;
		}
		btn.top += btn.height + 1;
		ui.add(btn, float(b.l), float(b.t));
		ui.next_layer();
		if (c.progress >= 1) {
			const IfaceRect st = at("jep_star", b), oc = at("jep_overlay_complete", b);
			ui.add(ron::iface_find_piece(e, "jep_star"), float(st.l), float(st.t), float(st.w()), float(st.h()));  // NORMAL in the exe; its black is cut there by the alpha test
			ui.add(overlay, float(oc.l), float(oc.t), float(oc.w()), float(oc.h()));
			continue;
		}
		const IfaceRect o = at("jep_overlay", b);
		ui.add(overlay, float(o.l), float(o.t), float(o.w()), float(o.h()));
		if (!researching) continue;
		const IfaceRect br = at("jep_bar", b), fr = at("jep_bar_fill", b);
		ui.add(ron::iface_find_piece(e, "jep_bar", i), float(br.l), float(br.t), float(br.w()), float(br.h()));
		ui.next_layer();
		const IfacePiece fill = ron::iface_find_piece(e, "jep_bar_fill");
		const float fw = float(fr.w()) * c.progress, sw = float(fill.width) * c.progress;
		ui.add_sub(fill, 0, 0, sw, float(fill.height), float(fr.l), float(fr.t), fw, float(fr.h()), kTint[i], UiType::Alpha);
	}
	ui.next_layer();
}

// IFaceMiniLibrary buttons (interface.xml): 0 military, 1 civic, 2 commerce, 3 science, 4 age, 5 toggle (toggle @00813860
// moves it to max_button_rect while open, min_button_rect while minimised).
IfaceRect Hud::minilib_button_rect(int id) const {
	static const char* kNames[5] = {"military_button", "civic_button", "commerce_button", "science_button", "age_button"};
	const ron::XmlElement& e = *ml_el_;
	const int w = minilib_win_.w(), h = minilib_win_.h();
	if (id == 5) {
		const IfaceRect b = rect_in(e, "BUTTON", "toggle", w, h);
		const IfaceRect at = rect_in(e, "IFACERECT", minilib_open_ ? "max_button_rect" : "min_button_rect", w, h);
		return IfaceRect{at.l, at.l + b.w(), at.t, at.t + b.h()}.offset(minilib_win_.l, minilib_win_.t);
	}
	return rect_in(e, "BUTTON", kNames[id], w, h).offset(minilib_win_.l, minilib_win_.t);
}

int Hud::minilib_button_at(int x, int y, const State& s) const {
	if (!ml_el_) return -1;
	if (minilib_button_rect(5).contains(x, y)) return 5;
	if (!minilib_open_ || !s.minilib.valid) return -1;
	for (int i = 0; i < 5; i++) {
		if (minilib_button_rect(i).contains(x, y)) return i;
	}
	return -1;
}

// IFaceMiniLibrary::on_redraw @00814210 (back, per-category ticks) and on_button_redraw @00813f90 (toggle tab,
// progress: the done part tinted with the button colour at alpha 0xBA, then age_progress / tech_progress at its edge).
void Hud::draw_mini_library(UiRenderer& ui, const State& s) {
	if (!ml_el_ || !s.minilib.valid) return;
	const ron::XmlElement& e = *ml_el_;
	const IfaceRect win = minilib_win_;
	const int w = win.w(), h = win.h();
	if (minilib_open_) {
		ui.add(ron::iface_find_piece(e, "back"), float(win.l), float(win.t));
		ui.next_layer();
		static const char* kCats[4] = {"military", "civic", "commerce", "science"};
		const IfaceRect off = rect_in(e, "IFACERECT", "tick_offset_rect", w, h);
		for (int c = 0; c < 4; c++) {
			const IfacePiece tick = ron::iface_find_piece(e, std::string(kCats[c]) + "_tick");
			const IfaceRect at = rect_in(e, "IFACERECT", std::string(kCats[c]) + "_tick_rect", w, h).offset(win.l, win.t);
			int x = at.l;
			for (int k = 0; k < s.minilib.ticks[c]; k++) {
				ui.add(tick, float(x), float(at.t));
				x += off.w() + tick.width;
			}
		}
		for (int i = 0; i < 5; i++) {
			const int t = s.minilib.type[i];
			if (t < 0) continue;
			const IfaceRect r = minilib_button_rect(i);
			const bool hover = r.contains(hover_x_, hover_y_);
			const bool held = pressed_ml_ == i && hover;
			const int factor = !s.minilib.enabled[i] ? 0x40 : held ? 0x80 : hover ? 0xa4 : 0x80;
			const Option& ic = s.minilib.icon[i];
			ui.next_layer();
			draw_icon_button(ui, ic.tex_id, ic.tex_col, ic.tex_row, ic.tex_x, ic.tex_y, r, factor, false);
			// ORANGE for the age; get_tech_color per line: HOT_RED, CYAN, GREEN, YELLOW.
			static const uint32_t kTint[5] = {rgb(255, 100, 100), rgb(0, 255, 255), rgb(0, 255, 0), rgb(255, 255, 0), rgb(255, 160, 0)};
			ui.next_layer();
			draw_progress(ui, r, ron::iface_find_piece(e, i == 4 ? "age_progress" : "tech_progress"), s.minilib.progress[i], kTint[i]);
		}
		ui.next_layer();
	}
	const IfaceRect tg = minilib_button_rect(5);
	ui.add(ron::iface_find_piece(e, minilib_open_ ? "min_button_tex" : "max_button_tex"), float(tg.l), float(tg.t));
	ui.next_layer();
}

// IFaceMiniMap::on_redraw @008152e0 (the frame) and WorldMap::on_redraw @008c81f0 (background, fog, blips, view box).
// StatWin::draw_normal_stats @7ebd20 (stat_mode 0). The window's right edge is the screen's and its bottom the minimap's
// top (StatWin::init: screen_ys - 196). Lines go bottom-up from the last entry; each is written right to left: the
// diplomacy letters (each centred in the widest letter's width), score, territory, age2, age (each right-aligned in
// its column's widest text, 5 px apart), the pointer (pointer_tex 0 white under pointer_tex 1 in the unit colour)
// and the name (markup: the wonder count's #ICON46), over the "gradient" in the neon colour from the name column to
// the right edge. A defeated leader's name takes data_defeat_size and a red strike line. Line pitch: max(font
// height, pointer height).
void Hud::draw_stats(UiRenderer& ui, const State& s) {
	stat_spots_.clear();
	if (!stat_el_) return;
	if (s.stats.empty()) {
		draw_stat_entries(ui, s);
		return;
	}
	const int f_norm = ui.font_tag("data_size"), f_def = ui.font_tag("data_defeat_size");
	const int f0 = f_norm >= 0 ? f_norm : ui.font(12, ron::kFontBold);
	const int fd = f_def >= 0 ? f_def : f0;
	const ron::FontMetrics* fm = ui.font_metrics(f0);
	const int fh = fm ? fm->font_height : 14;
	const IfacePiece ptr0 = ron::iface_find_piece(*stat_el_, "pointer_tex", 0), ptr1 = ron::iface_find_piece(*stat_el_, "pointer_tex", 1);
	const IfacePiece grad = ron::iface_find_piece(*stat_el_, "gradient");
	const int pitch = std::max(fh, ptr0.height);
	ron::backend::UiRenderer::Markup m;
	for (int i = 0; i < 6; i++) m.font[i] = f0, m.color[i] = kWhite;
	m.shadow = kBlack;
	m.icons = &icons_;
	auto name_text = [](const StatLine& l) { return l.wonder.empty() ? l.name : l.name + " (" + l.wonder + ")"; };
	// calc_column_widths @7eff90: the widest text per column (relations: the widest of "*", "A", "P", "W").
	int w_rel = 0, w_name = 0, w_age = 0, w_age2 = 0, w_terr = 0, w_score = 0, w_econ = 0;
	for (const char* t : {"*", "A", "P", "W"}) w_rel = std::max(w_rel, ui.text_width(f0, t));
	for (const StatLine& l : s.stats) {
		w_name = std::max(w_name, ui.markup_width(m, name_text(l)));
		w_age = std::max(w_age, ui.text_width(f0, l.age));
		w_age2 = std::max(w_age2, ui.text_width(f0, l.age2));
		w_terr = std::max(w_terr, ui.text_width(f0, l.territory));
		w_score = std::max(w_score, ui.text_width(f0, l.score));
		w_econ = std::max(w_econ, ui.text_width(f0, l.econ));
	}
	const int right = ui.width(), bottom = minimap_win_.t;
	int y = bottom - pitch - 3;
	for (int i = int(s.stats.size()) - 1; i >= 0; i--, y -= pitch) {
		const StatLine& l = s.stats[size_t(i)];
		const bool defeated = (l.flags & 1) != 0;
		const int f = defeated ? fd : f0;
		int x = right - 3;
		if ((l.flags & 2) && l.who >= 0) {
			for (int k = int(l.rel.size()) - 1; k >= 0; k--) {
				const StatRel& r = l.rel[size_t(k)];
				x -= w_rel;
				ui.text_centered(f, r.text, {x, x + w_rel, y, y + fh}, rgb(r.rgb[0], r.rgb[1], r.rgb[2]), kBlack);
			}
			x -= 5;
		}
		auto column = [&](const std::string& t, int w) {
			if (w <= 0) return;
			if (!t.empty()) ui.text(f, t, float(x - ui.text_width(f, t)), float(y), kWhite, kBlack);
			x -= 5 + w;
		};
		column(l.econ, w_econ);
		column(l.score, w_score);
		column(l.territory, w_terr);
		column(l.age2, w_age2);
		column(l.age, w_age);
		// Pointer, vertically centred on the text cell.
		const int py = y + (fh - ptr0.height) / 2;
		ui.add(ptr0, float(x - ptr0.width), float(py));
		ui.add(ptr1, float(x - ptr1.width), float(py), 0, 0, rgb(l.unit[0], l.unit[1], l.unit[2]));
		int nx = x - ptr0.width - 5;
		if (!(l.flags & 2) || l.who < 0) {
			const int gx = nx - w_name;
			ui.add(grad, float(gx), float(y + 1), float(right - gx), float(fh - 2), rgb(l.neon[0], l.neon[1], l.neon[2]), UiType::Alpha);
		}
		const std::string nt = name_text(l);
		m.font[0] = f;
		nx -= ui.markup_width(m, nt);
		ui.markup(m, nt, float(nx), float(y));
		if (defeated) ui.fill(float(nx), float(y + fh / 2), float(right - 3 - nx), 1, rgb(255, 0, 0), UiType::Normal);
		// Spot::add(who, 0, ...): from the name to the right edge, one line high.
		if (l.who >= 0) stat_spots_.push_back({{nx, right, y, y + pitch}, 0, l.who});
	}
}

// StatWin::on_redraw @7f0e70 for tabs 1..8: entries bottom-up (empty ones take no line), each right-aligned at the
// right edge - 3 (minus the group icon and 2 px with flag 4) after the diplomacy letters (flag 2: leaders 0..7 from
// the right, write_right_l), in data_size (data_defeat_size with flag 1), white with a 1,1 black shadow. Tab 7 puts
// the pointer left of a leader's line (1 px gap).
void Hud::draw_stat_entries(UiRenderer& ui, const State& s) {
	if (s.stat_entries.empty()) return;
	const int f_norm = ui.font_tag("data_size"), f_def = ui.font_tag("data_defeat_size");
	const int f0 = f_norm >= 0 ? f_norm : ui.font(12, ron::kFontBold);
	const int fd = f_def >= 0 ? f_def : f0;
	const IfacePiece ptr0 = ron::iface_find_piece(*stat_el_, "pointer_tex", 0), ptr1 = ron::iface_find_piece(*stat_el_, "pointer_tex", 1);
	const IfacePiece group = ron::iface_find_piece(*stat_el_, "first_group_icon");
	const int right = ui.width();
	int y = minimap_win_.t - 3;
	for (int i = int(s.stat_entries.size()) - 1; i >= 0; i--) {
		const StatEntry& e = s.stat_entries[size_t(i)];
		if (e.text.empty()) continue;
		const int f = (e.flags & 1) ? fd : f0;
		const ron::FontMetrics* fm = ui.font_metrics(f);
		const int fh = fm ? fm->font_height : 14;
		y -= fh;
		int x = right - 3;
		if (e.flags & 4) x -= 2 + group.width;
		if ((e.flags & 2) && e.who >= 0) {
			for (const StatRel& r : e.rel) {
				x -= ui.text_width(f, r.text);
				ui.text(f, r.text, float(x), float(y), rgb(r.rgb[0], r.rgb[1], r.rgb[2]), kBlack);
			}
		}
		x -= ui.text_width(f, e.text);
		ui.text(f, e.text, float(x), float(y), kWhite, kBlack);
		if (s.stat_mode == 6 && e.who >= 0 && (e.flags & 4) && group.valid()) {
			// The group icon at the right edge, row `extra` of the strip ((height + 1) px per row), centred on the line.
			IfacePiece q = group;
			q.top += (q.height + 1) * e.extra;
			ui.add(q, float(right - 3 - q.width), float(y + (fh - q.height) / 2));
		}
		if (s.stat_mode == 7 && e.who >= 0) {
			const int px = x - 1 - ptr0.width, py = y + (fh - ptr0.height) / 2;
			ui.add(ptr0, float(px), float(py));
			ui.add(ptr1, float(px), float(py), 0, 0, rgb(e.unit[0], e.unit[1], e.unit[2]));
			stat_spots_.push_back({{px, right, y, y + fh}, 0, e.who});
		}
		// on_redraw's spots: tab 5 a building line (CYCLE_BUILDING), tab 6 a group line (its key), text to the edge.
		if (s.stat_mode == 5 && e.who >= 0) stat_spots_.push_back({{x, right, y, y + fh}, 2, e.who});
		if (s.stat_mode == 6 && e.who >= 0) stat_spots_.push_back({{x, right, y, y + fh}, 1, e.who});
	}
}

void Hud::draw_minimap(UiRenderer& ui, const State& s) {
	ui.add(ron::iface_find_piece(*mini_el_, "back"), float(minimap_win_.l), float(minimap_win_.t));
	ui.next_window();
	float px[4], py[4];
	const float cw[4] = {0, s.world_w, s.world_w, 0}, ch[4] = {0, 0, s.world_h, s.world_h};
	for (int i = 0; i < 4; i++) world_to_minimap(cw[i], ch[i], s, px[i], py[i]);
	const float xy[8] = {px[0], py[0], px[1], py[1], px[2], py[2], px[3], py[3]};
	if (s.has_minimap_bg) {
		const float uv[8] = {0, 0, 256, 0, 256, 256, 0, 256};
		ui.add_quad("MINIMAP_BG", xy, uv, kWhite, UiType::Normal);
	} else {
		const float uv[8] = {};
		ui.add_quad("", xy, uv, rgb(40, 60, 40), UiType::Normal);
	}
	ui.next_layer();
	if (s.has_territory && s.territory_xs > 0) {
		// Territory (render_borders): the owners' border colours, alpha 0x50 inside / 0xC8 on edges.
		const float tx = float(s.territory_xs), ty = float(s.territory_ys);
		const float uv[8] = {0, 0, tx, 0, tx, ty, 0, ty};
		ui.add_quad("MINIMAP_TERRITORY", xy, uv, kWhite, UiType::Alpha);
		ui.next_layer();
	}
	if (s.fog && s.fog_xs > 0) {
		// The fog texture multiplies the map (fog-spec 9.4); texel centres at fog-cell centres.
		const float fx = float(s.fog_xs), fy = float(s.fog_ys);
		const float uv[8] = {0, 0, fx, 0, fx, fy, 0, fy};
		ui.add_quad("MINIMAP_FOG", xy, uv, kWhite, UiType::Multiply);
		ui.next_layer();
	}
	// Blips (add_blip @008ce500) in batch order: ruins, resources, buildings, units.
	for (const Blip& b : s.blips) {
		float x, y;
		world_to_minimap(b.x, b.y, s, x, y);
		const int half = b.size / 2;
		const float bx = std::floor(x) - float(half), by = std::floor(y) - float(half);
		ui.fill(bx - 1, by - 1, float(b.size + 2), float(b.size + 2), b.white_rim ? kWhite : kBlack, UiType::Normal);
		ui.fill(bx, by, float(b.size), float(b.size), rgb(b.rgb[0], b.rgb[1], b.rgb[2]), UiType::Normal);
	}
	ui.next_layer();
	// Pings (WorldMap::render_ping @008ca6d0, ui-spec 6.6): the "default" PING phase of EFFECTS/MINIMAP (64 x 64 alpha mask,
	// half-size 16 px x the usescale term, alpha a triangle wave over the 8-tick cycle) and the pinging player's square
	// (half-size 16 * p in the owner's colour over a black shadow), for the ping's lifetime.
	for (const Ping& pg : s.pings) {
		if (s.graphic_tick >= pg.end_tick) continue;
		float x, y;
		world_to_minimap(pg.x, pg.y, s, x, y);
		const int t = s.graphic_tick - pg.start_tick;
		const float p = float(8 - (t % 8)) / 8.0f;  // 1 .. 1/8
		const uint32_t col = rgb(pg.rgb[0], pg.rgb[1], pg.rgb[2]);
		if (pg.attack && pg.flash && !s.attack_phases.empty()) {
			// WorldMap::render_ping (-10): successive 64px masks overlap at a fixed half-size of 16px.
			const float xy[8] = {x - 16, y - 16, x + 16, y - 16, x + 16, y + 16, x - 16, y + 16};
			const float uv[8] = {0, 0, 64, 0, 64, 64, 0, 64};
			for (const auto& a : s.attack_phases) {
				if (p < a.end || p > a.start) continue;
				const float f = (p - a.end) / (a.start - a.end);
				const float alpha = a.fade ? 2 * std::min(f, 1 - f) : 1;
				std::string id;
				if (alpha <= 0 || !ui.file_texture(a.texture, &id)) continue;
				const uint32_t tint = (uint32_t(alpha * float(a.color >> 24)) << 24) | (a.color & 0xFFFFFF);
				ui.add_quad(id, xy, uv, tint, UiType::ColorAlphaMod);
			}
		} else if (!s.ping_tex.empty() && pg.flash) {
			// scaleby 1, scalespeed 0.5: the size grows from 1x to 1.5x over the cycle; alpha 2 * (p or 1 - p).
			const float hs = 16.0f * (1.0f + (1.0f - p) * 0.5f);
			const float alpha = p > 0.5f ? 2 * (1 - p) : 2 * p;
			const float xy[8] = {x - hs, y - hs, x + hs, y - hs, x + hs, y + hs, x - hs, y + hs};
			const float uv[8] = {0, 0, 64, 0, 64, 64, 0, 64};
			ui.add_quad(s.ping_tex, xy, uv, argb(int(std::clamp(alpha, 0.0f, 1.0f) * 255), 255, 255, 255), UiType::ColorAlphaMod);
		}
		const float h = std::max(1.0f, std::round(16.0f * p * 0.5f));
		ui.fill(std::floor(x - h) + 1, std::floor(y - h) + 1, 2 * h, 2 * h, kBlack, UiType::Normal);
		ui.fill(std::floor(x - h), std::floor(y - h), 2 * h, 2 * h, col, UiType::Normal);
	}
	ui.next_layer();
	// View rect (draw_view_rect @008c7f70): an axis-aligned white box between the main view's projected corners, kept
	// 4 px inside the window.
	{
		float x0, y0, x1, y1;
		world_to_minimap(s.view_corners[0], s.view_corners[1], s, x0, y0);
		world_to_minimap(s.view_corners[2], s.view_corners[3], s, x1, y1);
		const float l = std::clamp(std::min(x0, x1), float(map_.l + 4), float(map_.r - 4));
		const float r = std::clamp(std::max(x0, x1), float(map_.l + 4), float(map_.r - 4));
		const float t = std::clamp(std::min(y0, y1), float(map_.t + 4), float(map_.b - 4));
		const float b = std::clamp(std::max(y0, y1), float(map_.t + 4), float(map_.b - 4));
		if (r - l >= 2 && b - t >= 2) ui.frame(std::round(l), std::round(t), std::round(r - l), std::round(b - t), kWhite);
	}
	ui.next_window();
	for (const auto& b : minimap_buttons_) {
		const bool disabled = b.option == 95 && !s.idle_citizen;
		const bool down = pressed_minimap_ == b.option && b.rect.contains(hover_x_, hover_y_);
		ui.add(b.tex, float(b.rect.l), float(b.rect.t), 0, 0, disabled ? 0xFF707070u : down ? kGrey : kWhite);
	}
}

int Hud::minimap_button_at(int x, int y) const {
	for (const auto& b : minimap_buttons_) {
		if (b.rect.contains(x, y)) return b.option;
	}
	return -1;
}

int Hud::multi_index_at(int x, int y, const State& s) const {
	if (s.selection.size() < 2) return -1;
	const IfaceRect win{right_.l + 4, right_.r - 4, right_.t + 4, right_.b - 4};
	const int nx = std::max(1, (win.w() + 2) / 62), ny = std::max(1, (win.h() + 2) / 37);
	int k = 1;
	while (int(s.selection.size()) > k * k * nx * ny) k++;
	const int cw = 62 / k, chh = 37 / k;
	if (!win.contains(x, y)) return -1;
	const int cx = (x - win.l) / cw, cy = (y - win.t) / chh;
	const int i = cx * (ny * k) + cy;  // column-major
	return i < int(s.selection.size()) ? i : -1;
}

// IFaceSelected::on_redraw @00826420 / update_selected @00823790.
void Hud::draw_selected(UiRenderer& ui, const State& s) {
	if (s.selection.empty()) return;
	const ron::XmlElement& e = *sel_el_;
	const int pw = sel_win_.w(), ph = sel_win_.h();
	if (s.selection.size() > 1) {
		// Multi-selection: 60x35 cells, 2 px apart, column-major; shrunk by k with small icons when they do not fit.
		const IfaceRect win{right_.l + 4, right_.r - 4, right_.t + 4, right_.b - 4};
		const int nx = std::max(1, (win.w() + 2) / 62), ny = std::max(1, (win.h() + 2) / 37);
		int k = 1;
		while (int(s.selection.size()) > k * k * nx * ny) k++;
		const int cw = 62 / k, chh = 37 / k;
		const bool small = k > 1;
		for (size_t i = 0; i < s.selection.size(); i++) {
			const int col = int(i) / (ny * k), row = int(i) % (ny * k);
			const IfaceRect rc{win.l + col * cw, win.l + col * cw + cw - 2, win.t + row * chh, win.t + row * chh + chh - 2};
			if (rc.r > win.r) break;
			const Object& o = s.selection[i];
			const bool hover = rc.contains(hover_x_, hover_y_);
			draw_icon_button(ui, o.tex_id, o.tex_col, o.tex_row, o.tex_x, o.tex_y, rc, hover ? 0xa4 : 0x80, small);
			ui.next_layer();
			draw_health(ui, rc, o.hp, o.max_hp, small);
			ui.next_layer();
		}
		return;
	}
	const Object& o = s.selection.front();
	const int ox = sel_win_.l, oy = sel_win_.t;
	// Streamlined (IFaceSelected::on_redraw with !opened): the panel takes main_streamlined (626 x 158) and draws only
	// the progress bar, its text and the queue (the *_streamlined rects and buttons), clipped by the right window.
	auto nm = [this](const char* n) { return opened_ ? std::string(n) : std::string(n) + "_streamlined"; };
	auto fits = [this](const IfaceRect& r) { return opened_ || r.r <= right_.r; };
	if (opened_) {
	// Frame: back tiled, misc_border borders, misc_tile rules, misc joints.
	const IfaceRect main = rect_in(e, "IFACERECT", "main", pw, ph).offset(ox, oy);
	ui.tile(ron::iface_find_piece(e, "back"), main, kWhite, UiType::Normal);
	ui.next_layer();
	const IfaceBorder mb = ron::iface_find_border(e, "misc_border");
	for (int i = 0; i < 2; i++) ui.border(mb, rect_in(e, "IFACERECT", "misc_border", pw, ph, i).offset(ox, oy));
	ui.next_layer();
	for (int i = 0; i < 3; i++) ui.tile(ron::iface_find_piece(e, "misc_tile", i), rect_in(e, "IFACERECT", "misc_tile", pw, ph, i).offset(ox, oy));
	ui.next_layer();
	for (int i = 0; i < 5; i++) {
		const IfaceRect rc = rect_in(e, "IFACERECT", "misc", pw, ph, i).offset(ox, oy);
		ui.add(ron::iface_find_piece(e, "misc", i), float(rc.l), float(rc.t), float(rc.w()), float(rc.h()));
	}
	ui.next_layer();
	const uint32_t team = rgb(o.rgb[0], o.rgb[1], o.rgb[2]);
	// Name line: the team colour bar with the name, 12 B white, 1,1 black shadow, centred.
	const IfaceRect name = rect_in(e, "IFACERECT", "name", pw, ph).offset(ox, oy);
	ui.fill(float(name.l), float(name.t), float(name.w()), float(name.h()), team, UiType::Normal);
	// Owner plate behind the portrait, modulated by the team colour.
	const IfaceRect plate = rect_in(e, "IFACERECT", "player_color", pw, ph).offset(ox, oy);
	ui.add(ron::iface_find_piece(e, "player_color"), float(plate.l), float(plate.t), float(plate.w()), float(plate.h()), team);
	ui.next_layer();
	ui.text_centered(ui.font(12, ron::kFontBold), o.name, name, kWhite, kBlack);
	// Portrait (object button) with its health bar.
	const IfaceRect obj = rect_in(e, "BUTTON", "object", pw, ph).offset(ox, oy);
	draw_icon_button(ui, o.tex_id, o.tex_col, o.tex_row, o.tex_x, o.tex_y, obj, 0x80, false);
	ui.next_layer();
	draw_health(ui, obj, o.hp, o.max_hp, false);
	// Hit points "cur/max" (10 px, white, centred).
	if (o.max_hp > 0) {
		const IfaceRect hp = rect_in(e, "IFACERECT", "hitpoints", pw, ph).offset(ox, oy);
		ui.text_centered(ui.font(10), std::to_string(o.hp) + "/" + std::to_string(o.max_hp), hp, kWhite);
	}
	}  // opened_
	// Production (update_progress @00824d20, update_queue @00824200): construction or the item in production on the
	// progress bar (progress_bar0 over the done part, progress_bar1 for the rest), its text above, the current item's
	// button, then the rest of the queue in 30x32 buttons; the in-progress item gets a translucent green overlay.
	if (o.building && (o.progress >= 0 || !o.queue.empty())) {
		const int pct = o.progress >= 0 ? o.progress : o.queue.front().percent;
		const std::string label = o.progress >= 0 ? "Construction " + std::to_string(pct) + "%"
		                                          : o.queue.front().name + " " + std::to_string(pct) + "%";
		const IfaceRect bar = rect_in(e, "IFACERECT", nm("progress_bar"), pw, ph).offset(ox, oy);
		const IfacePiece p0 = ron::iface_find_piece(e, "progress_bar0"), p1 = ron::iface_find_piece(e, "progress_bar1");
		const int done = bar.w() * pct / 100;
		ui.add_sub(p0, 0, 0, float(done), float(p0.height), float(bar.l), float(bar.t), float(done), float(bar.h()));
		ui.add_sub(p1, float(done), 0, float(bar.w() - done), float(p1.height), float(bar.l + done), float(bar.t), float(bar.w() - done),
		           float(bar.h()));
		const IfaceRect txt = rect_in(e, "IFACERECT", nm("progress_bar_text"), pw, ph).offset(ox, oy);
		const int f = ui.font(12, ron::kFontBold);
		if (const ron::FontMetrics* m = ui.font_metrics(f)) ui.text(f, label, float(txt.l), float(txt.b - m->font_height), 0xFFCFCFCF, kBlack);
		if (!o.queue.empty()) {
			const IfaceRect big = rect_in(e, "BUTTON", nm("queue"), pw, ph, 0).offset(ox, oy);
			const QueueItem& q0 = o.queue.front();
			tip_spots_.push_back({big, 166, 0, q0.type});
			draw_icon_button(ui, q0.tex_id, q0.tex_col, q0.tex_row, q0.tex_x, q0.tex_y, big, big.contains(hover_x_, hover_y_) ? 0xa4 : 0x80, false);
			ui.next_layer();
			ui.fill(float(big.l), float(big.t), float(big.w() * q0.percent / 100), float(big.h()), argb(0x80, 0, 255, 0), UiType::ColorBlend);
			for (size_t i = 1; i < o.queue.size() && i <= 10; i++) {
				const IfaceRect qb = rect_in(e, "BUTTON", nm("queue"), pw, ph, int(i)).offset(ox, oy);
				if (!fits(qb)) break;
				const QueueItem& q = o.queue[i];
				tip_spots_.push_back({qb, 166, int(i), q.type});
				draw_icon_button(ui, q.tex_id, q.tex_col, q.tex_row, q.tex_x, q.tex_y, qb, qb.contains(hover_x_, hover_y_) ? 0xa4 : 0x80, false);
			}
			ui.next_layer();
		}
		const std::string inf_name = nm(o.repeat ? "infinite_queue_on" : "infinite_queue_off");
		const ron::XmlElement* ib = ron::iface_child(e, "BUTTON", inf_name);
		const ron::XmlElement* it = ib ? ron::iface_child(*ib, "IFACETEX", "tex") : nullptr;
		if (it) {
			const IfaceRect inf = rect_in(e, "BUTTON", inf_name, pw, ph).offset(ox, oy);
			ui.add(ron::iface_piece(*it), float(inf.l), float(inf.t));
		}
	}
	// Stats (draw_stat @008214d0): cells in the fixed order attack, armor, range; left column right-aligned plate with
	// the icon at its left, right column with the icon at its right. Values in a 10 px font, white.
	struct Stat {
		const char* icon;
		std::string value;
		int id;  // OPTION_UNIT_INFO index (0 armor, 1 attack, 3 range)
	};
	std::vector<Stat> stats;
	if (!opened_) return;
	if (o.building && !o.staffing.empty()) {
		const IfaceRect cell = rect_in(e, "IFACERECT", "stat_long", pw, ph).offset(ox, oy);
		ui.text_centered(ui.font(10, ron::kFontBold), o.staffing, cell, kWhite, kBlack);
	}
	if (!o.attack.empty()) stats.push_back({"stat_attack", o.attack, 1});
	if (!o.armor.empty()) stats.push_back({"stat_armor", o.armor, 0});
	if (!o.range.empty()) stats.push_back({"stat_range", o.range, 3});
	for (size_t i = 0; i < stats.size() && i < 8; i++) {
		const int col = int(i % 2), row = int(i / 2);
		const IfaceRect cell = rect_in(e, "IFACERECT", "stat_short", pw, ph, col * 4 + row).offset(ox, oy);
		tip_spots_.push_back({cell, 192, stats[i].id});
		const IfacePiece bg = ron::iface_find_piece(e, col == 0 ? "stat_left" : "stat_right");
		const IfacePiece icon = ron::iface_find_piece(e, stats[i].icon);
		const int bx = col == 0 ? cell.r - bg.width : cell.l;
		ui.add(bg, float(bx), float(cell.t));
		ui.next_layer();
		ui.add(icon, float(col == 0 ? cell.l : cell.r - icon.width), float(cell.t - 3));
		ui.text_centered(ui.font(10), stats[i].value, {bx, bx + bg.width, cell.t, cell.b}, kWhite);
		ui.next_layer();
	}
}

int Hud::queue_index_at(int x, int y, const State& s) const {
	if (s.selection.size() != 1 || !s.selection.front().building) return -1;
	const int pw = sel_win_.w(), ph = sel_win_.h();
	for (size_t i = 0; i < s.selection.front().queue.size() && i <= 10; i++) {
		const IfaceRect r = rect_in(*sel_el_, "BUTTON", opened_ ? "queue" : "queue_streamlined", pw, ph, int(i)).offset(sel_win_.l, sel_win_.t);
		if ((opened_ || r.r <= right_.r) && r.contains(x, y)) return int(i);
	}
	return -1;
}

int Hud::card_slot_at(int x, int y) const {
	for (int gx = 0; gx < 5; gx++) {
		for (int gy = 0; gy < 4; gy++) {
			if (card_[gx][gy].contains(x, y)) return gx * 4 + gy;
		}
	}
	return -1;
}

// IFaceOptions::on_redraw @00815a50 and the option buttons (IFaceButton::on_redraw).
void Hud::draw_options(UiRenderer& ui, const State& s) {
	if (s.selection.empty()) return;
	if (s.library.shown && lib_el_ && !s.disabled) {
		draw_library(ui, s);
		return;
	}
	const ron::XmlElement& e = *opt_el_;
	const int pw = opt_win_.w(), ph = opt_win_.h();
	if (s.library.shown && lib_el_) {
		// IFaceLibrary::on_redraw @008071d0, disabled branch: IFACEOPTIONS' misc_tile, misc and a blank_button at every
		// option button, each moved by (+3, +3), then the message (font 18, WHITE / BLACK shadow) wrapped to the
		// library's rect less 10 on the right and bottom, centred vertically; no option button is drawn.
		const int ox = opt_win_.l + 3, oy = opt_win_.t + 3;
		for (int i = 0; i < 8; i++) ui.tile(ron::iface_find_piece(e, "misc_tile", i), rect_in(e, "IFACERECT", "misc_tile", pw, ph, i).offset(ox, oy));
		ui.next_layer();
		for (int i = 0; i < 15; i++) {
			const IfaceRect rc = rect_in(e, "IFACERECT", "misc", pw, ph, i).offset(ox, oy);
			ui.add(ron::iface_find_piece(e, "misc", i), float(rc.l), float(rc.t), float(rc.w()), float(rc.h()));
		}
		ui.next_layer();
		const IfacePiece blank = ron::iface_find_piece(e, "blank_button");
		for (int x = 0; x < 5; x++)
			for (int y = 0; y < 4; y++) {
				const IfaceRect rc = card_[x][y].offset(3, 3);
				ui.add(blank, float(rc.l), float(rc.t), float(rc.w()), float(rc.h()), kWhite, UiType::Normal);
			}
		if (!s.disabled_msg.empty()) draw_disabled_message(ui, s.disabled_msg, IfaceRect{left_.l, left_.r - 10, left_.t, left_.b - 10});
		return;
	}
	for (int i = 0; i < 8; i++) {
		ui.tile(ron::iface_find_piece(e, "misc_tile", i), rect_in(e, "IFACERECT", "misc_tile", pw, ph, i).offset(opt_win_.l, opt_win_.t));
	}
	ui.next_layer();
	for (int i = 0; i < 15; i++) {
		const IfaceRect rc = rect_in(e, "IFACERECT", "misc", pw, ph, i).offset(opt_win_.l, opt_win_.t);
		ui.add(ron::iface_find_piece(e, "misc", i), float(rc.l), float(rc.t), float(rc.w()), float(rc.h()));
	}
	ui.next_layer();
	const Option* slot[5][4] = {};
	for (const Option& o : s.options) {
		if (o.grid_x >= 0 && o.grid_x < 5 && o.grid_y >= 0 && o.grid_y < 4 && !slot[o.grid_x][o.grid_y]) slot[o.grid_x][o.grid_y] = &o;
	}
	const IfacePiece blank = ron::iface_find_piece(e, "blank_button");
	int hl_x = -1, hl_y = -1;
	for (int x = 0; x < 5; x++) {
		for (int y = 0; y < 4; y++) {
			const IfaceRect& rc = card_[x][y];
			const Option* o = slot[x][y];
			if (!o) {
				ui.add(blank, float(rc.l), float(rc.t), float(rc.w()), float(rc.h()), kWhite, UiType::Normal);
				continue;
			}
			const bool hover = rc.contains(hover_x_, hover_y_);
			const bool held = pressed_slot_ == x * 4 + y && hover;
			int factor = !o->enabled ? 0x40 : held ? 0x80 : (hover || o->latched) ? 0xa4 : 0x80;
			std::string tex = o->tex_id;
			int col = o->tex_col, row = o->tex_row;
			if (tex.empty() && o->option >= 0 && size_t(o->option) < option_info_.size()) {
				tex = option_info_[size_t(o->option)].tex_id;
				col = option_info_[size_t(o->option)].col;
				row = option_info_[size_t(o->option)].row;
			}
			IfaceRect r = rc;
			if (held || !o->enabled) r = r.offset(0, 0);
			if (!o->iface.empty()) {
				// setup_button: STANCE / FORM show the group's most common stance or formation.
				const uint32_t c = o->orange ? rgb(factor, factor * 160 / 255, 0) : rgb(factor, factor, factor);
				ui.add(ron::iface_find_piece(e, o->iface, o->iface_idx), float(r.l), float(r.t), float(r.w()), float(r.h()), c, UiType::Highlight);
				ui.add(ron::iface_find_piece(*btn_el_, "def_overlay_texs0"), float(r.l), float(r.t), float(r.w()), float(r.h()), c);
			} else {
				draw_icon_button(ui, tex, col, row, o->tex_x, o->tex_y, r, factor, false, o->orange);
			}
			if (o->option == kOptResearch) {
				const IfacePiece badge = ron::iface_find_piece(*btn_el_, "research_icon");
				ui.add(badge, float(rc.r - 19), float(rc.b - 25));
			}
			// IFaceButton::on_redraw: plain option buttons match hilite_option, unit / building / tech buttons their object.
			const bool by_option = o->object < 0 && o->option >= 0 && o->option == s.hilite_option;
			const bool by_object = o->object >= 0 && o->object == s.hilite_object;
			if (s.highlight && (by_option || by_object)) hl_x = (rc.l + rc.r) / 2, hl_y = (rc.t + rc.b) / 2;
		}
	}
	ui.next_layer();
	if (hl_x >= 0 && !s.highlight_tex.empty()) {
		// GraphicPieces::draw_highlight_circle @00902e40: the BUTTONHIGHLIGHT texture centred on the button, half extents
		// = half the texture size, turning 20 degrees per graphic tick, WHITE.
		const ron::backend::UiTexture* t = ui.texture(s.highlight_tex);
		if (t) {
			const float a = float((s.graphic_tick % 360) * 20 % 360) * float(M_PI) / 180.0f;
			const float hx = float(t->w / 2), hy = float(t->h / 2);
			const float ax = std::cos(a) * hx, ay = std::sin(a) * hy;                          // first axis
			const float bx = std::cos(a + float(M_PI) / 2) * hx, by = std::sin(a + float(M_PI) / 2) * hy;  // second
			const float cx = float(hl_x), cy = float(hl_y);
			const float xy[8] = {cx - ax - bx, cy - ay - by, cx + ax - bx, cy + ay - by, cx + ax + bx, cy + ay + by, cx - ax + bx, cy - ay + by};
			const float uv[8] = {0, 0, float(t->w), 0, float(t->w), float(t->h), 0, float(t->h)};
			ui.add_quad(s.highlight_tex, xy, uv, kWhite, UiType::Alpha);
			ui.next_layer();
		}
	}
	if (s.disabled && !s.disabled_msg.empty()) {
		// on_redraw: the message wrapped to the rect inset by 10, centred vertically; the rect ends at row 2's bottom
		// (row 3 keeps the buttons).
		draw_disabled_message(ui, s.disabled_msg, IfaceRect{opt_win_.l + 10, opt_win_.r - 10, opt_win_.t + 10, card_[0][2].b - 10});
	}
}

// The options_disabled message of IFaceOptions / IFaceLibrary::on_redraw: font 18, WHITE with a BLACK shadow, wrapped
// to the rect's width and centred in it (Buffer::wrap_height / wrap_cent).
void Hud::draw_disabled_message(UiRenderer& ui, const std::string& msg, const IfaceRect& r) {
	const int f = ui.font(18);
	if (f < 0) return;
	std::vector<std::string> lines;
	std::string line, word;
	auto flush_word = [&]() {
		if (word.empty()) return;
		const std::string cand = line.empty() ? word : line + " " + word;
		if (!line.empty() && ui.text_width(f, cand) > r.w()) lines.push_back(line), line = word;
		else line = cand;
		word.clear();
	};
	for (char c : msg) {
		if (c == ' ') flush_word();
		else if (c == '\n') flush_word(), lines.push_back(line), line.clear();
		else word += c;
	}
	flush_word();
	if (!line.empty()) lines.push_back(line);
	const auto* m = ui.font_metrics(f);
	const int lh = m && m->line_height > 0 ? m->line_height : 18;
	int y = r.t + (r.h() - lh * int(lines.size())) / 2;
	ui.next_layer();
	for (const std::string& l : lines) {
		ui.text_centered(f, l, IfaceRect{r.l, r.r, y, y + lh}, 0xFFFFFFFF, 0xFF000000);
		y += lh;
	}
}

// IFaceResources::adjust_buttons @00819660: 0 market toggle, 1 resource toggle, 2 infra toggle, 3..8 sell, 9..14 buy
// (rows of the market goods, pitch 20). Screen space (the panel sits at the top-left).
IfaceRect Hud::res_button_rect(int id) const {
	const ron::XmlElement& r = *res_el_;
	const int w = ui_w_, h = ui_h_;
	if (id == 0 || id == 2) {
		const IfaceRect& sec = id == 0 ? market_rect_ : infra_rect_;
		const bool open = id == 0 ? (res_flags_ & 3) == 3 : (res_flags_ & 6) == 6;
		const std::string n = id == 0 ? "market_button_rect" : "infra_button_rect";
		IfaceRect b = rect_in(r, "IFACERECT", n + (open ? "1" : "0"), w, h);
		b.b = sec.h() - b.t;
		return b.offset(sec.l, sec.t);
	}
	if (id == 1) return rect_in(r, "IFACERECT", "resource_button_rect1", w, h).offset(resource_rect_.l, resource_rect_.t);
	const bool sell = id < 9;
	const int row = sell ? id - 3 : id - 9;
	const IfaceRect b = rect_in(r, "IFACERECT", sell ? "market_sell_rect" : "market_buy_rect", w, h);
	return b.offset(market_rect_.l, market_rect_.t + (b.h() + 3) * row);
}

int Hud::res_button_at(int x, int y) const {
	if (!res_win_.contains(x, y)) return -1;
	if (res_button_rect(1).contains(x, y)) return 1;
	if (!(res_flags_ & 2)) return -1;  // collapsing the resources hides both side toggles
	for (int id : {0, 2}) {
		if (res_button_rect(id).contains(x, y)) return id;
	}
	if ((res_flags_ & 3) == 3) {
		for (int i = 0; i < 4; i++) {  // the market's four goods (num_market_resources)
			if (res_button_rect(3 + i).contains(x, y)) return 3 + i;
			if (res_button_rect(9 + i).contains(x, y)) return 9 + i;
		}
	}
	return -1;
}

// ---------------------------------------------------------------- input

Action Hud::mouse_down(int x, int y, bool right, const State& s) {
	Action a;
	hover_x_ = x, hover_y_ = y;
	if (!captures(x, y)) return a;
	a.kind = ActionKind::Consumed;
	pressed_minimap_ = minimap_button_at(x, y);
	if (pressed_minimap_ >= 0) {
		if (right || (pressed_minimap_ == 95 && !s.idle_citizen)) pressed_minimap_ = -2;  // swallow release too
		return a;
	}
	float wx, wy;
	if (map_.contains(x, y) && minimap_to_world(x, y, s, wx, wy)) {
		// WorldMap::on_left_down: press / drag moves the camera; right release orders at that point.
		a.kind = right ? ActionKind::None : ActionKind::MinimapLook;
		if (right) a.kind = ActionKind::Consumed;
		a.wx = wx, a.wy = wy;
		minimap_drag_ = !right;
		return a;
	}
	if (!right) pressed_res_ = res_button_at(x, y);
	if (!right) pressed_ml_ = minilib_button_at(x, y, s);
	if (!right) pressed_lib_ = library_cell_at(x, y, s);
	if (!s.selection.empty() && !s.library.shown) {
		const int slot = card_slot_at(x, y);
		if (slot >= 0) pressed_slot_ = slot;
	}
	return a;
}

Action Hud::mouse_drag(int x, int y, const State& s) {
	Action a;
	hover_x_ = x, hover_y_ = y;
	if (minimap_drag_) {
		minimap_to_world(x, y, s, a.wx, a.wy);
		a.kind = ActionKind::MinimapLook;
	}
	return a;
}

Action Hud::mouse_up(int x, int y, bool right, const State& s) {
	Action a;
	hover_x_ = x, hover_y_ = y;
	const bool was_drag = minimap_drag_;
	minimap_drag_ = false;
	if (was_drag) return {ActionKind::Consumed};
	const int button = minimap_button_at(x, y), was = pressed_minimap_;
	pressed_minimap_ = -1;
	if (was != -1 || button >= 0) {
		if (!right && button >= 0 && button == was && (button != 95 || s.idle_citizen)) return {ActionKind::GlobalOption, button};
		return {ActionKind::Consumed};
	}
	if (!captures(x, y)) {
		pressed_slot_ = -1;
		return a;
	}
	a.kind = ActionKind::Consumed;
	float wx, wy;
	if (right && map_.contains(x, y) && minimap_to_world(x, y, s, wx, wy)) {
		a.kind = ActionKind::MinimapOrder;
		a.wx = wx, a.wy = wy;
		return a;
	}
	if (const int sp = stat_spot_at(x, y); sp >= 0) {
		a.kind = ActionKind::StatSpot;
		a.option = stat_spots_[size_t(sp)].kind, a.index = stat_spots_[size_t(sp)].id, a.object = right ? 1 : 0;
		pressed_slot_ = -1;
		return a;
	}
	{
		// IFaceResources::on_button_clicked @0081b570: toggles, then BUY / SELL for the row's good.
		const int id = res_button_at(x, y), was = pressed_res_;
		pressed_res_ = -1;
		if (!right && id >= 0 && id == was) {
			static const int goods[4] = {0, 1, 4, 5};
			static const int toggles[3] = {kOptToggleMarket, kOptToggleResources, kOptToggleInfra};
			a.kind = ActionKind::Option;
			if (id < 3) a.option = toggles[id];
			else a.option = id < 9 ? kOptSell : kOptBuy, a.object = goods[(id < 9 ? id - 3 : id - 9)];
			pressed_slot_ = -1;
			return a;
		}
	}
	{
		// IFaceMiniLibrary::on_button_clicked @00813d10: toggle, or QUEUE_UP the button's type at the first library.
		const int id = minilib_button_at(x, y, s), was = pressed_ml_;
		pressed_ml_ = -1;
		if (!right && id >= 0 && id == was) {
			if (id == 5) {
				a.kind = ActionKind::MiniLibToggle;
			} else if (s.minilib.enabled[id] && s.minilib.type[id] >= 0) {
				a.kind = ActionKind::MiniLibResearch;
				a.object = s.minilib.type[id];
			}
			pressed_slot_ = -1;
			return a;
		}
	}
	{
		// IFaceLibrary::on_button_clicked @00807930: Options::exec(OPTION_RESEARCH, type).
		const int id = library_cell_at(x, y, s), was = pressed_lib_;
		pressed_lib_ = -1;
		if (s.library.shown) {
			pressed_slot_ = -1;
			if (!right && id >= 0 && id == was && s.library.cell(id).enabled) {
				a.kind = ActionKind::Option;
				a.option = kOptResearch;
				a.object = s.library.cell(id).type;
				return a;
			}
		}
	}
	if (!right && opened_ && s.cannon > 0 && cannon_btn_.contains(x, y)) {
		if (s.cannon == 2) a.kind = ActionKind::Option, a.option = kOptCannonTime;
		pressed_slot_ = -1;
		return a;
	}
	if (!right && display_btn_.contains(x, y)) {
		a.kind = ActionKind::Option;  // the display button: OPTION_TOGGLE_IFACE_MAIN
		a.option = kOptToggleIfaceMain;
		pressed_slot_ = -1;
		return a;
	}
	if (!right && !opened_ && bar_buttons_.size() > 1 && (bar_buttons_[3].contains(x, y) || bar_buttons_[1].contains(x, y))) {
		return a;  // hidden bar buttons
	}
	if (!right && bar_buttons_.size() > 3 && bar_buttons_[3].contains(x, y)) {
		a.kind = ActionKind::Option;
		a.option = kOptDiplo;
		pressed_slot_ = -1;
		return a;
	}
	if (!right && bar_buttons_.size() > 1 && bar_buttons_[1].contains(x, y)) {
		a.kind = ActionKind::Option;  // OPTION_TOGGLE_ADVANCED: the "Advanced Menu" extra unit orders (ui-spec 6.4)
		a.option = kOptToggleAdvanced;
		pressed_slot_ = -1;
		return a;
	}
	const int slot = card_slot_at(x, y);
	if (!right && slot >= 0 && slot == pressed_slot_ && !s.selection.empty()) {
		for (const Option& o : s.options) {
			if (o.grid_x * 4 + o.grid_y == slot && o.enabled) {
				a.kind = ActionKind::Option;
				a.option = o.option;
				a.object = o.object;
				break;
			}
		}
	}
	pressed_slot_ = -1;
	const int idx = multi_index_at(x, y, s);
	if (!right && idx >= 0) {
		a.kind = ActionKind::SelectIndex;
		a.index = idx;
	}
	const int q = queue_index_at(x, y, s);
	if (!right && q >= 0) {
		a.kind = ActionKind::QueueItem;
		a.index = q;
	}
	return a;
}

}  // namespace hud
