// "Learn to Play": TutorialWin (re/decomp/frontwins, interface.xml TUTORIALWIN, scenario/tutorial.xml). See tutorialwin.hpp.
#include "tutorialwin.hpp"

#include <algorithm>
#include <cstdio>

#include "assets/xml.hpp"

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;

namespace {
constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000, kLightGrey = 0xFFC0C0C0;
constexpr int kKeyEscape = 53;

std::string attr(const ron::XmlElement& e, const char* k) { return e.get(k); }
int attrNum(const ron::XmlElement& e, const char* k, int dflt) {
	const std::string v = e.get(k);
	if (v.empty()) return dflt;
	try {
		return std::stoi(v);
	} catch (...) {
		return dflt;
	}
}
}  // namespace

std::string TutorialWin::wonKey(const std::string& campaign, const std::string& scenario) {
	return "ScenarioWon." + campaign + "." + scenario;
}

IfacePiece TutorialWin::piece(const std::string& name) const { return win_ ? ron::iface_find_piece(*win_, name) : IfacePiece{}; }

IfaceRect TutorialWin::rect(const std::string& name) const {
	if (!win_) return {};
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768))
		if (ron::iface_attr(*l.el, "name") == name && !ron::iface_tag_is(*l.el, "IFACETEX")) return l.rect;
	return {};
}

// TutorialWin::init @7bde10: the campaign file's ROOT name is the screen title, its SCENARIO elements the buttons
// (selection_button_rect, then one button height + 3 down each), those with a year the timeline's values; a won
// scenario (PlayerProfile::scenario_won) is checked and moves the selection to the one after it.
bool TutorialWin::init(const ron::GameFiles& files, rg::UiRenderer& ui, const ron::XmlElement* win,
                       std::function<std::string(uint32_t, const std::string&)> loc) {
	ui_ = &ui, win_ = win, loc_ = std::move(loc);
	if (!win_) return false;
	ron::XmlElement doc;
	try {
		std::string path = std::string("scenario/tutorial.xml") + ron::language_suffix(ron::current_language());
		if (files.resolve(path).empty()) path = "scenario/tutorial.xml";
		doc = ron::parse_xml(ron::text_as_utf8(files.read_text(path)));
	} catch (const std::exception& e) {
		std::fprintf(stderr, "tutorial.xml: %s\n", e.what());
		return false;
	}
	const ron::XmlElement* root = doc.name == "ROOT" ? &doc : doc.child("ROOT");
	if (!root) return false;
	title_ = attr(*root, "name");
	campaign_ = attr(*root, "id");
	scen_.clear(), yearList_.clear(), buttons_.clear();
	for (const ron::XmlElement& s : root->children) {
		if (s.name != "SCENARIO") continue;
		Scen c;
		c.title = attr(s, "title"), c.subtitle = attr(s, "subtitle"), c.id = attr(s, "id");
		c.file = ron::normalize_game_path(attr(s, "file"));
		c.index = attrNum(s, "index", -1), c.age = attrNum(s, "age", -1), c.difficulty = attrNum(s, "difficulty", -1);
		c.year = attrNum(s, "year", 999999);
		for (const ron::XmlElement& k : s.children) {
			if (k.name == "CONTEXT") c.context = k.get("#text");
			if (k.name == "CONCEPT") c.concepts.push_back(k.get("#text"));
		}
		scen_.push_back(c);
	}
	const IfaceRect b0 = rect("selection_button_rect");
	cur_ = 0;
	for (size_t i = 0; i < scen_.size(); i++) {
		Scen& c = scen_[i];
		if (c.year != 999999) yearList_.push_back(int(i));
		buttons_.push_back(b0.offset(0, int(i) * (b0.h() + 3)));
		c.completed = prefs::get_int(wonKey(campaign_, c.id), 0) != 0;
		if (c.completed) cur_ = std::min(int(i) + 1, int(scen_.size()) - 1);
	}
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768)) {
		const std::string n = ron::iface_attr(*l.el, "name");
		if (ron::iface_tag_is(*l.el, "BUTTON") && n == "cancel") cancel_ = l.rect;
		if (ron::iface_tag_is(*l.el, "SLIDER") && n == "timeline") slider_ = l.rect;
	}
	setCur(cur_);
	prev_ = -1, hover_ = pressed_ = -2, dragSlider_ = false;
	return !scen_.empty();
}

