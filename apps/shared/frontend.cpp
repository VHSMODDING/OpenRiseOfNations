// The front end shared by the Mac (Metal) and SDL (OpenGL) editions; see frontend.hpp.
#include "frontend.hpp"
#include "assets/strings.hpp"
#include "savegame.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#include "assets/cursors.hpp"
#include "assets/tga.hpp"
#include "assets/xml.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WARNINGS
#include "stb/stb_image.h"

using namespace fe;

#include "renderer.hpp"
#include "ui.hpp"

namespace {

namespace rg = ron::gfx;
using ron::IfacePiece;
using ron::IfaceRect;
using rg::argb;
using rg::rgb;
using rg::UiType;

constexpr int kW = 1024, kH = 768;  // the design canvas (the front end's 1024 x 768 backgrounds)
constexpr uint32_t kWhite = 0xFFFFFFFF, kBlack = 0xFF000000;
const uint32_t kLabel = rgb(212, 212, 212), kSecondary = rgb(189, 205, 216), kButtonShadow = rgb(64, 64, 64);

const char* const kDifficulty[6] = {"Easiest", "Easy", "Moderate", "Tough", "Tougher", "Toughest"};
const char* const kScreenNames[9] = {"main", "tutorials", "skirmish", "scenarios", "setup", "mods", "load", "options", "credits"};
constexpr int kOptionsScreen = 7, kCreditsScreen = 8;
constexpr int kModsScreen = 5;
constexpr int kSetupScreen = 4;
constexpr int kSetupCell = 1000;  // + row * 8 + cell
const char* const kListTitles[7] = {"Main Menu", "Learn to Play", "Quick Battle", "Load a Scenario", "", "", "Load Saved Game"};
const char* const kListNotes[7] = {
    "",
    "Start with Tutorial 1. The tutorials guide you with voice-overs, arrows and objectives.",
    ("Pick a map, then choose who plays each nation, its civilization, team and difficulty. Random maps and map sizes "
     "are not supported yet."),
    "Chess exercises and the battle maps of the Conquer the World campaigns.",
    "",
    "",
    "Saved games, newest first. A game resumes by playing its orders again up to the saved moment.",
};

// Hit-test ids.
enum : int {
	kNone = -1,
	kMainBtn = 0,  // + item
	kChange = 10,
	kBack = 11,
	kPlay = 12,
	kDrop = 13,
	kDropItem = 20,  // + difficulty
	kScrollUp = 30,
	kScrollDown = 31,
	kThumb = 32,
	kTrack = 33,
	kPopupBtn = 40,  // + button
	kRow = 100,      // + entry
};


constexpr int kRowH = 40;


// The logo quad (UI pixels -> clip space) and its two fragment programs (GLSL ports of the Metal ones).
std::vector<std::string> wrap_text(rg::UiRenderer& ui, int f, const std::string& text, int width) {
	std::vector<std::string> lines;
	std::string line, word;
	auto flush_word = [&]() {
		if (word.empty()) return;
		const std::string cand = line.empty() ? word : line + " " + word;
		if (!line.empty() && ui.text_width(f, cand) > width) {
			lines.push_back(line);
			line = word;
		} else {
			line = cand;
		}
		word.clear();
	};
	for (char ch : text) {
		if (ch == ' ') flush_word();
		else word += ch;
	}
	flush_word();
	if (!line.empty()) lines.push_back(line);
	return lines;
}

}  // namespace


bool FrontEnd::init(const std::string& dir, std::string* error) {
	_dir = dir;
	_fit = 1, _uiW = kW, _uiH = kH;
	_hover = _pressed = kNone;
	_lastClickRow = -1;
	std::string err;
	try {
		_files = std::make_unique<ron::GameFiles>(dir);
		_iface = std::make_unique<ron::IfaceLayout>(_files->read_text("Data/interface.xml"));
		_top = std::make_unique<ron::IfaceLayout>(_files->read_text("Data/topmenu.xml"));
	} catch (const std::exception& e) {
		if (error) *error = std::string("Could not read the game's menu data: ") + e.what();
		return false;
	}
	if (!_ui.init(_files.get(), _iface.get(), err)) {
		if (error) *error = err;
		return false;
	}
	// topmenu.xml's atlas ids (TEX_TOPMENU_0, TEX_WRAPPER_LOGO, ANIM_*, TEX_WRAPPER_4) next to interface.xml's.
	std::map<std::string, int> sort_of;
	ron::for_each_element(_top->root(), "IFACETEXLOAD", [&](const ron::XmlElement& e) {
		const std::string id = ron::iface_attr(e, "id");
		if (!sort_of.count(id)) sort_of[id] = ron::iface_int(ron::iface_attr(e, "sort"));
	});
	for (const auto& [id, file] : _top->texloads()) _ui.add_texload(id, file);

	const ron::XmlElement* bg = _top->find("BACKGROUND");
	const ron::XmlElement* sel = _top->find("topmenuselection");
	const ron::XmlElement* mm = _top->find("MAINMENU");
	if (!bg || !sel || !mm) {
		if (error) *error = "Data/topmenu.xml lacks the TopMenu windows";
		return false;
	}
	for (const ron::XmlElement& a : bg->children) {
		if (!ron::iface_tag_is(a, "ANIM")) continue;
		Anim an;
		an.duration = a.get_float("duration", 30);
		for (const ron::XmlElement& l : a.children) {
			if (!ron::iface_tag_is(l, "ANIMLAYER")) continue;
			AnimLayer layer;
			layer.piece = ron::iface_find_piece(*bg, ron::iface_attr(l, "texture"));
			layer.move_x = l.get_float("move_x"), layer.move_y = l.get_float("move_y");
			layer.off_x = l.get_float("start_offset_x"), layer.off_y = l.get_float("start_offset_y");
			layer.sort = sort_of.count(layer.piece.texture) ? sort_of[layer.piece.texture] : 0;
			if (layer.piece.valid() && !_files->resolve(_top->texload_file(layer.piece.texture)).empty()) an.layers.push_back(layer);
		}
		std::stable_sort(an.layers.begin(), an.layers.end(), [](const AnimLayer& x, const AnimLayer& y) { return x.sort < y.sort; });
		if (!an.layers.empty() && an.duration > 0) _anims.push_back(an);
	}
	_staticBg = ron::iface_find_piece(*bg, "static_bg_tex");
	_flatLogo = ron::iface_find_piece(*bg, "logo");
	_thin = ron::iface_find_border(*bg, "motd_border");
	_btn[0] = ron::iface_find_piece(*sel, "button_left");
	_btn[1] = ron::iface_find_piece(*sel, "button_mid");
	_btn[2] = ron::iface_find_piece(*sel, "button_right");
	for (int k = 0; k < 3; k++) _ribbon[k] = ron::iface_find_piece(*sel, "ribbon", k);
	_border = ron::iface_find_border(*sel, "border");
	ron::iface_find_rect(*sel, "IFACERECT", "title", kW, kH, _titleRect);
	ron::iface_find_rect(*sel, "IFACERECT", "title_text", kW, kH, _titleText);
	const auto kids = ron::iface_layout_children(*mm, 548, 768);
	_btnRect = kids.empty() ? IfaceRect{41, 495, 114, 149} : kids[0].rect;
	_btnInc = kids.size() > 1 ? kids[1].rect.t - kids[0].rect.t : 36;
	// interface.xml: POPUPSTYLE default, the GameSpy dialog's combo box / large buttons, SCROLLCLASS.
	_popBg = argb(224, 39, 40, 43);
	if (const ron::XmlElement* pop = _iface->find("POPUP")) {
		for (const ron::XmlElement& st : pop->children) {
			if (!ron::iface_tag_is(st, "POPUPSTYLE") || ron::iface_attr(st, "name") != "default") continue;
			const char* kinds[3] = {"butnormal", "buthighlight", "butdown"};
			for (int s = 0; s < 3; s++) {
				for (int k = 0; k < 3; k++) _popBtn[s][k] = ron::iface_find_piece(st, std::string(kinds[s]) + std::to_string(k));
			}
			if (const ron::XmlElement* c = ron::iface_child(st, "IFACECOLOR", "bg_color")) _popBg = ron::iface_color(*c);
		}
	}
	if (const ron::XmlElement* gs = _iface->find("gamespyrejoin")) {
		const char* names[4] = {"combo_left", "combo_mid", "combo_right", "combo_arrow"};
		for (int k = 0; k < 4; k++) _combo[k] = ron::iface_find_piece(*gs, names[k]);
		for (int k = 0; k < 3; k++) _large[k] = ron::iface_find_piece(*gs, "large_button" + std::to_string(k));
	}
	if (const ron::XmlElement* sc = _iface->find("SCROLLCLASS")) {
		_scrollUp = ron::iface_find_piece(*sc, "button_up");
		_scrollDown = ron::iface_find_piece(*sc, "button_down");
		for (int k = 0; k < 3; k++) _scrollBack[k] = ron::iface_find_piece(*sc, "back_vert", k);
		for (int k = 0; k < 3; k++) _scrollSlider[k] = ron::iface_find_piece(*sc, "slider_vert", k);
	}
	loadLogo(_top->find("LOGO"));
	loadMenuLogo();
	// Sounds: soundglobals KEY -> soundfiles tag -> file (SoundGlobal::play).
	try {
		const ron::XmlElement sg = ron::parse_xml(_files->read_text("Data/soundglobals.xml"));
		ron::for_each_element(sg, "GLOBAL", [&](const ron::XmlElement& e) {
			const ron::XmlElement* k = e.child("KEY");
			if (!k) return;
			std::vector<std::string> tags;
			for (const ron::XmlElement& c : e.children) {
				if (c.name == "SOUND") tags.push_back(ron::to_lower(c.get("#text")));
			}
			_soundGlobals.push_back({k->get("#text"), tags});
		});
		const ron::XmlElement sf = ron::parse_xml(_files->read_text("Data/soundfiles.xml"));
		ron::for_each_element(sf, "SOUNDFILE", [&](const ron::XmlElement& e) {
			_soundFiles.push_back({ron::to_lower(e.get("tag")), ron::normalize_game_path(e.get("file"))});
		});
	} catch (const std::exception& e) {
		std::fprintf(stderr, "menu sounds: %s\n", e.what());
	}
	_difficulty = prefs::has(launcher::kDefDifficulty) ? std::clamp(prefs::get_int(launcher::kDefDifficulty), 0, 5) : 2;
	loadStrings();
	_animT = 0;
	if (const char* a = getenv("RON_MENU_ANIM")) {  // "N,T": animation N at T seconds (snapshot checks)
		std::sscanf(a, "%d,%lf", &_anim, &_animT);
		_anim = _anims.empty() ? 0 : std::clamp(_anim, 0, int(_anims.size()) - 1);
	} else {
		_animT = 6.0;  // headless renders show the picture after its fade-in; startInteractive restarts it
	}
	_mouse = Pt(300, 250);  // a light from the menu side until the mouse moves
	loadPage("MAINMENU");
	showScreen(kScreenNames[0]);
	return true;
}

