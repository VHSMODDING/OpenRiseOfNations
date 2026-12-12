// "Skill Test": SkillTestWin (re/decomp/skilltest, interface.xml SKILLTESTWIN, scenario/skilltest.xml). See
// skilltestwin.hpp.
#include "skilltestwin.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>

#include "assets/xml.hpp"
#include "script/bhs_common.hpp"
#include "sim/script_host.hpp"

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;
using XmlNode = ron::sim::ScriptHost::XmlNode;

namespace {
constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
constexpr int kKeyEscape = 53;
constexpr const char* kRecordsFile = "skilltestresults.xml";

int attrNum(const ron::XmlElement& e, const char* k, int dflt) {
	const std::string v = e.get(k);
	if (v.empty()) return dflt;
	try {
		return std::stoi(v);
	} catch (...) {
		return dflt;
	}
}

std::string nodeAttr(const XmlNode& n, const char* k, const std::string& dflt) {
	const ron::bhs::U16 key = ron::bhs::to_u16(k);
	for (const auto& kv : n.attribs)
		if (ron::bhs::ieq(kv.first, key)) return ron::bhs::to_utf8(kv.second);
	return dflt;
}

int nodeNum(const XmlNode& n, const char* k, int dflt) {
	const std::string v = nodeAttr(n, k, std::string());
	if (v.empty()) return dflt;
	return ron::bhs::convert_int(ron::bhs::to_u16(v));
}

bool sameName(const std::string& a, const std::string& b) {
	return ron::bhs::ieq(ron::bhs::to_u16(a), ron::bhs::to_u16(b));
}

// ScenarioFuncSet::sort_element_list @a02bb0: the `elem` children taken out and put back, ordered by their numeric
// `attrib` (ordered_insert: equal keys keep their order), ascending, or descending (from the list's tail) when `desc`;
// only the first `keep` of them (all when keep < 0 or past the count).
void sortElementList(XmlNode& parent, const char* elem, const char* attrib, int keep, bool desc) {
	std::vector<std::pair<int, std::shared_ptr<XmlNode>>> sel;
	std::vector<std::shared_ptr<XmlNode>> rest;
	for (auto& c : parent.children) {
		if (!sameName(c->name, elem)) {
			rest.push_back(c);
			continue;
		}
		const int key = nodeNum(*c, attrib, -1);
		size_t at = 0;
		while (at < sel.size() && sel[at].first <= key) at++;
		sel.insert(sel.begin() + long(at), {key, c});
	}
	if (desc) std::reverse(sel.begin(), sel.end());
	const size_t n = keep < 0 || size_t(keep) >= sel.size() ? sel.size() : size_t(keep);
	parent.children = rest;
	for (size_t i = 0; i < n; i++) parent.children.push_back(sel[i].second);
}
}  // namespace

IfacePiece SkillTestWin::piece(const std::string& name) const { return win_ ? ron::iface_find_piece(*win_, name) : IfacePiece{}; }

IfaceRect SkillTestWin::rect(const std::string& name) const {
	if (!win_) return {};
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768))
		if (ron::iface_attr(*l.el, "name") == name && !ron::iface_tag_is(*l.el, "IFACETEX")) return l.rect;
	return {};
}

