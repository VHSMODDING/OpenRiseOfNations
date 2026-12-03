// Options & Profiles; see optionswin.hpp. Reference: re/decomp/optionswin (OptionsWin, OptionsWinGame / Hotkeys /
// Control / Graphics / Sound / Player, PlayerProfile::default_*).
#include "optionswin.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "assets/xml.hpp"
#include "keymap.hpp"

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;
using rg::argb;
using rg::rgb;

namespace {

constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
const uint32_t kGold = rgb(255, 214, 120), kGrey = rgb(140, 140, 140);

// PlayerProfile::default_game / default_mouse / default_audio / default_video (re/decomp/optionswin): the prefs bits
// mapped to their check boxes by OptionsWinGame::do_load (friend_foe_color 0x100, always_combine 0x20000,
// research_progress_bars 0x40, advanced_menu 2, names_on_zoom_out 0x40000, start_paused 0x10000, record_games
// 0x1000000, auto_transport 0x4000, craft_as_group 0x8000, auto_deploy 0x80000, auto_all_clear 0x800000).
const std::map<std::string, int>& defaults() {
	static const std::map<std::string, int> d = {
	    {"game_speed", 2}, {"diff_level", 2}, {"message_detail", 2}, {"message_duration", 5}, {"auto_peasants", 0},
	    {"auto_peasants_timing", 2}, {"building_stances", 0}, {"advanced_menu", 0}, {"friend_foe_color", 0},
	    {"auto_transport", 1}, {"craft_as_group", 0}, {"research_progress_bars", 1}, {"names_on_zoom_out", 1},
	    {"start_paused", 0}, {"auto_deploy", 1}, {"auto_all_clear", 0}, {"always_combine", 1}, {"record_games", 1},
	    {"disable_cross_network_play", 0}, {"scroll_speed", 6}, {"left_click_interface", 0}, {"one_click_garrison", 0},
	    {"right_click_execute", 0}, {"drag_military", 1}, {"Vsync", 1}, {"Anti-Aliasing", 1}, {"show_framerate", 0},
	    {"show_units_behind", 0}, {"fx_volume", 192}, {"music_volume", 128}, {"taunt_volume", 192}, {"allow_taunts", 1},
	    {"allow_in_game_music", 1}, {"allow_main_menu_music", 1}, {"disable_audio_ducking", 0},
	};
	return d;
}

bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

}  // namespace

namespace opt {
int default_value(const std::string& name) {
	auto it = defaults().find(name);
	if (it != defaults().end()) return it->second;
	if (starts(name, "notice_") || starts(name, "section.") || starts(name, "detail.")) return 1;  // all on / high
	return 0;
}
int get(const std::string& name) { return prefs::get_int("opt." + name, default_value(name)); }
bool on(const std::string& name) { return get(name) != 0; }
}  // namespace opt

// ---------------------------------------------------------------- set-up