rg::TexRef FrontEnd::textureFromFile(const std::string& rel) {
	const std::string path = _files->resolve(rel);
	if (path.empty()) return nullptr;
	try {
		return rg::make_texture(ron::parse_tga(ron::read_file(path)), true);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "menu texture %s: %s\n", rel.c_str(), e.what());
		return nullptr;
	}
}

// topmenu.xml LOGO: LOGODIFFUSE texture + normalmap (TopMenu::init_logo).
void FrontEnd::loadLogo(const ron::XmlElement* logo) {
	if (getenv("RON_FLAT_LOGO")) return;
	const ron::XmlElement* dif = logo ? logo->child("LOGODIFFUSE") : nullptr;
	if (!dif) return;
	_logoTex = textureFromFile(ron::normalize_game_path(dif->get("texture")));
	_logoNormal = textureFromFile(ron::normalize_game_path(dif->get("normalmap")));
	if (!_logoTex || !_logoNormal) {
		_logoTex = _logoNormal = nullptr;
		return;
	}
	std::string err;
	if (!_logoPipe.init(rg::LogoShader::Bump, err)) {
		std::fprintf(stderr, "logo shader: %s\n", err.c_str());
		_logoTex = _logoNormal = nullptr;
	}
}

// The main-menu logo the project ships (menu-logo.png): next to the executable (resources/), or in the source tree.
void FrontEnd::loadMenuLogo() {
	if (getenv("RON_INSTALL_LOGO")) return;
	const std::string exe = exe_dir();
	const std::vector<std::string> paths = {exe + "resources/menu-logo.png", exe + "menu-logo.png",
	                                        exe + "../Resources/menu-logo.png", exe + "../apps/map-mac/resources/menu-logo.png",
	                                        "apps/map-mac/resources/menu-logo.png"};
	int w = 0, h = 0, n = 0;
	unsigned char* px = nullptr;
	for (const std::string& p : paths) {
		if ((px = stbi_load(p.c_str(), &w, &h, &n, 4))) break;
	}
	if (!px) return;
	// Premultiply (the Metal path drew the CoreGraphics-premultiplied image with ONE / INV_SRC_ALPHA).
	for (size_t i = 0; i < size_t(w) * size_t(h); i++) {
		const unsigned a = px[i * 4 + 3];
		for (int k = 0; k < 3; k++) px[i * 4 + k] = (unsigned char)((px[i * 4 + k] * a + 127) / 255);
	}
	_menuLogo = rg::make_rgba(w, h, px, true);
	stbi_image_free(px);
	std::string err;
	if (!_imagePipe.init(rg::LogoShader::Image, err)) {
		std::fprintf(stderr, "menu logo shader: %s\n", err.c_str());
		_menuLogo = nullptr;
	}
}

// ---------------------------------------------------------------- state

void FrontEnd::showScreen(const std::string& name) {
	_popup = Popup{};
	_dropOpen = false;
	_hover = _pressed = kNone;
	if (name == "quit-popup") {
		showScreen("main");
		openQuitPopup();
		return;
	}
	if (name == "options") {
		showOptions();
		if (const char* p = getenv("RON_OPT_PANE")) prefs::set_int("OptionsPane", std::atoi(p)), showOptions();  // snapshot checks
		return;
	}
	if (name == "solo" || name == "multi" || name == "tools") {
		showScreen("main");
		loadPage(name == "solo" ? "SOLO" : name == "multi" ? "MULTI" : "OPTIONS");
		return;
	}
	if (name == "credits") {
		showCredits();
		return;
	}
	Screen s = kMain;
	for (int i = 0; i < 4; i++) {
		if (name == kScreenNames[i]) s = Screen(i);
	}
	// A list screen returns to the TopMenu page that opens it.
	if (s == kTutorials) _listPage = "MAINMENU", _listButton = "tutorial";
	else if (s == kSkirmish) _listPage = "SOLO", _listButton = "solo";
	else if (s == kScenarios) _listPage = "SOLO", _listButton = "main_load_scenario";
	else if (name == kScreenNames[fe::kLoad]) _listPage = "SOLO", _listButton = "load_solo";
	if (name == kScreenNames[fe::kLoad]) s = fe::kLoad;
	_screen = s;
	_sel = 0, _top0 = 0, _focus = 0;
	_entries.clear();
	if (s != kMain) {
		if (s == fe::kLoad) {
			for (const savegame::Entry& e : savegame::list()) _entries.push_back({e.title, e.detail, e.path});
		} else {
			_entries = launcher::entries_for(s == kTutorials ? launcher::Mode::Tutorials : s == kSkirmish ? launcher::Mode::Skirmish
			                                                                                              : launcher::Mode::Scenarios,
			                                 _dir);
		}
		const long saved = prefs::get_int(std::string("MenuSelection.") + kScreenNames[s]);
		if (saved > 0 && size_t(saved) < _entries.size()) _sel = int(saved);
		scrollToSelection();
		_dropOpen = getenv("RON_MENU_DROP") && s != kTutorials && s != fe::kLoad;  // snapshot check of the open drop-down
	}
	if (_interactive) prefs::set(launcher::kDefScreen, kScreenNames[s]);
}

// ---------------------------------------------------------------- TopMenu pages and localised text

void FrontEnd::loadStrings() {
	const ron::Language lang = ron::current_language();
	try {
		_str = std::make_unique<ron::StringTables>(*_files, lang);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "menu strings: %s\n", e.what());
		_str = std::make_unique<ron::StringTables>();
	}
	// help.xml: ENTRY name -> the STRING's text (tags dropped, <BULLET/> as a new line).
	_helpText.clear();
	try {
		const std::string t = ron::read_localised(*_files, "help.xml", lang);
		size_t i = 0;
		while ((i = t.find("<ENTRY name=\"", i)) != std::string::npos) {
			const size_t n0 = i + 13, n1 = t.find('"', n0);
			const size_t e0 = t.find("</ENTRY>", n1);
			const size_t s0 = t.find("<STRING>", n1);
			if (n1 == std::string::npos || e0 == std::string::npos) break;
			i = e0;
			if (s0 == std::string::npos || s0 > e0) continue;
			const size_t s1 = std::min(t.find("</STRING>", s0), e0);
			std::string out;
			bool tag = false;
			for (size_t k = s0 + 8; k < s1; k++) {
				const char c = t[k];
				if (c == '<') {
					tag = true;
					if (t.compare(k, 7, "<BULLET") == 0) out += "\n";
				} else if (c == '>') {
					tag = false;
				} else if (!tag) {
					out += (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
				}
			}
			auto rep = [&](const char* a, const char* b) {
				for (size_t p = 0; (p = out.find(a, p)) != std::string::npos; p += std::strlen(b)) out.replace(p, std::strlen(a), b);
			};
			rep("&amp;", "&"), rep("&lt;", "<"), rep("&gt;", ">"), rep("&quot;", "\""), rep("&apos;", "'");
			while (out.find("  ") != std::string::npos) out.replace(out.find("  "), 2, " ");
			_helpText.emplace(t.substr(n0, n1 - n0), out);
		}
	} catch (const std::exception& e) {
		std::fprintf(stderr, "menu help: %s\n", e.what());
	}
}

std::string FrontEnd::tr(const std::string& english) const { return _str ? _str->lookup_any(english) : english; }

std::string FrontEnd::helpFor(const std::string& key) const {
	auto it = _helpText.find(key);
	return it == _helpText.end() ? std::string() : it->second;
}

// TopMenuSelection pages: the EE block of topmenu.xml (the first of each tag). What the port cannot offer stays on the
// page, greyed (its help says why): the Steam services, the editors, the skill test, Conquer the World and recorded
// game playback. The LAN button comes from the file's older MULTI page (the EE page lists only Steam services).
void FrontEnd::loadPage(const std::string& tag, const std::string& focus) {
	const ron::XmlElement* page = _top->find(tag);
	if (!page) return;
	_pageTag = tag;
	_pageTitle = tr(ron::iface_attr(*page, "title"));
	_menu.clear();
	std::vector<const ron::XmlElement*> buttons;
	std::function<void(const ron::XmlElement&)> walk = [&](const ron::XmlElement& e) {
		for (const ron::XmlElement& c : e.children) {
			if (ron::iface_tag_is(c, "BUTTON")) buttons.push_back(&c);
			else walk(c);
		}
	};
	walk(*page);
	const std::string unavailable = " (Not available in OpenRiseOfNations.)";
	for (const ron::XmlElement* b : buttons) {
		MenuBtn m;
		m.name = ron::iface_attr(*b, "name");
		m.title = tr(ron::iface_attr(*b, "title"));
		m.help = helpFor(m.name);
		m.enabled = ron::iface_attr(*b, "disabled") != "1";
		static const char* const kOff[] = {"ctw", "editor", "skilltest", "script_ide", "solo_recorded", "mp_recorded",
		                                   "steamqm", "steamlobby", "steamleaderboards", "gamespy", "map_balance"};
		for (const char* o : kOff) {
			if (m.name == o) m.enabled = false;
		}
		if (m.name == "steamqm") {  // the LAN page of the older MULTI layout, before the Steam services
			MenuBtn lan;
			lan.name = "lan";
			lan.title = tr("Local Area Network or Direct Internet");
			lan.help = helpFor("lan");
			if (lan.help.empty()) lan.help = "Host a game on your local network, or join one.";
			_menu.push_back(lan);
		}
		if (m.name == "workshop") {
			m.title = tr("Mods") == "Mods" ? m.title : tr("Mods");
			if (m.help.empty()) m.help = "Turn mods on or off. Every LAN player needs the same mods.";
		}
		if (!m.enabled) m.help += unavailable;
		_menu.push_back(m);
	}
	_focus = 0;
	for (size_t i = 0; i < _menu.size(); i++) {
		if (_menu[i].name == focus) _focus = int(i);
	}
	while (_focus < int(_menu.size()) - 1 && !_menu[size_t(_focus)].enabled) _focus++;
	_help = _menu.empty() ? std::string() : _menu[size_t(_focus)].help;
	if (_interactive) prefs::set("MenuPage", tag);
}

