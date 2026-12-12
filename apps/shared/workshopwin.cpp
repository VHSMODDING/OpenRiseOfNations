// "Steam Workshop": WorkshopWin + PaneModManager (re/decomp/frontwins, Data/workshopwin.xml). See workshopwin.hpp.
#include "workshopwin.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;
using rg::argb;

namespace {

constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
// The engine's colour constants (WHITE, GREY, LIGHT_GREY, YELLOW, DARK_YELLOW, RED).
constexpr uint32_t kGrey = 0xFF808080, kLightGrey = 0xFFC0C0C0, kYellow = 0xFFFFFF00, kDarkYellow = 0xFF808000,
                   kRed = 0xFFFF0000;
constexpr int kKeyEscape = 53;
constexpr int kEntryH = 20;    // ListBox2::clear: entry_height
constexpr int kScrollW = 0x18;  // ListBox2::recalc: the scroll bar's width
constexpr int kBack = 100;

// ModCategories (s_ModCategoryInfo @00c07ad0): the content folders a mod's files are listed from, and whether their
// sub-folders count. Category order is the file list's order.
struct Category {
	const char* dir;
	bool recursive;
};
const Category kCategories[12] = {{"ai/scripts", false}, {"art", true},     {"conquest", true}, {"data", false},
                                  {"mapstyles", false},  {"scenario", true}, {"sounds", true},   {"terrain art", true},
                                  {"tribes", false},     {"replays", false}, {"saves", false},   {"", false}};
// s_SteamWorkshopTagNames @00c0667c and s_SteamWorkshopTagLinks @00c068d0 (tag, category, file suffix, sub-folders).
const char* const kTagNames[13] = {"AI",       "Art",   "Conquest", "Cursors", "Data",  "Mods", "MapStyles",
                                   "Replays",  "Scenarios", "Sound", "Terrain", "Tribes", "Other"};
struct TagLink {
	int tag, category;
	const char* suffix;
	bool recursive;
};
const TagLink kTagLinks[] = {
    {0, 0, ".bho", false},  {0, 0, ".bhs", false},  {1, 1, ".bh3", true},   {1, 1, ".bha", true},   {1, 1, ".mot", true},
    {1, 1, ".tga", true},   {1, 1, ".wmv", true},   {2, 2, ".png", true},   {2, 2, ".bhs", true},   {2, 2, ".xml", true},
    {2, 2, ".4", false},    {2, 2, ".7", false},    {2, 2, ".9", false},    {2, 2, ".10", false},   {2, 2, ".12", false},
    {2, 2, ".16", false},   {2, 2, ".17", false},   {2, 2, ".18", false},   {3, 1, ".cur", false},  {4, 11, ".txt", false},
    {4, 11, ".wmv", false}, {4, 11, ".bhs", false}, {4, 11, ".xml", false}, {4, 3, ".4", false},    {4, 3, ".7", false},
    {4, 3, ".9", false},    {4, 3, ".10", false},   {4, 3, ".12", false},   {4, 3, ".16", false},   {4, 3, ".17", false},
    {4, 3, ".18", false},   {4, 3, ".bhs", false},  {4, 3, ".dtd", false},  {4, 3, ".sps", false},  {4, 3, ".xml", false},
    {4, 3, ".xsd", false},  {5, 11, "info.xml", false}, {6, 4, ".xml", false}, {7, 9, ".rcx", false}, {8, 5, ".4", true},
    {8, 5, ".7", true},     {8, 5, ".9", true},     {8, 5, ".10", true},    {8, 5, ".12", true},    {8, 5, ".16", true},
    {8, 5, ".17", true},    {8, 5, ".18", true},    {8, 5, ".bhs", true},   {8, 5, ".sce", true},   {8, 5, ".scx", true},
    {8, 5, ".wav", true},   {8, 5, ".xml", true},   {9, 6, ".wav", true},   {10, 7, ".bh3", true},  {10, 7, ".png", true},
    {10, 7, ".tga", true},  {11, 8, ".4", false},   {11, 8, ".7", false},   {11, 8, ".9", false},   {11, 8, ".10", false},
    {11, 8, ".12", false},  {11, 8, ".16", false},  {11, 8, ".17", false},  {11, 8, ".18", false},
};

bool endsWith(const std::string& s, const char* suffix) {
	const size_t n = std::char_traits<char>::length(suffix);
	return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

std::vector<std::string> split(const std::string& s) {
	std::vector<std::string> v;
	for (size_t a = 0; a < s.size();) {
		const size_t b = s.find('|', a);
		v.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		a = b + 1;
	}
	return v;
}

std::string join(const std::vector<std::string>& v) {
	std::string s;
	for (const std::string& x : v) s += (s.empty() ? "" : "|") + x;
	return s;
}

// The files of `dir`, relative to it with "\" separators and lowercase (ModPackage::buildCategory), sorted.
std::vector<std::string> categoryFiles(const std::filesystem::path& dir, bool recursive) {
	namespace fs = std::filesystem;
	std::vector<std::string> out;
	std::error_code ec;
	if (!fs::is_directory(dir, ec)) return out;
	auto add = [&](const fs::directory_entry& e) {
		if (!e.is_regular_file(ec)) return;
		std::string rel = e.path().lexically_relative(dir).generic_string();
		std::replace(rel.begin(), rel.end(), '/', '\\');
		out.push_back(ron::to_lower(rel));
	};
	if (recursive) {
		for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) add(*it);
	} else {
		for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) add(*it);
	}
	std::sort(out.begin(), out.end());
	return out;
}