// Slider::get_caret_pos @541300: buffer + (length - 2 buffer) / (max - min) * value (integer division first).
int TutorialWin::caretPos(int value) const {
	const int range = int(yearList_.size()) - 1, buffer = win_ ? 40 : 0;
	if (range <= 0) return 0;
	return (slider_.h() - 2 * buffer) / range * value + buffer;
}

// on_button_move: the hovered scenario becomes the current one; the timeline shows it when it has a year.
void TutorialWin::setCur(int i) {
	cur_ = std::clamp(i, 0, std::max(0, int(scen_.size()) - 1));
	sliderValue_ = -1;
	for (size_t k = 0; k < yearList_.size(); k++)
		if (yearList_[k] == cur_) sliderValue_ = int(k);
}

void TutorialWin::sliderAt(int y) {
	if (yearList_.empty()) return;
	const int range = int(yearList_.size()) - 1;
	int best = 0;
	for (int k = 1; k <= range; k++)
		if (std::abs(slider_.t + caretPos(k) - y) < std::abs(slider_.t + caretPos(best) - y)) best = k;
	if (yearList_[size_t(best)] != cur_) {
		if (onSound) onSound("MENU_FEEDBACK");  // TutorialWin::on_slider
		setCur(yearList_[size_t(best)]);
	}
}

// IFaceRenderManager::draw_vert_expander @51c600: top and bottom pieces, the middle one tiled down between them; the
// pieces' source shifted by (dx, dy).
void TutorialWin::drawVertExpander(const IfacePiece p[3], const IfaceRect& r, int dx, int dy) {
	IfacePiece q[3] = {p[0], p[1], p[2]};
	for (IfacePiece& s : q) s.left += dx, s.top += dy;
	ui_->add(q[0], float(r.l), float(r.t), float(q[0].width), float(q[0].height));
	ui_->add(q[2], float(r.l), float(r.b - q[2].height), float(q[2].width), float(q[2].height));
	ui_->tile(q[1], {r.l, r.l + q[1].width, r.t + q[0].height, r.b - q[2].height});
}

// IFaceRenderManager::draw_2d_expander @51c7b0: pieces prefix0..8, rows top / middle / bottom; the middle row's sides
// tile down, its centre tiles both ways; every source shifted down by dy.
void TutorialWin::draw2dExpander(const std::string& prefix, const IfaceRect& r, int dy) {
	IfacePiece p[9];
	for (int i = 0; i < 9; i++) p[i] = piece(prefix + std::to_string(i)), p[i].top += dy;
	const int th = p[0].height, bh = p[6].height;
	ui_->expander(p[0], p[1], p[2], {r.l, r.r, r.t, r.t + th});
	ui_->tile(p[3], {r.l, r.l + p[3].width, r.t + th, r.b - bh});
	ui_->tile(p[4], {r.l + p[3].width, r.r - p[5].width, r.t + th, r.b - bh});
	ui_->tile(p[5], {r.r - p[5].width, r.r, r.t + th, r.b - bh});
	ui_->expander(p[6], p[7], p[8], {r.l, r.r, r.b - bh, r.b});
}