bool OptionsWin::init(const ron::GameFiles& files, rg::UiRenderer& ui, const ron::StringTables* str, Host* host, bool in_game) {
	ui_ = &ui, str_ = str, host_ = host, in_game_ = in_game;
	try {
		xml_ = std::make_unique<ron::IfaceLayout>(files.read_text("Data/optionswin.xml"));
	} catch (const std::exception& e) {
		std::fprintf(stderr, "options: %s\n", e.what());
		return false;
	}
	const ron::XmlElement* w = xml_->find("OPTIONSWIN");
	if (!w) return false;
	for (const auto& [id, file] : xml_->texloads()) ui.add_texload(id, file);
	win_ = ron::resolve_iface_rect(*w, 1024, 768);
	const int W = win_.w(), H = win_.h();
	ron::iface_find_rect(*w, "IFACERECT", "border", W, H, border_);
	ron::iface_find_rect(*w, "IFACERECT", "main", W, H, main_);
	ron::iface_find_rect(*w, "IFACERECT", "first_tab", W, H, firstTab_);
	ron::iface_find_rect(*w, "IFACERECT", "first_tab_text", W, H, firstTabText_);
	ron::iface_find_rect(*w, "IFACERECT", "button_border", W, H, bottom_);
	ron::iface_find_rect(*w, "BUTTON", "ok", W, H, okRect_);
	ron::iface_find_rect(*w, "BUTTON", "reset", W, H, resetRect_);
	ron::iface_find_rect(*w, "BUTTON", "cancel", W, H, cancelRect_);
	check_[0] = ron::iface_find_piece(*w, "check_off"), check_[1] = ron::iface_find_piece(*w, "check_on");
	checkSmall_[0] = ron::iface_find_piece(*w, "check_off_small"), checkSmall_[1] = ron::iface_find_piece(*w, "check_on_small");
	btn_[0] = ron::iface_find_piece(*w, "button_left"), btn_[1] = ron::iface_find_piece(*w, "button_mid"),
	btn_[2] = ron::iface_find_piece(*w, "button_right");
	for (int a = 0; a < 2; a++) {
		const std::string s = std::to_string(a);
		tab_[a][0] = ron::iface_find_piece(*w, "tab_left_" + s), tab_[a][1] = ron::iface_find_piece(*w, "tab_mid_" + s),
		tab_[a][2] = ron::iface_find_piece(*w, "tab_right_" + s);
	}
	bbar_[0] = ron::iface_find_piece(*w, "button_border_left"), bbar_[1] = ron::iface_find_piece(*w, "button_border_mid"),
	bbar_[2] = ron::iface_find_piece(*w, "button_border_right");
	large_[0] = ron::iface_find_piece(*w, "large_button_left"), large_[1] = ron::iface_find_piece(*w, "large_button_mid"),
	large_[2] = ron::iface_find_piece(*w, "large_button_right");
	border_b_ = ron::iface_find_border(*w, "border");
	area_ = ron::iface_find_border(*w, "area_full");
	langs_ = ron::available_languages(files);

	// Tabs: OptionsWin::exec's tab_names (loc 0xebdc..0xec40) over the six panes in windows[] order.
	struct P {
		const char* tag;
		uint32_t loc;
		const char* en;
	};
	static const P kPanes[6] = {{"GAMEPANE", 0xebdc, "Game"},        {"HOTKEYSPANE", 0xebf0, "Hotkeys"},
	                            {"CONTROLPANE", 0xec04, "Mouse"},    {"GRAPHICSPANE", 0xec18, "Graphics"},
	                            {"SOUNDPANE", 0xec2c, "Sound"},      {"PLAYERPANE", 0xec40, "Player"}};
	for (const P& p : kPanes) {
		const ron::XmlElement* e = xml_->find(p.tag);
		if (!e) continue;
		Pane pane;
		pane.tag = p.tag;
		pane.title = loc(p.loc, p.en);
		pane.rect = ron::resolve_iface_rect(*e, W, H);
		for (const ron::IfaceLaidOut& l : ron::iface_layout_children(*e, pane.rect.w(), pane.rect.h())) {
			const ron::XmlElement& x = *l.el;
			Ctl c;
			c.name = ron::iface_attr(x, "name");
			c.title = tr(ron::iface_attr(x, "title"));
			const std::string idv = ron::iface_attr(x, "id");
			c.id = idv.empty() ? -1 : ron::iface_int(idv);
			c.rect = l.rect.offset(pane.rect.l, pane.rect.t);
			if (ron::iface_tag_is(x, "AREA")) c.kind = Kind::Area;
			else if (ron::iface_tag_is(x, "CHECKBOX")) c.kind = Kind::Check, c.small = c.rect.h() <= 13;
			else if (ron::iface_tag_is(x, "SLIDER")) {
				c.kind = Kind::Slider;
				c.min = ron::iface_int(ron::iface_attr(x, "min")), c.max = ron::iface_int(ron::iface_attr(x, "max"));
			} else if (ron::iface_tag_is(x, "COMBOBOX")) c.kind = Kind::Combo;
			else if (ron::iface_tag_is(x, "BUTTON")) c.kind = Kind::Button;
			else if (ron::iface_tag_is(x, "LISTBOX2")) c.kind = Kind::List;
			else if (ron::iface_tag_is(x, "HOTKEYEDITBOX")) c.kind = Kind::KeyEdit;
			else continue;
			if (c.kind == Kind::Button && c.title.empty()) continue;  // the +/- detail buttons (POSITIONING2, unused)
			// The fullscreen COMBOBOX carries a title; draw it as a label left of the box.
			pane.ctls.push_back(c);
		}
		panes_.push_back(pane);
	}
	// Key groups (KeyMap::keygroup_strings, loc 0xa910 + i * 0x14) and the actions (playerprofile.xml KEY / STRING).
	for (int i = 0; i < keymap::kNumGroups; i++) groupNames_.push_back(loc(0xa910 + uint32_t(i) * 0x14, ""));
	try {
		const ron::XmlElement doc = ron::parse_xml(ron::read_localised(files, "playerprofile.xml", ron::current_language()));
		std::map<std::string, std::string> label;
		ron::for_each_element(doc, "KEY", [&](const ron::XmlElement& e) {
			if (const ron::XmlElement* s = e.child("STRING")) label[e.get("enum")] = s->get("#text");
		});
		const int n = int(sizeof(keymap::kDefaults) / sizeof(keymap::kDefaults[0]));
		for (int i = 0; i < n; i++) {
			const keymap::Entry& k = keymap::kDefaults[i];
			if (k.dep || k.groups == (1u << 22)) continue;  // dependents follow their key; group 22 is the cheat / debug keys
			auto it = label.find(k.name);
			if (it == label.end() || it->second.empty() || it->second == k.name) continue;
			actions_.push_back({i, it->second, int(k.groups)});
		}
	} catch (const std::exception& e) {
		std::fprintf(stderr, "options hotkeys: %s\n", e.what());
	}
	return !panes_.empty();
}

void OptionsWin::show() {
	load();
	open_ = true;
	pane_ = std::clamp(prefs::get_int("OptionsPane", 0), 0, int(panes_.size()) - 1);
	if (in_game_ && panes_[size_t(pane_)].tag == "PLAYERPANE") pane_ = 0;  // OptionsWin::exec: no Player pane in a game
	openCombo_ = -1, dragSlider_ = -1, hover_ = pressed_ = -1000, editFocus_ = false;
	modes_ = host_ ? host_->display_modes() : std::vector<std::pair<int, int>>{};
}

std::string OptionsWin::tr(const std::string& english) const { return str_ && !english.empty() ? str_->lookup_any(english) : english; }

std::string OptionsWin::loc(uint32_t offset, const char* fallback) const {
	const std::string s = str_ ? str_->translated_at_offset(offset) : std::string();
	return s.empty() ? std::string(fallback) : s;
}

// ---------------------------------------------------------------- values

void OptionsWin::load() {
	vals_.clear();
	svals_.clear();
	for (const Pane& p : panes_) {
		for (const Ctl& c : p.ctls) {
			if (c.kind == Kind::Check) {
				if (c.name == "auto_peasants" || c.name == "building_stances") vals_[c.name] = opt::get(c.name);
				else if (c.name == "section" || c.name == "section_onoff") vals_["section." + std::to_string(c.id)] = opt::get("section." + std::to_string(c.id));
				else if (c.name == "low" || c.name == "high" || c.name == "low_onoff" || c.name == "high_onoff")
					vals_["detail." + std::to_string(c.id)] = opt::get("detail." + std::to_string(c.id));
				else vals_[c.name] = opt::get(c.name);
			} else if (c.kind == Kind::Slider) {
				vals_[c.name] = opt::get(c.name);
			}
		}
	}
	vals_["Fullscreen"] = host_ && host_->fullscreen() ? 1 : prefs::get_int("Fullscreen", 0);
	svals_["Resolution"] = prefs::get("Resolution");
	svals_["Language"] = ron::language_code(ron::current_language());
	if (!prefs::get("Language").empty()) svals_["Language"] = prefs::get("Language");
	svals_["Profiles"] = prefs::get("Profiles", "Player");
	svals_["Profile"] = prefs::get("Profile", split(svals_["Profiles"]).empty() ? "Player" : split(svals_["Profiles"])[0]);
	for (const std::string& p : split(svals_["Profiles"])) svals_["PlayerNames." + p] = prefs::get("PlayerNames." + p, p);
	for (const Action& a : actions_) {
		const std::string k = std::string("Hotkey.") + keymap::kDefaults[a.entry].name;
		const std::string v = prefs::get(k);
		if (!v.empty()) svals_[k] = v;
	}
	const std::vector<std::string> profs = split(svals_["Profiles"]);
	profileSel_ = 0;
	for (size_t i = 0; i < profs.size(); i++) {
		if (profs[i] == svals_["Profile"]) profileSel_ = int(i);
	}
	nameSel_ = 0;
	keySel_ = 0, keyTop_ = 0, assignedSel_ = -1, editKey_ = 0;
}