// A folder child of `dir` whose name matches `name` case-insensitively ("" names `dir` itself).
std::filesystem::path childNoCase(const std::filesystem::path& dir, const std::string& name) {
	namespace fs = std::filesystem;
	if (name.empty()) return dir;
	fs::path p = dir;
	size_t a = 0;
	while (a <= name.size()) {
		const size_t b = name.find('/', a);
		const std::string part = ron::to_lower(name.substr(a, b == std::string::npos ? std::string::npos : b - a));
		std::error_code ec;
		fs::path found;
		for (fs::directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec))
			if (ron::to_lower(it->path().filename().string()) == part) found = it->path();
		if (found.empty()) return {};
		p = found;
		if (b == std::string::npos) break;
		a = b + 1;
	}
	return p;
}

}  // namespace

// ---------------------------------------------------------------- mods

std::vector<ron::mods::Mod> WorkshopWin::installed(const std::string& game_dir, std::vector<std::string>* enabled_low_first) {
	std::vector<ron::mods::Mod> all = ron::mods::scan(ron::mods::default_workshop_dir(game_dir));
	const std::string local = prefs::get("ModsDir");
	if (!local.empty() && local != ron::mods::default_workshop_dir(game_dir))
		for (ron::mods::Mod& m : ron::mods::scan(local)) all.push_back(m);
	// ModManager::sortViaPriority: the saved order, then the mods not in it (found order).
	const std::vector<std::string> order = split(prefs::get("ModsOrder"));
	std::stable_sort(all.begin(), all.end(), [&](const ron::mods::Mod& a, const ron::mods::Mod& b) {
		const auto ia = std::find(order.begin(), order.end(), a.id), ib = std::find(order.begin(), order.end(), b.id);
		return ia < ib;
	});
	if (enabled_low_first) *enabled_low_first = split(prefs::get("ModsEnabled"));
	return all;
}