// Buffer::wrap_cent: word-wrapped lines, each centred in r, from r.t down.
void TutorialWin::wrapCentred(int f, const std::string& text, const IfaceRect& r, uint32_t color) {
	const ron::FontMetrics* m = ui_->font_metrics(f);
	const int lh = m ? m->font_height : 14;
	std::vector<std::string> lines;
	std::string line, word;
	auto flush = [&]() {
		if (word.empty()) return;
		const std::string t = line.empty() ? word : line + " " + word;
		if (!line.empty() && ui_->text_width(f, t) > r.w()) lines.push_back(line), line = word;
		else line = t;
		word.clear();
	};
	for (char c : text) {
		if (c == ' ') flush();
		else word += c;
	}
	flush();
	if (!line.empty()) lines.push_back(line);
	const int total = int(lines.size()) * lh;
	int y = r.t + std::max(0, (r.h() - total) / 2);
	for (const std::string& l : lines) {
		ui_->text(f, l, float(r.l + (r.w() - ui_->text_width(f, l)) / 2), float(y), color);
		y += lh;
	}
}

void TutorialWin::draw(int ox, int oy) {
	if (!ui_ || !win_) return;
	ox_ = ox, oy_ = oy;
	rg::UiRenderer& ui = *ui_;
	auto U = [&](const IfaceRect& r) { return r.offset(ox, oy); };
	auto fh = [&](int f) {
		const ron::FontMetrics* m = ui.font_metrics(f);
		return m ? m->font_height : 14;
	};
	ui.next_window();

	// draw_title_ribbon: title_ribbon0..2 over title_ribbon_rect, the campaign's name in font 22.
	if (!title_.empty()) {
		const IfaceRect R = U(rect("title_ribbon_rect"));
		ui.expander(piece("title_ribbon0"), piece("title_ribbon1"), piece("title_ribbon2"), R);
		ui.next_layer();
		ui.text_centered(ui.font(22, -1), title_, {R.l + 59, R.r - 59, R.t - 7, R.b - 7}, kWhite, kBlack);
		ui.next_layer();
	}
	const Scen* cs = cur_ >= 0 && size_t(cur_) < scen_.size() ? &scen_[size_t(cur_)] : nullptr;
	// draw_ribbon: the ribbon and its trail; "#<index + 1> <title>" and the year (loc 0x11c74 A.D. / 0x11c88 B.C.).
	{
		ui.expander(piece("ribbon_left"), piece("ribbon_mid"), piece("ribbon_right"), U(rect("ribbon_rect")));
		const IfaceRect T = U(rect("ribbon_trail_rect"));
		ui.add(piece("ribbon_trail"), float(T.l), float(T.t), float(T.w()), float(T.h()));
		ui.next_layer();
		if (cs) {
			std::string msg = loc_(0x11c60, "#") + std::to_string(cs->index + 1) + " " + cs->title;
			if (cs->year != 999999) {
				std::string y = loc_(cs->year < 0 ? 0x11c88 : 0x11c74, cs->year < 0 ? " ($NUMBER0 B.C.)" : " ($NUMBER0 A.D.)");
				const size_t p = y.find("$NUMBER0");
				if (p != std::string::npos) y.replace(p, 8, std::to_string(std::abs(cs->year)));
				msg += y;
			}
			ui.text_centered(ui.font(18, -1), msg, U(rect("ribbon_text_rect")), kWhite, kBlack);
			ui.next_layer();
		}
	}
	// draw_start_area: the button border behind Back.
	ui.expander(piece("button_border_left"), piece("button_border_mid"), piece("button_border_right"), U(rect("button_border")));
	ui.next_layer();
	// draw_bullets_area: the dark box, border_small, then "title - subtitle", the context and "- concept" lines (font 14).
	{
		const IfaceRect F = U(rect("bullets_fill_rect")), B = U(rect("bullets_rect")), T = U(rect("bullets_text_rect"));
		ui.fill(float(F.l), float(F.t), float(F.w()), float(F.h()), rg::argb(100, 0, 0, 0));
		ui.next_layer();
		ui.border(ron::iface_find_border(*win_, "border_small"), B);
		ui.next_layer();
		if (cs) {
			const int f = ui.font(14, -1), h = fh(f);
			ui.text(f, cs->title + " - " + cs->subtitle, float(T.l), float(T.t), kWhite);
			if (!cs->context.empty()) ui.text(f, cs->context, float(T.l), float(T.t + h), kWhite);
			int y = T.t + 2 * h;
			for (const std::string& c : cs->concepts) {
				ui.text(f, "- " + c, float(T.l), float(y), kWhite);
				y += h + 1;
			}
			ui.next_layer();
		}
	}
	// draw_selection_area: the dark box and border_small behind the buttons.
	{
		const IfaceRect F = U(rect("selection_fill_rect"));
		ui.fill(float(F.l), float(F.t), float(F.w()), float(F.h()), rg::argb(100, 0, 0, 0));
		ui.next_layer();
		ui.border(ron::iface_find_border(*win_, "border_small"), U(rect("selection_rect")));
		ui.next_layer();
	}
	// draw_difficulties (tutorial.xml only): brackets right of the buttons grouping them by difficulty (Quick Start, new
	// player, experienced player, advanced), each with its label box.
	if (buttons_.size() >= 6) {
		const IfaceRect B0 = U(buttons_[0]);
		const int h = B0.h(), X = B0.r + 4;
		const IfacePiece br[3] = {piece("bracket_top"), piece("bracket_mid"), piece("bracket_bot")};
		const int w = br[0].width;
		const IfaceRect b0 = {X, X + w, B0.t, B0.t + h};
		const IfaceRect b12 = {X, X + w, B0.t + (h + 3), B0.t + (h + 3) + 2 * h + 3};
		const IfaceRect b34 = {X, X + w, B0.t + 3 * (h + 3), B0.t + 3 * (h + 3) + 2 * h + 3};
		const IfaceRect b5 = {X, X + w, B0.t + 5 * (h + 3), B0.t + 5 * (h + 3) + h};
		const int bh = br[0].height;
		drawVertExpander(br, b12, 0, 0);
		drawVertExpander(br, b34, 0, bh * 4 + 4);
		drawVertExpander(br, b5, 0, bh * 8 + 8);
		drawVertExpander(br, b0, 12, (bh + 1) * 12);
		auto cy = [](const IfaceRect& r) { return r.t + r.h() / 2 - 1; };
		const char* cents[4] = {"bracket_cent", "bracket_cent2", "bracket_cent3", "bracket_cent4"};
		const IfaceRect* at[4] = {&b12, &b34, &b5, &b0};
		for (int i = 0; i < 4; i++) ui.add(piece(cents[i]), float(X), float(cy(*at[i])));
		ui.next_layer();
		const int f = ui.font(14, -1);
		const IfaceRect D = rect("diff_rect"), Hh = rect("small_diff_rect_half");
		const int lx = X + piece("bracket_cent4").width * 3 / 4;
		auto label = [&](int centre, int dy, uint32_t text, const char* fallback) {
			const IfaceRect L = {lx + D.l, lx + D.r, centre - D.h() / 2, centre - D.h() / 2 + D.h()};
			draw2dExpander("skill_label_", L, dy);
			ui.next_layer();
			wrapCentred(f, loc_(text, fallback), {L.l + 8, L.r - 8, L.t + 8, L.b - 8}, kBlack);
			ui.next_layer();
		};
		label(cy(b12), 0, 0x11cec, "New player");
		const int rowDy = piece("skill_label_0").height + piece("skill_label_3").height + piece("skill_label_6").height + 3;
		label(cy(b34), rowDy, 0x11d00, "Experienced RTS player");
		auto half = [&](int top, const char* prefix, uint32_t text, const char* fallback) {
			const std::string p = prefix;
			const IfaceRect A = {lx + Hh.l, lx + Hh.r, top + 2, top + 2 + Hh.h()};
			ui.expander(piece(p + "top_0"), piece(p + "top_1"), piece(p + "top_2"), A);
			ui.expander(piece(p + "bottom_0"), piece(p + "bottom_1"), piece(p + "bottom_2"), A.offset(0, A.h()));
			ui.next_layer();
			wrapCentred(f, loc_(text, fallback), {A.l + 8, A.r - 8, A.t, A.b + A.h()}, kBlack);
			ui.next_layer();
		};
		half(b0.t, "sandbox_skill_label_", 0x11d14, "Quick Start");
		half(b5.t, "adv_skill_label_", 0x11d28, "Advanced Topics");
	}

	// The scenario buttons (on_button_redraw), in button pixels: the current one in select_border with its difficulty's
	// colour strip (skill_label_4, one 53-pixel row per difficulty) and black text, the others white; the age medal over
	// its left end; a check mark when won, else radio_on (current) / radio_off.
	for (size_t i = 0; i < buttons_.size(); i++) {
		const Scen& c = scen_[i];
		const IfaceRect B = U(buttons_[i]);
		const bool cur = int(i) == cur_;
		if (cur) {
			ui.border(ron::iface_find_border(*win_, "select_border"), B);
			IfacePiece s = piece("skill_label_4");
			const int rowDy = piece("skill_label_0").height + piece("skill_label_3").height + piece("skill_label_6").height + 3;
			s.left += 3, s.width -= 6, s.top += rowDy * c.difficulty;
			ui.tile(s, {B.l + 4, B.r - 4, B.t + 4, B.b - 4});
			ui.next_layer();
		}
		const int age = c.age < 0 || c.age > 5 ? 0 : c.age;
		const IfaceRect A = rect("selection_age_rect");  // laid out, used as button pixels (as the original does)
		ui.add(piece("age_" + std::to_string(age)), float(B.l + A.l), float(B.t - 1), float(A.w()), float(B.h() + 2));
		ui.next_layer();
		const IfaceRect T = rect("selection_button_text_rect");
		ui.text_centered(ui.font(16, -1), c.title, {B.l + T.l, B.l + T.r, B.t, B.b}, cur ? kBlack : kWhite);
		const IfaceRect C = rect("check_mark_rect");
		if (c.completed) ui.add(piece("check_mark"), float(B.l + C.l), float(B.t + C.t), float(C.w()), float(C.h()));
		else ui.add(piece(cur ? "radio_on" : "radio_off"), float(B.l + C.l), float(B.t + C.t), float(C.w()), float(C.h()));
		ui.next_layer();
	}

	// Back (on_button_redraw "cancel"): small_button0..2, row 0 hot, 1 normal, 2 pressed; the label 2 pixels down-right.
	{
		IfacePiece p[3] = {piece("small_button0"), piece("small_button1"), piece("small_button2")};
		const int row = pressed_ == -1 && hover_ == -1 ? 2 : hover_ == -1 ? 0 : 1;
		for (IfacePiece& q : p) q.top += row * (q.height + 1);
		const IfaceRect R = U(cancel_);
		ui.expander(p[0], p[1], p[2], R);
		ui.next_layer();
		std::string back = "Back";
		for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768))
			if (ron::iface_tag_is(*l.el, "BUTTON") && ron::iface_attr(*l.el, "name") == "cancel") back = ron::iface_attr(*l.el, "title");
		if (translate) back = translate(back);
		ui.text_centered(ui.font(16, -1), back, R.offset(2, 2), kWhite);
		ui.next_layer();
	}

	// The timeline (on_slider_redraw), in slider pixels: the scroll (scroll0..2, its ends outside the slider), the tick
	// marks, each dated scenario's title (white when current, else light grey) and year, its marker, and over the
	// current one the caret (one column per difficulty) and its plaque (caret_ext0..2).
	if (!yearList_.empty() && slider_.w() > 0) {
		const IfaceRect S = U(slider_);
		const IfacePiece sc[3] = {piece("scroll0"), piece("scroll1"), piece("scroll2")};
		const int sw = sc[0].width;
		drawVertExpander(sc, {S.l, S.l + sw, S.t - sc[0].height, S.b + sc[2].height}, 0, 0);
		ui.next_layer();
		const IfaceRect tick = rect("timeline_tick_rect");
		ui.tile(piece("tick_marks"), {S.l + tick.l, S.l + tick.l + piece("tick_marks").width, S.t + tick.t, S.t + tick.b});
		ui.next_layer();
		const IfaceRect cr = rect("caret_rect"), ct = rect("caret_text_rect"), mr = rect("timeline_marker_rect");
		const int extL = int(float(sw) * 0.6f) + cr.l;
		const int extH = piece("caret_ext0").height;
		if (cs && cs->difficulty >= 0 && sliderValue_ >= 0) {
			const int pos = caretPos(sliderValue_);
			IfacePiece caret = piece("caret");
			caret.left += (caret.width + 1) * cs->difficulty;
			ui.add(caret, float(S.l + int(float(sw) * 0.6f)), float(S.t + pos - caret.height / 2));
			ui.next_layer();
			ui.expander(piece("caret_ext0"), piece("caret_ext1"), piece("caret_ext2"),
			            {S.l + extL, S.l + extL + cr.w(), S.t + pos - cr.h(), S.t + pos - cr.h() + extH});
			ui.next_layer();
		}
		const int textDy = (extH - 6) / 2;
		const IfacePiece marker = piece("timeline_marker");
		for (size_t k = 0; k < yearList_.size(); k++) {
			const Scen& c = scen_[size_t(yearList_[k])];
			const int pos = caretPos(int(k));
			const IfaceRect R = {S.l + extL + ct.l, S.l + extL + ct.r, S.t + pos - textDy + ct.t, S.t + pos - textDy + ct.b};
			ui.text_centered(ui.font(14, -1), c.title, R, yearList_[k] == cur_ ? kWhite : kLightGrey);
			const int f12 = ui.font(12, -1);
			const std::string y = std::to_string(c.year);
			const int yr = S.l + extL - 0x37;
			ui.text(f12, y, float(yr - ui.text_width(f12, y)), float(R.t + (R.h() - fh(f12)) / 2), kBlack);
			ui.add(marker, float(S.l + sw + mr.l), float(S.t + pos + mr.t));
		}
		ui.next_layer();
	}
}