void OptionsWin::save() {
	const std::string oldLang = prefs::get("Language"), oldRes = prefs::get("Resolution");
	const int oldFull = prefs::get_int("Fullscreen", 0);
	for (const auto& [k, v] : vals_) {
		if (k == "Fullscreen") prefs::set_int("Fullscreen", v);
		else prefs::set_int("opt." + k, v);
	}
	for (const auto& [k, v] : svals_) prefs::set(k, v);
	// Hotkeys removed from svals_ by Reset Defaults go back to the default binding.
	for (const Action& a : actions_) {
		const std::string k = std::string("Hotkey.") + keymap::kDefaults[a.entry].name;
		if (!svals_.count(k) && !prefs::get(k).empty()) prefs::set(k, "");
	}
	// The profile's first name is the player's name (setup screen, LAN lobby).
	const std::vector<std::string> names = split(svals_["PlayerNames." + svals_["Profile"]]);
	if (!names.empty()) prefs::set("PlayerName", names[0]);
	prefs::set_int(std::string("Difficulty"), vals_.count("diff_level") ? vals_["diff_level"] : opt::get("diff_level"));
	keymap::reload();
	if (svals_["Language"] != oldLang && onLanguage) onLanguage();
	if ((svals_["Resolution"] != oldRes || vals_["Fullscreen"] != oldFull) && onDisplay) onDisplay();
}

void OptionsWin::resetPane(int p) {
	const Pane& pane = panes_[size_t(p)];
	for (const Ctl& c : pane.ctls) {
		if (c.kind == Kind::Check || c.kind == Kind::Slider) {
			std::string k = c.name;
			if (c.name == "section" || c.name == "section_onoff") k = "section." + std::to_string(c.id);
			else if (c.name == "low" || c.name == "high" || c.name == "low_onoff" || c.name == "high_onoff") k = "detail." + std::to_string(c.id);
			vals_[k] = opt::default_value(k);
		}
	}
	if (pane.tag == "HOTKEYSPANE") {
		for (auto it = svals_.begin(); it != svals_.end();) it = starts(it->first, "Hotkey.") ? svals_.erase(it) : std::next(it);
	} else if (pane.tag == "GRAPHICSPANE") {
		svals_["Resolution"] = "";
		vals_["Fullscreen"] = 0;
	} else if (pane.tag == "PLAYERPANE") {
		svals_["Language"] = "en";
	}
}

int OptionsWin::value(const std::string& key) const {
	auto it = vals_.find(key);
	return it == vals_.end() ? opt::default_value(key) : it->second;
}

void OptionsWin::set(const std::string& key, int v) { vals_[key] = v; }

bool OptionsWin::checked(const Ctl& c) const {
	if (c.name == "auto_peasants" || c.name == "building_stances") return value(c.name) == c.id;
	if (c.name == "section" || c.name == "section_onoff") return value("section." + std::to_string(c.id)) != 0;
	if (c.name == "low" || c.name == "low_onoff") return value("detail." + std::to_string(c.id)) == 0;
	if (c.name == "high" || c.name == "high_onoff") return value("detail." + std::to_string(c.id)) != 0;
	return value(c.name) != 0;
}

void OptionsWin::toggle(const Ctl& c) {
	if (c.name == "auto_peasants" || c.name == "building_stances") set(c.name, c.id);
	else if (c.name == "section" || c.name == "section_onoff") set("section." + std::to_string(c.id), checked(c) ? 0 : 1);
	else if (c.name == "low" || c.name == "low_onoff") set("detail." + std::to_string(c.id), 0);
	else if (c.name == "high" || c.name == "high_onoff") set("detail." + std::to_string(c.id), 1);
	else set(c.name, checked(c) ? 0 : 1);
}

bool OptionsWin::enabled(const Ctl& c) const {
	if (c.name == "disable_cross_network_play") return false;  // no cross-network play in the port
	if (c.name == "accept") return svals_.at("Resolution") != prefs::get("Resolution");
	if (c.name == "remove") return assignedSel_ >= 0 || boundKey(visibleActions().empty() ? -1 : actions_[size_t(visibleActions()[size_t(std::clamp(keySel_, 0, int(visibleActions().size()) - 1))])].entry) != 0;
	if (c.name == "assign") return editKey_ != 0;
	if (c.name == "delete") return split(svals_.at("Profiles")).size() > 1;
	return true;
}

// ---------------------------------------------------------------- combos

std::vector<OptionsWin::Choice> OptionsWin::comboChoices(const Ctl& c) const {
	std::vector<Choice> out;
	if (c.name == "resolution") {
		out.push_back({loc(0x13fc4, "Windowed"), ""});
		for (const auto& [w, h] : modes_) out.push_back({std::to_string(w) + " x " + std::to_string(h), std::to_string(w) + "x" + std::to_string(h)});
		const std::string cur = svals_.count("Resolution") ? svals_.at("Resolution") : std::string();
		if (!cur.empty() && std::none_of(out.begin(), out.end(), [&](const Choice& ch) { return ch.value == cur; })) {
			std::string l = cur;
			if (const size_t x = l.find('x'); x != std::string::npos) l.replace(x, 1, " x ");
			out.push_back({l, cur});
		}
	} else if (c.name == "fullscreen") {
		out.push_back({loc(0x13fc4, "Windowed"), "0"});
		out.push_back({loc(0x13fb0, "Fullscreen"), "1"});
	} else if (c.name == "language") {
		for (ron::Language l : langs_) out.push_back({ron::language_name(l), ron::language_code(l)});
	} else if (c.name == "groups") {
		out.push_back({loc(61000, "All"), "0"});
		for (int i = 0; i < keymap::kNumGroups; i++) {
			if (i == 22 || groupNames_[size_t(i)].empty()) continue;
			out.push_back({groupNames_[size_t(i)], std::to_string(i + 1)});
		}
	}
	return out;
}