void WorkshopWin::scan() {
	std::vector<std::string> on;
	const std::string localDir = prefs::get("ModsDir");
	items_.clear();
	for (ron::mods::Mod& m : installed(gameDir_, &on)) {
		Item it;
		it.local = !localDir.empty() && m.folder.rfind(localDir, 0) == 0 && localDir != ron::mods::default_workshop_dir(gameDir_);
		it.enabled = std::find(on.begin(), on.end(), m.id) != on.end();
		const std::filesystem::path root = m.content_root.empty() ? std::filesystem::path(m.folder) : std::filesystem::path(m.content_root);
		std::vector<std::vector<std::string>> cat(12);
		for (int c = 0; c < 12; c++) {
			const std::filesystem::path d = childNoCase(root, kCategories[c].dir);
			if (!d.empty()) cat[size_t(c)] = categoryFiles(d, kCategories[c].recursive);
			for (const std::string& f : cat[size_t(c)]) it.files.push_back(f);
		}
		// ModPackage::isDropdownMod: an info.xml at the top.
		it.dropdown = std::find(cat[11].begin(), cat[11].end(), "info.xml") != cat[11].end();
		// ModPackage::calculateSteamTags: each tag in order once any file of its category ends with one of its suffixes
		// (outside the category's top folder only for the links that allow it).
		for (int t = 0; t < 13; t++) {
			bool has = false;
			for (const TagLink& l : kTagLinks) {
				if (l.tag != t || has) continue;
				for (const std::string& f : cat[size_t(l.category)])
					if ((l.recursive || f.find('\\') == std::string::npos) && endsWith(f, l.suffix)) has = true;
			}
			if (has) it.tags.push_back(t);
		}
		it.mod = std::move(m);
		items_.push_back(std::move(it));
	}
}

void WorkshopWin::save() const {
	std::vector<std::string> order, on;
	for (const Item& it : items_) order.push_back(it.mod.id);
	for (auto it = items_.rbegin(); it != items_.rend(); ++it)
		if (it->enabled) on.push_back(it->mod.id);
	prefs::set("ModsOrder", join(order));
	prefs::set("ModsEnabled", join(on));
}

// WorkshopWin::isDirty: the mod count, a mod's name, its enabled state or its storage point changed since the window
// opened (storeInitialStateForDirtyCheck). The priority order counts too here: it changes which file wins.
bool WorkshopWin::dirty() const {
	std::vector<std::string> order, on;
	for (const Item& it : items_) {
		order.push_back(it.mod.id);
		if (it.enabled) on.push_back(it.mod.id);
	}
	return order != initOrder_ || on != initEnabled_;
}

// ---------------------------------------------------------------- set-up

IfacePiece WorkshopWin::piece(const char* name) const {
	IfacePiece p = win_ ? ron::iface_find_piece(*win_, name) : IfacePiece{};
	if (!p.valid() && pane_) p = ron::iface_find_piece(*pane_, name);
	return p;
}

bool WorkshopWin::init(const ron::GameFiles& files, rg::UiRenderer& ui, const std::string& game_dir, const ScrollArt& scroll,
                       std::function<std::string(uint32_t, const std::string&)> loc) {
	ui_ = &ui, gameDir_ = game_dir, scroll_ = scroll, loc_ = std::move(loc);
	try {
		xml_ = std::make_unique<ron::IfaceLayout>(files.read_text("Data/workshopwin.xml"));
	} catch (const std::exception& e) {
		std::fprintf(stderr, "workshopwin.xml: %s\n", e.what());
		return false;
	}
	win_ = xml_->find("WORKSHOPWIN");
	if (!win_) return false;
	pane_ = ron::iface_child(*win_, "PANEMODMANAGER", "panemodmanager");
	for (const auto& [id, file] : xml_->texloads()) ui.add_texload(id, file);
	const IfaceRect W = ron::resolve_iface_rect(*win_, 1024, 768);
	cx_ = (1024 - W.w()) / 2, cy_ = (768 - W.h()) / 2;  // centred like the original's modal windows
	for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*win_, W.w(), W.h())) {
		const std::string n = ron::iface_attr(*l.el, "name");
		if (ron::iface_tag_is(*l.el, "IFACERECT")) {
			if (n == "border") border_ = l.rect;
			else if (n == "main") main_ = l.rect;
			else if (n == "first_tab") tab_ = l.rect;
			else if (n == "first_tab_text") tabText_ = l.rect;
			else if (n == "button_border") buttonBorder_ = l.rect;
		} else if (ron::iface_tag_is(*l.el, "BUTTON") && n == "btn-back") back_ = l.rect;
	}
	// WorkshopWin::on_redraw: the frame spans the window's width, the border rect's height.
	border_ = {0, W.w(), 0, border_.h()};
	if (pane_) {
		const IfaceRect P = ron::resolve_iface_rect(*pane_, W.w(), W.h());
		for (const ron::IfaceLaidOut& l : ron::iface_layout_resized(*pane_, P.w(), P.h())) {
			const std::string n = ron::iface_attr(*l.el, "name");
			const IfaceRect r = l.rect.offset(P.l, P.t);
			if (ron::iface_tag_is(*l.el, "LISTBOX2")) {
				if (n == "listbox-installedmods") mods_.rect = r;
				else if (n == "listbox-filelist") files_.rect = r;
				else if (n == "listbox-taglist") tags_.rect = r;
			} else if (ron::iface_tag_is(*l.el, "BUTTON")) {
				buttons_.push_back({n, ron::iface_attr(*l.el, "title"), r});
			}
		}
	}
	scan();
	for (const Item& it : items_) {
		initOrder_.push_back(it.mod.id);
		if (it.enabled) initEnabled_.push_back(it.mod.id);
	}
	sel_ = 0;  // update_list_installedmods(true): the first entry
	return true;
}