void FrontEnd::menuAction(const std::string& name) {
	if (name == "tutorial") showScreen("tutorials");
	else if (name == "solo_menu") loadPage("SOLO");
	else if (name == "mp_menu") loadPage("MULTI");
	else if (name == "options_menu") loadPage("OPTIONS");
	else if (name == "options") showOptions();
	else if (name == "quit") openQuitPopup();
	else if (name == "solo") showScreen("skirmish");
	else if (name == "main_load_scenario") showScreen("scenarios");
	else if (name == "load_solo") showScreen("load");
	else if (name == "lan") {
		if (host) host->frontEndMultiplayer();
	} else if (name == "workshop") {
		_listPage = "OPTIONS", _listButton = "workshop";
		showMods();
	} else if (name == "credits") showCredits();
	else if (name == "about") showAbout();
	else if (name == "back") {
		const std::string from = _pageTag;
		loadPage("MAINMENU", from == "SOLO" ? "solo_menu" : from == "MULTI" ? "mp_menu" : "options_menu");
	}
}

// Back from a list (or the options, credits, mods): the TopMenu page that opened it.
void FrontEnd::backToPage() {
	const std::string page = _listPage, button = _listButton;
	showScreen("main");
	loadPage(page, button);
}

void FrontEnd::showAbout() {
	std::string text = tr("About Rise of Nations");
	try {
		const ron::XmlElement doc = ron::parse_xml(ron::read_localised(*_files, "aboutbox.xml", ron::current_language()));
		std::string legal;
		ron::for_each_element(doc, "LINE", [&](const ron::XmlElement& e) {
			if (!legal.empty()) legal += "\n\n";
			legal += e.get("#text");
		});
		text = "OpenRiseOfNations\n\n" + legal;
	} catch (const std::exception&) {
	}
	openDialog(text, {tr("OK")}, [](int, const std::string&) {});
}

void FrontEnd::openQuitPopup() {
	_popup = Popup{};
	_popup.open = true, _popup.kind = 0;
	_popup.text = "Are you sure you want to quit Rise of Nations?";
	_popup.buttons = {tr("Yes"), tr("No")};
}

void FrontEnd::setBusy(const char* text) {
	if (!text) {
		if (_popup.kind == 2) _popup = Popup{};
		return;
	}
	_popup = Popup{};
	_popup.open = true, _popup.kind = 2, _popup.text = text;
}

void FrontEnd::showError(const std::string& text) {
	_popup = Popup{};
	_popup.open = true, _popup.kind = 1, _popup.text = text, _popup.buttons = {"OK"};
}

std::string FrontEnd::soundFile(const std::string& key) {
	for (const auto& [k, tags] : _soundGlobals) {
		if (k != key || tags.empty()) continue;
		for (const auto& [t, f] : _soundFiles) {
			if (t == tags.front()) return _files->resolve(f);
		}
	}
	return {};
}

void FrontEnd::click() {
	if (_audio) {
		const std::string f = soundFile("TOP_MENU_BUTTON");
		if (!f.empty()) _audio->play_effect(f);
	}
}

void FrontEnd::startInteractive() {
	_interactive = true;
	_animT = 0;
	_lastFrame = 0;
	if (_audio) return;
	_audio = std::make_unique<ron::audio::Audio>();
	// The front end's music: Data/sound.xml TRACKS/INTROS, shuffled by the JukeBox like any mood.
	try {
		std::vector<std::string> intros;
		const ron::XmlElement doc = ron::parse_xml(ron::read_localised(*_files, "sound.xml", ron::current_language()));
		ron::for_each_element(doc, "INTROS", [&](const ron::XmlElement& e) {
			if (!intros.empty()) return;
			for (const ron::XmlElement& s : e.children) {
				const std::string f = _files->resolve(ron::normalize_game_path(s.get("file")));
				if (!f.empty()) intros.push_back(f);
			}
		});
		if (!intros.empty() && !getenv("RON_NO_MUSIC")) {
			_audio->set_music({{"economic", intros}}, "", "");
			_audio->update(_timeMs);
			_audio->music_start();
		}
	} catch (const std::exception& e) {
		std::fprintf(stderr, "menu music unavailable: %s\n", e.what());
	}
}

void FrontEnd::stopAudio() {
	_audio.reset();
}

int FrontEnd::visibleRows() {
	return std::max(1, layout().list.h() / kRowH);
}

void FrontEnd::scrollToSelection() {
	const int rows = visibleRows();
	if (_sel < _top0) _top0 = _sel;
	if (_sel >= _top0 + rows) _top0 = _sel - rows + 1;
	_top0 = std::clamp(_top0, 0, std::max(0, int(_entries.size()) - rows));
}

// ---------------------------------------------------------------- layout (canvas pixels)

Layout FrontEnd::layout() {
	Layout L;
	if (_screen == kMain) {
		// TopMenuSelection's window at the design's spot: frame (44, 112), the ribbon over its top edge.
		const int wx = 44, wy = 38;
		L.title = _titleRect.offset(wx, wy);
		L.title_text = _titleText.offset(wx, wy);
		int bottom = 0;
		for (size_t i = 0; i < _menu.size(); i++) {
			const IfaceRect r = _btnRect.offset(wx, wy + int(i) * _btnInc);
			L.buttons.push_back(r);
			bottom = r.b;
		}
		L.frame = {wx + _btnRect.l - 41, wx + _btnRect.r + 41, L.title.t + _titleRect.h() - _titleRect.t + _titleRect.t, bottom + 41};
		L.frame.t = wy + _titleRect.h();  // client top + title height (TopMenuSelection::on_redraw)
		L.info = {44, 580, 452, 532};
		L.folder_y = 640;
		L.label_x = 44;
		L.change = {980 - 110, 980, 638, 666};
		L.edit = {0, L.change.l - 14, 640, 664};  // left edge set once the label is measured
	} else {
		const int tw = _titleRect.w(), th = _titleRect.h();
		L.title = {(kW - tw) / 2, (kW - tw) / 2 + tw, 22, 22 + th};
		L.title_text = {L.title.l, L.title.r, 22, 22 + _titleText.h()};
		L.note_y = 104;
		L.list_frame = {95, 929, 140, 630};
		L.list = {137, 863, 182, 588};
		L.scroll = {863, 887, 182, 588};
		L.up = {867, 883, 184, 200};
		L.down = {867, 883, 570, 586};
		L.track = {867, 883, 202, 568};
		const int n = int(_entries.size()), rows = std::max(1, L.list.h() / kRowH);
		L.rows = rows;
		if (n > rows) {
			const int th2 = std::max(24, L.track.h() * rows / n);
			const int maxTop = n - rows;
			const int y = L.track.t + (L.track.h() - th2) * _top0 / std::max(1, maxTop);
			L.thumb = {L.track.l, L.track.r, y, y + th2};
		}
		L.drop = {0, 0, 652, 673};  // placed after the label
		L.play = {912 - 173, 912, 646, 678};
		L.back = {L.play.l - 12 - 173, L.play.l - 12, 646, 678};
	}
	return L;
}

// ---------------------------------------------------------------- drawing helpers

void FrontEnd::menuButton_label_hot_enabled(const IfaceRect& r, const char* label, bool hot, bool enabled) {
	const IfaceRect R = r.offset(_ox, _oy);
	IfacePiece p[3] = {_btn[0], _btn[1], _btn[2]};
	for (IfacePiece& q : p) {
		if (!enabled) q.top += q.height + 1;
		else if (hot) q.top -= q.height + 1;
	}
	if (p[0].valid() && p[1].valid() && p[2].valid()) {
		_ui.add(p[0], float(R.l), float(R.t));
		_ui.add(p[2], float(R.r - p[2].width), float(R.t));
		_ui.tile(p[1], {R.l + p[0].width, R.r - p[2].width, R.t, R.t + p[1].height});
	}
	_ui.next_layer();
	const int f = _ui.font(18, -1);
	const IfaceRect tr = enabled ? R.offset(2, 2) : R;
	_ui.text_centered(f, label, tr, enabled ? kWhite : rgb(150, 150, 150), kButtonShadow);
}

void FrontEnd::popupButton_label_state_font(const IfaceRect& r, const std::string& label, int state, int f) {
	const IfaceRect R = r.offset(_ox, _oy);
	const IfacePiece* p = _popBtn[std::clamp(state, 0, 2)];
	if (p[0].valid() && p[1].valid() && p[2].valid()) _ui.expander(p[0], p[1], p[2], R);
	else _ui.fill(float(R.l), float(R.t), float(R.w()), float(R.h()), argb(255, 70, 70, 70));
	_ui.next_layer();
	_ui.text_centered(f, label, R, kWhite, kBlack);
}

void FrontEnd::thinBox_fill(const IfaceRect& r, uint32_t fill) {
	const IfaceRect R = r.offset(_ox, _oy);
	_ui.fill(float(R.l), float(R.t), float(R.w()), float(R.h()), fill, UiType::ColorBlend);
	_ui.next_layer();
	_ui.border(_thin, R);
}