std::string OptionsWin::comboValue(const Ctl& c) const {
	std::string v;
	if (c.name == "resolution") v = svals_.at("Resolution");
	else if (c.name == "fullscreen") v = std::to_string(value("Fullscreen"));
	else if (c.name == "language") v = svals_.at("Language");
	else if (c.name == "groups") v = std::to_string(group_);
	for (const Choice& ch : comboChoices(c)) {
		if (ch.value == v) return ch.label;
	}
	if (c.name == "language") return ron::language_name(ron::parse_language(v));
	return v;
}

void OptionsWin::comboSelect(const Ctl& c, const Choice& ch) {
	if (c.name == "resolution") svals_["Resolution"] = ch.value;
	else if (c.name == "fullscreen") vals_["Fullscreen"] = std::atoi(ch.value.c_str());
	else if (c.name == "language") svals_["Language"] = ch.value;
	else if (c.name == "groups") group_ = std::atoi(ch.value.c_str()), keySel_ = 0, keyTop_ = 0, assignedSel_ = -1;
}

// ---------------------------------------------------------------- hotkeys / player helpers

std::vector<int> OptionsWin::visibleActions() const {
	std::vector<int> out;
	for (size_t i = 0; i < actions_.size(); i++) {
		if (group_ == 0 || ((unsigned(actions_[i].group) >> (group_ - 1)) & 1u)) out.push_back(int(i));
	}
	return out;
}

int32_t OptionsWin::boundKey(int entry) const {
	if (entry < 0) return 0;
	const std::string k = std::string("Hotkey.") + keymap::kDefaults[entry].name;
	auto it = svals_.find(k);
	if (it != svals_.end()) return int32_t(std::strtol(it->second.c_str(), nullptr, 16));
	return keymap::kDefaults[entry].key;
}

std::vector<std::string> OptionsWin::split(const std::string& s) const {
	std::vector<std::string> out;
	size_t a = 0;
	while (a <= s.size() && !s.empty()) {
		const size_t b = s.find('|', a);
		const std::string t = s.substr(a, b == std::string::npos ? std::string::npos : b - a);
		if (!t.empty()) out.push_back(t);
		if (b == std::string::npos) break;
		a = b + 1;
	}
	return out;
}

std::string OptionsWin::join(const std::vector<std::string>& v) const {
	std::string s;
	for (const std::string& t : v) s += (s.empty() ? "" : "|") + t;
	return s;
}

void OptionsWin::button(const Ctl& c) {
	const std::string& n = c.name;
	if (n == "all_low" || n == "all_high" || n == "render_off" || n == "render_on") {
		for (const Ctl& k : panes_[size_t(pane_)].ctls) {
			if (n == "all_low" && k.name == "low") toggle(k);
			if (n == "all_high" && k.name == "high") toggle(k);
			if (n == "render_off" && k.name == "low_onoff") toggle(k);
			if (n == "render_on" && k.name == "high_onoff") toggle(k);
		}
	} else if (n == "accept") {
		// OptionsWinGraphics::change_resolution: applied at once (the original asks to keep it; the port saves on OK).
		prefs::set("Resolution", svals_["Resolution"]);
		if (onDisplay) onDisplay();
	} else if (n == "assign" || n == "remove") {
		const std::vector<int> vis = visibleActions();
		if (vis.empty()) return;
		const Action& a = actions_[size_t(vis[size_t(std::clamp(keySel_, 0, int(vis.size()) - 1))])];
		char buf[16];
		std::snprintf(buf, sizeof buf, "%x", n == "assign" ? unsigned(editKey_) : 0u);
		if (n == "assign") {
			// The key leaves any other action that had it (KeyMap allows one action per key in a mode).
			for (const Action& o : actions_) {
				if (o.entry != a.entry && boundKey(o.entry) == editKey_ && keymap::kDefaults[o.entry].mode == keymap::kDefaults[a.entry].mode)
					svals_[std::string("Hotkey.") + keymap::kDefaults[o.entry].name] = "0";
			}
		}
		svals_[std::string("Hotkey.") + keymap::kDefaults[a.entry].name] = buf;
		editKey_ = 0, assignedSel_ = -1;
	} else if (n == "new" || n == "rename" || n == "add_name") {
		if (!askText) return;
		const std::vector<std::string> profs = split(svals_["Profiles"]);
		const std::string cur = profs.empty() ? std::string() : profs[size_t(std::clamp(profileSel_, 0, int(profs.size()) - 1))];
		const std::string prompt = n == "add_name" ? tr("Add Name") : n == "new" ? tr("New") : tr("Rename");
		askText(prompt, n == "rename" ? cur : std::string(), [this, n, cur](const std::string& t0) {
			std::string t = t0;
			t.erase(std::remove(t.begin(), t.end(), '|'), t.end());
			if (t.empty()) return;
			std::vector<std::string> profs = split(svals_["Profiles"]);
			if (n == "new") {
				if (std::find(profs.begin(), profs.end(), t) != profs.end()) return;
				profs.push_back(t);
				svals_["PlayerNames." + t] = t;
				svals_["Profile"] = t;
				profileSel_ = int(profs.size()) - 1;
			} else if (n == "rename") {
				for (std::string& p : profs) {
					if (p == cur) p = t;
				}
				svals_["PlayerNames." + t] = svals_["PlayerNames." + cur];
				svals_.erase("PlayerNames." + cur);
				if (svals_["Profile"] == cur) svals_["Profile"] = t;
			} else {
				std::vector<std::string> names = split(svals_["PlayerNames." + cur]);
				names.push_back(t);
				svals_["PlayerNames." + cur] = join(names);
			}
			svals_["Profiles"] = join(profs);
		});
	} else if (n == "delete") {
		std::vector<std::string> profs = split(svals_["Profiles"]);
		if (profs.size() <= 1) return;
		const int i = std::clamp(profileSel_, 0, int(profs.size()) - 1);
		svals_.erase("PlayerNames." + profs[size_t(i)]);
		profs.erase(profs.begin() + i);
		svals_["Profiles"] = join(profs);
		profileSel_ = 0;
		svals_["Profile"] = profs[0];
	} else if (n == "delete_name") {
		const std::vector<std::string> profs = split(svals_["Profiles"]);
		if (profs.empty()) return;
		const std::string cur = profs[size_t(std::clamp(profileSel_, 0, int(profs.size()) - 1))];
		std::vector<std::string> names = split(svals_["PlayerNames." + cur]);
		if (names.size() <= 1 || nameSel_ < 0 || nameSel_ >= int(names.size())) return;
		names.erase(names.begin() + nameSel_);
		svals_["PlayerNames." + cur] = join(names);
		nameSel_ = 0;
	}
}