// SkillTestWin::init @840d90: skilltest.xml's SCENARIO elements are the tests; at most five rows show
// (num_items_displayed), the title buttons from test_selection_button_rect and the number buttons from
// test_number_button_rect, each row one button height + 11 below the last.
bool SkillTestWin::init(const ron::GameFiles& files, rg::UiRenderer& ui, const ron::XmlElement* win,
                        std::function<std::string(uint32_t, const std::string&)> loc) {
	ui_ = &ui, win_ = win, loc_ = std::move(loc);
	if (!win_) return false;
	ron::XmlElement doc;
	try {
		std::string path = std::string("scenario/skilltest.xml") + ron::language_suffix(ron::current_language());
		if (files.resolve(path).empty()) path = "scenario/skilltest.xml";
		doc = ron::parse_xml(ron::text_as_utf8(files.read_text(path)));
	} catch (const std::exception& e) {
		std::fprintf(stderr, "skilltest.xml: %s\n", e.what());
		return false;
	}
	const ron::XmlElement* root = doc.name == "ROOT" ? &doc : doc.child("ROOT");
	if (!root) return false;
	tests_.clear();
	for (const ron::XmlElement& s : root->children) {
		if (s.name != "SCENARIO") continue;
		Test t;
		t.title = s.get("title");
		t.file = ron::normalize_game_path(s.get("file"));
		t.scoreType = attrNum(s, "score_type", 0);
		for (const ron::XmlElement& k : s.children) {
			if (k.name == "DESCRIPTION") t.description = k.get("#text");
			if (k.name == "SCORE_NAME") t.scoreName = k.get("#raw").empty() ? k.get("#text") : k.get("#raw");
			if (k.name == "SCORE_DATA") t.scores.push_back({k.get("name"), attrNum(k, "score", -1)});
		}
		tests_.push_back(t);
	}
	if (tests_.empty()) return false;
	loadRecords();
	rows_ = std::min(5, int(tests_.size()));
	const IfaceRect s0 = rect("test_selection_button_rect"), n0 = rect("test_number_button_rect");
	select_.clear(), number_.clear();
	for (int i = 0; i < rows_; i++) {
		select_.push_back(s0.offset(0, i * (s0.h() + 11)));
		number_.push_back(n0.offset(0, i * (n0.h() + 11)));
	}
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768)) {
		if (!ron::iface_tag_is(*l.el, "BUTTON")) continue;
		const std::string n = ron::iface_attr(*l.el, "name");
		if (n == "back") back_ = l.rect, backTitle_ = ron::iface_attr(*l.el, "title");
		if (n == "up_arrow") up_ = l.rect;
		if (n == "down_arrow") down_ = l.rect;
	}
	cur_ = 0, top_ = 0, hover_ = pressed_ = kNone;
	return true;
}

// The records: <profile>/skilltestresults.xml, root > one element per test named after its .scx (no extension) >
// SCORE_DATA name / score. A test without an element gets one with the skilltest.xml SCORE_DATA; each list is then
// sorted (ascending for times, score_type 0; descending otherwise), cut to ten and saved back (XML::save).
void SkillTestWin::loadRecords() {
	std::shared_ptr<XmlNode> records = ron::sim::read_profile_xml(kRecordsFile);
	if (!records) records = std::make_shared<XmlNode>(), records->name = "root";
	for (Test& t : tests_) {
		std::string base = t.file;
		const size_t slash = base.find_last_of("/\\");
		if (slash != std::string::npos) base = base.substr(slash + 1);
		const size_t dot = base.find_last_of('.');
		if (dot != std::string::npos) base = base.substr(0, dot);
		if (base.empty()) continue;
		std::shared_ptr<XmlNode> el;
		for (auto& c : records->children)
			if (sameName(c->name, base)) el = c;
		if (!el) {
			el = std::make_shared<XmlNode>();
			el->name = base;
			for (const Score& s : t.scores) {
				auto d = std::make_shared<XmlNode>();
				d->name = "SCORE_DATA";
				d->attribs.push_back({ron::bhs::to_u16("name"), ron::bhs::utf8_to_u16(s.name)});
				d->attribs.push_back({ron::bhs::to_u16("score"), ron::bhs::to_u16(std::to_string(s.score))});
				el->children.push_back(d);
			}
			records->children.push_back(el);
		}
		sortElementList(*el, "SCORE_DATA", "score", 10, t.scoreType != 0);
		t.scores.clear();
		for (const auto& c : el->children)
			if (sameName(c->name, "SCORE_DATA")) t.scores.push_back({nodeAttr(*c, "name", ""), nodeNum(*c, "score", -1)});
	}
	ron::sim::write_profile_xml(kRecordsFile, *records);
}

