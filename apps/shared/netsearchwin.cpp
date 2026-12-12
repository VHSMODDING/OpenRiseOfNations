// Multiplayer > Game Browser (LAN): NetSearchWin. See netsearchwin.hpp.
#include "netsearchwin.hpp"

#include <algorithm>

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;

namespace {
constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
constexpr int kKeyEscape = 53, kKeyReturn = 36, kKeyEnter = 76, kKeyUp = 126, kKeyDown = 125;

std::vector<std::string> split_tabs(const std::string& s) {
	std::vector<std::string> out(1);
	for (char c : s) {
		if (c == '\t') out.emplace_back();
		else out.back() += c;
	}
	return out;
}
}  // namespace

std::string NetSearchWin::advert(const std::string& name, int players, const std::string& map) {
	auto clean = [](std::string s) {
		std::replace(s.begin(), s.end(), '\t', ' ');
		std::replace(s.begin(), s.end(), '\n', ' ');
		return s.substr(0, 64);
	};
	return clean(name) + "\t" + std::to_string(players) + "\t" + clean(map);
}

IfacePiece NetSearchWin::piece(const std::string& name) const { return win_ ? ron::iface_find_piece(*win_, name) : IfacePiece{}; }

// NetSearchWin::init: the window, its sessions list box and the six buttons laid out as interface.xml has them (at the
// 1024 x 768 canvas); Join needs a selected session, Observe / Observe IP are off (no observers here).
bool NetSearchWin::init(rg::UiRenderer& ui, const ron::XmlElement* win, std::function<std::string(uint32_t, const std::string&)> loc) {
	ui_ = &ui, win_ = win, loc_ = std::move(loc);
	if (!win_) return false;
	for (const auto& c : win_->children)
		if (ron::iface_tag_is(c, "IFACETEXLOAD")) ui.add_texload(c.get("id"), c.get("file"));
	const ron::XmlElement* w = nullptr;
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, 1024, 768))
		if (ron::iface_tag_is(*l.el, "WINDOW") && ron::iface_attr(*l.el, "name") == "window") w = l.el, window_ = l.rect;
	if (!w) return false;
	buttons_.clear();
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*w, window_.w(), window_.h())) {
		const std::string n = ron::iface_attr(*l.el, "name");
		const IfaceRect r = l.rect.offset(window_.l, window_.t);
		if (ron::iface_tag_is(*l.el, "BUTTON")) {
			Button b{n, ron::iface_attr(*l.el, "title"), r, n != "observe" && n != "observe_ip"};
			buttons_.push_back(b);
		} else if (ron::iface_tag_is(*l.el, "LISTBOX2") && n == "sessions") {
			list_ = r;
		} else if (ron::iface_tag_is(*l.el, "IFACERECT")) {
			if (n == "misc_border") border_ = r;
			else if (n == "back") back_ = r;
		}
	}
	if (const ron::XmlElement* ss = ron::iface_child(*w, "STRETCHSPRITE", "misc"))
		if (const ron::XmlElement* re = ss->child("IFACERECT"))
			stretch_ = ron::resolve_iface_rect(*re, window_.w(), window_.h()).offset(window_.l, window_.t);
	browser_ = std::make_unique<ron::net::LanBrowser>();
	tick();
	return true;
}

void NetSearchWin::addTestSession(const std::string& address, const std::string& info) {
	const auto f = split_tabs(info);
	test_.push_back({address, f[0], f.size() > 2 ? f[2] : "", f.size() > 1 ? std::atoi(f[1].c_str()) : 0});
	tick();
}

// NetSearchWin::on_timer @951820: the entries follow the sessions heard (a new one plays the "new game" sound); the
// selection stays on the same host.
void NetSearchWin::tick() {
	const std::string selAddr = sel_ >= 0 && size_t(sel_) < sessions_.size() ? sessions_[size_t(sel_)].address : std::string();
	const size_t before = sessions_.size();
	sessions_ = test_;
	if (browser_) {
		browser_->poll();
		for (const auto& s : browser_->sessions()) {
			const auto f = split_tabs(s.info);
			sessions_.push_back({s.address, f[0], f.size() > 2 ? f[2] : "", f.size() > 1 ? std::atoi(f[1].c_str()) : 0});
		}
	}
	if (sessions_.size() > before && onSound) onSound("S_JOINWIN_NEW_GAME");
	sel_ = -1;
	for (size_t i = 0; i < sessions_.size(); i++)
		if (sessions_[i].address == selAddr) sel_ = int(i);
	for (Button& b : buttons_)
		if (b.name == "join") b.enabled = sel_ >= 0;
}

int NetSearchWin::hit(int x, int y) const {
	for (size_t i = 0; i < buttons_.size(); i++)
		if (buttons_[i].enabled && buttons_[i].r.contains(x, y)) return int(i);
	if (list_.contains(x, y)) {
		const int row = (y - list_.t) / rowH();
		if (row >= 0 && row < int(sessions_.size())) return kEntry + row;
	}
	return kNone;
}

void NetSearchWin::mouseMoved(int x, int y) { hover_ = hit(x, y); }

void NetSearchWin::mouseDown(int x, int y, int clicks) {
	const int h = hit(x, y);
	if (h >= kEntry) {
		sel_ = h - kEntry;
		for (Button& b : buttons_)
			if (b.name == "join") b.enabled = true;
		if (clicks >= 2 && onJoin) onJoin(sessions_[size_t(sel_)].address);  // on_listbox_double_clicked: Join
		return;
	}
	pressed_ = h;
}

