// The front end shared by the Mac (Metal) and SDL (OpenGL) editions; see frontend.hpp.
#include "frontend.hpp"
#include "assets/strings.hpp"
#include "savegame.hpp"
#include "updater.hpp"
#include "sim/script_host.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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
const char* const kScreenNames[13] = {"main",    "tutorials", "skirmish", "scenarios", "setup",     "mods",     "load",
                                     "options", "credits",   "ctw",      "skilltest", "scripteditor", "netsearch"};
constexpr int kOptionsScreen = 7, kCreditsScreen = 8, kCtwScreen = 9, kSkillScreen = 10, kScriptScreen = 11, kNetScreen = 12;
constexpr int kSetupReady = 5000;  // + row: the Ready check (LAN lobby)
constexpr int kSetupSend = 5990;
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
	kUpdate = 14,  // the main menu's update bar
	kDelete = 15,  // LoadWin's Delete
	kAboutClose = 16,
	kAboutCredits = 17,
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
		_setupXml = std::make_unique<ron::IfaceLayout>(_files->read_text("Data/setupwin.xml"));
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
	for (const auto& [id, file] : _setupXml->texloads()) _ui.add_texload(id, file);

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
	_loadWinXml = _iface->find("LOADWIN");
	try {
		const ron::XmlElement icons = ron::parse_xml(_files->read_text("Data/icon_texs.xml"));
		ron::for_each_element(icons, "IFACETEX", [&](const ron::XmlElement& e) { _icons.push_back(ron::iface_piece(e)); });
	} catch (const std::exception&) {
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

// The project's own logo (menu-logo.png), shown by default; RON_EE_LOGO=1 shows the install's EE logo like the
// original. Looked for next to the executable (resources/), or in the source tree.
void FrontEnd::loadMenuLogo() {
	if (getenv("RON_EE_LOGO")) return;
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
	if (name == "skilltest") {
		showSkillTest();
		return;
	}
	if (name == "scripteditor") {
		showScriptEditor();
		return;
	}
	if (name == "netsearch") {
		loadPage("MULTI", "lan");
		showNetSearch();
		return;
	}
	if (name == "editor") {  // the scenario editor's end, --menu snapshots
		loadPage("OPTIONS", "editor");
		showEditorLoad();
		return;
	}
	if (name == "recorded" || name == "mp_recorded") {  // a game's end after a playback, --menu snapshots
		loadPage(name == "recorded" ? "SOLO" : "MULTI", name == "recorded" ? "solo_recorded" : "mp_recorded");
		showRecorded(name == "mp_recorded");
		return;
	}
	if (name == "about") {  // Tools & Extras > About
		showScreen("main");
		loadPage("OPTIONS", "about");
		showAbout();
		return;
	}
	if (name == "ctw") {
		showCtw();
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
	_lwRecorded = 0;
	_lwEditor = false;
	_sel = 0, _top0 = 0, _focus = 0;
	_entries.clear();
	_entryKind.clear();
	if (loadWin()) {
		// LoadWin::exec: LoadGame::load_game_screen opens the saves folder, ScenarioRead::load_scenario_screen the
		// install's .\scenario\Custom\ (pref), nothing selected.
		_lwRoot = s == fe::kLoad ? savegame::folder() : _dir;
		_lwDir = s == fe::kLoad ? _lwRoot : (std::filesystem::path(_dir) / "scenario" / "Custom").string();
		fillLoadWin();
	} else if (s == kTutorials) {
		openTutorialWin();
	} else if (s != kMain) {
		_entries = launcher::entries_for(s == kTutorials ? launcher::Mode::Tutorials : launcher::Mode::Skirmish, _dir);
		const long saved = prefs::get_int(std::string("MenuSelection.") + kScreenNames[s]);
		if (saved > 0 && size_t(saved) < _entries.size()) _sel = int(saved);
		scrollToSelection();
		_dropOpen = getenv("RON_MENU_DROP") && s != kTutorials;  // snapshot check of the open drop-down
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

// TopMenuSelection pages: the EE block of topmenu.xml (the first of each tag), buttons and titles as the file has them.
// A button whose feature the port lacks (the editors, QuickMatch,
// leaderboards) answers with a message (menuAction); the Game Browser opens the LAN / direct-connection lobby.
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
	for (const ron::XmlElement* b : buttons) {
		MenuBtn m;
		m.name = ron::iface_attr(*b, "name");
		m.title = tr(ron::iface_attr(*b, "title"));
		m.help = helpFor(m.name);
		m.enabled = ron::iface_attr(*b, "disabled") != "1";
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
	else if (name == "solo") {
		// Quick Battle opens the setup screen at once (TopMenu::check_result -> GAME_SOLO -> SetupWin), on a random map.
		_listPage = "SOLO", _listButton = "solo";
		_setupToPage = true;
		if (host) host->frontEndPlay(setup_screen::kRandomPath, _difficulty);
		_setupToPage = _setupToPage && _screen == kSetupScreen;
	}
	else if (name == "main_load_scenario") showScreen("scenarios");
	else if (name == "load_solo") showScreen("load");
	else if (name == "lan" || name == "steamlobby") showNetSearch(); else if (name == "workshop") {
		_listPage = "OPTIONS", _listButton = "workshop";
		showMods();
	} else if (name == "credits") showCredits();
	else if (name == "about") showAbout();
	else if (name == "ctw") showCtw();
	else if (name == "skilltest") showSkillTest();
	else if (name == "solo_recorded" || name == "mp_recorded") showRecorded(name == "mp_recorded");
	else if (name == "script_ide") showScriptEditor();
	else if (name == "editor") showEditorLoad();
	else if (name == "steamqm" || name == "steamleaderboards" || name == "gamespy")
		openDialog(tr("This feature is not available yet in OpenRiseOfNations."), {tr("OK")}, [](int, const std::string&) {});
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

// AboutBox::exec @7b0290: aboutbox.xml's ABOUTBOX (480 x 480) centred, its LEGAL lines in the "legal" string box.
void FrontEnd::showAbout() {
	try {
		auto doc = std::make_unique<ron::XmlElement>(ron::parse_xml(ron::read_localised(*_files, "aboutbox.xml", ron::current_language())));
		const ron::XmlElement* root = doc->name == "ROOT" ? doc.get() : doc->child("ROOT");
		if (!root || !root->child("ABOUTBOX")) throw std::runtime_error("no ABOUTBOX");
		_aboutLegal.clear();
		if (const ron::XmlElement* legal = root->child("LEGAL"))
			for (const ron::XmlElement& l : legal->children) _aboutLegal.push_back(l.name == "LINE" ? l.get("#text") : std::string());
		for (const ron::XmlElement& c : root->child("ABOUTBOX")->children)
			if (ron::iface_tag_is(c, "IFACETEXLOAD")) _ui.add_texload(ron::iface_attr(c, "id"), ron::iface_attr(c, "file"));
		_aboutXml = std::move(doc);
		_aboutOpen = true;
	} catch (const std::exception& e) {
		std::fprintf(stderr, "aboutbox.xml: %s\n", e.what());
	}
}

// AboutBox::on_redraw @7afd10: draw_scroll behind the window, draw_basics (the misc border), the title (loc 0x1336c,
// font 22), the logo, "Version : " (loc 0x50) and the version (font 14); the legal text (font 12); Credits / Close
// (butnormal / buthighlight / butdown, font 12, the label 2 pixels down-right while pressed).
void FrontEnd::drawAbout() {
	if (!_aboutOpen || !_aboutXml) return;
	const ron::XmlElement* root = _aboutXml->name == "ROOT" ? _aboutXml.get() : _aboutXml->child("ROOT");
	const ron::XmlElement& w = *root->child("ABOUTBOX");
	const int ww = 480, wh = 480, wx = (kW - ww) / 2, wy = (kH - wh) / 2;
	const auto kids = ron::iface_layout_resized(w, ww, wh);
	auto R = [&](const char* tag, const char* name) {
		for (const ron::IfaceLaidOut& l : kids)
			if (ron::iface_tag_is(*l.el, tag) && ron::iface_attr(*l.el, "name") == name) return l.rect.offset(wx + _ox, wy + _oy);
		return IfaceRect{};
	};
	auto P = [&](const std::string& n) { return ron::iface_find_piece(w, n); };
	_ui.next_window();
	if (const ron::XmlElement* rm = _iface->find("IFACERENDERMANAGER"))
		_ui.scroll(*rm, IfaceRect{wx - 8, wx + ww + 8, wy - 4, wy + wh + 4}.offset(_ox, _oy), kBlack);
	_ui.next_layer();
	_ui.border(ron::iface_find_border(w, "misc"), R("IFACERECT", "misc_border"));
	_ui.next_layer();
	_ui.text_centered(_ui.font(22, -1), locString(0x1336c, "Rise of Nations: Extended Edition"), R("IFACERECT", "title"), kWhite);
	const IfaceRect lg = R("IFACERECT", "skyboxlogo");
	_ui.add(P("skyboxlogo"), float(lg.l), float(lg.t), float(lg.w()), float(lg.h()));
	_ui.text_centered(_ui.font(14, -1), locString(0x50, "Version: ") + updater::current_version(), R("IFACERECT", "version"), kWhite);
	_ui.next_layer();
	const IfaceRect L = R("STRINGBOX", "legal");
	const int f12 = _ui.font(12, -1);
	const ron::FontMetrics* m = _ui.font_metrics(f12);
	const int lh = m ? m->line_height : 14;
	int y = L.t;
	for (const std::string& para : _aboutLegal) {
		for (const std::string& line : wrap_text(_ui, f12, para, L.w())) {
			if (y + lh > L.b) break;
			_ui.text(f12, line, float(L.l), float(y), kWhite);
			y += lh;
		}
		if (para.empty()) y += lh;
	}
	_ui.next_layer();
	auto button = [&](const char* name, int id, const IfaceRect& r) {
		const bool down = _pressed == id && _hover == id;
		const char* kind = down ? "butdown" : _hover == id ? "buthighlight" : "butnormal";
		const std::string k = kind;
		_ui.expander(P(k + "0"), P(k + "1"), P(k + "2"), r);
		_ui.next_layer();
		std::string title = name;
		for (const ron::IfaceLaidOut& l : kids)
			if (ron::iface_tag_is(*l.el, "BUTTON") && ron::iface_attr(*l.el, "name") == name) title = tr(ron::iface_attr(*l.el, "title"));
		_ui.text_centered(_ui.font(12, -1), title, down ? r.offset(2, 2) : r, kWhite);
		_ui.next_layer();
	};
	_aboutClose = R("BUTTON", "close").offset(-_ox, -_oy);
	_aboutCredits = R("BUTTON", "credits").offset(-_ox, -_oy);
	button("credits", kAboutCredits, R("BUTTON", "credits"));
	button("close", kAboutClose, R("BUTTON", "close"));
}

void FrontEnd::openQuitPopup() {
	_popup = Popup{};
	_popup.open = true, _popup.kind = 0;
	// TopMenuSelection::ValidateQuit: the system quit popup (OK + Cancel), loc 0x1183c, OK 0x11828, Cancel 0x11850.
	_popup.text = locString(0x1183c, "Are you sure you want to quit?");
	_popup.buttons = {locString(0x11828, "Quit to Windows"), locString(0x11850, "Cancel")};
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
	return std::max(1, layout().list.h() / rowH());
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
		L.update = {44, 980, 598, 626};
		L.edit = {0, L.change.l - 14, 640, 664};  // left edge set once the label is measured
	} else if (loadWin()) {
		// interface.xml LOADWIN (533 x 608), centred: Window::center_window.
		const int ww = 533, wh = 608, wx = (kW - ww) / 2, wy = (kH - wh) / 2;
		L.frame = {wx, wx + ww, wy, wy + wh};
		std::vector<ron::IfaceLaidOut> k;
		if (_loadWinXml) k = ron::iface_layout_resized(*_loadWinXml, ww, wh);
		auto R = [&](const char* tag, const char* name, IfaceRect def) {
			for (const ron::IfaceLaidOut& l : k)
				if (ron::iface_tag_is(*l.el, tag) && ron::iface_attr(*l.el, "name") == name) return l.rect.offset(wx, wy);
			return def.offset(wx, wy);
		};
		L.ribbon = R("IFACERECT", "ribbon_draw_rect", {10, 523, 20, 94});
		L.ribbon_text = R("IFACERECT", "ribbon_text_rect", {40, 493, 25, 79});
		L.lw_border = R("IFACERECT", "border", {47, 487, 74, 560});
		L.lw_main = R("IFACERECT", "main", {87, 449, 115, 519});
		L.button_border = R("IFACERECT", "button_border", {0, 533, 550, 625});
		L.play = R("BUTTON", "load", {16, 171, 566, 596});
		L.del = R("BUTTON", "delete", {185, 340, 566, 596});
		L.back = R("BUTTON", "quit", {354, 509, 566, 596});
		L.list = R("LISTBOX2", "files", {97, 437, 124, 464});
		L.edit = R("EDITBOX", "edit", {103, 432, 482, 503});
		const int n = int(_entries.size()), rows = std::max(1, L.list.h() / rowH());
		L.rows = rows;
		const int sw = _scrollUp.valid() ? _scrollUp.width + 4 : 20;
		L.scroll = {L.list.r - sw, L.list.r, L.list.t, L.list.b};
		L.up = {L.scroll.l + 2, L.scroll.r - 2, L.scroll.t + 2, L.scroll.t + 2 + (_scrollUp.valid() ? _scrollUp.height : 16)};
		L.down = {L.up.l, L.up.r, L.scroll.b - 2 - (_scrollDown.valid() ? _scrollDown.height : 16), L.scroll.b - 2};
		L.track = {L.up.l, L.up.r, L.up.b + 2, L.down.t - 2};
		if (n > rows) {
			const int th2 = std::max(24, L.track.h() * rows / n);
			const int y = L.track.t + (L.track.h() - th2) * _top0 / std::max(1, n - rows);
			L.thumb = {L.track.l, L.track.r, y, y + th2};
		}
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
	_ui.text_centered(f, label, state == 2 ? R.offset(2, 2) : R, kWhite);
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
	// The update bar over the folder row (updater.hpp): this build's version and what GitHub's releases say.
	// With an update to install, the bar glows in and out (lit button, then a warm wash pulsing over it) so it reads
	// as something to click.
	updater::Release newest;
	const bool offer = updater::status(&newest) == updater::Status::Newer && updater::install_state() == updater::Install::Idle;
	const double pulse = offer ? 0.5 + 0.5 * std::sin(now_seconds() * 4.0) : 0.0;
	const int barState = _pressed == kUpdate ? 2 : (_hover == kUpdate || pulse > 0.5) ? 1 : 0;
	popupButton_label_state_font(L.update, updateBarText(), barState, f14);
	if (offer) {
		const IfaceRect R = L.update.offset(_ox, _oy);
		_ui.next_layer();
		_ui.fill(float(R.l + 3), float(R.t + 3), float(R.w() - 6), float(R.h() - 6), argb(int(25 + 70 * pulse), 255, 220, 120),
		         UiType::ColorBlend);
		_ui.next_layer();
		_ui.text_centered(f14, updateBarText(), R, kWhite, kBlack);
	}
	// The project's credit line, at the foot of the screen.
	const std::string credit = "Open Rise Of Nations by VHSModding, ben-wright-1 & mickeyc17";
	textAt_text_x_y_color(f14, credit, float((kW - _ui.text_width(f14, credit)) / 2), float(kH - 30), kSecondary);
}

// The update bar's words, in French for a French install, else in English.
std::string FrontEnd::updateBarText() const {
	const bool fr = ron::current_language() == ron::Language::French;
	const std::string cur = std::string("v") + updater::current_version();
	updater::Release r;
	const updater::Status st = updater::status(&r);
	if (updater::install_state() == updater::Install::Downloading)
		return (fr ? "Téléchargement de la mise à jour v" : "Downloading update v") + r.version + "…";
	switch (st) {
		case updater::Status::Checking: return (fr ? "Recherche de mises à jour " : "Checking for updates ") + cur;
		case updater::Status::UpToDate: return (fr ? "Jeu à jour " : "Up to date ") + cur;
		case updater::Status::Newer: return (fr ? "Mise à jour disponible v" : "Update available v") + r.version;
		case updater::Status::Failed: return (fr ? "Mises à jour indisponibles " : "Updates unavailable ") + cur;
		default: return cur;
	}
}

// The update bar or the startup dialog's Install: replace this copy in place when it can, else open the download.
void FrontEnd::installUpdate(const updater::Release& r) {
	if (updater::can_install(r)) {
		updater::start_install(r);
		setBusy(ron::current_language() == ron::Language::French ? "Téléchargement de la mise à jour…" : "Downloading the update…");
	} else if (!open_url(r.file_url)) {
		open_url(r.page_url);
	}
}

void FrontEnd::drawList(const Layout& L) {
	banner_text(L, tr(kListTitles[_screen]).c_str());
	_ui.next_window();
	const int f14 = _ui.font(14, -1), f12 = _ui.font(12, -1);
	const ron::FontMetrics* m14 = _ui.font_metrics(f14);
	const int lh = m14 ? m14->line_height : 16;
	int y = L.note_y;
	const std::string note = kListNotes[_screen];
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
		const int tx = R.l + 14;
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
	if (_screen != kTutorials && _screen != fe::kLoad) {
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
	popupButton_label_state_font(L.play, tr("Play"), (_pressed == kPlay ? 2 : _hover == kPlay ? 1 : 0), fb);
}

// Popup (BasePop::calculate_dimensions @52ec50, BasePop::exec @52d970, Popup::on_draw_background / on_button_redraw):
// dialog_width 320 plus the margins (margin_padding 10, object_padding 4, both x 1.5 on a 1024-wide screen), the text
// wrapped to calc_width - 25 - 2 margins at (margin, margin), the buttons one row at the bottom sharing the width
// (button height = 7/4 of the font height), centred on the screen; the background is draw_scroll over the window plus
// the scroll pads, tinted black. Buttons: POPUPSTYLE "default" butnormal / buthighlight / butdown, white font 14, the
// label 2 pixels down-right while pressed.
void FrontEnd::drawPopup() {
	if (!_popup.open) return;
	_ui.next_window();
	const int f = _ui.font(14, -1);
	const ron::FontMetrics* m = _ui.font_metrics(f);
	const int fh = m ? m->font_height : 16, lh = m ? m->line_height : 16;
	const int margin = 15, pad = 6, nb = int(_popup.buttons.size());
	const int w = 320 + 2 * margin;
	const std::vector<std::string> lines = wrap_text(_ui, f, _popup.text, w - 25 - 2 * margin);
	const int strH = int(lines.size()) * lh;
	const int boxH = _popup.input ? fh + 8 : 0;
	const int bh = nb ? fh * 7 / 4 : 0;
	int h = strH + boxH + 2 * margin + bh;
	if (boxH) h += pad;
	if (bh) h += pad;
	const int x = (kW - w) / 2, y = (kH - h) / 2;
	if (const ron::XmlElement* rm = _iface->find("IFACERENDERMANAGER"))
		_ui.scroll(*rm, IfaceRect{x - 8, x + w + 8, y - 4, y + h + 4}.offset(_ox, _oy), kBlack);  // scroll_pad 8 / 4
	else thinBox_fill({x, x + w, y, y + h}, _popBg);
	_ui.next_layer();
	int ty = y + margin;
	for (const auto& l : lines) {
		textAt_text_x_y_color(f, l, float(x + margin), float(ty), kWhite);
		ty += lh;
	}
	if (_popup.input) {
		const IfaceRect field{x + margin, x + w - margin, y + margin + strH + (strH ? pad : 0), y + margin + strH + (strH ? pad : 0) + boxH};
		thinBox_fill(field, argb(200, 0, 0, 0));
		_ui.next_layer();
		const bool caret = (int(_timeMs / 500) & 1) == 0;
		textAt_text_x_y_color(f, _popup.value + (caret ? "|" : ""), float(field.l + 4), float(field.t + 4), kWhite);
		_ui.next_layer();
	}
	_popup.rects.clear();
	if (!nb) return;
	const int bw = (w - 2 * margin - (nb - 1) * pad) / nb, by = y + h - margin - bh;
	for (int i = 0; i < nb; i++) {
		const int bx = x + margin + i * (bw + pad);
		const IfaceRect r{bx, bx + bw, by, by + bh};
		_popup.rects.push_back(r);
		popupButton_label_state_font(r, _popup.buttons[size_t(i)], (_pressed == kPopupBtn + i ? 2 : _hover == kPopupBtn + i ? 1 : 0), f);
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
	else if (int(_screen) == kCtwScreen) {
		if (_ctwWin) _ctwWin->draw(_uiW, _uiH);
	} else if (scriptEd()) _scriptEd->draw(_uiW, _uiH);
	else if (loadWin()) drawLoadWin(L);
	else if (tutorialWin()) _tutWin->draw(_ox, _oy);
	else if (workshopWin()) _workshop->draw(_ox, _oy);
	else if (skillWin()) _skillWin->draw(_ox, _oy);
	else if (netSearch()) _netWin->draw(_ox, _oy);
	else drawList(L);
	drawAbout();
	drawPopup();
	_ui.encode(dw, dh);
}

// ---------------------------------------------------------------- mods

// Main Menu > Tools > Steam Workshop: WorkshopWin over the menu background (see workshopwin.hpp).
void FrontEnd::showMods() {
	showScreen("main");
	_screen = Screen(kModsScreen);
	_workshop = std::make_unique<WorkshopWin>();
	const WorkshopWin::ScrollArt art{_scrollUp, _scrollDown, {_scrollBack[0], _scrollBack[1], _scrollBack[2]},
	                                 {_scrollSlider[0], _scrollSlider[1], _scrollSlider[2]}};
	auto loc = [this](uint32_t off, const std::string& fb) { return locString(off, fb); };
	if (!_workshop->init(*_files, _ui, _dir, art, loc)) {
		_workshop.reset();
		backToPage();
		return;
	}
	_workshop->translate = [this](const std::string& s) { return tr(s); };
	_workshop->onSound = [this](const char* key) {
		const std::string f = soundFile(key);
		if (_audio && !f.empty()) _audio->play_effect(f);
	};
	_workshop->openFolder = [](const std::string& folder) { open_url("file://" + folder); };
	// The reload replaces this FrontEnd (App::showMenu): it runs once the window's call has returned (afterWorkshop).
	_workshop->onClose = [this](bool reload) {
		backToPage();
		_modsReload = reload;
	};
	_workshop->onSound("OPTIONS_OPEN");
}

bool FrontEnd::workshopWin() const { return int(_screen) == kModsScreen && _workshop; }

// Skill Test: TopMenu::check_result -> Game::run_skilltest, which shows SkillTestWin on scenario/skilltest.xml, plays
// the chosen test and shows the window again when it ends, until Back.
void FrontEnd::showSkillTest() {
	showScreen("main");
	loadPage("SOLO", "skilltest");
	_screen = Screen(kSkillScreen);
	ron::sim::set_script_profile_dir(pref_dir());  // skilltestresults.xml, shared with the tests' scripts
	_skillWin = std::make_unique<SkillTestWin>();
	auto loc = [this](uint32_t off, const std::string& fb) { return locString(off, fb); };
	if (!_skillWin->init(*_files, _ui, _iface->find("SKILLTESTWIN"), loc)) {
		_skillWin.reset();
		backToPage();
		return;
	}
	_skillWin->playerName = prefs::get("PlayerName", "Player");
	_skillWin->translate = [this](const std::string& s) { return tr(s); };
	_skillWin->onSound = [this](const char* key) {
		const std::string f = soundFile(key);
		if (_audio && !f.empty()) _audio->play_effect(f);
	};
	_skillWin->onCancel = [this]() { backToPage(); };
	_skillWin->onStart = [this](const std::string& path) {
		if (!host) return;
		host->frontEndReturnTo("skilltest");
		host->frontEndPlay(path, -1);
	};
}

bool FrontEnd::skillWin() const { return int(_screen) == kSkillScreen && _skillWin; }

// TopMenu "lan" (Multiplayer > Game Browser): TopMenu::check_result -> NetSearchWin::exec (netsearchwin.hpp).
void FrontEnd::showNetSearch() {
	const std::string page = _pageTag.empty() || _pageTag == "MAINMENU" ? std::string("MULTI") : _pageTag;
	showScreen("main");
	_listPage = page, _listButton = "lan";
	_screen = Screen(kNetScreen);
	_netWin = std::make_unique<NetSearchWin>();
	auto loc = [this](uint32_t off, const std::string& fb) { return locString(off, fb); };
	if (!_netWin->init(_ui, _iface->find("NETSEARCHWIN"), loc)) {
		_netWin.reset();
		backToPage();
		showError("interface.xml has no NETSEARCHWIN.");
		return;
	}
	_netWin->translate = [this](const std::string& s) { return tr(s); };
	_netWin->onSound = [this](const char* key) {
		const std::string f = soundFile(key);
		if (_audio && !f.empty()) _audio->play_effect(f);
	};
	_netWin->onCancel = [this]() { backToPage(); };
	_netWin->onCreate = [this]() {
		if (host) host->frontEndLanCreate();
	};
	_netWin->onJoin = [this](const std::string& address) {
		if (host) host->frontEndLanJoin(address);
	};
	// Join IP: the address typed in (NetSys join by address).
	_netWin->onJoinIp = [this]() {
		const bool fr = ron::current_language() == ron::Language::French;
		openDialog(fr ? "Adresse IP de l'hôte :" : "The host's IP address:", {tr("Join"), tr("Cancel")},
		           [this](int b, const std::string& value) {
			           if (win) win->text_input(false);
			           if (b != 0) return;
			           std::string a = value;
			           a.erase(0, a.find_first_not_of(" \t"));
			           a.erase(a.find_last_not_of(" \t") + 1);
			           if (a.empty()) return;
			           prefs::set("LanLastHost", a);
			           if (host) host->frontEndLanJoin(a);
		           },
		           true, prefs::get("LanLastHost", ""));
		if (win) win->text_input(true);
	};
	if (const char* t = std::getenv("RON_NET_TEST_SESSIONS")) {  // snapshot hook
		for (int i = 0; i < std::atoi(t); i++)
			_netWin->addTestSession("192.168.1." + std::to_string(20 + i), NetSearchWin::advert(i ? "Joueur " + std::to_string(i + 1) : "Yohan", 2 + i, "Continents"));
	}
}

// Tools & Extras > Script Editor: TopMenu "script_ide" -> ScriptEditor::exec (scripteditor.hpp).
void FrontEnd::showScriptEditor() {
	showScreen("main");
	loadPage("OPTIONS", "script_ide");
	auto ed = std::make_unique<ScriptEditor>();
	std::string err;
	if (!ed->init(*_files, _ui, &err)) {
		showError(err);
		return;
	}
	_scriptEd = std::move(ed);
	_screen = Screen(kScriptScreen);
	_scriptEd->userFolder = savegame::user_folder("Scripts");
	_scriptEd->translate = [this](const std::string& s) { return tr(s); };
	_scriptEd->onSound = [this](const char* key) {
		const std::string f = soundFile(key);
		if (_audio && !f.empty()) _audio->play_effect(f);
	};
	_scriptEd->onExit = [this]() { _scriptClose = true; };  // tick closes it: the call comes from inside the window
	if (const char* f = std::getenv("RON_SCRIPT_OPEN")) _scriptEd->open(f);  // snapshot checks
	if (std::getenv("RON_SCRIPT_COMPILE")) _scriptEd->key(KeyEvent{-1, NSF1FunctionKey + 6, 0, false, true});
	if (win) win->text_input(true);
}

bool FrontEnd::scriptEd() const { return int(_screen) == kScriptScreen && _scriptEd; }

void FrontEnd::afterWorkshop() {
	if (!_modsReload) return;
	_modsReload = false;
	if (host) host->frontEndModsChanged();  // last: this object is gone afterwards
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
	if (!_popup.open && scriptEd()) {
		_scriptEd->textInput(utf8);
		return;
	}
	if (_popup.open && _popup.input && _popup.value.size() < 120) _popup.value += utf8;
	else if (!_popup.open && _screen == kSetupScreen && _lobbyOn && _chatEdit.size() < 120)
		for (const char* q = utf8; *q; q++)
			if (static_cast<unsigned char>(*q) >= 0x20) _chatEdit += *q;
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

// ---------------------------------------------------------------- Conquer the World (ctw_win.hpp)

void FrontEnd::showCtw() {
	CtwSession* s = host ? host->frontEndCtwSession() : nullptr;
	if (!s) {
		showError("Conquer the World could not be loaded from this install.");
		return;
	}
	_ctwWin = std::make_unique<CtwWin>();
	if (!_ctwWin->init(*this, _ui, *s)) {
		_ctwWin.reset();
		showError("The campaign's map could not be read.");
		return;
	}
	_ctwWin->onClose = [this]() { _ctwClose = true; };  // tick closes it: the call comes from inside the window
	_ctwWin->onBattle = [this]() {
		if (host) host->frontEndCtwBattle();
	};
	if (_screen != Screen(kCtwScreen) && _pageTag != "") _listPage = _pageTag, _listButton = "ctw";
	_popup = Popup{};
	_screen = Screen(kCtwScreen);
}

void FrontEnd::tick() {
	if (netSearch()) _netWin->tick();
	// Update check (updater.hpp): started with the first menu frame, offered on the main menu once it answers.
	updater::start_check();
	std::string installError;
	const updater::Install ist = updater::install_state(&installError);
	if (ist == updater::Install::Ready && !_updateQuit) {  // the script waits for the app to quit, then installs
		_updateQuit = true;
		if (host) host->frontEndQuit();
		return;
	}
	if (ist == updater::Install::Failed && !_updateFailShown) {
		_updateFailShown = true;
		setBusy(nullptr);
		showError(installError);
	}
	if (_screen == kMain && !_popup.open && !_updateOffered) {
		updater::Release r;
		if (updater::take_newer(r)) {
			_updateOffered = true;
			const std::string text =
			    ron::current_language() == ron::Language::French
			        ? "Une nouvelle version d'OpenRiseOfNations est disponible : " + r.version + " (vous avez " +
			              updater::current_version() + ").\n\nL'installer maintenant ?"
			        : "A new version of OpenRiseOfNations is available: " + r.version + " (you have " + updater::current_version() +
			              ").\n\nInstall it now?";
			const bool fr = ron::current_language() == ron::Language::French;
			openDialog(text, {fr ? "Installer" : "Install", fr ? "Plus tard" : "Later", fr ? "Ignorer cette version" : "Skip this version"},
			           [this, r](int b, const std::string&) {
				           if (b == 0) installUpdate(r);
				           else if (b == 2) updater::skip(r.version);
			           });
		}
	}
	if (_scriptClose) {
		_scriptClose = false;
		_scriptEd.reset();
		if (win) win->text_input(false);
		_listPage = "OPTIONS", _listButton = "script_ide";
		backToPage();
		return;
	}
	if (_ctwClose) {
		_ctwClose = false;
		_ctwWin.reset();
		_listPage = "SOLO", _listButton = "ctw";
		backToPage();
		return;
	}
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) _ctwWin->tick();
}

// ---------------------------------------------------------------- credits (credits.xml CREDITSWIN)

// Learn to Play: TopMenu::check_result returns GAME_TUTORIAL, and the game opens TutorialWin on scenario/tutorial.xml.
void FrontEnd::openTutorialWin() {
	_tutWin = std::make_unique<TutorialWin>();
	auto loc = [this](uint32_t off, const std::string& fb) { return locString(off, fb); };
	if (!_tutWin->init(*_files, _ui, _iface->find("TUTORIALWIN"), loc)) {
		_tutWin.reset();
		return;
	}
	_tutWin->translate = [this](const std::string& s) { return tr(s); };
	_tutWin->onSound = [this](const char* key) {
		const std::string f = soundFile(key);
		if (_audio && !f.empty()) _audio->play_effect(f);
	};
	_tutWin->onCancel = [this]() { backToPage(); };
	_tutWin->onStart = [this](const std::string& path) {
		if (host) host->frontEndPlay(path, -1);
	};
}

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

void FrontEnd::openSetup(bool multi, const std::vector<std::string>& headers, std::vector<SetupRow> rows,
                         std::function<void(bool)> done) {
	// Back returns where the setup was opened from: a list screen (Load Scenario, the Game Browser), else the TopMenu
	// page (SetupWin::exec returns to TopMenu).
	_setupReturn = _screen == kMain || _screen == kSetupScreen ? -1 : int(_screen);
	if (_setupReturn < 0 && !_pageTag.empty()) _listPage = _pageTag;
	const std::string page = _pageTag;
	showScreen("main");
	if (_setupToPage) loadPage(page, "solo");
	_screen = Screen(kSetupScreen);
	_setupMulti = multi;
	_setupHeaders = headers;
	_setupRows = std::move(rows);
	for (SetupRow& r : _setupRows) r.sel.resize(r.cells.size(), 0);
	_setupInitial = _setupRows;
	_setupDrop = {-1, -1};
	// Test hook (snapshots): RON_SETUP_DROP="row,cell" opens that combo's list.
	if (const char* d = std::getenv("RON_SETUP_DROP")) {
		int r = -1, c = -1;
		if (std::sscanf(d, "%d,%d", &r, &c) == 2 && r >= 0 && size_t(r) < _setupRows.size() && c >= 0 &&
		    size_t(c) < _setupRows[size_t(r)].cells.size())
			_setupDrop = {r, c};
	}
	_setupDone = std::move(done);
	_lobbyOn = false;
	_lobby = SetupLobby{};
	_chatEdit.clear();
}

void FrontEnd::setSetupLobby(SetupLobby l) {
	_lobby = std::move(l);
	_lobbyOn = true;
	_chatEdit.clear();
	if (win) win->text_input(true);  // the chat line
}

void FrontEnd::updateSetupLobby(std::vector<SetupRow> rows, const SetupLobby& st) {
	_setupRows = std::move(rows);
	for (SetupRow& r : _setupRows) r.sel.resize(r.cells.size(), 0);
	_lobby.lines = st.lines, _lobby.ready = st.ready, _lobby.mine = st.mine, _lobby.human = st.human;
	_lobby.canStart = st.canStart, _lobby.isHost = st.isHost;
	if (_setupDrop.first >= 0 && (size_t(_setupDrop.first) >= _setupRows.size() ||
	                              !_setupRows[size_t(_setupDrop.first)].cell_on(size_t(_setupDrop.second))))
		_setupDrop = {-1, -1};
}

std::string FrontEnd::locString(uint32_t offset, const std::string& fallback) const {
	const std::string s = _str ? _str->translated_at_offset(offset) : std::string();
	return s.empty() ? fallback : s;
}

// A cell's next / previous choice (right click, the arrow keys of the original's combo), skipping hidden entries.
void FrontEnd::stepSetupCell(int row, int cell, int d) {
	SetupRow& r = _setupRows[size_t(row)];
	const int n = int(r.cells[size_t(cell)].size());
	if (n == 0 || !r.cell_on(size_t(cell))) return;
	int s = r.sel[size_t(cell)];
	for (int k = 0; k < n; k++) {
		s = (s + d + n) % n;
		if (cell != 0 || r.item_hidden.empty() || !r.item_hidden[size_t(s)]) break;
	}
	if (_lobbyOn) {  // the host decides
		if (_lobby.edit) _lobby.edit(row, cell, s);
		return;
	}
	r.sel[size_t(cell)] = s;
	setup_screen::changed(_setupRows, size_t(row));
}

void FrontEnd::mouseDownRight(Pt p) {
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) {
		const Pt c = canvas(p);
		_ctwWin->mouseDown(int(c.x) + _ox, int(c.y) + _oy, true);
		return;
	}
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		const Pt c = canvas(p);
		_opts->mouseDown(int(c.x) + _ox, int(c.y) + _oy, true);
		return;
	}
	if (_screen != kSetupScreen || _popup.open) return;
	_setupDrop = {-1, -1};
	const int h = hit(canvas(p));
	if (h < kSetupCell || h >= kSetupCell + 1000) return;
	stepSetupCell((h - kSetupCell) / 8, (h - kSetupCell) % 8, -1);
	click();
}

// ---------------------------------------------------------------- the game setup screen (setupwin.xml, SetupWin)
// SETUPWIN at the 1024 x 768 canvas: the players window (PLAYERSWINSOLO, or PLAYERSWINMP in a LAN game) on the left,
// RULESWIN on the right with CUSTOMWIN inside it. Every element's rect comes from the file (iface_layout_resized =
// GraphicWinXML::resize_elements); the rules combos that show are stacked from first_major_rule (RULESWIN) and
// first_minor_rule (CUSTOMWIN), one row step (second_* - first_*) apart, as SetupWin::update_interface moves them.
namespace {
const uint32_t kSwatch[9] = {0xFFFF0000, 0xFF2252FF, 0xFFFF00FF, 0xFF00D000, 0xFFFFFF00, 0xFF00FFFF, 0xFFFFFFFF, 0xFFFF6900, 0xFF808080};
constexpr int kSetupDropItem = 6000, kSetupReset = 5998;

const IfaceRect* laidRect(const std::vector<ron::IfaceLaidOut>& v, const char* tag, const std::string& name) {
	for (const ron::IfaceLaidOut& l : v)
		if (ron::iface_tag_is(*l.el, tag) && ron::iface_attr(*l.el, "name") == name) return &l.rect;
	return nullptr;
}
// The combos' stacking order: SetupWin::update_interface swaps 0x36 (Game Rules) and 0x3f (Cannon Time).
int stackKey(int n) { return n == 6 ? 15 : n == 15 ? 6 : n; }
}  // namespace

// ---------------------------------------------------------------- LoadWin (Load Scenario / Load Saved Game)

namespace {
std::filesystem::path lwPath(const std::string& s) {
#if defined(_WIN32)
	return std::filesystem::u8path(s);
#else
	return std::filesystem::path(s);
#endif
}
std::string lwUtf8(const std::filesystem::path& p) {
#if defined(_WIN32)
	const auto s = p.u8string();
	return std::string(s.begin(), s.end());
#else
	return p.string();
#endif
}
std::string lwLower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}
const uint32_t kWashGreen = 0xFF93CF84;  // basecolors WASH_GREEN
}  // namespace

int FrontEnd::rowH() const { return loadWin() ? 20 : kRowH; }

// LoadWin::fill_listbox: the folder's sub-folders (id 0, found order) and its files of the window's extension (name
// without the extension), the folders first (sort_by_id), the files by name (sort_by_left); saves newest first. ".."
// shows as the parent folder entry; it stops at the top folder here (the install, or the saves folder).
void FrontEnd::fillLoadWin() {
	namespace fs = std::filesystem;
	_entries.clear();
	_entryKind.clear();
	_sel = -1, _top0 = 0;
	const std::string ext = _lwRecorded ? ".rcx" : _screen == fe::kLoad ? ".ronsave" : ".scx";
	const fs::path dir = lwPath(_lwDir);
	std::error_code ec;
	// The editor's saves (and the Load Scenario list's): "My Scenarios" in the user folder, shown as a folder of
	// the scenario list's top; its ".." goes back there.
	const fs::path mine = lwPath(savegame::user_folder("Scenarios"));
	const bool scenarioList = !_lwRecorded && _screen != fe::kLoad;
	const fs::path custom = fs::path(lwPath(_dir)) / "scenario" / "Custom";
	if (scenarioList && fs::equivalent(dir, mine, ec)) {
		_entries.push_back({"..", "", lwUtf8(custom)});
		_entryKind.push_back(2);
	} else if (fs::equivalent(dir, lwPath(_lwRoot), ec) == false) {
		_entries.push_back({"..", "", lwUtf8(dir.parent_path())});
		_entryKind.push_back(2);
	}
	if (scenarioList && fs::equivalent(dir, custom, ec) && fs::is_directory(mine, ec)) {
		_entries.push_back({ron::current_language() == ron::Language::French ? "Mes scénarios" : "My Scenarios", "", lwUtf8(mine)});
		_entryKind.push_back(1);
	}
	struct F {
		std::string name, path;
		fs::file_time_type t;
	};
	std::vector<F> dirs, files;
	for (const fs::directory_entry& d : fs::directory_iterator(dir, ec)) {
		const std::string name = lwUtf8(d.path().filename());
		if (name.empty() || name[0] == '.') continue;
		std::error_code e2;
		if (d.is_directory(e2)) dirs.push_back({name, lwUtf8(d.path()), {}});
		else if (lwLower(lwUtf8(d.path().extension())) == ext) files.push_back({lwUtf8(d.path().stem()), lwUtf8(d.path()), d.last_write_time(e2)});
	}
	auto byName = [](const F& a, const F& b) { return lwLower(a.name) < lwLower(b.name); };
	std::sort(dirs.begin(), dirs.end(), byName);
	if (_screen == fe::kLoad) std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return a.t > b.t; });
	else std::sort(files.begin(), files.end(), byName);
	for (const F& f : dirs) _entries.push_back({f.name, "", f.path}), _entryKind.push_back(1);
	for (const F& f : files) _entries.push_back({f.name, "", f.path}), _entryKind.push_back(0);
}

// TopMenu "solo_recorded" / "mp_recorded": RecordGame::init_playback -> select_file, LoadWin::load with the title
// "Load Recorded Game" (loc 0xf154), the record folder (+ "\\Multi" for multiplayer) and the extension "rcx".
void FrontEnd::showRecorded(bool multi) {
	const std::string page = _pageTag;
	showScreen(kScreenNames[fe::kLoad]);
	_listPage = page.empty() ? (multi ? "MULTI" : "SOLO") : page, _listButton = multi ? "mp_recorded" : "solo_recorded";
	_lwRecorded = multi ? 2 : 1;
	_lwRoot = _lwDir = savegame::records_folder(multi);
	fillLoadWin();
}

// TopMenu "editor": ScenarioEditor::load_map: the Load Scenario window (title "Scenario Editor"), the chosen
// scenario opens in the editor instead of the setup screen.
void FrontEnd::showEditorLoad() {
	const std::string page = _pageTag;
	showScreen(kScreenNames[kScenarios]);
	_listPage = page.empty() ? "OPTIONS" : page, _listButton = "editor";
	_lwEditor = true;
	fillLoadWin();
}

// LoadWin::on_key_click(Enter): a folder opens in the list, a file loads (a scenario goes to the setup screen).
void FrontEnd::loadWinOpen() {
	if (_sel < 0 || size_t(_sel) >= _entries.size()) return;
	click();
	const launcher::Entry e = _entries[size_t(_sel)];
	if (_entryKind[size_t(_sel)] != 0) {
		_lwDir = e.path;
		fillLoadWin();
		return;
	}
	if (!host) return;
	if (_lwRecorded) {
		host->frontEndReturnTo(_lwRecorded == 2 ? "mp_recorded" : "recorded");
		host->frontEndPlayback(e.path);
		return;
	}
	if (_screen == fe::kLoad) {
		host->frontEndLoad(e.path);
		return;
	}
	if (_lwEditor) {
		host->frontEndReturnTo("editor");
		host->frontEndEditor(e.path);
		return;
	}
	std::error_code ec;
	const std::string rel = lwUtf8(std::filesystem::relative(lwPath(e.path), lwPath(_dir), ec).generic_string());
	host->frontEndPlay(ec || rel.empty() ? e.path : rel, _difficulty);
}

// LoadWin::on_key_click(Delete): the selected file, after a confirmation.
void FrontEnd::loadWinDelete() {
	if (_sel < 0 || size_t(_sel) >= _entries.size() || _entryKind[size_t(_sel)] != 0) return;
	click();
	const launcher::Entry e = _entries[size_t(_sel)];
	const bool fr = ron::current_language() == ron::Language::French;
	openDialog((fr ? "Supprimer " : "Delete ") + e.title + " ?", {tr("Yes"), tr("No")}, [this, e](int b, const std::string&) {
		if (b != 0) return;
		std::error_code ec;
		std::filesystem::remove(lwPath(e.path), ec);
		const int keep = _top0;
		fillLoadWin();
		_top0 = std::clamp(keep, 0, std::max(0, int(_entries.size()) - visibleRows()));
	});
}

// LoadWin::on_redraw: the ribbon and its title (font 18), the dark wash, IFACEBORDER border, the button bar; the
// list (LoadWin::on_listbox_entry_redraw), the edit box, the buttons (LoadWin::on_button_redraw).
void FrontEnd::drawLoadWin(const Layout& L) {
	auto U = [&](const IfaceRect& r) { return r.offset(_ox, _oy); };
	const ron::XmlElement* w = _loadWinXml;
	auto piece = [&](const char* name) { return w ? ron::iface_find_piece(*w, name) : IfacePiece{}; };
	_ui.next_window();
	const IfaceRect M = U(L.lw_main);
	_ui.fill(float(M.l), float(M.t), float(M.w()), float(M.h()), argb(100, 0, 0, 0), UiType::ColorBlend);
	_ui.next_layer();
	if (w) _ui.border(ron::iface_find_border(*w, "border"), U(L.lw_border));
	_ui.next_layer();
	_ui.expander(piece("button_border_left"), piece("button_border_mid"), piece("button_border_right"), U(L.button_border));
	_ui.next_layer();
	_ui.expander(piece("ribbon_left"), piece("ribbon_mid"), piece("ribbon_right"), U(L.ribbon));
	_ui.next_layer();
	const std::string title = _lwEditor                ? tr("Scenario Editor")
	                          : _lwRecorded              ? locString(0xf154, "Load Recorded Game")
	                          : _screen == fe::kLoad ? locString(62000, "Load Saved Game")
	                                                 : locString(0xf578, "Load Scenario");
	_ui.text_centered(_ui.font(18, -1), title, U(L.ribbon_text), kWhite, kBlack);
	_ui.next_layer();

	// The file list.
	const int n = int(_entries.size()), rh = rowH();
	const int rowW = n > L.rows ? L.scroll.l - L.list.l : L.list.w();
	const std::string here = lwUtf8(lwPath(_lwDir).filename());
	for (int r = 0; r < L.rows && _top0 + r < n; r++) {
		const int i = _top0 + r, kind = _entryKind[size_t(i)];
		const IfaceRect R = U(IfaceRect{L.list.l, L.list.l + rowW, L.list.t + r * rh, L.list.t + (r + 1) * rh});
		const bool sel = i == _sel;
		if (sel) _ui.fill(float(R.l), float(R.t), float(R.w()), float(R.h()), kind ? kWhite : kWashGreen, UiType::ColorBlend);
		_ui.next_layer();
		rg::UiRenderer::Markup m;
		m.font[0] = _ui.font(14, kind ? 1 : 0);
		m.color[0] = sel ? kBlack : kind ? kWhite : kWashGreen;
		m.shadow = sel ? 0 : kBlack;
		m.icons = &_icons;
		const launcher::Entry& e = _entries[size_t(i)];
		const std::string text = kind == 2 ? "#ICON82 " + here : kind == 1 ? "#ICON83 " + e.title : e.title;
		const ron::FontMetrics* fm = _ui.font_metrics(m.font[0]);
		_ui.markup(m, text, float(R.l + 3), float(R.t + (rh - (fm ? fm->font_height : 14)) / 2));
		_ui.next_layer();
	}
	if (n > L.rows) {
		const IfaceRect s = U(L.scroll), u = U(L.up), d = U(L.down);
		if (_scrollBack[0].valid()) _ui.vexpander(_scrollBack[0], _scrollBack[1], _scrollBack[2], s);
		_ui.next_layer();
		if (_scrollSlider[0].valid()) _ui.vexpander(_scrollSlider[0], _scrollSlider[1], _scrollSlider[2], U(L.thumb));
		_ui.add(_scrollUp, float(u.l), float(u.t));
		_ui.add(_scrollDown, float(d.l), float(d.t));
		_ui.next_layer();
	}
	// The edit box: the selected entry (LoadWin::on_listbox_selected).
	const IfaceRect E = U(L.edit);
	_ui.fill(float(E.l), float(E.t), float(E.w()), float(E.h()), argb(255, 0, 0, 0), UiType::ColorBlend);
	_ui.next_layer();
	const std::string edit = _sel >= 0 && size_t(_sel) < _entries.size() && _entryKind[size_t(_sel)] != 2 ? _entries[size_t(_sel)].title : "";
	const int fe14 = _ui.font(14, -1);
	const ron::FontMetrics* em = _ui.font_metrics(fe14);
	_ui.text(fe14, edit, float(E.l + 4), float(E.t + (E.h() - (em ? em->font_height : 14)) / 2), kWhite);
	_ui.next_layer();

	// The buttons: large_button_* (ALPHAHIGHLIGHT, grey 0x80 / 0x8c focus / 0xa0 hot; the third row and the label 2
	// pixels down-right when pressed or disabled), the label in font 16. Load and Delete need an entry.
	const bool any = _sel >= 0 && size_t(_sel) < _entries.size();
	const bool canDel = any && _entryKind[size_t(_sel)] == 0;
	auto button = [&](const IfaceRect& r, int id, const std::string& label, bool enabled) {
		IfacePiece p[3] = {piece("large_button_left"), piece("large_button_mid"), piece("large_button_right")};
		const bool down = !enabled || _pressed == id;
		if (down)
			for (IfacePiece& q : p) q.top += 2 * q.height + 2;
		const int g = _hover == id || _pressed == id ? 0xa0 : 0x80;
		const IfaceRect B = U(r);
		_ui.expander(p[0], p[1], p[2], B, argb(255, g, g, g), UiType::AlphaHighlight);
		_ui.next_layer();
		_ui.text_centered(_ui.font(16, -1), label, down ? B.offset(2, 2) : B, enabled ? kWhite : rgb(150, 150, 150));
		_ui.next_layer();
	};
	button(L.play, kPlay, tr("Load"), any);
	button(L.del, kDelete, tr("Delete"), canDel);
	button(L.back, kBack, tr("Back"), true);
}

void FrontEnd::layoutSetup() {
	SetupGeo& G = _setupGeo;
	G = SetupGeo{};
	G.cells.assign(_setupRows.size(), {});
	G.ready.assign(_setupRows.size(), {});
	G.chatRecv = G.chatSend = G.send = {};
	if (!_setupXml) return;
	const ron::XmlElement* sw = _setupXml->find("SETUPWIN");
	G.pw = _setupXml->find(_setupMulti ? "PLAYERSWINMP" : "PLAYERSWINSOLO");
	G.rw = _setupXml->find("RULESWIN");
	const ron::XmlElement* cw = _setupXml->find("CUSTOMWIN");
	if (!sw || !G.pw || !G.rw || !cw) return;
	G.players = ron::resolve_iface_rect(*G.pw, kW, kH);
	G.rules = ron::resolve_iface_rect(*G.rw, kW, kH);
	G.custom = ron::resolve_iface_rect(*cw, G.rules.w(), G.rules.h()).offset(G.rules.l, G.rules.t);  // a child of RULESWIN
	G.pk = ron::iface_layout_resized(*G.pw, G.players.w(), G.players.h());
	G.rk = ron::iface_layout_resized(*G.rw, G.rules.w(), G.rules.h());
	const std::vector<ron::IfaceLaidOut> ck = ron::iface_layout_resized(*cw, G.custom.w(), G.custom.h());
	const std::vector<ron::IfaceLaidOut> sk = ron::iface_layout_resized(*sw, kW, kH);
	auto P = [&](const IfaceRect& r) { return r.offset(G.players.l, G.players.t); };
	if (const IfaceRect* r = laidRect(sk, "IFACERECT", "ip_address")) G.ip = *r;
	if (const IfaceRect* r = laidRect(G.pk, "BUTTON", "start")) G.start = P(*r);
	if (const IfaceRect* r = laidRect(G.pk, "BUTTON", "cancel")) G.cancel = P(*r);
	if (const IfaceRect* r = laidRect(G.rk, "BUTTON", _setupMulti ? "reset" : "reset_solo")) G.reset = r->offset(G.rules.l, G.rules.t);
	if (_lobbyOn) {
		G.reset = {};  // the lobby's setup is the host's: no local reset
		if (const IfaceRect* r = laidRect(G.pk, "STRINGBOX", "chat_receive")) G.chatRecv = P(*r);
		if (const IfaceRect* r = laidRect(G.pk, "EDITBOX", "chat_send")) G.chatSend = P(*r);
		if (const IfaceRect* r = laidRect(G.pk, "BUTTON", "send")) G.send = P(*r);
	}
	const char* heads[5] = {"title_name", "title_nation", "title_who", "title_diff", "title_team"};
	for (int k = 0; k < 5; k++)
		if (const IfaceRect* r = laidRect(G.pk, "IFACERECT", heads[k])) G.heads[k] = P(*r);
	// Player rows: the window's player<i> / nation<i> / who<i> / diff<i> / team<i> combos; PLAYERSWINMP leaves its row
	// groups empty, so its cells are the column rects one row group (40 + 25 i) down.
	const char* combos[5] = {"player", "nation", "who", "diff", "team"};
	const char* cols[5] = {"player", "nation", "who", "handicap", "team"};
	int pi = 0;
	for (size_t row = 0; row < _setupRows.size(); row++) {
		const SetupRow& sr = _setupRows[row];
		if (sr.rule >= 0) continue;
		const int i = pi++;
		if (!sr.visible) continue;
		if (_lobbyOn)
			if (const IfaceRect* t = laidRect(G.pk, "IFACERECT", "ready")) G.ready[row] = P(t->offset(0, 40 + 25 * i));
		for (int k = 0; k < 5 && k < int(sr.cells.size()); k++) {
			IfaceRect rc{};
			if (const IfaceRect* r = laidRect(G.pk, "COMBOBOX", combos[k] + std::to_string(i))) rc = *r;
			else if (const IfaceRect* t = laidRect(G.pk, "IFACERECT", cols[k])) rc = t->offset(0, 40 + 25 * i);
			G.cells[row].push_back(P(rc));
		}
	}
	// Rules combos.
	IfaceRect m0{}, m1{}, c0{}, c1{};
	if (const IfaceRect* r = laidRect(G.rk, "IFACERECT", "first_major_rule")) m0 = r->offset(G.rules.l, G.rules.t);
	if (const IfaceRect* r = laidRect(G.rk, "IFACERECT", "second_major_rule")) m1 = r->offset(G.rules.l, G.rules.t);
	if (const IfaceRect* r = laidRect(ck, "IFACERECT", "first_minor_rule")) c0 = r->offset(G.custom.l, G.custom.t);
	if (const IfaceRect* r = laidRect(ck, "IFACERECT", "second_minor_rule")) c1 = r->offset(G.custom.l, G.custom.t);
	std::vector<size_t> order;
	for (size_t row = 0; row < _setupRows.size(); row++)
		if (_setupRows[row].rule >= 0 && _setupRows[row].visible) order.push_back(row);
	std::stable_sort(order.begin(), order.end(),
	                 [&](size_t a, size_t b) { return stackKey(_setupRows[a].rule) < stackKey(_setupRows[b].rule); });
	int nm = 0, nc = 0;
	for (size_t row : order) {
		const int n = _setupRows[row].rule;
		if (n == 3) {
			if (const IfaceRect* r = laidRect(G.pk, "COMBOBOX", "rules3")) G.cells[row] = {P(*r)};
		} else if (setup_screen::in_rules_win(n)) {
			G.cells[row] = {m0.offset(0, nm++ * (m1.t - m0.t))};
		} else if (setup_screen::in_custom_win(n)) {
			G.cells[row] = {c0.offset(0, nc++ * (c1.t - c0.t))};
		}
	}
}

void FrontEnd::drawSetup(const Layout& L) {
	(void)L;
	layoutSetup();
	const SetupGeo& G = _setupGeo;
	if (!G.pw) return;
	const ron::XmlElement& sw = *_setupXml->find("SETUPWIN");
	const int f12 = _ui.font(12, -1), fo = _ui.font(12, 1);
	const ron::FontMetrics* om = _ui.font_metrics(fo);
	const int oh = om ? om->font_height : 14;
	auto U = [&](const IfaceRect& r) { return r.offset(_ox, _oy); };
	auto fillRect = [&](const IfaceRect& r, uint32_t c) { _ui.fill(float(r.l), float(r.t), float(r.w()), float(r.h()), c, UiType::ColorBlend); };
	// GraphicWinXML::draw_basics(section): the <section>_back (or back) IFACECOLOR into its rect, IFACEBORDER main
	// around the window, IFACEBORDER <section> into IFACERECT <section>_border.
	auto basics = [&](const ron::XmlElement& w, const IfaceRect& W, const std::vector<ron::IfaceLaidOut>& kids, const std::string& sec) {
		std::string bn = sec.empty() ? "back" : sec + "_back";
		if (!ron::iface_child(w, "IFACECOLOR", bn)) bn = "back";
		if (const ron::XmlElement* c = ron::iface_child(w, "IFACECOLOR", bn)) {
			const IfaceRect* r = laidRect(kids, "IFACERECT", bn);
			fillRect(U(r ? r->offset(W.l, W.t) : W), ron::iface_color(*c));
			_ui.next_layer();
		}
		if (ron::iface_child(w, "IFACEBORDER", "main")) {
			_ui.border(ron::iface_find_border(w, "main"), U(W));
			_ui.next_layer();
		}
		if (!sec.empty() && ron::iface_child(w, "IFACEBORDER", sec)) {
			if (const IfaceRect* r = laidRect(kids, "IFACERECT", sec + "_border")) _ui.border(ron::iface_find_border(w, sec), U(r->offset(W.l, W.t)));
			_ui.next_layer();
		}
	};
	auto divider = [&](const ron::XmlElement& w, const IfaceRect& W, const std::vector<ron::IfaceLaidOut>& kids, const char* name) {
		const ron::XmlElement* t = ron::iface_child(w, "IFACETEX", name);
		const IfaceRect* r = laidRect(kids, "IFACERECT", name);
		if (!t) return;
		const IfacePiece p = ron::iface_find_piece(w, ron::iface_attr(*t, "ref"));
		if (!p.valid() || !r) return;
		const IfaceRect D = U(r->offset(W.l, W.t));
		_ui.add(p, float(D.l), float(D.t), float(D.w()), float(D.h()));
	};
	// The players window: SetupWinPlayers::on_redraw.
	_ui.next_window();
	const ron::XmlElement& pw = *G.pw;
	basics(pw, G.players, G.pk, "");
	basics(pw, G.players, G.pk, _setupMulti ? "multi" : "solo");
	if (_setupMulti) {
		for (const char* d : {"misc_tile1", "misc_tile2"})
			if (ron::iface_child(pw, "IFACETEX", d)) divider(pw, G.players, G.pk, d);
		_ui.next_layer();
	}
	// The bronze frame of the Start / Back bar (STRETCHSPRITE misc).
	if (const ron::XmlElement* ss = ron::iface_child(pw, "STRETCHSPRITE", "misc")) {
		if (const ron::XmlElement* re = ss->child("IFACERECT")) {
			const IfaceRect r = U(ron::resolve_iface_rect(*re, G.players.w(), G.players.h()).offset(G.players.l, G.players.t));
			_ui.expander(ron::iface_find_piece(pw, "button_border_left"), ron::iface_find_piece(pw, "button_border_mid"),
			             ron::iface_find_piece(pw, "button_border_right"), r);
			_ui.next_layer();
		}
	}
	for (int k = 0; k < 5 && k < int(_setupHeaders.size()); k++)
		if (G.heads[k].w() > 0) _ui.text_centered(f12, _setupHeaders[size_t(k)], U(G.heads[k]), kWhite);
	// The rules window: draw_basics, then the two dividers (SetupWinRules::on_redraw); CUSTOMWIN draws nothing.
	_ui.next_window();
	basics(*G.rw, G.rules, G.rk, "");
	divider(*G.rw, G.rules, G.rk, "misc_tile1");
	divider(*G.rw, G.rules, G.rk, "misc_tile2");
	// Combos: IFaceComboBox::on_redraw (combo_left / mid / right, the arrow; *_d when disabled) and
	// SetupWin::on_combo_redraw (the colour swatch, the title right-aligned 3 pixels left of the box).
	IfacePiece cp[2][4];
	const char* cn[4] = {"combo_left", "combo_mid", "combo_right", "combo_arrow"};
	for (int k = 0; k < 4; k++) cp[0][k] = ron::iface_find_piece(sw, cn[k]), cp[1][k] = ron::iface_find_piece(sw, std::string(cn[k]) + "_d");
	_ui.next_window();
	for (size_t row = 0; row < _setupRows.size(); row++) {
		const SetupRow& sr = _setupRows[row];
		for (size_t k = 0; k < G.cells[row].size() && k < sr.cells.size(); k++) {
			const IfaceRect D = U(G.cells[row][k]);
			if (D.w() <= 0) continue;
			const bool on = sr.cell_on(k);
			const IfacePiece* c = cp[on ? 0 : 1];
			const int aw = c[3].valid() ? c[3].width : 21;
			if (c[0].valid()) {
				_ui.expander(c[0], c[1], c[2], {D.l, D.r - aw + 2, D.t, D.b});
				_ui.add(c[3], float(D.r - aw), float(D.t), 0, float(D.h()));
			} else {
				fillRect(D, rgb(240, 240, 240));
			}
			_ui.next_layer();
			const int sel = sr.sel[k];
			const IfaceRect text{D.l + 6, D.r - aw - 2, D.t, D.b};
			if (int(k) == sr.swatch && sr.rule < 0) {
				// The middle of the combo: past combo_left, up to the arrow (local rect after the end pieces).
				const IfaceRect sq{D.l + (c[0].valid() ? c[0].width : 2), D.r - aw, D.t, D.b};
				// team_color (TEX_SETUP_BUTTONS 0,284) lies past the 256-pixel texture: fill the team colour instead.
				fillRect(sq, kSwatch[sel % 9]);
			} else if (!sr.cells[k].empty()) {
				std::string t = sr.cells[k][size_t(std::clamp(sel, 0, int(sr.cells[k].size()) - 1))];
				while (t.size() > 1 && _ui.text_width(fo, t) > text.w()) t.pop_back();
				const bool hot = _hover == kSetupCell + int(row) * 8 + int(k) && on;
				_ui.text(fo, t, float(text.l), float(D.t + (D.h() - oh) / 2), !on ? rgb(60, 60, 60) : hot ? rgb(53, 47, 132) : kBlack);
			}
			if (k == 0 && sr.rule >= 0 && !sr.label.empty()) {
				const int lw = _ui.text_width(fo, sr.label);
				_ui.text(fo, sr.label, float(D.l - 3 - lw), float(D.t + (D.h() - oh) / 2), kWhite);
			}
			_ui.next_layer();
		}
	}
	// Buttons.
	_ui.next_window();
	const bool canStart = !_lobbyOn || _lobby.canStart;
	if (G.start.w() > 0) menuButton_label_hot_enabled(G.start, tr("Start").c_str(), canStart && (_hover == kPlay || _pressed == kPlay), canStart);
	if (G.cancel.w() > 0) menuButton_label_hot_enabled(G.cancel, tr("Back").c_str(), _hover == kBack || _pressed == kBack, true);
	if (G.reset.w() > 0)
		popupButton_label_state_font(G.reset, tr("Reset"), _pressed == kSetupReset ? 2 : _hover == kSetupReset ? 1 : 0, f12);
	// The LAN lobby: SetupWinPlayers' Ready checks (check_on / check_off, the human slots), the chat history
	// (chat_receive, font 12, the last lines that fit), the chat line (chat_send) and Send (its tex, row by state).
	if (_lobbyOn) {
		const IfacePiece on = ron::iface_find_piece(sw, "check_on"), off = ron::iface_find_piece(sw, "check_off");
		for (size_t r = 0; r < G.ready.size(); r++) {
			if (G.ready[r].w() <= 0 || r >= _lobby.human.size() || !_lobby.human[r]) continue;
			const bool rd = r < _lobby.ready.size() && _lobby.ready[r];
			const IfacePiece& p = rd ? on : off;
			const IfaceRect D = U(G.ready[r]);
			if (p.valid()) _ui.add(p, float(D.l), float(D.t), float(std::min(D.w(), p.width)), float(std::min(D.h(), p.height)));
			else fillRect(D, rd ? rgb(60, 200, 60) : rgb(90, 90, 90));
		}
		_ui.next_layer();
		const int fc = _ui.font(12, 0);
		const ron::FontMetrics* cm = _ui.font_metrics(fc);
		const int lh = cm ? cm->line_height : 14;
		if (G.chatRecv.w() > 0) {
			std::vector<std::string> lines;
			for (const std::string& l : _lobby.lines)
				for (const std::string& w : wrap_text(_ui, fc, l, G.chatRecv.w() - 8)) lines.push_back(w);
			const int fit = std::max(1, G.chatRecv.h() / std::max(1, lh));
			const size_t first = lines.size() > size_t(fit) ? lines.size() - size_t(fit) : 0;
			const IfaceRect C = U(G.chatRecv);
			for (size_t i = first; i < lines.size(); i++)
				_ui.text(fc, lines[i], float(C.l + 4), float(C.t + int(i - first) * lh), kWhite);
			_ui.next_layer();
		}
		if (G.chatSend.w() > 0) {
			const IfaceRect E = U(G.chatSend);
			fillRect(E, argb(160, 0, 0, 0));
			_ui.frame(float(E.l), float(E.t), float(E.w()), float(E.h()), rgb(150, 150, 150));
			_ui.next_layer();
			std::string t = _chatEdit + "_";
			while (t.size() > 1 && _ui.text_width(fc, t) > E.w() - 10) t.erase(0, 1);
			const int fh = cm ? cm->font_height : 12;
			_ui.text(fc, t, float(E.l + 5), float(E.t + (E.h() - fh) / 2), kWhite);
			_ui.next_layer();
		}
		if (G.send.w() > 0) {
			const ron::XmlElement* sb = ron::iface_child(pw, "BUTTON", "send");
			IfacePiece tex = sb ? ron::iface_find_piece(*sb, "tex") : IfacePiece{};
			const int state = _pressed == kSetupSend ? 2 : _hover == kSetupSend ? 0 : 1;
			const IfaceRect B = U(G.send);
			if (tex.valid()) {
				tex.top += (tex.height + 1) * state;
				_ui.add(tex, float(B.l), float(B.t), float(B.w()), float(B.h()));
			} else {
				fillRect(B, rgb(40, 50, 120));
			}
			_ui.next_layer();
			_ui.text_centered(_ui.font(14, -1), tr("Send"), state == 2 ? B.offset(2, 2) : B, kWhite);
			_ui.next_layer();
		}
	}
	// SetupWin::draw_ip_address (LAN): "My IP Address: " and the local addresses, font 12 at ip_address.
	if (_setupMulti && G.ip.w() > 0) {
		std::string ips;
		for (const std::string& ip : ron::net::Lan::local_addresses()) ips += (ips.empty() ? "" : ", ") + ip;
		if (!ips.empty()) _ui.text(_ui.font(12, 0), locString(0x103d8, "My IP Address: ") + ips, float(G.ip.l + _ox), float(G.ip.t + _oy), kWhite);
	}
	// The open list of a combo (ComboBox pulldown).
	if (_setupDrop.first >= 0) {
		const SetupRow& sr = _setupRows[size_t(_setupDrop.first)];
		const size_t k = size_t(_setupDrop.second);
		const std::vector<IfaceRect> items = setupDropItems();
		if (!items.empty()) {
			_ui.next_window();
			IfaceRect box{items.front().l - 2, items.front().r + 2, items.front().t - 2, items.back().b + 2};
			fillRect(U(box), rgb(0, 0, 0));
			_ui.next_layer();
			fillRect(U({box.l + 1, box.r - 1, box.t + 1, box.b - 1}), rgb(244, 244, 240));
			_ui.next_layer();
			for (size_t i = 0; i < items.size(); i++) {
				const int it = setupDropItem(i);
				if (it < 0) continue;
				const IfaceRect I = U(items[i]);
				const bool hot = _hover == kSetupDropItem + it || (_hover < kSetupDropItem && it == sr.sel[k]);
				if (hot) fillRect(I, rgb(53, 47, 132));
				_ui.next_layer();
				if (int(k) == sr.swatch && sr.rule < 0) {
					fillRect({I.l + 3, I.r - 3, I.t + 2, I.b - 2}, kSwatch[it % 9]);
				} else {
					_ui.text(fo, sr.cells[k][size_t(it)], float(I.l + 4), float(I.t + (I.h() - oh) / 2), hot ? kWhite : kBlack);
				}
				_ui.next_layer();
			}
		}
	}
}

// The open list's entries (visible items of the cell), one per rect, under the box (above it near the bottom).
int FrontEnd::setupDropItem(size_t i) const {
	if (_setupDrop.first < 0) return -1;
	const SetupRow& sr = _setupRows[size_t(_setupDrop.first)];
	const size_t k = size_t(_setupDrop.second);
	size_t n = 0;
	for (size_t it = 0; it < sr.cells[k].size(); it++) {
		if (k == 0 && it < sr.item_hidden.size() && sr.item_hidden[it]) continue;
		if (n++ == i) return int(it);
	}
	return -1;
}

std::vector<FrontEnd::IfaceRect> FrontEnd::setupDropItems() const {
	std::vector<IfaceRect> out;
	if (_setupDrop.first < 0 || size_t(_setupDrop.first) >= _setupGeo.cells.size()) return out;
	const std::vector<IfaceRect>& cells = _setupGeo.cells[size_t(_setupDrop.first)];
	if (size_t(_setupDrop.second) >= cells.size()) return out;
	const IfaceRect box = cells[size_t(_setupDrop.second)];
	int n = 0;
	while (setupDropItem(size_t(n)) >= 0) n++;
	const int ih = 17;
	int top = box.b + 2;
	if (top + n * ih + 4 > kH) top = std::max(2, box.t - 2 - n * ih);
	for (int i = 0; i < n; i++) out.push_back({box.l + 2, box.r - 2, top + i * ih, top + (i + 1) * ih});
	return out;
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
	if (_aboutOpen && !_popup.open) {
		if (_aboutClose.contains(x, y)) return kAboutClose;
		if (_aboutCredits.contains(x, y)) return kAboutCredits;
		return kNone;
	}
	if (_popup.open) {
		for (size_t i = 0; i < _popup.rects.size(); i++) {
			if (_popup.rects[i].contains(x, y)) return kPopupBtn + int(i);
		}
		return kNone;
	}
	if (int(_screen) == kOptionsScreen) return hitOptions(x, y);
	if (int(_screen) == kCreditsScreen) return kBack;
	if (int(_screen) == kCtwScreen) return kNone;
	if (_screen == kSetupScreen) {
		layoutSetup();
		const SetupGeo& G = _setupGeo;
		if (_setupDrop.first >= 0) {
			const std::vector<IfaceRect> items = setupDropItems();
			for (size_t i = 0; i < items.size(); i++)
				if (items[i].contains(x, y)) return kSetupDropItem + setupDropItem(i);
		}
		if (G.start.contains(x, y)) return kPlay;
		if (G.cancel.contains(x, y)) return kBack;
		if (G.reset.contains(x, y)) return kSetupReset;
		if (_lobbyOn) {
			if (G.send.contains(x, y)) return kSetupSend;
			for (size_t r = 0; r < G.ready.size() && r < _lobby.mine.size(); r++)
				if (_lobby.mine[r] && !_lobby.isHost && G.ready[r].contains(x, y)) return kSetupReady + int(r);
		}
		for (size_t r = 0; r < G.cells.size(); r++) {
			for (size_t k = 0; k < G.cells[r].size(); k++)
				if (G.cells[r][k].contains(x, y) && _setupRows[r].cell_on(k)) return kSetupCell + int(r) * 8 + int(k);
		}
		return kNone;
	}
	if (_screen == kMain) {
		for (int i = 0; i < int(_menu.size()); i++) {
			if (L.buttons[size_t(i)].contains(x, y) && _menu[size_t(i)].enabled) return kMainBtn + i;
		}
		if (L.change.contains(x, y)) return kChange;
		if (L.update.contains(x, y)) return kUpdate;
		return kNone;
	}
	if (L.back.contains(x, y)) return kBack;
	if (L.play.contains(x, y)) return kPlay;
	if (loadWin() && L.del.contains(x, y)) return kDelete;
	if (_screen != kTutorials && !loadWin()) {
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
		const int i = _top0 + (y - L.list.t) / rowH();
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
	if (scriptEd() && !_popup.open) {
		_scriptEd->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) {
		_ctwWin->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (tutorialWin() && !_popup.open) {
		_tutWin->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (skillWin() && !_popup.open) {
		_skillWin->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (workshopWin() && !_popup.open) {
		_workshop->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (netSearch() && !_popup.open) {
		_netWin->mouseMoved(int(_mouse.x), int(_mouse.y));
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
	if (scriptEd() && !_popup.open) {
		_scriptEd->mouseDown(int(_mouse.x) + _ox, int(_mouse.y) + _oy, int(clicks));
		return;
	}
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		_opts->mouseDown(int(_mouse.x) + _ox, int(_mouse.y) + _oy, false);
		return;
	}
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) {
		_ctwWin->mouseDown(int(_mouse.x) + _ox, int(_mouse.y) + _oy, false);
		return;
	}
	if (tutorialWin() && !_popup.open) {
		_tutWin->mouseDown(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (skillWin() && !_popup.open) {
		_skillWin->mouseDown(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (workshopWin() && !_popup.open) {
		_workshop->mouseDown(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (netSearch() && !_popup.open) {
		_netWin->mouseDown(int(_mouse.x), int(_mouse.y), int(clicks));
		return;
	}
	const int h = hit(_mouse);
	if (_dropOpen && !(h >= kDropItem && h < kDropItem + 6) && h != kDrop) {
		_dropOpen = false;
		return;
	}
	_pressed = h;
	// The setup screen's ids (kSetupCell 1000+, list items 6000+) are above kRow too: they are pressed, then
	// activated on release like buttons, never taken for a list row.
	if (_screen == kSetupScreen) return;
	if (h >= kRow) {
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
	if (scriptEd() && !_popup.open) {
		_scriptEd->mouseDragged(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (tutorialWin() && !_popup.open) {
		_tutWin->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (skillWin() && !_popup.open) {
		_skillWin->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (workshopWin() && !_popup.open) {
		_workshop->mouseMoved(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) {
		_ctwWin->mouseMoved(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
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
	if (scriptEd() && !_popup.open) {
		_scriptEd->mouseUp(int(_mouse.x) + _ox, int(_mouse.y) + _oy);
		return;
	}
	if (int(_screen) == kCtwScreen && _ctwWin && !_popup.open) return;
	if (tutorialWin() && !_popup.open) {
		_tutWin->mouseUp(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (skillWin() && !_popup.open) {
		_skillWin->mouseUp(int(_mouse.x), int(_mouse.y));
		return;
	}
	if (workshopWin() && !_popup.open) {
		_workshop->mouseUp(int(_mouse.x), int(_mouse.y));
		afterWorkshop();
		return;
	}
	if (netSearch() && !_popup.open) {
		_netWin->mouseUp(int(_mouse.x), int(_mouse.y));
		return;
	}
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
	if (scriptEd() && !_popup.open) {
		_scriptEd->scroll(dy > 0 ? 1 : dy < 0 ? -1 : 0);
		return;
	}
	if (int(_screen) == kCtwScreen) {
		if (_ctwWin && !_popup.open) {
			const Pt c = canvas(p);
			_ctwWin->scroll(int(c.x) + _ox, int(c.y) + _oy, dy);
		}
		return;
	}
	if (int(_screen) == kOptionsScreen && _opts && !_popup.open) {
		const Pt c = canvas(p);
		_opts->scroll(int(c.x) + _ox, int(c.y) + _oy, dy);
		return;
	}
	if (workshopWin() && !_popup.open) {
		const Pt c = canvas(p);
		_workshop->scroll(int(c.x), int(c.y), dy);
		return;
	}
	if (skillWin() && !_popup.open) {
		_skillWin->scroll(dy > 0 ? 1 : dy < 0 ? -1 : 0);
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
	if (loadWin()) {
		loadWinOpen();
		return;
	}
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
	if (_aboutOpen && !_popup.open) {
		if (h == kAboutClose || h == kAboutCredits) {  // AboutBox::on_button_clicked
			click();
			_aboutOpen = false;
			if (h == kAboutCredits) showCredits();
		}
		return;
	}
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
		if (h >= kSetupDropItem) {  // an entry of the open list
			SetupRow& r = _setupRows[size_t(_setupDrop.first)];
			const int row = _setupDrop.first, cell = _setupDrop.second;
			_setupDrop = {-1, -1};
			if (_lobbyOn) {
				if (_lobby.edit) _lobby.edit(row, cell, h - kSetupDropItem);
			} else {
				r.sel[size_t(cell)] = h - kSetupDropItem;
				setup_screen::changed(_setupRows, size_t(row));
			}
			click();
		} else if (_setupDrop.first >= 0) {  // a click elsewhere closes the list
			_setupDrop = {-1, -1};
		} else if (h >= kSetupCell && h < kSetupCell + 1000) {
			const int row = (h - kSetupCell) / 8, k = (h - kSetupCell) % 8;
			if (_setupRows[size_t(row)].cells[size_t(k)].size() > 1) _setupDrop = {row, k};
			click();
		} else if (h == kSetupReset) {  // SetupWin reset_solo: the screen as it opened
			click();
			_setupRows = _setupInitial;
		} else if (h >= kSetupReady && h < kSetupReady + 900) {  // the local player's Ready check
			click();
			if (_lobby.toggleReady) _lobby.toggleReady();
		} else if (h == kSetupSend) {
			click();
			if (!_chatEdit.empty() && _lobby.chat) _lobby.chat(_chatEdit);
			_chatEdit.clear();
		} else if (h == kPlay && _lobbyOn) {
			// The host's Start, once every player is Ready; the screen stays until the game starts.
			if (_lobby.canStart && _lobby.start) {
				click();
				_lobby.start();
			}
		} else if (h == kBack || h == kPlay) {
			click();
			auto done = _setupDone;
			_setupDone = nullptr;
			if (_setupToPage || _setupReturn < 0) {
				_setupToPage = false;
				backToPage();
			} else {
				showScreen(kScreenNames[_setupReturn]);
			}
			if (done) done(h == kPlay);
		}
		return;
	}
	if (_screen == kMain && h >= kMainBtn && h < kMainBtn + int(_menu.size())) {
		click();
		menuAction(_menu[size_t(h - kMainBtn)].name);
		return;
	}
	if (h == kUpdate) {
		updater::Release r;
		if (updater::status(&r) == updater::Status::Newer && updater::install_state() == updater::Install::Idle) {
			click();
			installUpdate(r);
		}
	} else if (h == kChange) {
		click();
		if (host) host->frontEndChangeFolder();
	} else if (h == kBack) {
		click();
		backToPage();
	} else if (h == kPlay) {
		play();
	} else if (h == kDelete) {
		loadWinDelete();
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
	if (!_popup.open && scriptEd()) {
		_scriptEd->key(e);
		return;
	}
	if (!_popup.open && tutorialWin()) {
		_tutWin->key(e);
		return;
	}
	if (!_popup.open && skillWin()) {
		_skillWin->key(e);
		return;
	}
	if (!_popup.open && netSearch()) {
		_netWin->key(e);
		return;
	}
	// The LAN lobby's chat line (PLAYERSWINMP chat_send): typed text, Backspace, Return sends.
	if (!_popup.open && _screen == kSetupScreen && _lobbyOn && e.down && !esc) {
		if (ret) {
			if (!_chatEdit.empty() && _lobby.chat) _lobby.chat(_chatEdit);
			_chatEdit.clear();
			return;
		}
		if (e.keyCode == 51 || c == 127) {
			size_t n = _chatEdit.size();
			while (n > 0 && (static_cast<unsigned char>(_chatEdit[n - 1]) & 0xC0) == 0x80) n--;
			if (n > 0) n--;
			_chatEdit.resize(n);
			return;
		}
	}
	if (!_popup.open && workshopWin()) {
		_workshop->key(e);
		afterWorkshop();
		return;
	}
	if (!_popup.open && _aboutOpen) {
		if (esc || ret) _aboutOpen = false;  // AboutBox::on_key_click
		return;
	}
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
	if (int(_screen) == kCtwScreen) {
		if (_ctwWin) _ctwWin->key(e);
		return;
	}
	if (int(_screen) == kCreditsScreen) {
		if (esc || ret || c == ' ') activate(kBack);
		return;
	}
	if (_screen == kSetupScreen) {
		if (esc && _setupDrop.first >= 0) _setupDrop = {-1, -1};
		else if (esc) activate(kBack);
		else if (ret) activate(kPlay);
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
	else if (loadWin() && (c == NSDeleteFunctionKey || c == 127)) {
		loadWinDelete();
		return;
	} else if (c == NSLeftArrowFunctionKey && _screen != kTutorials && !loadWin()) _difficulty = std::max(0, _difficulty - 1);
	else if (c == NSRightArrowFunctionKey && _screen != kTutorials && !loadWin()) _difficulty = std::min(5, _difficulty + 1);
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