// draw_rankings_area: score_type 0 prints SCORE_NAME with (score / 60, score % 60), the others put the score in place
// of $NUM0 (String::parse).
std::string SkillTestWin::formatScore(const Test& t, int score) {
	std::string f = t.scoreName;
	if (t.scoreType == 0) {
		char buf[64];
		const int m = score / 60, s = score % 60;
		std::snprintf(buf, sizeof buf, "%d:%02d", m, s < 0 ? -s : s);
		const size_t p = f.find("%d:%02d");
		if (p != std::string::npos) f.replace(p, 7, buf);
		else f = buf;
		return f;
	}
	const size_t p = f.find("$NUM0");
	if (p != std::string::npos) f.replace(p, 5, std::to_string(score));
	else f = std::to_string(score);
	return f;
}

void SkillTestWin::draw2dExpander(const std::string& prefix, const IfaceRect& r) {
	IfacePiece p[9];
	for (int i = 0; i < 9; i++) p[i] = piece(prefix + std::to_string(i));
	const int th = p[0].height, bh = p[6].height;
	ui_->expander(p[0], p[1], p[2], {r.l, r.r, r.t, r.t + th});
	ui_->tile(p[3], {r.l, r.l + p[3].width, r.t + th, r.b - bh});
	ui_->tile(p[4], {r.l + p[3].width, r.r - p[5].width, r.t + th, r.b - bh});
	ui_->tile(p[5], {r.r - p[5].width, r.r, r.t + th, r.b - bh});
	ui_->expander(p[6], p[7], p[8], {r.l, r.r, r.b - bh, r.b});
}

// Buffer::wrap_cent: word-wrapped lines centred in r, from the top.
void SkillTestWin::wrapCentred(int f, const std::string& text, const IfaceRect& r, uint32_t color) {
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
		if (c == ' ' || c == '\n') flush();
		else word += c;
	}
	flush();
	if (!line.empty()) lines.push_back(line);
	int y = r.t;
	for (const std::string& l : lines) {
		ui_->text(f, l, float(r.l + (r.w() - ui_->text_width(f, l)) / 2), float(y), color);
		y += lh;
	}
}