void OptionsWin::sliderAt(const Ctl& c, int x) {
	const int span = std::max(1, c.rect.w());
	const int v = c.min + int(std::lround(double(x - c.rect.l) * (c.max - c.min) / span));
	set(c.name, std::clamp(v, c.min, c.max));
}

// ---------------------------------------------------------------- drawing

void OptionsWin::drawButton(const IfaceRect& r, const std::string& label, bool hot, bool down, bool on, bool large) {
	const IfacePiece* p = large ? large_ : btn_;
	const IfaceRect R = r.offset(ox_, oy_);
	const uint32_t tint = !on ? argb(255, 110, 110, 110) : down ? argb(255, 170, 170, 170) : hot ? argb(255, 255, 240, 200) : kWhite;
	if (p[0].valid()) ui_->expander(p[0], p[1], p[2], R, tint);
	else ui_->fill(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(255, 60, 50, 30));
	ui_->next_layer();
	const int f = ui_->font(large ? 16 : 12, -1);
	ui_->text_centered(f, label, down ? R.offset(1, 1) : R, on ? (hot ? kGold : kWhite) : kGrey, kBlack);
}

void OptionsWin::drawList(const Ctl& c, int ox, int oy) {
	const IfaceRect R = c.rect.offset(ox, oy);
	ui_->fill(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(170, 0, 0, 0));
	ui_->frame(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(255, 120, 100, 60));
	ui_->next_layer();
	const int f = ui_->font(12, -1);
	const int rowH = 16, rows = std::max(1, (R.h() - 4) / rowH);
	std::vector<std::string> items;
	int sel = -1;
	if (c.name == "key") {
		for (int i : visibleActions()) {
			const Action& a = actions_[size_t(i)];
			const std::string k = keymap::key_name(boundKey(a.entry), boundKey(a.entry) == keymap::kDefaults[a.entry].key ? keymap::kDefaults[a.entry].mouse : 0);
			items.push_back(a.label + (k.empty() ? "" : "\t" + k));
		}
		sel = keySel_;
	} else if (c.name == "assigned") {
		const std::vector<int> vis = visibleActions();
		if (!vis.empty()) {
			const Action& a = actions_[size_t(vis[size_t(std::clamp(keySel_, 0, int(vis.size()) - 1))])];
			const int32_t k = boundKey(a.entry);
			const std::string s = keymap::key_name(k, k == keymap::kDefaults[a.entry].key ? keymap::kDefaults[a.entry].mouse : 0);
			if (!s.empty()) items.push_back(s);
			// The dependent entries that follow this key (Ctrl+N, Shift+N...).
			const int n = int(sizeof(keymap::kDefaults) / sizeof(keymap::kDefaults[0]));
			for (int i = a.entry + 1; i < n && keymap::kDefaults[i].dep; i++) {
				const std::string d = keymap::key_name(k ? ((keymap::kDefaults[i].key & 0x70000) | (k & 0xFFFF)) : 0);
				if (!d.empty()) items.push_back(d + "   (" + keymap::kDefaults[i].name + ")");
			}
		}
		sel = assignedSel_;
	} else if (c.name == "profile") {
		items = split(svals_["Profiles"]);
		sel = profileSel_;
	} else if (c.name == "name") {
		const std::vector<std::string> profs = split(svals_["Profiles"]);
		if (!profs.empty()) items = split(svals_["PlayerNames." + profs[size_t(std::clamp(profileSel_, 0, int(profs.size()) - 1))]]);
		sel = nameSel_;
	}
	int& top = listTop_[c.name];
	if (sel >= 0) {
		if (sel < top) top = sel;
		if (sel >= top + rows) top = sel - rows + 1;
	}
	top = std::clamp(top, 0, std::max(0, int(items.size()) - rows));
	for (int i = top; i < int(items.size()) && i < top + rows; i++) {
		const int y = R.t + 2 + (i - top) * rowH;
		if (i == sel) ui_->fill(float(R.l + 2), float(y), float(R.w() - 4), float(rowH), argb(200, 90, 70, 30));
		const std::string& s = items[size_t(i)];
		const size_t tab = s.find('\t');
		ui_->text(f, tab == std::string::npos ? s : s.substr(0, tab), float(R.l + 6), float(y + 1), kWhite, kBlack);
		if (tab != std::string::npos) {
			const std::string k = s.substr(tab + 1);
			ui_->text(f, k, float(R.r - 8 - ui_->text_width(f, k)), float(y + 1), kGold, kBlack);
		}
	}
	if (int(items.size()) > rows) {  // a thin scroll indicator
		const float h = float(R.h()) * float(rows) / float(items.size());
		const float y = float(R.t) + float(R.h() - h) * float(top) / float(std::max(1, int(items.size()) - rows));
		ui_->fill(float(R.r - 5), y, 3, h, argb(200, 200, 170, 100));
	}
	ui_->next_layer();
}

