// The front end shared by the Mac (Metal) and SDL (OpenGL) editions: the Main Menu, the Tutorials / Skirmish / Scenarios
// lists, the AI difficulty drop-down and the popups, drawn with the install's own menu art through ron::gfx.
#pragma once

#include <functional>

#include "updater.hpp"
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "assets/files.hpp"
#include "assets/iface_layout.hpp"
#include "assets/mods.hpp"
#include "assets/strings.hpp"
#include "audio.hpp"
#include "ctw_win.hpp"
#include "launcher.hpp"
#include "optionswin.hpp"
#include "setup_screen.hpp"
#include "tutorialwin.hpp"
#include "workshopwin.hpp"
#include "host.hpp"
#include "skilltestwin.hpp"
#include "scripteditor.hpp"
#include "netsearchwin.hpp"
#include "logo_quad.hpp"
#include "platform.hpp"
#include "renderer.hpp"
#include "ui.hpp"

namespace rg = ron::gfx;

// What the menu asks of the app.
struct FrontEndHost {
	virtual ~FrontEndHost() = default;
	// Play a scenario (path relative to the install); difficulty 0..5, or -1 to keep the scenario's default (tutorials).
	virtual void frontEndPlay(const std::string& scenario, int difficulty) = 0;
	virtual void frontEndChangeFolder() = 0;
	virtual void frontEndMultiplayer() = 0;
	// NetSearchWin (Multiplayer > Game Browser): host a game, or join the one at `address`.
	virtual void frontEndLanCreate() {}
	virtual void frontEndLanJoin(const std::string& address) { (void)address; }
	virtual void frontEndQuit() = 0;
	// The mod list changed (prefs ModsDir / ModsEnabled saved): apply the overlay and reload the menu.
	virtual void frontEndModsChanged() {}
	// Options: the language or the display settings changed.
	virtual void frontEndLanguageChanged() {}
	virtual void frontEndDisplayChanged() {}
	// "Load Game": resume the saved game at this path (savegame.hpp).
	virtual void frontEndLoad(const std::string& path) { (void)path; }
	virtual void frontEndPlayback(const std::string& path) { (void)path; }  // a recorded game
	virtual void frontEndEditor(const std::string& path) { (void)path; }    // the scenario editor on a scenario
	// Conquer the World: the app's campaign (null when unavailable), and its battle set up (session->battle_pending).
	virtual CtwSession* frontEndCtwSession() { return nullptr; }
	virtual void frontEndCtwBattle() {}
	// The menu screen to reopen when the next game ends (Game::run_skilltest reopens SkillTestWin after each test).
	virtual void frontEndReturnTo(const std::string& screen) { (void)screen; }
};

namespace fe {
struct AnimLayer {
	ron::IfacePiece piece;
	float move_x = 0, move_y = 0, off_x = 0, off_y = 0;
	int sort = 0;
};
struct Anim {
	float duration = 30;
	std::vector<AnimLayer> layers;
};
struct Layout {
	ron::IfaceRect title, title_text, frame;
	std::vector<ron::IfaceRect> buttons;
	ron::IfaceRect info, edit, change, update;  // update: the update bar over the folder row
	int folder_y = 0, label_x = 0;
	ron::IfaceRect list_frame, list, scroll, up, down, track, thumb;
	ron::IfaceRect drop, back, play;
	ron::IfaceRect del, ribbon, ribbon_text, lw_border, lw_main, button_border;  // LoadWin (interface.xml LOADWIN)
	std::vector<ron::IfaceRect> drop_items;
	int note_y = 0;
	int rows = 0;
};
enum Screen { kMain = 0, kTutorials, kSkirmish, kScenarios, kLoad = 6 };  // 4 setup and 5 mods are not list screens
}  // namespace fe