void SkillTestWin::draw(int ox, int oy) {
	if (!ui_ || !win_) return;
	rg::UiRenderer& ui = *ui_;
	auto U = [&](const IfaceRect& r) { return r.offset(ox, oy); };
	const Test* ct = cur_ >= 0 && size_t(cur_) < tests_.size() ? &tests_[size_t(cur_)] : nullptr;
	ui.next_window();

	// draw_ribbon: ribbon_left/mid/right over ribbon_rect, the title (loc 0x1093c) in font 24, black 3 right and 4
	// down, then white.
	{
		ui.expander(piece("ribbon_left"), piece("ribbon_mid"), piece("ribbon_right"), U(rect("ribbon_rect")));
		ui.next_layer();
		const IfaceRect T = U(rect("ribbon_text_rect"));
		const int f = ui.font(24, -1);
		const std::string title = loc_(0x1093c, "Skill Test");
		ui.text_centered(f, title, T.offset(3, 4), kBlack);
		ui.text_centered(f, title, T, kWhite);
		ui.next_layer();
	}
	// draw_selection_area: the dark box, then border_small.
	{
		const IfaceRect F = U(rect("test_selection_fill_rect"));
		ui.fill(float(F.l), float(F.t), float(F.w()), float(F.h()), rg::argb(100, 0, 0, 0));
		ui.next_layer();
		ui.border(ron::iface_find_border(*win_, "border_small"), U(rect("test_selection_rect")));
		ui.next_layer();
	}
	// draw_help_area: the dark box, border_small and the test's DESCRIPTION wrapped and centred in font 14.
	{
		const IfaceRect F = U(rect("help_fill_rect"));
		ui.fill(float(F.l), float(F.t), float(F.w()), float(F.h()), rg::argb(100, 0, 0, 0));
		ui.next_layer();
		ui.border(ron::iface_find_border(*win_, "border_small"), U(rect("help_rect")));
		ui.next_layer();
		if (ct) {
			wrapCentred(ui.font(14, -1), ct->description, U(rect("help_text_rect")), kWhite);
			ui.next_layer();
		}
	}
	// draw_rankings_area: the scroll (record_scroll_0..8), the doodle (doodle_left/mid/right) with its title
	// (loc 0x10950, font 14, white), then the current test's scores in black font 15: the name on the left and the
	// score on the right of high_score_text_rect, each row one font height + 0x37 lower.
	{
		draw2dExpander("record_scroll_", U(rect("scroll_rect")));
		ui.next_layer();
		ui.expander(piece("doodle_left"), piece("doodle_mid"), piece("doodle_right"), U(rect("doodle_rect")));
		ui.next_layer();
		ui.text_centered(ui.font(14, -1), loc_(0x10950, "High Scores"), U(rect("doodle_text_rect")), kWhite);
		ui.next_layer();
		if (ct) {
			const int f = ui.font(15, -1);
			const ron::FontMetrics* m = ui.font_metrics(f);
			const int fh = m ? m->font_height : 15;
			IfaceRect R = U(rect("high_score_text_rect"));
			const size_t n = std::min<size_t>(ct->scores.size(), 10);
			for (size_t i = 0; i < n; i++) {
				const Score& s = ct->scores[i];
				const std::string sc = formatScore(*ct, s.score);
				ui.text(f, s.name, float(R.l), float(R.t), kBlack);
				ui.text(f, sc, float(R.r - ui.text_width(f, sc)), float(R.t), kBlack);
				R.t += fh + 0x37;
			}
			ui.next_layer();
		}
	}
	// draw_start_area: the button border behind Back.
	ui.expander(piece("button_border_left"), piece("button_border_mid"), piece("button_border_right"), U(rect("button_border")));
	ui.next_layer();

	// on_button_redraw. State rows: 0 lit (hovered, or the current test's buttons), 1 normal, 2 pressed; the arrows
	// use row 3 when they cannot scroll. Pressed labels move 2 pixels right and down.
	auto state = [&](int id, bool lit) { return pressed_ == id && hover_ == id ? 2 : (hover_ == id || lit) ? 0 : 1; };
	const IfacePiece sel[3] = {piece("select_button0"), piece("select_button1"), piece("select_button2")};
	auto expander3 = [&](const IfacePiece src[3], int row, const IfaceRect& R) {
		IfacePiece p[3] = {src[0], src[1], src[2]};
		for (IfacePiece& q : p) q.top += row * (q.height + 1);
		ui.expander(p[0], p[1], p[2], R);
	};
	const int f14 = ui.font(14, -1);
	for (int i = 0; i < rows_; i++) {
		const int test = top_ + i;
		if (size_t(test) >= tests_.size()) break;
		const bool lit = test == cur_;
		{  // number_button: the test's number (top_item + row + 1)
			const int st = std::max(state(kNumber + i, lit), state(i, lit) == 2 ? 2 : 0);
			IfacePiece p = piece("number_button");
			p.top += st * (p.height + 1);
			const IfaceRect R = U(number_[size_t(i)]);
			ui.add(p, float(R.l), float(R.t), float(R.w()), float(R.h()));
			ui.next_layer();
			ui.text_centered(f14, std::to_string(test + 1), st == 2 ? R.offset(2, 2) : R, kWhite);
			ui.next_layer();
		}
		{  // selection_button: the test's title
			const int st = std::max(state(i, lit), state(kNumber + i, lit) == 2 ? 2 : 0);
			const IfaceRect R = U(select_[size_t(i)]);
			expander3(sel, st, R);
			ui.next_layer();
			ui.text_centered(f14, tests_[size_t(test)].title, st == 2 ? R.offset(2, 2) : R, kWhite);
			ui.next_layer();
		}
	}
	auto arrow = [&](const char* name, int id, bool can, const IfaceRect& r) {
		IfacePiece p = piece(name);
		const int st = can ? state(id, false) : 3;
		p.top += st * (p.height + 1);
		const IfaceRect R = U(r);
		ui.add(p, float(R.l), float(R.t), float(R.w()), float(R.h()));
	};
	arrow("arrow_up", kUp, top_ > 0, up_);
	arrow("arrow_down", kDown, top_ < int(tests_.size()) - rows_, down_);
	ui.next_layer();
	{  // Back: the select_button pieces, font 16.
		const int st = state(kBack, false);
		const IfaceRect R = U(back_);
		expander3(sel, st, R);
		ui.next_layer();
		ui.text_centered(ui.font(16, -1), translate ? translate(backTitle_) : backTitle_, st == 2 ? R.offset(2, 2) : R, kWhite);
		ui.next_layer();
	}
}