void NetSearchWin::mouseUp(int x, int y) {
	const int h = hit(x, y);
	if (h == pressed_ && h >= 0 && h < int(buttons_.size())) activate(h);
	pressed_ = kNone;
}

// NetSearchWin::on_button_clicked @951ca0.
void NetSearchWin::activate(int h) {
	const Button& b = buttons_[size_t(h)];
	if (b.name == "join" && sel_ >= 0) {
		if (onSound) onSound("S_JOINWIN_JOIN_BUTTON");
		if (onJoin) onJoin(sessions_[size_t(sel_)].address);
	} else if (b.name == "join_ip") {
		if (onSound) onSound("S_JOINWIN_JOIN_BUTTON");
		if (onJoinIp) onJoinIp();
	} else if (b.name == "create") {
		if (onSound) onSound("S_JOINWIN_CREATE_BUTTON");
		if (onCreate) onCreate();
	} else if (b.name == "cancel") {
		if (onSound) onSound("S_JOINWIN_CANCEL_BUTTON");
		if (onCancel) onCancel();
	}
}

// NetSearchWin::on_key_down: Esc is Back, Return joins the selection, the arrows move it.
void NetSearchWin::key(const KeyEvent& e) {
	if (!e.down) return;
	if (e.keyCode == kKeyEscape) {
		if (onCancel) onCancel();
	} else if ((e.keyCode == kKeyReturn || e.keyCode == kKeyEnter) && sel_ >= 0) {
		if (onJoin) onJoin(sessions_[size_t(sel_)].address);
	} else if (e.keyCode == kKeyUp && !sessions_.empty()) {
		sel_ = std::max(0, sel_ - 1);
	} else if (e.keyCode == kKeyDown && !sessions_.empty()) {
		sel_ = std::min(int(sessions_.size()) - 1, sel_ + 1);
	}
	for (Button& b : buttons_)
		if (b.name == "join") b.enabled = sel_ >= 0;
}

// on_window_redraw / on_listbox_back_redraw / on_listbox_entry_redraw / on_button_redraw: the bordered panel tinted
// black (alpha 120), the bronze button bar, the entries (font 14, white; the selected one on a white bar in black), the
// buttons as large_button0..2 expanders (row 0 hot, 1 normal, 2 pressed / disabled), titles in font 16.
void NetSearchWin::draw(int ox, int oy) {
	if (!win_ || !ui_) return;
	rg::UiRenderer& ui = *ui_;
	const ron::XmlElement* w = ron::iface_child(*win_, "WINDOW", "window");
	auto U = [&](const IfaceRect& r) { return r.offset(ox, oy); };
	ui.next_window();
	if (back_.w() > 0) {
		const IfaceRect B = U(back_);
		ui.fill(float(B.l), float(B.t), float(B.w()), float(B.h()), 0x78000000);
		ui.next_layer();
	}
	if (w && border_.w() > 0) {
		ui.border(ron::iface_find_border(*w, "misc"), U(border_));
		ui.next_layer();
	}
	if (w && stretch_.w() > 0) {
		ui.expander(ron::iface_find_piece(*w, "button_border_left"), ron::iface_find_piece(*w, "button_border_mid"),
		            ron::iface_find_piece(*w, "button_border_right"), U(stretch_));
		ui.next_layer();
	}
	// The sessions.
	const int f14 = ui.font(14, 0), f14b = ui.font(14, 1);
	const ron::FontMetrics* m = ui.font_metrics(f14);
	const int fh = m ? m->font_height : 14;
	for (size_t i = 0; i < sessions_.size(); i++) {
		const IfaceRect R = U(IfaceRect{list_.l, list_.r, list_.t + int(i) * rowH(), list_.t + int(i + 1) * rowH()});
		if (R.b > U(list_).b) break;
		const bool sel = int(i) == sel_;
		if (sel) ui.fill(float(R.l), float(R.t), float(R.w()), float(R.h()), kWhite);
		ui.next_layer();
		const Session& s = sessions_[i];
		const std::string text = s.name + loc_(0xd0c0, " ") + loc_(0xd0d4, "(") + std::to_string(s.players) + loc_(0xd0e8, ")");
		ui.text(f14b, text, float(R.l + 4), float(R.t + (rowH() - fh) / 2), sel ? kBlack : kWhite);
		if (!s.map.empty()) {
			const int tw = ui.text_width(f14, s.map);
			ui.text(f14, s.map, float(R.r - 4 - tw), float(R.t + (rowH() - fh) / 2), sel ? kBlack : kWhite);
		}
		ui.next_layer();
	}
	// The buttons.
	const IfacePiece p0 = piece("large_button0"), p1 = piece("large_button1"), p2 = piece("large_button2");
	const int f16 = ui.font(16, -1);
	for (size_t i = 0; i < buttons_.size(); i++) {
		const Button& b = buttons_[i];
		const bool down = !b.enabled || pressed_ == int(i);
		const int state = down ? 2 : hover_ == int(i) ? 0 : 1;
		IfacePiece q[3] = {p0, p1, p2};
		for (IfacePiece& k : q) k.top += (k.height + 1) * state;
		const IfaceRect R = U(b.r);
		if (q[1].valid()) ui.expander(q[0], q[1], q[2], R);
		ui.next_layer();
		const std::string title = translate ? translate(b.title) : b.title;
		ui.text_centered(f16, title, pressed_ == int(i) ? R.offset(2, 2) : R, b.enabled ? kWhite : 0xFFA0A0A0, kBlack);
		ui.next_layer();
	}
}