class FrontEnd {
public:
	using IfacePiece = ron::IfacePiece;
	using IfaceRect = ron::IfaceRect;
	using Anim = fe::Anim;
	using AnimLayer = fe::AnimLayer;
	using Layout = fe::Layout;
	using Screen = fe::Screen;
	FrontEndHost* host = nullptr;
	Host* win = nullptr;  // the window (cursors, text entry); may be null (headless)
	FrontEnd() = default;
	// Loads the menu data; false (and `error`) when the folder is not usable.
	bool init(const std::string& dir, std::string* error);
	const std::string& gameDir() const { return _dir; }
	// Renders the current screen into `out` (dw x dh drawable pixels), the window being `points` large.
	void renderInto(int dw, int dh, const rg::Output& out, Sz points);
	// One window frame (clock, animation, music, render to the window).
	void drawFrame(int dw, int dh, Sz points);
	bool snapshotTo(const std::string& path, int w, int h, float scale);
	// A popup with buttons (button index, -1 when closed with Esc) and optionally a text field (`value`).
	void openDialog(const std::string& text, const std::vector<std::string>& buttons,
	                std::function<void(int button, const std::string& value)> done, bool input = false,
	                const std::string& initial = "");
	void setDialogText(const std::string& text);
	bool dialogOpen() const { return _popup.open; }
	void closeDialog() { _popup = Popup{}; }
	void textInput(const char* utf8);
	// The game setup screen (setupwin.xml; `multi`: the LAN players window): a click opens a combo's list, a right
	// click steps it back; Start / Back.
	void openSetup(bool multi, const std::vector<std::string>& headers, std::vector<SetupRow> rows,
	               std::function<void(bool start)> done);
	// A translated_strings.xml entry by byte offset (loc_str_array), or `fallback`.
	std::string locString(uint32_t offset, const std::string& fallback) const;
	const std::vector<SetupRow>& setupRows() const { return _setupRows; }
	// The LAN setup lobby (lobby.hpp): a change goes to `edit` instead of the local rows (the host applies it and sends
	// the state back); the chat, the Ready checks and whether this screen may Start.
	struct SetupLobby {
		std::function<void(int row, int cell, int sel)> edit;
		std::function<void(const std::string&)> chat;
		std::function<void()> toggleReady;
		std::function<void()> start;  // the host's Start (the screen stays until the game starts)
		std::vector<std::string> lines;
		std::vector<bool> ready, mine, human;  // per row
		bool canStart = true, isHost = true;
	};
	void setSetupLobby(SetupLobby l);
	void updateSetupLobby(std::vector<SetupRow> rows, const SetupLobby& state);
	bool setupOpen() const { return int(_screen) == 4; }
	// Multiplayer > Game Browser: NetSearchWin over the menu background.
	void showNetSearch();
	NetSearchWin* netSearch() { return int(_screen) == 12 ? _netWin.get() : nullptr; }
	void mouseDownRight(Pt p);
	void showMods();
	void layoutSetup();
	void drawSetup(const Layout& L);
	void stepSetupCell(int row, int cell, int d);
	int setupDropItem(size_t i) const;
	std::vector<IfaceRect> setupDropItems() const;