int SkillTestWin::hit(int x, int y) const {
	if (back_.contains(x, y)) return kBack;
	if (up_.contains(x, y)) return kUp;
	if (down_.contains(x, y)) return kDown;
	for (int i = 0; i < rows_; i++) {
		if (size_t(top_ + i) >= tests_.size()) break;
		if (select_[size_t(i)].contains(x, y)) return i;
		if (number_[size_t(i)].contains(x, y)) return kNumber + i;
	}
	return kNone;
}

// on_button_move: a test's buttons make it the current one.
void SkillTestWin::mouseMoved(int x, int y) {
	hover_ = hit(x, y);
	if (hover_ >= 0) cur_ = top_ + (hover_ >= kNumber ? hover_ - kNumber : hover_);
}

void SkillTestWin::mouseDown(int x, int y) { pressed_ = hit(x, y); }

void SkillTestWin::scroll(int dy) {
	if (dy > 0 && top_ > 0) top_--;
	else if (dy < 0 && top_ < int(tests_.size()) - rows_) top_++;
}

void SkillTestWin::start(int test) {
	if (test < 0 || size_t(test) >= tests_.size()) return;
	if (onSound) onSound("SKILLTESTWIN_BUTTON");
	cur_ = test;
	if (onStart) onStart(tests_[size_t(test)].file);
}

// on_button_clicked: Back leaves (result 1); the arrows scroll one row (MENU_FEEDBACK); a test's button plays it.
void SkillTestWin::mouseUp(int x, int y) {
	const int h = hit(x, y), p = pressed_;
	pressed_ = kNone;
	if (h != p || h == kNone) return;
	if (h == kBack) {
		if (onSound) onSound("SKILLTESTWIN_BUTTON");
		if (onCancel) onCancel();
	} else if (h == kUp) {
		if (top_ > 0) {
			if (onSound) onSound("MENU_FEEDBACK");
			top_--;
		}
	} else if (h == kDown) {
		if (top_ < int(tests_.size()) - rows_) {
			if (onSound) onSound("MENU_FEEDBACK");
			top_++;
		}
	} else {
		start(top_ + (h >= kNumber ? h - kNumber : h));
	}
}

// on_key_up: Return plays the current test, Escape leaves, the arrows move the selection.
void SkillTestWin::key(const KeyEvent& e) {
	if (!e.down) return;
	if (e.keyCode == kKeyEscape) {
		if (onSound) onSound("SKILLTESTWIN_BUTTON");
		if (onCancel) onCancel();
	} else if (e.ch == '\r' || e.ch == 3) {
		start(cur_);
	} else if (e.ch == NSUpArrowFunctionKey && cur_ > 0) {
		cur_--;
		if (cur_ < top_) top_ = cur_;
	} else if (e.ch == NSDownArrowFunctionKey && cur_ + 1 < int(tests_.size())) {
		cur_++;
		if (cur_ >= top_ + rows_) top_ = cur_ - rows_ + 1;
	}
}