void FrontEnd::banner_text(const Layout& L, const char* text) {
	_ui.next_window();
	if (_ribbon[0].valid()) _ui.expander(_ribbon[0], _ribbon[1], _ribbon[2], L.title.offset(_ox, _oy));
	_ui.next_layer();
	_ui.text_centered(_ui.font(22, -1), text, L.title_text.offset(_ox, _oy), kWhite, kBlack);
}

int FrontEnd::textAt_text_x_y_color(int f, const std::string& s, float x, float y, uint32_t c) {
	_ui.text(f, s, x + float(_ox), y + float(_oy), c, kBlack);
	return _ui.text_width(f, s);
}

// ---------------------------------------------------------------- the backdrop

// The rect a 16:9 picture covers the window with (the original stretches it over the screen; the port keeps the
// picture's aspect and crops).
IfaceRect FrontEnd::coverFor_height(int w, int h) {
	const float a = float(w) / float(h);
	int cw = _uiW, ch = _uiH;
	if (float(_uiW) / float(_uiH) > a) ch = int(std::ceil(float(_uiW) / a));
	else cw = int(std::ceil(float(_uiH) * a));
	const int x = (_uiW - cw) / 2, y = (_uiH - ch) / 2;
	return {x, x + cw, y, y + ch};
}

void FrontEnd::drawBackdrop() {
	_ui.next_window();
	if (_screen != kMain || _anims.empty()) {
		// The setup screens' antique map (TEX_TOPMENU_0, iface_wrapper1.tga), TopMenu's static_bg_tex.
		if (_staticBg.valid()) {
			const IfaceRect c = coverFor_height(_staticBg.width, _staticBg.height);
			_ui.add(_staticBg, float(c.l), float(c.t), float(c.w()), float(c.h()), kWhite, UiType::Normal);
		}
		return;
	}
	const Anim& a = _anims[size_t(_anim) % _anims.size()];
	const float t = float(_animT);
	float alpha = 255;
	const float left = a.duration - t;
	if (left > 0 && left <= 1) alpha = left * 255;
	else if (t <= 0.5f) alpha = 0;
	else if (t <= 1.5f) alpha = std::clamp((t - 0.5f) * 255.0f, 0.0f, 255.0f);
	const uint32_t col = argb(int(alpha), 255, 255, 255);
	const IfaceRect c = a.layers.empty() ? IfaceRect{} : coverFor_height(a.layers.front().piece.width, a.layers.front().piece.height);
	for (const AnimLayer& l : a.layers) {
		const float dx = float(c.w()) * (l.move_x * t + l.off_x), dy = float(c.h()) * (l.move_y * t + l.off_y);
		_ui.add(l.piece, float(c.l) + dx, float(c.t) + dy, float(c.w()), float(c.h()), col, UiType::ColorAlphaMod);
	}
}

void FrontEnd::advanceAnimation(double dt) {
	if (_anims.empty() || _screen != kMain) return;
	_animT += dt;
	const Anim& a = _anims[size_t(_anim) % _anims.size()];
	if (_animT > a.duration) {
		for (const AnimLayer& l : a.layers) _ui.release(l.piece.texture);  // ~3.7 MB each; the next set loads on first use
		_animT = 0;
		_anim = (_anim + 1) % int(_anims.size());
	}
}

// The logo rect (canvas): the design's spot at the right of the menu.
IfaceRect FrontEnd::logoRect() {
	return {505, 505 + 512, 35, 35 + 512};
}

void FrontEnd::encodeLogo() {
	if (_menuLogo) {
		// The design's spot (470 x 470 at right 28, top 56, drop-shadow(0 6px 14px rgba(0,0,0,.6))), 440 px on the same
		// vertical centre so that it clears the original's wider (536 px) bronze frame.
		const int size = 440, top = 56 + (470 - size) / 2;
		const IfaceRect r = IfaceRect{kW - 28 - size, kW - 28, top, top + size}.offset(_ox, _oy);
		const float blurLevel = std::log2(std::max(1.0f, 14.0f * float(_menuLogo->w) / float(size)));
		for (int pass = 0; pass < 2; pass++) {
			const float dy = pass == 0 ? 6 : 0;
			struct {
				float rect[4], view[4], light[4];
			} q = {{float(r.l), float(r.t) + dy, float(r.w()), float(r.h())}, {float(_uiW), float(_uiH), 0, 0}, {float(pass), blurLevel, 0, 0}};
			_imagePipe.draw(q.rect, q.view, q.light, _menuLogo, nullptr, true);
		}
		return;
	}
	const IfaceRect r = logoRect().offset(_ox, _oy);
	if (!_logoPipe.ready()) return;
	// TopMenu::draw_logo: the light leans toward the mouse: dir = normalize(k * unit(centre - mouse), -1); the shader's
	// L (toward the light) is its negation, in UI axes (x right, y down, z toward the viewer).
	const float cx = float(r.l + r.w() / 2), cy = float(r.t + r.h() / 2);
	float mx = float(_mouse.x + _ox) - cx, my = float(_mouse.y + _oy) - cy;
	const float len = std::sqrt(mx * mx + my * my);
	if (len > 0.001f) mx /= len, my /= len;
	else mx = 0, my = -1;
	const float k = std::sqrt(2.0f) * 512.0f / float(kW);
	struct {
		float rect[4], view[4], light[4];
	} q = {{float(r.l), float(r.t), float(r.w()), float(r.h())}, {float(_uiW), float(_uiH), 0, 0}, {mx * k, my * k, 1, -1}};
	_logoPipe.draw(q.rect, q.view, q.light, _logoTex, _logoNormal, false);
}

// ---------------------------------------------------------------- screens

void FrontEnd::drawMain(const Layout& L) {
	// The bronze frame around the buttons, then the ribbon over its top edge (TopMenuSelection::on_redraw).
	_ui.next_window();
	_ui.border(_border, L.frame.offset(_ox, _oy));
	banner_text(L, _pageTitle.c_str());
	_ui.next_layer();
	for (int i = 0; i < int(_menu.size()); i++) {
		const MenuBtn& b = _menu[size_t(i)];
		const bool hot = _hover == kMainBtn + i || _pressed == kMainBtn + i || (_hover == kNone && _focus == i && !_popup.open);
		menuButton_label_hot_enabled(L.buttons[size_t(i)], b.title.c_str(), hot && b.enabled, b.enabled);
		_ui.next_layer();
	}
	// Help box (TopMenu::on_window_redraw): the hovered button's help, font 16, in the MOTD style box.
	_ui.next_window();
	const int hf = _ui.font(16, -1);
	const ron::FontMetrics* hm = _ui.font_metrics(hf);
	const std::vector<std::string> helpLines = wrap_text(_ui, hf, _help, L.info.w() - 20);
	IfaceRect info = L.info;
	info.b = std::max(info.b, info.t + 20 + int(helpLines.size()) * (hm ? hm->line_height : 20));
	thinBox_fill(info, argb(100, 0, 0, 0));
	_ui.next_layer();
	int y = L.info.t + 10;
	for (const std::string& line : helpLines) {
		textAt_text_x_y_color(hf, line, float(L.info.l + 10), float(y), kWhite);
		y += hm ? hm->line_height : 20;
	}
	// Game folder row.
	_ui.next_window();
	const int f14 = _ui.font(14, -1);
	const ron::FontMetrics* m14 = _ui.font_metrics(f14);
	const int fh = m14 ? m14->font_height : 16;
	const int lw = textAt_text_x_y_color(f14, tr("Game Folder") + ":", float(L.label_x), float(L.edit.t + (L.edit.h() - fh) / 2), kLabel);
	IfaceRect edit = L.edit;
	edit.l = L.label_x + lw + 14;
	thinBox_fill(edit, argb(170, 0, 0, 0));
	_ui.next_layer();
	std::string path = _dir;
	const int room = edit.w() - 16;
	if (_ui.text_width(f14, path) > room) {
		while (path.size() > 4 && _ui.text_width(f14, "..." + path) > room) path.erase(0, 1);
		path = "..." + path;
	}
	textAt_text_x_y_color(f14, path, float(edit.l + 8), float(edit.t + (edit.h() - fh) / 2), kWhite);
	popupButton_label_state_font(L.change, "Change…", (_pressed == kChange ? 2 : _hover == kChange ? 1 : 0), f14);
	textAt_text_x_y_color(f14, "Your game files are ready.", float(L.label_x), float(L.edit.b + 10), kSecondary);
}