// ---------------------------------------------------------------- behaviour

void WorkshopWin::select(int i) {
	if (items_.empty()) return;
	sel_ = std::clamp(i, 0, int(items_.size()) - 1);
	files_.top = tags_.top = 0;
}

// PaneModManager::on_listbox_selected: Publish Mod for one's own local mods, Unsubscribe for subscribed ones; both go
// through Steam, which this port does not talk to.
bool WorkshopWin::enabled(const Btn& b) const {
	if (b.name == "btn-publishmod" || b.name == "btn-unsubscribe") return false;
	if (b.name == "btn-enabletoggle" || b.name == "btn-priorityup" || b.name == "btn-prioritydown" || b.name == "btn-opendirectory")
		return !items_.empty();
	return true;
}

// PaneModManager::on_button_clicked.
void WorkshopWin::press(const Btn& b) {
	if (onSound) onSound("MENU_FEEDBACK");
	if (items_.empty() && b.name != "btn-reloadassets") return;
	if (b.name == "btn-enabletoggle") {
		items_[size_t(sel_)].enabled = !items_[size_t(sel_)].enabled;
	} else if (b.name == "btn-priorityup") {  // swap priorities with the mod above
		if (sel_ > 0) std::swap(items_[size_t(sel_)], items_[size_t(sel_ - 1)]), sel_--;
	} else if (b.name == "btn-prioritydown") {
		if (sel_ + 1 < int(items_.size())) std::swap(items_[size_t(sel_)], items_[size_t(sel_ + 1)]), sel_++;
	} else if (b.name == "btn-opendirectory") {
		if (openFolder) openFolder(items_[size_t(sel_)].mod.folder);
	} else if (b.name == "btn-reloadassets") {  // WorkshopWin::reloadAssets: restart with the files reloaded
		save();
		if (onClose) onClose(true);
	}
}

// WorkshopWin::on_button_clicked("btn-back"): close; a changed mod set restarts the game (reloads its files).
void WorkshopWin::back() {
	if (onSound) onSound("OPTIONS_BUTTON"), onSound("OPTIONS_CLOSE");
	const bool d = dirty();
	if (d) save();
	if (onClose) onClose(d);
}

int WorkshopWin::rows(const List& l) const { return std::max(1, (l.rect.h() - 2) / kEntryH); }

int WorkshopWin::hit(int x, int y) const {
	x -= cx_, y -= cy_;
	if (back_.contains(x, y)) return kBack;
	for (size_t i = 0; i < buttons_.size(); i++)
		if (buttons_[i].rect.contains(x, y)) return int(i);
	return -1;
}

void WorkshopWin::mouseMoved(int x, int y) { hover_ = hit(x, y); }