	rg::TexRef textureFromFile(const std::string& rel);
	void loadLogo(const ron::XmlElement* logo);
	void loadMenuLogo();
	void showScreen(const std::string& name);
	void openQuitPopup();
	void setBusy(const char* text);  // nullptr clears
	void showError(const std::string& text);
	std::string soundFile(const std::string& key);
	void click();
	void startInteractive();
	void stopAudio();
	int visibleRows();
	void scrollToSelection();
	Layout layout();
	void menuButton_label_hot_enabled(const IfaceRect& r, const char* label, bool hot, bool enabled);
	void popupButton_label_state_font(const IfaceRect& r, const std::string& label, int state, int f);
	void thinBox_fill(const IfaceRect& r, uint32_t fill);
	void banner_text(const Layout& L, const char* text);
	int textAt_text_x_y_color(int f, const std::string& s, float x, float y, uint32_t c);
	IfaceRect coverFor_height(int w, int h);
	void drawBackdrop();
	void advanceAnimation(double dt);
	IfaceRect logoRect();
	void encodeLogo();
	void drawMain(const Layout& L);
	void drawList(const Layout& L);
	// LoadWin (Load Scenario / Load Saved Game): the folder's files and sub-folders, Load / Delete / Back.
	bool loadWin() const { return _screen == fe::kScenarios || _screen == fe::kLoad; }
	int rowH() const;
	void fillLoadWin();
	void drawLoadWin(const Layout& L);
	void loadWinOpen();     // Load or a double click: into a folder, or the file
	void loadWinDelete();
	void drawPopup();
	void updateMapping(Sz points);
	Pt canvas(Pt p);
	int hit(Pt c);
	IfaceRect dropRect();
	void setHover(int h);
	void mouseMoved(Pt p);
	void mouseDown_clicks(Pt p, long clicks);
	void mouseDragged(Pt p);
	void mouseUp(Pt p);
	void scrollWheel_at(double dy, Pt p);
	void scrollBy(int rows);
	void remember();
	void play();
	void activate(int h);
	void keyDown(const KeyEvent& e);
	void* cursor();  // the menu cursor (Host::game_cursor)
	// ---- the TopMenu pages (topmenu.xml MAINMENU / SOLO / MULTI / OPTIONS) and the localised text
	struct MenuBtn {
		std::string name, title, help;
		bool enabled = true;
	};
	void loadStrings();
	std::string tr(const std::string& english) const;  // String::lookup over the menu categories
	std::string helpFor(const std::string& key) const;   // help.xml ENTRY
	void loadPage(const std::string& tag, const std::string& focus = {});
	void menuAction(const std::string& name);
	void backToPage();
	const std::string& pageTag() const { return _pageTag; }
	// Options & Profiles (optionswin.xml) and the credits (credits.xml): optionswin.cpp.
	void showOptions();
	void drawOptions();
	int hitOptions(int x, int y);
	void activateOptions(int h, bool right);
	void keyOptions(const KeyEvent& e);
	void showCredits();
	void drawCredits();
	void showAbout();
	void drawAbout();  // AboutBox (aboutbox.xml ABOUTBOX), over the menu
	bool _aboutOpen = false;
	std::unique_ptr<ron::XmlElement> _aboutXml;
	std::vector<std::string> _aboutLegal;
	IfaceRect _aboutClose, _aboutCredits;
	// Conquer the World (ctw_win.hpp): the campaign's window, and its step between frames (the app calls tick
	// outside any drawing, since the campaign's popups run nested frames).
	void showCtw();
	void tick();
	void ctwTestStart(int entry) {
		if (_ctwWin) _ctwWin->testStart(entry);
	}
	int originX() const { return _ox; }
	int originY() const { return _oy; }

private:
	std::string _dir;
	std::unique_ptr<ron::GameFiles> _files;
	std::unique_ptr<ron::IfaceLayout> _iface, _top, _setupXml;
	rg::UiRenderer _ui;
	// topmenu.xml / interface.xml pieces
	std::vector<Anim> _anims;
	IfacePiece _staticBg, _flatLogo;
	IfacePiece _btn[3], _ribbon[3];
	ron::IfaceBorder _border, _thin;
	IfaceRect _titleRect, _titleText;
	IfaceRect _btnRect;  // first MAINMENU button, window-relative
	int _btnInc;
	IfacePiece _popBtn[3][3];  // normal, highlight, down x 3 slices
	uint32_t _popBg;
	IfacePiece _combo[4], _large[3];
	IfacePiece _scrollUp, _scrollDown, _scrollBack[3], _scrollSlider[3];
	// the bump-mapped logo
	rg::LogoQuad _logoPipe;  // the bump-mapped EE logo
	rg::TexRef _logoTex, _logoNormal;
	rg::LogoQuad _imagePipe;  // the project menu logo
	rg::TexRef _menuLogo;  // apps/map-mac/resources/menu-logo.png (the app bundle's Resources when packaged)
	// state
	Screen _screen;
	std::vector<launcher::Entry> _entries;
	int _sel, _top0;  // selected entry, first visible row
	std::string _lwRoot, _lwDir;  // LoadWin: the top folder (absolute) and the one shown
	int _lwRecorded = 0;  // the load screen lists recorded games: 1 solo, 2 multiplayer (RecordGame::select_file)
	void showRecorded(bool multi);
	bool _lwEditor = false;  // the load screen picks the scenario the editor opens (TopMenu "editor")
	void showEditorLoad();
	std::vector<int> _entryKind;  // LoadWin entries: 0 file, 1 folder, 2 the parent folder
	const ron::XmlElement* _loadWinXml = nullptr;  // interface.xml LOADWIN
	std::vector<IfacePiece> _icons;              // icon_texs.xml (#ICONn = _icons[n - 1])
	int _difficulty;
	int _focus;       // main menu: keyboard focus (button index)
	int _hover, _pressed;
	bool _dropOpen;
	bool _dragThumb;
	int _dragOffset;
	std::string _help;
	struct Popup {
		bool open = false;
		int kind = 0;  // 0 quit, 1 error, 2 busy, 3 custom (buttons call `done`)
		std::string text;
		std::vector<std::string> buttons;
		std::vector<IfaceRect> rects;
		std::function<void(int button, const std::string& value)> done;
		bool input = false;  // a one-line text field under the text
		std::string value;
	} _popup;
	std::unique_ptr<OptionsWin> _opts;  // Options & Profiles
	std::unique_ptr<CtwWin> _ctwWin;    // Conquer the World
	std::unique_ptr<TutorialWin> _tutWin;  // Learn to Play (kTutorials)
	std::unique_ptr<SkillTestWin> _skillWin;  // Skill Test (kSkillScreen)
	std::unique_ptr<ScriptEditor> _scriptEd;  // Script Editor (kScriptScreen)
	bool _scriptClose = false;
	bool scriptEd() const;
	void showScriptEditor();
	void showSkillTest();
	bool skillWin() const;
	void openTutorialWin();
	bool tutorialWin() const { return _screen == fe::kTutorials && _tutWin; }
	bool _ctwClose = false;
	bool _updateOffered = false;  // the update dialog was shown this run
	bool _updateQuit = false, _updateFailShown = false;  // the self-install's quit / its error, once
	std::string updateBarText() const;
	void installUpdate(const updater::Release& r);
	// The game setup screen (kSetupScreen).
	struct SetupGeo {
		const ron::XmlElement *pw = nullptr, *rw = nullptr;  // PLAYERSWINSOLO / MP, RULESWIN
		IfaceRect players, rules, custom;                    // canvas rects of the windows
		std::vector<ron::IfaceLaidOut> pk, rk;               // their children, window-relative
		IfaceRect start, cancel, reset, ip, heads[5];
		IfaceRect chatRecv, chatSend, send;                  // PLAYERSWINMP: chat_receive, chat_send, send
		std::vector<IfaceRect> ready;                        // per row: the Ready check (PLAYERSWINMP ready<i>)
		std::vector<std::vector<IfaceRect>> cells;           // per row, per cell (canvas; none when hidden)
	} _setupGeo;
	bool _setupMulti = false;
	std::pair<int, int> _setupDrop{-1, -1};  // the open list: row, cell
	std::vector<SetupRow> _setupRows, _setupInitial;
	std::function<void(bool start)> _setupDone;
	SetupLobby _lobby;
	bool _lobbyOn = false;
	std::string _chatEdit;
	std::unique_ptr<NetSearchWin> _netWin;
	// The Mods screen.
	std::unique_ptr<WorkshopWin> _workshop;  // Steam Workshop (kModsScreen)
	bool _modsReload = false;                // the workshop closed with changed mods
	bool workshopWin() const;
	void afterWorkshop();
	std::vector<std::string> _setupHeaders;
	// TopMenu pages.
	std::vector<MenuBtn> _menu;
	std::string _pageTag = "MAINMENU", _pageTitle;
	std::string _listPage = "MAINMENU", _listButton;  // the page and button a list screen returns to
	std::unique_ptr<ron::StringTables> _str;
	std::map<std::string, std::string> _helpText;
public:
	// Options & Profiles state (optionswin.cpp).
	struct OptRow {
		std::string label, help, key;  // key: the preference
		std::vector<std::string> choices;  // empty: a check box
		std::vector<std::string> values;   // preference value of each choice
		int sel = 0;
		bool check = false;
		bool restart = false;  // applies on the next start (language)
	};
	struct OptTab {
		std::string title;
		std::vector<OptRow> rows;
	};
	std::vector<OptTab> _optTabs;
	int _optTab = 0;
	std::vector<std::string> _optBodyLines;  // read-only text (key list) of the current tab
	int _optScroll = 0;
	bool _optDirty = false;
	// Credits.
	struct CreditScreen {
		std::string title, media;
		std::vector<std::string> lines;
		double time = 6;
	};
	std::vector<CreditScreen> _credits;
	size_t _creditIdx = 0;
	double _creditT = 0;
	rg::TexRef _creditPic;
private:
	int _setupReturn = -1;  // the screen Back returns to (-1: the TopMenu page that opened the setup)
	bool _setupToPage = false;  // opened by Quick Battle: Back returns to the Solo page (SetupWin)
	// animation / time
	int _anim;
	double _animT, _timeMs, _lastFrame;
	bool _interactive;
	std::unique_ptr<ron::audio::Audio> _audio;
	std::vector<std::pair<std::string, std::vector<std::string>>> _soundGlobals;
	std::vector<std::pair<std::string, std::string>> _soundFiles;
	// view mapping (set every frame)
	float _fit;          // points per canvas pixel
	int _uiW, _uiH;      // the window in canvas pixels
	int _ox, _oy;        // the canvas origin in the window
	Pt _mouse;      // canvas pixels
	bool _mouseKnown;
	double _lastClickMs;
	int _lastClickRow;
};