void FrontEnd::drawList(const Layout& L) {
	banner_text(L, tr(int(_screen) == kModsScreen ? "Steam Workshop" : kListTitles[_screen]).c_str());
	_ui.next_window();
	const int f14 = _ui.font(14, -1), f12 = _ui.font(12, -1);
	const ron::FontMetrics* m14 = _ui.font_metrics(f14);
	const int lh = m14 ? m14->line_height : 16;
	int y = L.note_y;
	const std::string note = int(_screen) == kModsScreen
	                             ? (_modsDir.empty() ? std::string("No mod folder yet: press Folder… to choose where your mods are.")
	                                                 : "Mods in " + _modsDir + ". Click a mod to turn it on or off.")
	                             : std::string(kListNotes[_screen]);
	for (const std::string& line : wrap_text(_ui, f14, note, 800)) {
		textAt_text_x_y_color(f14, line, float((kW - _ui.text_width(f14, line)) / 2), float(y), kSecondary);
		y += lh;
	}
	// The list in the bronze frame on a dark wash.
	_ui.next_window();
	const IfaceRect inner{L.list_frame.l + 30, L.list_frame.r - 30, L.list_frame.t + 30, L.list_frame.b - 30};
	_ui.fill(float(inner.l + _ox), float(inner.t + _oy), float(inner.w()), float(inner.h()), argb(150, 13, 11, 40), UiType::ColorBlend);
	_ui.next_layer();
	_ui.border(_border, L.list_frame.offset(_ox, _oy));
	_ui.next_layer();
	const int n = int(_entries.size());
	if (n == 0) {
		const char* none = "None of these maps were found in your game folder.";
		textAt_text_x_y_color(f14, none, float(L.list.l + (L.list.w() - _ui.text_width(f14, none)) / 2), float(L.list.t + 20), kSecondary);
	}
	const int rowW = n > L.rows ? L.list.w() - 4 : L.scroll.r - L.list.l;
	for (int r = 0; r < L.rows && _top0 + r < n; r++) {
		const int i = _top0 + r;
		const IfaceRect row{L.list.l, L.list.l + rowW, L.list.t + r * kRowH, L.list.t + (r + 1) * kRowH};
		const IfaceRect R = row.offset(_ox, _oy);
		if (i == _sel || _hover == kRow + i) {
			IfacePiece p[3] = {_large[0], _large[1], _large[2]};
			if (i != _sel)
				for (IfacePiece& q : p) q.top += q.height + 1;  // the darker row below for the hovered entry
			if (p[0].valid()) _ui.expander(p[0], p[1], p[2], {R.l, R.r, R.t + 1, R.b - 1});
		}
		_ui.next_layer();
		const launcher::Entry& e = _entries[size_t(i)];
		int tx = R.l + 14;
		if (int(_screen) == kModsScreen && size_t(i) < _mods.size()) {
			// The game's own check box (interface.xml TEX_DIPLO check_on / check_off, 25 x 22).
			const ron::mods::Mod& m = _mods[size_t(i)];
			const bool on = std::find(_modsOn.begin(), _modsOn.end(), m.id) != _modsOn.end();
			IfacePiece box;
			box.texture = "TEX_DIPLO", box.left = 98, box.top = on ? 102 : 125, box.width = 25, box.height = 22;
			const uint32_t tint = m.level == ron::mods::Level::Incompatible ? argb(255, 110, 110, 110) : kWhite;
			_ui.add(box, float(R.l + 10), float(R.t + (kRowH - 22) / 2), 0, 0, tint);
			tx = R.l + 46;
		}
		_ui.text(f14, e.title, float(tx), float(R.t + 5), kWhite, kBlack);
		_ui.text(f12, e.detail, float(tx), float(R.t + 23), i == _sel ? rgb(225, 225, 235) : kSecondary, kBlack);
		_ui.next_layer();
	}
	if (n > L.rows) {  // SCROLLCLASS: vertical back, slider, arrow buttons
		const IfaceRect s = L.scroll.offset(_ox, _oy), u = L.up.offset(_ox, _oy), d = L.down.offset(_ox, _oy);
		if (_scrollBack[0].valid()) _ui.vexpander(_scrollBack[0], _scrollBack[1], _scrollBack[2], s);
		_ui.next_layer();
		if (_scrollSlider[0].valid()) _ui.vexpander(_scrollSlider[0], _scrollSlider[1], _scrollSlider[2], L.thumb.offset(_ox + 0, _oy));
		_ui.add(_scrollUp, float(u.l), float(u.t));
		_ui.add(_scrollDown, float(d.l), float(d.t));
		_ui.next_layer();
	}
	// Bottom row: AI difficulty, Back, Play.
	_ui.next_window();
	if (_screen != kTutorials && _screen != fe::kLoad && int(_screen) != kModsScreen) {
		const ron::FontMetrics* fm = _ui.font_metrics(f14);
		const int fh = fm ? fm->font_height : 16;
		const int lw = textAt_text_x_y_color(f14, tr("AI Difficulty") + ":", 112, float(L.drop.t + (L.drop.h() - fh) / 2), kLabel);
		IfaceRect drop = L.drop;
		drop.l = 112 + lw + 12, drop.r = drop.l + 170;
		const IfaceRect D = drop.offset(_ox, _oy);
		// The GameSpy dialog's combo box: white field (left / mid / right) and the arrow button at the right.
		if (_combo[0].valid()) {
			const IfaceRect field{D.l, D.r - _combo[3].width + 2, D.t, D.b};
			_ui.expander(_combo[0], _combo[1], _combo[2], field);
			_ui.add(_combo[3], float(D.r - _combo[3].width), float(D.t));
		} else {
			thinBox_fill(drop, rgb(240, 240, 240));
		}
		_ui.next_layer();
		const int fo = _ui.font(12, 1);
		const ron::FontMetrics* om = _ui.font_metrics(fo);
		const int oh = om ? om->font_height : 14;
		_ui.text(fo, tr(kDifficulty[_difficulty]), float(D.l + 7), float(D.t + (D.h() - oh) / 2), kBlack);
		if (_dropOpen) {  // the option list opens upward (the box sits at the bottom of the screen)
			_ui.next_window();
			const int ih = 20, lh2 = 6 * ih + 6;
			const IfaceRect list{drop.l, drop.r - _combo[3].width, drop.t - lh2 - 2, drop.t - 2};
			thinBox_fill(list, rgb(244, 244, 240));
			_ui.next_layer();
			for (int k = 0; k < 6; k++) {
				const IfaceRect it{list.l + 3, list.r - 3, list.t + 3 + k * ih, list.t + 3 + (k + 1) * ih};
				const IfaceRect I = it.offset(_ox, _oy);
				const bool hot = _hover == kDropItem + k || (_hover < kDropItem && k == _difficulty);
				if (hot) _ui.fill(float(I.l), float(I.t), float(I.w()), float(I.h()), rgb(53, 47, 132), UiType::ColorBlend);
				_ui.next_layer();
				_ui.text(fo, tr(kDifficulty[k]), float(I.l + 5), float(I.t + (ih - oh) / 2), hot ? kWhite : kBlack);
			}
		}
	}
	_ui.next_window();
	const int fb = _ui.font(14, -1);
	popupButton_label_state_font(L.back, tr("Back"), (_pressed == kBack ? 2 : _hover == kBack ? 1 : 0), fb);
	popupButton_label_state_font(L.play, int(_screen) == kModsScreen ? std::string("Folder…") : tr("Play"), (_pressed == kPlay ? 2 : _hover == kPlay ? 1 : 0), fb);
}

void FrontEnd::drawPopup() {
	if (!_popup.open) return;
	_ui.next_window();
	_ui.fill(0, 0, float(_uiW), float(_uiH), argb(115, 0, 0, 0), UiType::ColorBlend);
	_ui.next_layer();
	const int f = _ui.font(14, -1);
	const ron::FontMetrics* m = _ui.font_metrics(f);
	const int lh = m ? m->line_height : 16;
	const std::vector<std::string> lines = wrap_text(_ui, f, _popup.text, 360);
	int tw = 0;
	for (const auto& l : lines) tw = std::max(tw, _ui.text_width(f, l));
	const int bw = 173, bh = 32, gap = 12, nb = int(_popup.buttons.size());
	const int w = std::max({tw, nb * bw + std::max(0, nb - 1) * gap, 240}) + 48;
	const int fieldH = _popup.input ? 32 : 0;
	const int h = int(lines.size()) * lh + (nb ? bh + 24 : 0) + 48 + fieldH;
	const int x = (kW - w) / 2, y = (kH - h) / 2;
	thinBox_fill({x, x + w, y, y + h}, _popBg);
	_ui.next_layer();
	int ty = y + 24;
	for (const auto& l : lines) {
		textAt_text_x_y_color(f, l, float(x + (w - _ui.text_width(f, l)) / 2), float(ty), kWhite);
		ty += lh;
	}
	if (_popup.input) {
		const IfaceRect field{x + 24, x + w - 24, ty + 4, ty + 28};
		thinBox_fill(field, argb(200, 0, 0, 0));
		_ui.next_layer();
		const bool caret = (int(_timeMs / 500) & 1) == 0;
		textAt_text_x_y_color(f, _popup.value + (caret ? "|" : ""), float(field.l + 8), float(field.t + 4), kWhite);
		_ui.next_layer();
	}
	_popup.rects.clear();
	int bx = x + (w - (nb * bw + std::max(0, nb - 1) * gap)) / 2;
	for (int i = 0; i < nb; i++) {
		const IfaceRect r{bx, bx + bw, y + h - 24 - bh, y + h - 24};
		_popup.rects.push_back(r);
		popupButton_label_state_font(r, _popup.buttons[size_t(i)], (_pressed == kPopupBtn + i ? 2 : _hover == kPopupBtn + i ? 1 : 0), f);
		bx += bw + gap;
	}
}

// ---------------------------------------------------------------- frame

void FrontEnd::updateMapping(Sz points) {
	const float pw = float(std::max(1.0, points.width)), ph = float(std::max(1.0, points.height));
	_fit = std::min(pw / kW, ph / kH);
	_uiW = int(std::ceil(pw / _fit)), _uiH = int(std::ceil(ph / _fit));
	_ox = (_uiW - kW) / 2, _oy = (_uiH - kH) / 2;
}

void FrontEnd::renderInto(int dw, int dh, const rg::Output& out, Sz points) {
	updateMapping(points);
	const float scale = float(dw) / float(_uiW);
	rg::begin_clear(out, dw, dh, 0, 0, 0, 1);
	_ui.set_smooth(std::fabs(scale - std::round(scale)) > 0.01f);
	// 1. backdrop, 2. the logo (main menu), 3. the windows.
	_ui.begin(_uiW, _uiH, scale, kW);
	drawBackdrop();
	if (_screen == kMain && !_menuLogo && !_logoPipe.ready() && _flatLogo.valid()) {
		const IfaceRect r = logoRect().offset(_ox, _oy);
		_ui.next_window();
		_ui.add(_flatLogo, float(r.l), float(r.t + 512 / 2 - _flatLogo.height / 2));
	}
	_ui.encode(dw, dh);
	if (_screen == kMain) encodeLogo();
	_ui.begin(_uiW, _uiH, scale, kW);
	const Layout L = layout();
	if (_screen == kMain) drawMain(L);
	else if (_screen == kSetupScreen) drawSetup(L);
	else if (int(_screen) == kOptionsScreen) drawOptions();
	else if (int(_screen) == kCreditsScreen) drawCredits();
	else drawList(L);
	drawPopup();
	_ui.encode(dw, dh);
}

// ---------------------------------------------------------------- mods