void WorkshopWin::mouseDown(int x, int y) {
	const int h = hit(x, y);
	pressed_ = h;
	if (h >= 0 && h != kBack && !enabled(buttons_[size_t(h)])) pressed_ = -1;
	if (h >= 0) return;
	// The lists: a row of the installed mods selects it; the scroll bars move their list.
	const int wx = x - cx_, wy = y - cy_;
	for (List* l : {&mods_, &files_, &tags_}) {
		if (!l->rect.contains(wx, wy)) continue;
		const int n = l == &mods_ ? int(items_.size())
		              : items_.empty() ? 0
		              : l == &files_ ? int(items_[size_t(sel_)].files.size())
		                             : int(items_[size_t(sel_)].tags.size());
		if (n * kEntryH > l->rect.h() && wx >= l->rect.r - kScrollW) {
			const int step = wy < l->rect.t + l->rect.h() / 2 ? -1 : 1;
			l->top = std::clamp(l->top + step, 0, std::max(0, n - rows(*l)));
			return;
		}
		if (l == &mods_) {
			const int i = l->top + (wy - l->rect.t - 1) / kEntryH;
			if (i >= 0 && i < n) {
				select(i);
				if (onSound) onSound("OPTIONS_LISTBOX");
			}
		}
		return;
	}
}

void WorkshopWin::mouseUp(int x, int y) {
	const int h = hit(x, y), p = pressed_;
	pressed_ = -1;
	if (h != p || h < 0) return;
	if (h == kBack) back();
	else press(buttons_[size_t(h)]);
}

void WorkshopWin::scroll(int x, int y, double notches) {
	const int wx = x - cx_, wy = y - cy_, step = notches > 0 ? -1 : 1;
	for (List* l : {&mods_, &files_, &tags_}) {
		if (!l->rect.contains(wx, wy)) continue;
		const int n = l == &mods_ ? int(items_.size())
		              : items_.empty() ? 0
		              : l == &files_ ? int(items_[size_t(sel_)].files.size())
		                             : int(items_[size_t(sel_)].tags.size());
		l->top = std::clamp(l->top + step, 0, std::max(0, n - rows(*l)));
	}
}

// WorkshopWin::on_key_click: Esc and Return are the back button.
void WorkshopWin::key(const KeyEvent& e) {
	if (e.keyCode == kKeyEscape || e.ch == '\r' || e.ch == 3) back();
}

// ---------------------------------------------------------------- drawing

// WorkshopWin::draw_area with no title: the area_full border.
void WorkshopWin::drawArea(const IfaceRect& r) {
	if (!win_) return;
	ui_->border(ron::iface_find_border(*win_, "area_full"), r.offset(ox_, oy_));
	ui_->next_layer();
}