void OptionsWin::drawCtl(const Ctl& c, int ox, int oy) {
	const IfaceRect R = c.rect.offset(ox, oy);
	const int f12 = ui_->font(12, -1), f14 = ui_->font(14, -1);
	const ron::FontMetrics* m12 = ui_->font_metrics(f12);
	const int fh = m12 ? m12->font_height : 14;
	const bool on = enabled(c);
	const int idx = int(&c - panes_[size_t(pane_)].ctls.data());
	const bool hot = hover_ == idx, down = pressed_ == idx;
	switch (c.kind) {
		case Kind::Area: {
			ui_->fill(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(90, 0, 0, 0));
			if (area_.slot[0].valid()) ui_->border(area_, R);
			else ui_->frame(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(255, 140, 110, 60));
			ui_->next_layer();
			// OptionsWin::draw_area: the title in font 14 bold, white, on the top edge (a strip of the back behind it).
			if (!c.title.empty()) {
				const int fb = ui_->font(14, 1);
				const ron::FontMetrics* mb = ui_->font_metrics(fb);
				const int th = mb ? mb->font_height : 16, tw = ui_->text_width(fb, c.title);
				ui_->fill(float(R.l + 8), float(R.t - th / 2), float(tw + 8), float(th), bg_);
				ui_->next_layer();
				ui_->text(fb, c.title, float(R.l + 12), float(R.t - th / 2), kWhite, kBlack);
			}
			break;
		}
		case Kind::Check: {
			const IfacePiece& p = (c.small ? checkSmall_ : check_)[checked(c) ? 1 : 0];
			const int ph = p.valid() ? p.height : 12, pw = p.valid() ? p.width : 12;
			if (p.valid()) ui_->add(p, float(R.l), float(R.t + (R.h() - ph) / 2), 0, 0, on ? kWhite : argb(255, 120, 120, 120));
			else ui_->frame(float(R.l), float(R.t), 12, 12, kWhite);
			if (!c.title.empty()) {
				const int f = c.small ? f12 : f12;
				ui_->text(f, c.title, float(R.l + pw + 5), float(R.t + (R.h() - fh) / 2), on ? (hot ? kGold : kWhite) : kGrey, kBlack);
			}
			break;
		}
		case Kind::Slider: {
			const int v = value(c.name);
			const int cy = R.t + R.h() / 2;
			ui_->fill(float(R.l), float(cy - 2), float(R.w()), 4, argb(255, 30, 24, 16));
			ui_->frame(float(R.l), float(cy - 3), float(R.w()), 6, argb(255, 150, 120, 70));
			ui_->next_layer();
			const float t = c.max > c.min ? float(v - c.min) / float(c.max - c.min) : 0;
			const float x = float(R.l) + t * float(R.w());
			ui_->fill(x - 5, float(R.t + 3), 10, float(R.h() - 6), hot || dragSlider_ == idx ? argb(255, 255, 220, 140) : argb(255, 210, 170, 90));
			ui_->frame(x - 5, float(R.t + 3), 10, float(R.h() - 6), kBlack);
			// End labels (OptionsWinGame::draw_game_speed / draw_message_duration, draw_zoom_scroll_speed, the sound "-" / "+").
			std::string lo, hi;
			if (c.name == "game_speed") lo = loc(0xece0, "Very Slow"), hi = loc(0xecf4, "Fast");
			else if (c.name == "diff_level") lo = loc(0xed08, "Easiest"), hi = loc(0xed1c, "Toughest");
			else if (c.name == "message_detail") lo = loc(0xec90, "None"), hi = loc(0xecb8, "High");
			else if (c.name == "message_duration" || c.name == "auto_peasants_timing") lo = loc(0xeccc, "Short"), hi = loc(0xeca4, "Long");
			else if (c.name == "scroll_speed") lo = loc(0xec54, "Slow"), hi = loc(0xec68, "Fast");
			else lo = loc(0xeec0, "-"), hi = loc(0xeed4, "+");
			ui_->text(f12, lo, float(R.l - 8 - ui_->text_width(f12, lo)), float(cy - fh / 2), kWhite, kBlack);
			ui_->text(f12, hi, float(R.r + 8), float(cy - fh / 2), kWhite, kBlack);
			break;
		}
		case Kind::Combo: {
			IfaceRect B = R;
			if (!c.title.empty() && c.name == "fullscreen") {  // a titled combo: label, then the box
				ui_->text(f12, c.title, float(R.l), float(R.t + (R.h() - fh) / 2), kWhite, kBlack);
				B.l += ui_->text_width(f12, c.title) + 8;
			}
			ui_->fill(float(B.l), float(B.t), float(B.w()), float(B.h()), on ? kWhite : argb(255, 160, 160, 160));
			ui_->frame(float(B.l), float(B.t), float(B.w()), float(B.h()), argb(255, 90, 70, 40));
			ui_->next_layer();
			const int aw = std::min(18, B.h());
			ui_->fill(float(B.r - aw), float(B.t + 1), float(aw - 1), float(B.h() - 2), argb(255, 120, 95, 50));
			ui_->text_centered(f12, "v", IfaceRect{B.r - aw, B.r, B.t, B.b}, kWhite);
			ui_->text(f12, comboValue(c), float(B.l + 5), float(B.t + (B.h() - fh) / 2), kBlack);
			break;
		}
		case Kind::Button:
			drawButton(c.rect.offset(ox - ox_, oy - oy_), c.title, hot && on, down && on, on, false);
			break;
		case Kind::List:
			drawList(c, ox, oy);
			break;
		case Kind::KeyEdit: {
			ui_->fill(float(R.l), float(R.t), float(R.w()), float(R.h()), editFocus_ ? kWhite : argb(255, 220, 220, 220));
			ui_->frame(float(R.l), float(R.t), float(R.w()), float(R.h()), editFocus_ ? kGold : argb(255, 90, 70, 40));
			ui_->next_layer();
			const std::string s = editKey_ ? keymap::key_name(editKey_) : (editFocus_ ? std::string("...") : std::string());
			ui_->text(f12, s, float(R.l + 5), float(R.t + (R.h() - fh) / 2), kBlack);
			break;
		}
	}
	ui_->next_layer();
}