void FrontEnd::showMods() {
	showScreen("main");
	_screen = Screen(kModsScreen);
	_modsDir = prefs::get("ModsDir");
	if (_modsDir.empty()) _modsDir = ron::mods::default_workshop_dir(_dir);
	_modsOn.clear();
	const std::string on = prefs::get("ModsEnabled");
	for (size_t a = 0; a < on.size();) {
		const size_t b = on.find('|', a);
		_modsOn.push_back(on.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		a = b + 1;
	}
	_mods = ron::mods::scan(_modsDir);
	_modsDirty = false;
	_sel = 0, _top0 = 0;
	modsToEntries();
}

void FrontEnd::setModsDir(const std::string& dir) {
	_modsDir = dir;
	_mods = ron::mods::scan(dir);
	_modsDirty = true;
	modsToEntries();
}

void FrontEnd::modsToEntries() {
	_entries.clear();
	for (const ron::mods::Mod& m : _mods) {
		const bool on = std::find(_modsOn.begin(), _modsOn.end(), m.id) != _modsOn.end();
		std::string detail = m.level == ron::mods::Level::Compatible ? "Compatible" : m.level == ron::mods::Level::Partial ? "Partly compatible" : "Not compatible";
		detail += " - " + std::to_string(m.files) + " game files";
		if (!m.notes.empty()) detail += " - " + m.notes.front();
		(void)on;
		std::string title = m.name;
		if (!m.version.empty()) title += "  (v" + m.version + ")";
		_entries.push_back({title, detail, m.id});
	}
	if (_mods.empty() && !_modsDir.empty()) _entries.push_back({"No mods found in this folder.", "Each mod is one sub-folder (Steam Workshop: steamapps/workshop/content/287450).", ""});
}

void FrontEnd::toggleMod(int i) {
	if (i < 0 || size_t(i) >= _mods.size()) return;
	const ron::mods::Mod& m = _mods[size_t(i)];
	if (m.level == ron::mods::Level::Incompatible) {
		showError(m.name + " cannot be used: " + (m.notes.empty() ? std::string("no game files") : m.notes.front()));
		return;
	}
	auto it = std::find(_modsOn.begin(), _modsOn.end(), m.id);
	if (it != _modsOn.end()) _modsOn.erase(it);
	else _modsOn.push_back(m.id);
	_modsDirty = true;
	click();
	modsToEntries();
}

void FrontEnd::leaveMods() {
	const bool changed = _modsDirty;
	if (changed) {
		std::string on;
		for (const std::string& id : _modsOn) on += (on.empty() ? "" : "|") + id;
		prefs::set("ModsDir", _modsDir);
		prefs::set("ModsEnabled", on);
	}
	backToPage();
	if (changed && host) host->frontEndModsChanged();
}

void FrontEnd::openDialog(const std::string& text, const std::vector<std::string>& buttons,
                          std::function<void(int, const std::string&)> done, bool input, const std::string& initial) {
	_popup = Popup{};
	_popup.open = true, _popup.kind = 3, _popup.text = text, _popup.buttons = buttons;
	_popup.done = std::move(done);
	_popup.input = input, _popup.value = initial;
	_hover = _pressed = kNone;
	if (input && win) win->text_input(true);
}

void FrontEnd::setDialogText(const std::string& text) {
	if (_popup.open) _popup.text = text;
}

void FrontEnd::textInput(const char* utf8) {
	if (_popup.open && _popup.input && _popup.value.size() < 120) _popup.value += utf8;
}

// ---------------------------------------------------------------- Options & Profiles (optionswin.hpp)

void FrontEnd::showOptions() {
	if (!_opts) {
		_opts = std::make_unique<OptionsWin>();
		if (!_opts->init(*_files, _ui, _str.get(), win, false)) {
			_opts.reset();
			showError("Data/optionswin.xml could not be read.");
			return;
		}
		_opts->onClose = [this](bool) { backToPage(); };
		_opts->onLanguage = [this]() {
			if (host) host->frontEndLanguageChanged();
		};
		_opts->onDisplay = [this]() {
			if (host) host->frontEndDisplayChanged();
		};
		_opts->askText = [this](const std::string& prompt, const std::string& initial, std::function<void(const std::string&)> done) {
			openDialog(prompt, {tr("OK"), tr("Cancel")}, [done](int b, const std::string& v) {
				if (b == 0) done(v);
			}, true, initial);
		};
	}
	if (_screen != Screen(kOptionsScreen) && _pageTag != "") _listPage = _pageTag, _listButton = "options";
	_popup = Popup{};
	_screen = Screen(kOptionsScreen);
	_opts->show();
}

void FrontEnd::drawOptions() {
	if (_opts) _opts->draw(_uiW, _uiH);
}

int FrontEnd::hitOptions(int, int) { return kNone; }
void FrontEnd::activateOptions(int, bool) {}
void FrontEnd::keyOptions(const KeyEvent& e) {
	if (_opts) _opts->key(e);
}

// ---------------------------------------------------------------- credits (credits.xml CREDITSWIN)

void FrontEnd::showCredits() {
	if (_credits.empty()) {
		try {
			const ron::XmlElement doc = ron::parse_xml(ron::read_localised(*_files, "credits.xml", ron::current_language()));
			ron::for_each_element(doc, "CREDITSCREEN", [&](const ron::XmlElement& e) {
				CreditScreen c;
				c.title = e.get("title");
				for (const ron::XmlElement& k : e.children) {
					if (k.name == "CREDIT") c.lines.push_back(k.get("text"));
					if (k.name == "MEDIA") c.media = ron::normalize_game_path(k.get("filename")), c.time = std::max(2.0, double(k.get_float("time", 5)));
				}
				if (!c.lines.empty()) c.time = std::clamp(2.0 + 0.35 * double(c.lines.size()), 5.0, 12.0);
				_credits.push_back(c);
			});
		} catch (const std::exception& e) {
			std::fprintf(stderr, "credits: %s\n", e.what());
		}
	}
	if (_screen != Screen(kCreditsScreen)) _listPage = _pageTag, _listButton = "credits";
	_screen = Screen(kCreditsScreen);
	_creditIdx = 0, _creditT = 0, _creditPic = nullptr;
}

void FrontEnd::drawCredits() {
	if (_credits.empty()) return;
	const CreditScreen& c = _credits[_creditIdx % _credits.size()];
	_ui.next_window();
	_ui.fill(0, 0, float(_uiW), float(_uiH), argb(170, 0, 0, 0));
	_ui.next_layer();
	if (!c.media.empty()) {
		{
			std::string id;
			if (_ui.file_texture(c.media, &id)) {
				const float s = 400;
				const float xy[8] = {(_uiW - s) / 2, (_uiH - s) / 2 - 40, (_uiW + s) / 2, (_uiH - s) / 2 - 40, (_uiW + s) / 2, (_uiH + s) / 2 - 40, (_uiW - s) / 2, (_uiH + s) / 2 - 40};
				const ron::gfx::UiTexture* t = _ui.file_texture(c.media);
				const float tw = t ? float(t->w) : 1, th = t ? float(t->h) : 1;
				const float uv[8] = {0, 0, tw, 0, tw, th, 0, th};
				_ui.add_quad(id, xy, uv, kWhite, UiType::Alpha);
			}
		}
	}
	const int ft = _ui.font(22, -1), fb = _ui.font(16, -1), fl = _ui.font(14, -1);
	const ron::FontMetrics* m = _ui.font_metrics(fl);
	const int lh = m ? m->line_height : 18;
	int y = _uiH / 2 - int(c.lines.size()) * lh / 2;
	if (!c.title.empty()) _ui.text_centered(ft, c.title, IfaceRect{0, _uiW, y - 50, y - 20}, kWhite, kBlack);
	for (const std::string& l0 : c.lines) {
		std::string l = l0;
		const bool head = l.size() > 1 && l.front() == '{' && l.back() == '}';
		if (head) l = l.substr(1, l.size() - 2);
		_ui.text_centered(head ? fb : fl, l, IfaceRect{0, _uiW, y, y + lh}, head ? rgb(255, 214, 120) : kWhite, kBlack);
		y += lh;
	}
}

void FrontEnd::openSetup(const std::string& title, const std::vector<std::string>& headers, std::vector<SetupRow> rows,
                         std::function<void(bool)> done) {
	_setupReturn = _screen == kMain || _screen == kSetupScreen ? 2 : int(_screen);
	showScreen("main");
	_screen = Screen(kSetupScreen);
	_setupTitle = title;
	_setupHeaders = headers;
	_setupRows = std::move(rows);
	for (SetupRow& r : _setupRows) r.sel.resize(r.cells.size(), 0);
	_setupDone = std::move(done);
}

void FrontEnd::mouseDownRight(Pt p) {
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		const Pt c = canvas(p);
		_opts->mouseDown(int(c.x) + _ox, int(c.y) + _oy, true);
		return;
	}
	if (_screen != kSetupScreen || _popup.open) return;
	const int h = hit(canvas(p));
	if (h < kSetupCell) return;
	SetupRow& r = _setupRows[size_t((h - kSetupCell) / 8)];
	const size_t k = size_t((h - kSetupCell) % 8);
	if (!r.cells[k].empty()) r.sel[k] = (r.sel[k] + int(r.cells[k].size()) - 1) % int(r.cells[k].size());
	click();
}

// The setup screen (the original's game setup look): the players table in a black panel at the top left (player,
// nation, colour, difficulty, team), the options panel down the right, Start / Back at the bottom left.
namespace {
const IfaceRect kSetupPlayers{24, 548, 64, 400}, kSetupOptions{560, 1000, 64, 700};
const int kPlayerCols[5][2] = {{50, 190}, {196, 330}, {336, 392}, {398, 478}, {484, 522}};  // x0, x1 (canvas)
const uint32_t kSwatch[9] = {0xFFFF0000, 0xFF2252FF, 0xFFFF00FF, 0xFF00D000, 0xFFFFFF00, 0xFF00FFFF, 0xFFFFFFFF, 0xFFFF6900, 0xFF808080};
}  // namespace