// ListBox2::on_redraw / draw_entry: rows of entry_height from one pixel inside the box, the scroll bar (24 pixels at
// the right) once the entries overflow; the right text right-aligned, the left text clipped 10 pixels before it.
void WorkshopWin::drawList(List& l, const std::vector<std::string>& left, const std::vector<std::string>& right,
                           const std::vector<uint32_t>& colors, int selected, bool greyed) {
	const int n = int(left.size());
	const bool bar = n * kEntryH > l.rect.h();
	l.top = std::clamp(l.top, 0, std::max(0, n - rows(l)));
	if (selected >= 0) {
		if (selected < l.top) l.top = selected;
		if (selected >= l.top + rows(l)) l.top = selected - rows(l) + 1;
	}
	const IfaceRect R = l.rect.offset(ox_, oy_);
	const IfaceRect inner{R.l + 1, R.r - 1 - (bar ? kScrollW : 0), R.t + 1, R.b - 1};
	const int f = ui_->font(12, -1);
	const ron::FontMetrics* fm = ui_->font_metrics(f);
	const int fh = fm ? fm->font_height : 14;
	for (int i = l.top; i < n; i++) {
		const int y = inner.t + (i - l.top) * kEntryH;
		if (y + kEntryH > inner.b + 1) break;
		const uint32_t c = greyed ? kGrey : i < int(colors.size()) ? colors[size_t(i)] : kWhite;
		const bool sel = i == selected;
		if (sel) ui_->fill(float(inner.l), float(y), float(inner.w()), float(kEntryH), c);
		ui_->next_layer();
		const uint32_t tc = sel ? kBlack : c;
		const float ty = float(y + (kEntryH - fh) / 2);
		int rl = inner.r;
		if (i < int(right.size()) && !right[size_t(i)].empty()) {
			const int w = ui_->text_width(f, right[size_t(i)]);
			ui_->text(f, right[size_t(i)], float(inner.r - w), ty, tc);
			rl = inner.r - w - 10;
		}
		std::string s = left[size_t(i)];
		while (!s.empty() && inner.l + ui_->text_width(f, s) > rl) {
			s.pop_back();
			while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
		}
		ui_->text(f, s, float(inner.l), ty, tc);
		ui_->next_layer();
	}
	if (bar) {
		const IfaceRect s{R.r - 1 - kScrollW, R.r - 1, R.t + 1, R.b - 1};
		if (scroll_.back[0].valid()) ui_->vexpander(scroll_.back[0], scroll_.back[1], scroll_.back[2], s);
		ui_->next_layer();
		const int bx = s.l + (s.w() - scroll_.up.width) / 2;
		const int uh = scroll_.up.valid() ? scroll_.up.height : 16, dh = scroll_.down.valid() ? scroll_.down.height : 16;
		const int tt = s.t + uh, tb = s.b - dh, range = std::max(1, n - rows(l));
		const int th = std::max(16, (tb - tt) * rows(l) / std::max(1, n));
		const int ty = tt + (tb - tt - th) * l.top / range;
		if (scroll_.slider[0].valid())
			ui_->vexpander(scroll_.slider[0], scroll_.slider[1], scroll_.slider[2], IfaceRect{bx, bx + scroll_.up.width, ty, ty + th});
		if (scroll_.up.valid()) ui_->add(scroll_.up, float(bx), float(s.t));
		if (scroll_.down.valid()) ui_->add(scroll_.down, float(bx), float(s.b - dh));
		ui_->next_layer();
	}
}

// WorkshopWin::button_redraw (the pane's buttons): button_left/mid/right, the third row (and the label 2 pixels
// down-right) when pressed or disabled; the label in font 14 bold, light grey when disabled. Enable / Disable follows
// the selected mod.
void WorkshopWin::drawButton(const Btn& b, int index) {
	const bool on = enabled(b), down = !on || pressed_ == index;
	IfacePiece p[3] = {piece("button_left"), piece("button_mid"), piece("button_right")};
	if (down)
		for (IfacePiece& q : p) q.top += q.height * 2 + 2;
	const IfaceRect R = b.rect.offset(ox_, oy_);
	ui_->expander(p[0], p[1], p[2], R);
	ui_->next_layer();
	std::string label = translate ? translate(b.title) : b.title;
	if (b.name == "btn-enabletoggle" && !items_.empty())
		label = items_[size_t(sel_)].enabled ? loc_(0x13b28, "Disable") : loc_(0x13b14, "Enable");
	ui_->text_centered(ui_->font(14, 1), label, down ? R.offset(2, 2) : R, on ? kWhite : kLightGrey);
	ui_->next_layer();
}