void OptionsWin::draw(int ui_w, int ui_h) {
	if (!open_) return;
	ox_ = (ui_w - win_.w()) / 2, oy_ = (ui_h - win_.h()) / 2;
	ui_->next_window();
	ui_->fill(0, 0, float(ui_w), float(ui_h), argb(110, 0, 0, 0));  // modal dimming
	ui_->next_layer();
	// Frame and back (border 838 x 509 at the top of the 880 x 600 window, under the tabs).
	const IfaceRect B = border_.offset(ox_, oy_ + firstTab_.h() - 2);
	ui_->fill(float(B.l + 12), float(B.t + 12), float(B.w() - 24), float(B.h() - 24), bg_);
	ui_->next_layer();
	if (border_b_.slot[0].valid()) ui_->border(border_b_, B);
	ui_->next_layer();
	// Tabs (OptionsWin::draw_tabs): the active one in the _1 pieces.
	const int f14 = ui_->font(14, -1);
	for (size_t i = 0; i < panes_.size(); i++) {
		const IfaceRect T = firstTab_.offset(ox_ + int(i) * firstTab_.w(), oy_);
		const bool act = int(i) == pane_;
		const bool off = in_game_ && panes_[i].tag == "PLAYERPANE";
		if (tab_[act ? 1 : 0][0].valid()) ui_->expander(tab_[act ? 1 : 0][0], tab_[act ? 1 : 0][1], tab_[act ? 1 : 0][2], T);
		else ui_->fill(float(T.l), float(T.t), float(T.w()), float(T.h()), act ? argb(255, 90, 70, 40) : argb(255, 50, 40, 25));
		ui_->next_layer();
		const IfaceRect TT = firstTabText_.offset(ox_ + int(i) * firstTab_.w(), oy_);
		ui_->text_centered(f14, panes_[i].title, TT, off ? kGrey : act ? kGold : (hover_ == -10 - int(i) ? kGold : kWhite), kBlack);
		ui_->next_layer();
	}
	// The pane (offset below the tabs like the border).
	const int py = oy_ + firstTab_.h() - 2;
	const Pane& p = panes_[size_t(pane_)];
	for (const Ctl& c : p.ctls) {
		if (c.kind == Kind::Area) drawCtl(c, ox_, py);
	}
	for (const Ctl& c : p.ctls) {
		if (c.kind != Kind::Area) drawCtl(c, ox_, py);
	}
	if (p.tag == "PLAYERPANE") {  // list titles (profile_title / player_title rects)
		const ron::XmlElement* e = xml_->find("PLAYERPANE");
		IfaceRect a, b;
		if (e && ron::iface_find_rect(*e, "IFACERECT", "profile_title", p.rect.w(), p.rect.h(), a))
			ui_->text(f14, loc(0xee98, "Profiles"), float(ox_ + p.rect.l + a.l), float(py + p.rect.t + a.t + 8), kGold, kBlack);
		if (e && ron::iface_find_rect(*e, "IFACERECT", "player_title", p.rect.w(), p.rect.h(), b))
			ui_->text(f14, loc(0xeeac, "Player Names"), float(ox_ + p.rect.l + b.l), float(py + p.rect.t + b.t + 8), kGold, kBlack);
	}
	// Bottom bar: OK / Reset Defaults / Cancel on the large buttons.
	const IfaceRect BB = bottom_.offset(ox_, oy_ + firstTab_.h() - 2);
	if (bbar_[0].valid()) ui_->expander(bbar_[0], bbar_[1], bbar_[2], BB);
	ui_->next_layer();
	const int dy = firstTab_.h() - 2;
	drawButton(okRect_.offset(0, dy), tr("OK"), hover_ == -2, pressed_ == -2, true, true);
	drawButton(resetRect_.offset(0, dy), tr("Reset Defaults"), hover_ == -3, pressed_ == -3, true, true);
	drawButton(cancelRect_.offset(0, dy), tr("Cancel"), hover_ == -4, pressed_ == -4, true, true);
	// An open drop-down over everything.
	if (openCombo_ >= 0) {
		ui_->next_window();
		const Ctl& c = p.ctls[size_t(openCombo_)];
		IfaceRect R = c.rect.offset(ox_, py);
		if (c.name == "fullscreen" && !c.title.empty()) R.l += ui_->text_width(ui_->font(12, -1), c.title) + 8;
		const int rowH = 18, rows = std::min(int(comboList_.size()), 14);
		const IfaceRect L{R.l, std::max(R.r, R.l + 160), R.b, R.b + rows * rowH + 4};
		ui_->fill(float(L.l), float(L.t), float(L.w()), float(L.h()), kWhite);
		ui_->frame(float(L.l), float(L.t), float(L.w()), float(L.h()), argb(255, 90, 70, 40));
		ui_->next_layer();
		const int f12 = ui_->font(12, -1);
		for (int i = comboTop_; i < int(comboList_.size()) && i < comboTop_ + rows; i++) {
			const int y = L.t + 2 + (i - comboTop_) * rowH;
			const bool h = hover_ == -100 - i;
			if (h) ui_->fill(float(L.l + 1), float(y), float(L.w() - 2), float(rowH), argb(255, 60, 80, 140));
			ui_->text(f12, comboList_[size_t(i)].label, float(L.l + 5), float(y + 2), h ? kWhite : kBlack);
		}
	}
}

// ---------------------------------------------------------------- input