IfaceRect FrontEnd::setupCellRect(int row, int cell) {
	int players = 0;
	for (const SetupRow& r : _setupRows) players += r.cells.size() > 1;
	if (_setupRows[size_t(row)].cells.size() > 1) {
		const int top = kSetupPlayers.t + 62 + row * 30;
		return {kPlayerCols[cell][0], kPlayerCols[cell][1], top, top + 22};
	}
	const int k = row - players, top = kSetupOptions.t + 46 + k * 29;
	return {kSetupOptions.l + 200, kSetupOptions.r - 18, top, top + 22};
}

void FrontEnd::drawSetup(const Layout& L) {
	const int f14 = _ui.font(14, -1), f12 = _ui.font(12, -1), fb = _ui.font(16, 1), fo = _ui.font(12, 1);
	const ron::FontMetrics* om = _ui.font_metrics(fo);
	const int oh = om ? om->font_height : 14;
	auto panel = [&](const IfaceRect& r) {
		_ui.next_window();
		_ui.fill(float(r.l + _ox), float(r.t + _oy), float(r.w()), float(r.h()), argb(235, 0, 0, 0), UiType::ColorBlend);
		_ui.next_layer();
		_ui.border(_border, r.offset(_ox, _oy));
		_ui.next_layer();
	};
	// A combo box as the original draws it: white field, black text, the blue arrow button.
	auto combo = [&](const IfaceRect& rc, const std::string& text, bool hot, int swatch) {
		const IfaceRect D = rc.offset(_ox, _oy);
		if (_combo[0].valid()) {
			_ui.expander(_combo[0], _combo[1], _combo[2], {D.l, D.r - _combo[3].width + 2, D.t, D.b});
			_ui.add(_combo[3], float(D.r - _combo[3].width), float(D.t), 0, float(D.h()));
		} else {
			_ui.fill(float(D.l), float(D.t), float(D.w()), float(D.h()), rgb(240, 240, 240), UiType::ColorBlend);
		}
		_ui.next_layer();
		if (swatch >= 0) {
			_ui.fill(float(D.l + 4), float(D.t + 4), float(D.w() - _combo[3].width - 6), float(D.h() - 8), kSwatch[swatch % 9], UiType::ColorBlend);
		} else {
			std::string t = text;
			const int room = D.w() - _combo[3].width - 10;
			while (t.size() > 3 && _ui.text_width(fo, t) > room) t.pop_back();
			_ui.text(fo, t, float(D.l + 5), float(D.t + (D.h() - oh) / 2), hot ? rgb(53, 47, 132) : kBlack);
		}
		_ui.next_layer();
	};
	// Players.
	panel(kSetupPlayers);
	for (size_t k = 0; k < _setupHeaders.size() && k < 5; k++) {
		const std::string& h = _setupHeaders[k];
		const int cx = (kPlayerCols[k][0] + kPlayerCols[k][1]) / 2;
		textAt_text_x_y_color(f14, h, float(cx - _ui.text_width(f14, h) / 2), float(kSetupPlayers.t + 34), kWhite);
	}
	int players = 0;
	for (size_t row = 0; row < _setupRows.size(); row++) {
		const SetupRow& sr = _setupRows[row];
		if (sr.cells.size() <= 1) continue;
		players++;
		for (size_t k = 0; k < sr.cells.size() && k < 5; k++) {
			const int h = kSetupCell + int(row) * 8 + int(k);
			const int sel = sr.sel[k];
			const int swatch = int(k) == sr.swatch ? sel : -1;
			combo(setupCellRect(int(row), int(k)), sr.cells[k].empty() ? "" : sr.cells[k][size_t(sel)], _hover == h, swatch);
		}
	}
	// Options.
	panel(kSetupOptions);
	{
		const IfaceRect title{kSetupOptions.l + 20, kSetupOptions.r - 20, kSetupOptions.t + 10, kSetupOptions.t + 34};
		popupButton_label_state_font(title, _setupTitle, 0, fb);
	}
	for (size_t row = 0; row < _setupRows.size(); row++) {
		const SetupRow& sr = _setupRows[row];
		if (sr.cells.size() != 1) continue;
		const IfaceRect r = setupCellRect(int(row), 0);
		const int lw = _ui.text_width(f14, sr.label);
		textAt_text_x_y_color(f14, sr.label, float(r.l - 8 - lw), float(r.t + 3), kWhite);
		const int h = kSetupCell + int(row) * 8;
		combo(r, sr.cells[0].empty() ? "" : sr.cells[0][size_t(sr.sel[0])], _hover == h, -1);
	}
	_ui.next_window();
	const char* note = "Left click: next choice. Right click: previous. Same team = allies.";
	textAt_text_x_y_color(f12, note, float(kSetupPlayers.l + 4), float(kSetupPlayers.b + 10), kSecondary);
	// Start / Back in the original's bronze-framed button bar.
	_ui.next_window();
	const IfaceRect bar{kSetupPlayers.l + 20, kSetupPlayers.r - 20, 680, 720};
	const IfaceRect start{bar.l + 10, bar.l + 10 + 220, bar.t + 4, bar.b - 4}, back{bar.r - 10 - 220, bar.r - 10, bar.t + 4, bar.b - 4};
	menuButton_label_hot_enabled(start, "Start", _hover == kPlay || _pressed == kPlay, true);
	menuButton_label_hot_enabled(back, "Back", _hover == kBack || _pressed == kBack, true);
	(void)L;
	(void)players;
}

void FrontEnd::drawFrame(int dw, int dh, Sz points) {
	const double now = now_seconds();
	const double dt = _lastFrame > 0 ? std::min(0.1, now - _lastFrame) : 0;
	_lastFrame = now;
	_timeMs += dt * 1000.0;
	advanceAnimation(dt);
	if (int(_screen) == kCreditsScreen && !_credits.empty() && (_creditT += dt) > _credits[_creditIdx % _credits.size()].time) {
		_creditT = 0;
		if (++_creditIdx >= _credits.size()) backToPage();
	}
	if (_audio) _audio->update(_timeMs);
	renderInto(dw, dh, rg::window_output(), points);
}

bool FrontEnd::snapshotTo(const std::string& path, int w, int h, float scale) {
	rg::RenderTarget out;
	out.ensure(w, h);
	if (scale <= 0) scale = 1;
	renderInto(w, h, out.output(), Sz(w / scale, h / scale));
	const std::vector<uint8_t> px = out.read();
	if (!rg::write_png_rgba(path, w, h, px.data())) {
		std::fprintf(stderr, "could not write %s\n", path.c_str());
		return false;
	}
	std::printf("wrote %s (%dx%d, menu %s)\n", path.c_str(), w, h, kScreenNames[_screen]);
	return true;
}

// ---------------------------------------------------------------- input

Pt FrontEnd::canvas(Pt p) {
	return Pt(p.x / _fit - _ox, p.y / _fit - _oy);
}

int FrontEnd::hit(Pt c) {
	const int x = int(std::floor(c.x)), y = int(std::floor(c.y));
	const Layout L = layout();
	if (_popup.open) {
		for (size_t i = 0; i < _popup.rects.size(); i++) {
			if (_popup.rects[i].contains(x, y)) return kPopupBtn + int(i);
		}
		return kNone;
	}
	if (int(_screen) == kOptionsScreen) return hitOptions(x, y);
	if (int(_screen) == kCreditsScreen) return kBack;
	if (_screen == kSetupScreen) {
		const IfaceRect bar{kSetupPlayers.l + 20, kSetupPlayers.r - 20, 680, 720};
		if (IfaceRect{bar.l + 10, bar.l + 230, bar.t + 4, bar.b - 4}.contains(x, y)) return kPlay;
		if (IfaceRect{bar.r - 230, bar.r - 10, bar.t + 4, bar.b - 4}.contains(x, y)) return kBack;
		for (size_t r = 0; r < _setupRows.size(); r++) {
			for (size_t k = 0; k < _setupRows[r].cells.size(); k++) {
				if (setupCellRect(int(r), int(k)).contains(x, y)) return kSetupCell + int(r) * 8 + int(k);
			}
		}
		return kNone;
	}
	if (_screen == kMain) {
		for (int i = 0; i < int(_menu.size()); i++) {
			if (L.buttons[size_t(i)].contains(x, y) && _menu[size_t(i)].enabled) return kMainBtn + i;
		}
		if (L.change.contains(x, y)) return kChange;
		return kNone;
	}
	if (L.back.contains(x, y)) return kBack;
	if (L.play.contains(x, y)) return kPlay;
	if (_screen != kTutorials && _screen != fe::kLoad && int(_screen) != kModsScreen) {
		const IfaceRect drop = dropRect();
		if (_dropOpen) {
			const int ih = 20, lh2 = 6 * ih + 6;
			const IfaceRect list{drop.l, drop.r - _combo[3].width, drop.t - lh2 - 2, drop.t - 2};
			for (int k = 0; k < 6; k++) {
				if (IfaceRect{list.l + 3, list.r - 3, list.t + 3 + k * ih, list.t + 3 + (k + 1) * ih}.contains(x, y)) return kDropItem + k;
			}
		}
		if (drop.contains(x, y)) return kDrop;
	}
	const int n = int(_entries.size());
	if (n > L.rows) {
		if (L.up.contains(x, y)) return kScrollUp;
		if (L.down.contains(x, y)) return kScrollDown;
		if (L.thumb.contains(x, y)) return kThumb;
		if (L.scroll.contains(x, y)) return kTrack;
	}
	if (L.list.contains(x, y)) {
		const int i = _top0 + (y - L.list.t) / kRowH;
		if (i >= 0 && i < n) return kRow + i;
	}
	return kNone;
}

IfaceRect FrontEnd::dropRect() {
	const int f14 = _ui.font(14, -1);
	const int lw = _ui.text_width(f14, tr("AI Difficulty") + ":");
	const Layout L = layout();
	IfaceRect d = L.drop;
	d.l = 112 + lw + 12, d.r = d.l + 170;
	return d;
}

void FrontEnd::setHover(int h) {
	_hover = h;
	if (_screen == kMain && h >= kMainBtn && h < kMainBtn + int(_menu.size())) {
		_help = _menu[size_t(h - kMainBtn)].help;
		_focus = h - kMainBtn;
	}
}