int TutorialWin::hit(int x, int y) const {
	if (cancel_.contains(x, y)) return -1;
	for (size_t i = 0; i < buttons_.size(); i++)
		if (buttons_[i].contains(x, y)) return int(i);
	return -2;
}

void TutorialWin::mouseMoved(int x, int y) {
	if (dragSlider_) {
		sliderAt(y);
		return;
	}
	hover_ = hit(x, y);
	if (hover_ >= 0 && hover_ != prev_) {
		if (onSound) onSound("TUTORIALWIN_PICK");
		prev_ = hover_;
	}
	if (hover_ >= 0) setCur(hover_);
	else prev_ = -1;
}

void TutorialWin::mouseDown(int x, int y) {
	pressed_ = hit(x, y);
	if (pressed_ == -2 && slider_.contains(x, y)) {
		dragSlider_ = true;
		sliderAt(y);
	}
}

// on_button_clicked: Back leaves; a scenario starts (the profile remembers it as the last one played).
void TutorialWin::mouseUp(int x, int y) {
	const int h = hit(x, y), p = pressed_;
	pressed_ = -2, dragSlider_ = false;
	if (h != p || h == -2) return;
	if (h == -1) {
		if (onSound) onSound("TUTORIALWIN_CANCEL_BUTTON");
		if (onCancel) onCancel();
		return;
	}
	if (onSound) onSound("TUTORIALWIN_DOUBLE_CLICK");
	setCur(h);
	prefs::set("LastCampaign", campaign_);
	prefs::set("LastScenario", scen_[size_t(h)].id);
	prefs::set("LastScenarioFile", scen_[size_t(h)].file);
	if (onStart) onStart(scen_[size_t(h)].file);
}

void TutorialWin::key(const KeyEvent& e) {
	if (e.down && e.keyCode == kKeyEscape) {
		if (onSound) onSound("TUTORIALWIN_CANCEL_BUTTON");
		if (onCancel) onCancel();
	}
}