int OptionsWin::hit(int x, int y) {
	const int py = oy_ + firstTab_.h() - 2;
	const Pane& p = panes_[size_t(pane_)];
	if (openCombo_ >= 0) {
		const Ctl& c = p.ctls[size_t(openCombo_)];
		IfaceRect R = c.rect.offset(ox_, py);
		if (c.name == "fullscreen" && !c.title.empty()) R.l += ui_->text_width(ui_->font(12, -1), c.title) + 8;
		const int rowH = 18, rows = std::min(int(comboList_.size()), 14);
		const IfaceRect L{R.l, std::max(R.r, R.l + 160), R.b, R.b + rows * rowH + 4};
		if (L.contains(x, y)) {
			const int i = comboTop_ + (y - L.t - 2) / rowH;
			return i >= 0 && i < int(comboList_.size()) ? -100 - i : -1000;
		}
		return -1000;
	}
	for (size_t i = 0; i < panes_.size(); i++) {
		if (firstTab_.offset(ox_ + int(i) * firstTab_.w(), oy_).contains(x, y)) return -10 - int(i);
	}
	const int dy = firstTab_.h() - 2;
	if (okRect_.offset(ox_, oy_ + dy).contains(x, y)) return -2;
	if (resetRect_.offset(ox_, oy_ + dy).contains(x, y)) return -3;
	if (cancelRect_.offset(ox_, oy_ + dy).contains(x, y)) return -4;
	for (size_t i = 0; i < p.ctls.size(); i++) {
		const Ctl& c = p.ctls[i];
		if (c.kind == Kind::Area) continue;
		IfaceRect R = c.rect.offset(ox_, py);
		if (c.kind == Kind::Check && !c.title.empty()) R.r = std::max(R.r, R.l + 30 + ui_->text_width(ui_->font(12, -1), c.title));
		if (c.kind == Kind::Slider) R.l -= 6, R.r += 6;
		if (R.contains(x, y)) return int(i);
	}
	return -1000;
}

bool OptionsWin::mouseDown(int x, int y, bool right) {
	if (!open_) return false;
	const int h = hit(x, y);
	const Pane& p = panes_[size_t(pane_)];
	if (openCombo_ >= 0) {
		if (h <= -100) comboSelect(p.ctls[size_t(openCombo_)], comboList_[size_t(-100 - h)]);
		openCombo_ = -1;
		return true;
	}
	editFocus_ = false;
	pressed_ = h;
	if (h >= 0) {
		const Ctl& c = p.ctls[size_t(h)];
		if (!enabled(c)) return true;
		const int py = oy_ + firstTab_.h() - 2;
		switch (c.kind) {
			case Kind::Check: toggle(c); break;
			case Kind::Slider:
				dragSlider_ = h;
				sliderAt(c, x - ox_);
				break;
			case Kind::Combo:
				comboList_ = comboChoices(c);
				comboTop_ = 0;
				openCombo_ = right ? -1 : h;
				break;
			case Kind::List: {
				const int row = (y - (c.rect.t + py) - 2) / 16 + listTop_[c.name];
				if (c.name == "key") keySel_ = std::clamp(row, 0, std::max(0, int(visibleActions().size()) - 1)), assignedSel_ = -1;
				else if (c.name == "assigned") assignedSel_ = row;
				else if (c.name == "profile") {
					const std::vector<std::string> profs = split(svals_["Profiles"]);
					if (row >= 0 && row < int(profs.size())) profileSel_ = row, svals_["Profile"] = profs[size_t(row)], nameSel_ = 0;
				} else if (c.name == "name") nameSel_ = row;
				break;
			}
			case Kind::KeyEdit: editFocus_ = true; break;
			default: break;
		}
	}
	return true;
}

void OptionsWin::mouseMoved(int x, int y) {
	if (!open_) return;
	if (dragSlider_ >= 0) {
		sliderAt(panes_[size_t(pane_)].ctls[size_t(dragSlider_)], x - ox_);
		return;
	}
	hover_ = hit(x, y);
}

void OptionsWin::mouseUp(int x, int y) {
	if (!open_) return;
	const int h = hit(x, y);
	const int pressed = pressed_;
	pressed_ = -1000;
	dragSlider_ = -1;
	if (h != pressed) return;
	if (h <= -10 && h > -100) {
		const int i = -10 - h;
		if (!(in_game_ && panes_[size_t(i)].tag == "PLAYERPANE")) pane_ = i, prefs::set_int("OptionsPane", i);
	} else if (h == -2) {
		save();
		open_ = false;
		if (onClose) onClose(true);
	} else if (h == -3) {
		resetPane(pane_);
	} else if (h == -4) {
		open_ = false;
		if (onClose) onClose(false);
	} else if (h >= 0) {
		const Ctl& c = panes_[size_t(pane_)].ctls[size_t(h)];
		if (c.kind == Kind::Button && enabled(c)) button(c);
	}
}

void OptionsWin::scroll(int x, int y, double notches) {
	if (!open_) return;
	const int step = notches > 0 ? -1 : 1;
	if (openCombo_ >= 0) {
		comboTop_ = std::clamp(comboTop_ + step, 0, std::max(0, int(comboList_.size()) - 14));
		return;
	}
	const int h = hit(x, y);
	if (h >= 0 && panes_[size_t(pane_)].ctls[size_t(h)].kind == Kind::List) listTop_[panes_[size_t(pane_)].ctls[size_t(h)].name] += step * 3;
}

bool OptionsWin::key(const KeyEvent& e) {
	if (!open_) return false;
	if (editFocus_) {
		const int32_t w = keymap::word(e);
		if (w >= 0) editKey_ = w;
		return true;
	}
	const bool esc = e.keyCode == 53, ret = e.ch == '\r' || e.ch == 3;
	if (openCombo_ >= 0 && esc) {
		openCombo_ = -1;
		return true;
	}
	if (esc) {
		open_ = false;
		if (onClose) onClose(false);
	} else if (ret) {
		save();
		open_ = false;
		if (onClose) onClose(true);
	} else if (e.ch == NSUpArrowFunctionKey || e.ch == NSDownArrowFunctionKey) {
		const int d = e.ch == NSUpArrowFunctionKey ? -1 : 1;
		if (panes_[size_t(pane_)].tag == "HOTKEYSPANE") keySel_ = std::clamp(keySel_ + d, 0, std::max(0, int(visibleActions().size()) - 1)), assignedSel_ = -1;
	}
	return true;
}

void OptionsWin::text(const std::string&) {}