void FrontEnd::mouseMoved(Pt p) {
	_mouse = canvas(p);
	_mouseKnown = true;
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	int h = hit(_mouse);
	// The help box also explains disabled buttons.
	if (_screen == kMain && !_popup.open && h == kNone) {
		const Layout L = layout();
		for (size_t i = 0; i < _menu.size() && i < L.buttons.size(); i++) {
			if (L.buttons[i].contains(int(_mouse.x), int(_mouse.y))) _help = _menu[i].help;
		}
	}
	setHover(h);
}

void FrontEnd::mouseDown_clicks(Pt p, long clicks) {
	_mouse = canvas(p);
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseDown(int(_mouse.x) + _ox, int(_mouse.y) + _oy, false);
		return;
	}
	const int h = hit(_mouse);
	if (_dropOpen && !(h >= kDropItem && h < kDropItem + 6) && h != kDrop) {
		_dropOpen = false;
		return;
	}
	_pressed = h;
	if (h >= kRow && int(_screen) == kModsScreen) {
		_sel = h - kRow;
		toggleMod(_sel);
		_pressed = kNone;
	} else if (h >= kRow) {
		_sel = h - kRow;
		remember();
		const double now = now_seconds() * 1000.0;
		if (clicks >= 2 && _lastClickRow == _sel) play();
		_lastClickRow = _sel, _lastClickMs = now;
		_pressed = kNone;
	} else if (h == kThumb) {
		_dragThumb = true;
		_dragOffset = int(_mouse.y) - layout().thumb.t;
	} else if (h == kScrollUp || h == kScrollDown) {
		scrollBy(h == kScrollUp ? -1 : 1);
	} else if (h == kTrack) {
		const Layout L = layout();
		scrollBy(int(_mouse.y) < L.thumb.t ? -L.rows : L.rows);
	}
}

void FrontEnd::mouseDragged(Pt p) {
	_mouse = canvas(p);
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (_dragThumb) {
		const Layout L = layout();
		const int n = int(_entries.size()), maxTop = std::max(0, n - L.rows);
		const int span = std::max(1, L.track.h() - L.thumb.h());
		_top0 = std::clamp(int(std::lround(double(int(_mouse.y) - _dragOffset - L.track.t) * maxTop / span)), 0, maxTop);
		return;
	}
	_hover = hit(_mouse) == _pressed ? _pressed : kNone;
}

void FrontEnd::mouseUp(Pt p) {
	_mouse = canvas(p);
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseUp(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	_dragThumb = false;
	const int h = hit(_mouse);
	const int pressed = _pressed;
	_pressed = kNone;
	if (h != pressed || h == kNone) return;
	activate(h);
	setHover(hit(_mouse));
}

void FrontEnd::scrollWheel_at(double dy, Pt p) {
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		const Pt c = canvas(p);
		_opts->scroll(int(c.x) + _ox, int(c.y) + _oy, dy);
		return;
	}
	if (_screen == kMain || _popup.open) return;
	static double acc = 0;
	acc += dy;
	while (acc >= 1) scrollBy(-1), acc -= 1;
	while (acc <= -1) scrollBy(1), acc += 1;
}

void FrontEnd::scrollBy(int rows) {
	const Layout L = layout();
	_top0 = std::clamp(_top0 + rows, 0, std::max(0, int(_entries.size()) - L.rows));
}

void FrontEnd::remember() {
	prefs::set_int(std::string("MenuSelection.") + kScreenNames[_screen], _sel);
}

void FrontEnd::play() {
	if (_sel < 0 || size_t(_sel) >= _entries.size()) return;
	click();
	remember();
	if (_screen == fe::kLoad) {
		if (host) host->frontEndLoad(_entries[size_t(_sel)].path);
		return;
	}
	const int diff = _screen == kTutorials ? -1 : _difficulty;
	if (host) host->frontEndPlay(_entries[size_t(_sel)].path, diff);
}

void FrontEnd::activate(int h) {
	if (_popup.open) {
		if (h < kPopupBtn) return;
		const int b = h - kPopupBtn;
		const int kind = _popup.kind;
		auto done = _popup.done;
		const std::string value = _popup.value;
		_popup = Popup{};
		click();
		if (kind == 0 && b == 0) if (host) host->frontEndQuit();
		if (done) done(b, value);
		return;
	}
	if (int(_screen) == kOptionsScreen) {
		activateOptions(h, false);
		return;
	}
	if (int(_screen) == kCreditsScreen) {
		click();
		backToPage();
		return;
	}
	if (_screen == kSetupScreen) {
		if (h >= kSetupCell) {
			SetupRow& r = _setupRows[size_t((h - kSetupCell) / 8)];
			const size_t k = size_t((h - kSetupCell) % 8);
			if (!r.cells[k].empty()) r.sel[k] = (r.sel[k] + 1) % int(r.cells[k].size());
			click();
		} else if (h == kBack || h == kPlay) {
			click();
			auto done = _setupDone;
			_setupDone = nullptr;
			showScreen(kScreenNames[_setupReturn]);
			if (done) done(h == kPlay);
		}
		return;
	}
	if (int(_screen) == kModsScreen) {
		if (h == kBack) {
			click();
			leaveMods();
		} else if (h == kPlay) {
			click();
			if (host) host->frontEndChooseModsFolder();
		}
		return;
	}
	if (_screen == kMain && h >= kMainBtn && h < kMainBtn + int(_menu.size())) {
		click();
		menuAction(_menu[size_t(h - kMainBtn)].name);
		return;
	}
	if (h == kChange) {
		click();
		if (host) host->frontEndChangeFolder();
	} else if (h == kBack) {
		click();
		backToPage();
	} else if (h == kPlay) {
		play();
	} else if (h == kDrop) {
		_dropOpen = !_dropOpen;
	} else if (h >= kDropItem && h < kDropItem + 6) {
		_difficulty = h - kDropItem;
		_dropOpen = false;
		prefs::set_int(launcher::kDefDifficulty, _difficulty);
	}
}

void FrontEnd::keyDown(const KeyEvent& e) {
	const uint32_t c = e.ch;
	const bool ret = c == '\r' || c == 3, esc = e.keyCode == 53;
	_hover = kNone;
	if (_popup.open) {
		if (_popup.kind == 2) return;  // busy
		if (_popup.input && c == 127) {
			while (!_popup.value.empty() && (static_cast<unsigned char>(_popup.value.back()) & 0xC0) == 0x80) _popup.value.pop_back();
			if (!_popup.value.empty()) _popup.value.pop_back();
			return;
		}
		if (esc) {
			auto done = _popup.done;
			_popup = Popup{};  // No / OK / Cancel
			if (done) done(-1, "");
		} else if (ret && !_popup.buttons.empty()) {
			activate(kPopupBtn);
		}
		return;
	}
	if (int(_screen) == kOptionsScreen) {
		keyOptions(e);
		return;
	}
	if (int(_screen) == kCreditsScreen) {
		if (esc || ret || c == ' ') activate(kBack);
		return;
	}
	if (_screen == kSetupScreen) {
		if (esc) activate(kBack);
		else if (ret) activate(kPlay);
		return;
	}
	if (int(_screen) == kModsScreen) {
		if (esc) leaveMods();
		else if (ret || c == ' ') toggleMod(_sel);
		else if (c == NSUpArrowFunctionKey) _sel = std::max(0, _sel - 1);
		else if (c == NSDownArrowFunctionKey) _sel = std::min(int(_entries.size()) - 1, _sel + 1);
		scrollToSelection();
		return;
	}
	if (_dropOpen) {
		if (c == NSUpArrowFunctionKey) _difficulty = std::max(0, _difficulty - 1);
		else if (c == NSDownArrowFunctionKey) _difficulty = std::min(5, _difficulty + 1);
		else if (ret || esc) {
			_dropOpen = false;
			prefs::set_int(launcher::kDefDifficulty, _difficulty);
		}
		return;
	}
	if (_screen == kMain) {
		auto step = [&](int d) {
			const int n = int(_menu.size());
			for (int k = 0; k < n; k++) {
				_focus = (_focus + d + n) % n;
				if (_menu[size_t(_focus)].enabled) break;
			}
			if (n) _help = _menu[size_t(_focus)].help;
		};
		if (c == NSUpArrowFunctionKey) step(-1);
		else if (c == NSDownArrowFunctionKey) step(1);
		else if (ret) activate(kMainBtn + _focus);
		else if (esc) {  // TopMenuSelection::on_key_down: Esc goes back a page; at the top menu it asks to quit
			if (_pageTag == "MAINMENU") openQuitPopup();
			else click(), menuAction("back");
		}
		return;
	}
	const int n = int(_entries.size()), rows = layout().rows;
	if (c == NSUpArrowFunctionKey) _sel = std::max(0, _sel - 1);
	else if (c == NSDownArrowFunctionKey) _sel = std::min(n - 1, _sel + 1);
	else if (c == NSPageUpFunctionKey) _sel = std::max(0, _sel - rows);
	else if (c == NSPageDownFunctionKey) _sel = std::min(n - 1, _sel + rows);
	else if (c == NSHomeFunctionKey) _sel = 0;
	else if (c == NSEndFunctionKey) _sel = n - 1;
	else if (c == NSLeftArrowFunctionKey && _screen != kTutorials && _screen != fe::kLoad) _difficulty = std::max(0, _difficulty - 1);
	else if (c == NSRightArrowFunctionKey && _screen != kTutorials && _screen != fe::kLoad) _difficulty = std::min(5, _difficulty + 1);
	else if (ret) play();
	else if (esc) {
		click();
		backToPage();
		return;
	}
	if (c == NSLeftArrowFunctionKey || c == NSRightArrowFunctionKey)
		prefs::set_int(launcher::kDefDifficulty, _difficulty);
	_sel = std::max(0, _sel);
	scrollToSelection();
	remember();
}

void* FrontEnd::cursor() {
	return win ? win->game_cursor(ron::kCursorMain) : nullptr;
}