void WorkshopWin::draw(int ox, int oy) {
	if (!win_) return;
	const IfaceRect W = ron::resolve_iface_rect(*win_, 1024, 768);
	ox_ = ox + cx_, oy_ = oy + cy_;
	auto U = [&](const IfaceRect& r) { return r.offset(ox_, oy_); };
	ui_->next_window();
	// WorkshopWin::on_redraw: the border, the main back (black, alpha 0xd2), the button bar, the tab.
	ui_->border(ron::iface_find_border(*win_, "border"), U(border_));
	ui_->next_layer();
	const IfaceRect M = U(main_);
	ui_->fill(float(M.l), float(M.t), float(M.w()), float(M.h()), 0xD2000000);
	ui_->next_layer();
	ui_->expander(piece("button_border_left"), piece("button_border_mid"), piece("button_border_right"), U(buttonBorder_));
	ui_->next_layer();
	// draw_tabs: the one tab ("Mod Manager"), current, so in the _1 pieces; its name in font 14, white.
	ui_->expander(piece("tab_left_1"), piece("tab_mid_1"), piece("tab_right_1"), U(tab_));
	ui_->next_layer();
	ui_->text_centered(ui_->font(14, -1), loc_(0x139c0, "Mod Manager"), U(tabText_), kWhite);
	ui_->next_layer();

	// PaneModManager::on_redraw: the list titles (font 14 bold, white) over their area borders, the dividers.
	if (pane_) {
		const IfaceRect P = ron::resolve_iface_rect(*pane_, W.w(), W.h());
		auto paneRect = [&](const char* name) {
			IfaceRect r;
			ron::iface_find_rect(*pane_, "IFACERECT", name, P.w(), P.h(), r);
			return r.offset(P.l, P.t);
		};
		const int fb = ui_->font(14, 1);
		ui_->text_centered(fb, loc_(0x13ab0, "Installed Mods"), U(paneRect("title-installedmods")), kWhite);
		drawArea(mods_.rect);
		ui_->text_centered(fb, loc_(0x13ac4, "Files"), U(paneRect("title-filelist")), kWhite);
		drawArea(files_.rect);
		ui_->text_centered(fb, loc_(0x13ad8, "Steam Tags"), U(paneRect("title-taglist")), kWhite);
		drawArea(tags_.rect);
		const IfacePiece hb = piece("horiz_bar"), vb = piece("vert_bar");
		const IfaceRect H = U(paneRect("horiz_bar")), V = U(paneRect("vert_bar"));
		if (hb.valid()) ui_->tile(hb, IfaceRect{H.l, H.r, H.t, H.t + hb.height});
		if (vb.valid()) ui_->tile(vb, IfaceRect{V.l, V.l + vb.width, V.t, V.b});
		ui_->next_layer();
	}

	// The lists. Installed mods (update_list_installedmods, on_listbox_entry_redraw): the title (+ " <LOCAL>" for a
	// local mod) and the priority; white / grey when disabled, yellow / dark yellow for info.xml mods, red for a mod
	// this port cannot load; the selected one filled in its colour with black text.
	std::vector<std::string> left, right;
	std::vector<uint32_t> colors;
	for (size_t i = 0; i < items_.size(); i++) {
		const Item& it = items_[i];
		left.push_back(it.mod.name + (it.local ? loc_(0x14078, " <LOCAL>") : std::string()));
		right.push_back(std::to_string(i + 1));
		uint32_t c = it.dropdown ? (it.enabled ? kYellow : kDarkYellow) : (it.enabled ? kWhite : kGrey);
		if (it.mod.level == ron::mods::Level::Incompatible) c = kRed;
		colors.push_back(c);
	}
	drawList(mods_, left, right, colors, items_.empty() ? -1 : sel_, false);
	// Files and tags of the selected mod (update_list_files / update_list_tags): unselectable entries, in grey.
	std::vector<std::string> files, tags;
	if (!items_.empty()) {
		files = items_[size_t(sel_)].files;
		for (int t : items_[size_t(sel_)].tags) tags.push_back(kTagNames[t]);
	}
	drawList(files_, files, {}, {}, -1, true);
	drawList(tags_, tags, {}, {}, -1, true);

	for (size_t i = 0; i < buttons_.size(); i++) drawButton(buttons_[i], int(i));

	// The back button (WorkshopWin::on_button_redraw): large_button_*, row 1 normal, 0 hot, 2 pressed; font 16;
	// "Reload Assets" once the mods changed, else "Back to Main Menu".
	{
		IfacePiece p[3] = {piece("large_button_left"), piece("large_button_mid"), piece("large_button_right")};
		const int row = pressed_ == kBack ? 2 : hover_ == kBack ? 0 : 1;
		for (IfacePiece& q : p) q.top += (q.height + 1) * row;
		const IfaceRect R = U(back_);
		ui_->expander(p[0], p[1], p[2], R);
		ui_->next_layer();
		const std::string label = dirty() ? loc_(0x13aec, "Reload Assets") : loc_(0x13b00, "Back to Main Menu");
		ui_->text_centered(ui_->font(16, -1), label, pressed_ == kBack ? R.offset(2, 2) : R, kWhite);
		ui_->next_layer();
	}
}
