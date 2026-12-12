// The application shared by every edition (Mac: AppKit + Metal, Windows / Linux / Mac: SDL2 + OpenGL): command-line
// options, the front end <-> game flow, LAN lobby, game setup, headless snapshots and the scripted test inputs. A shell
// (apps/map-mac/main.mm, apps/sdl/main.cpp) only opens the window, turns its events into the input calls below, and
// brackets each drawn frame (Shell::begin_frame / end_frame).
//
// Usage: OpenRiseOfNations [game-dir] [--menu [SCREEN] [--snapshot out.png [--size WxH]]]
//        OpenRiseOfNations [game-dir] <scenario.scx | random:...> [options]
//   --zoom LEVEL (0 far .. 6 closest)  --at X,Y  --no-bloom  --no-fog  --advanced  --no-hud  --ui-scale S  --no-sim  --seed S
//   --difficulty 0..5  --frames N  --snapshot out.png [--size WxH]  --farm-time SECONDS  --script-log
//   --build NAME@X,Y[@TEAM]  --unit NAME@X,Y[@ANGLE]  (static extras by graphic name)
//   --move WHO:o1,o2@X,Y[@FRAME]  --attack WHO:o1,..@TWHO:TO[@FRAME]  (GROUP + order at FRAME)
//   --play WHO  --select WHO:o1,..[@FRAME]  --select-build WHO:o1,..[@FRAME]  --select-all  --build-page N
//   --place TYPE@X,Y  --place-click  --queue WHO:O@TYPE[*N]  --option N[:MENU[:TYPE]]@FRAME (57:GOOD / 60:GOOD buy / sell, 315 toggles the market)  --cursor X,Y@FRAME
//   --look X,Y@FRAME  --zoom-at LEVEL@FRAME
//   See docs/ui-port.md for the HUD, script UI and front end these drive.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "frontend.hpp"
#include "lobby.hpp"
#include "game.hpp"
#include "host.hpp"
#include "platform.hpp"

// What the shell provides beyond Host (window services shared with the game / menu).
struct Shell : Host {
	virtual void* native_window() = 0;  // parent of message boxes (may be null)
	virtual Sz window_size() = 0;       // points
	// Starts drawing a frame into the window; false when none can be drawn now (the frame is skipped).
	virtual bool begin_frame() = 0;
	virtual void end_frame() = 0;
	virtual void set_cursor(void* cursor) = 0;
	// Processes pending window events (the nested loop of modal script popups); false when quitting.
	virtual bool pump_events() = 0;
};

struct AppOptions {
	std::string dir, scenario, snapshot, menu_screen;
	bool menu = false;
	int w = 1600, h = 1000, zoom = -1, frames = 0, difficulty = -1, play = -1, build_page = -1, place_type = -1;
	float at_x = -1, at_y = -1, ui_scale = 1, farm_time = 0, place_x = 0, place_y = 0;
	bool bloom = true, fog = true, hud = true, simulate = true, select_all = false, place_click = false, script_log = false;
	bool advanced = false;  // --advanced: the Advanced Menu for this run
	uint32_t seed = 12345;
	struct Select {
		int who = 0, frame = -1;  // frame -1: before the first frame
		bool builds = false;
		std::vector<int32_t> objs;
	};
	std::vector<Select> selects;
	struct Option {
		int option = -1, menu = -1, type = -1, frame = 0;
	};
	std::vector<Option> options;
	struct Key {
		KeyEvent e;
		int frame = 0;
	};
	std::vector<Key> keys;  // --key [shift+][ctrl+][alt+]X@F (X: a character, or kNN = a macOS key code)
	struct At {
		float x = 0, y = 0;
		int frame = 0;
	};
	std::vector<At> cursors, looks;
	bool playback = false;  // --playback FILE: play a recorded game (`load` holds the file)
	bool editor = false;    // --editor FILE: open the scenario in the scenario editor (`scenario` holds the file)
	std::string load;  // --load FILE: resume a saved game (its scenario, seed, difficulty and setup replace the others)
	struct Save {
		std::string path;
		int frame = 0;
	};
	std::vector<Save> saves;  // --save PATH@F
	int32_t stock = -1;          // --stock N: the local player's goods set to N before the first frame
	bool diplo = false;  // --diplo: open the diplomacy window at the start
	std::vector<int32_t> techs;
	// --spawn-build WHO@TYPE@X,Y: a finished building of TYPE for WHO before the first frame (test only; prints its o)
	struct Spawn { int who = 0, type = -1, x = 0, y = 0; };
	std::vector<Spawn> spawn_builds, spawn_units;  // --spawn-unit WHO@TYPE@X,Y (test only, before the first frame)
	int end_tech = -1;  // --end-tech N: GameInfo.ending_technology set to N before the first frame (test only)  // --tech T: the local player gains tech T before the first frame
	std::vector<At> clicks;  // --click X,Y@F: a left click at UI pixels (x, y) before frame F
	int hover_x = -1, hover_y = -1;  // --hover X,Y: the HUD mouse position (UI pixels) for snapshots
	struct Zoom {
		int level = 5, frame = 0;
	};
	std::vector<Zoom> zooms;
	struct Queue {
		int who = 0, o = 0, type = 0, n = 1;
	};
	std::vector<Queue> queues;
	struct Move {
		int who = 0, frame = 0;
		std::vector<int32_t> objs;
		int32_t x = 0, y = 0;
	};
	std::vector<Move> moves;
	struct Attack {
		int who = 0, frame = 0, twho = 0, to = 0;
		std::vector<int32_t> objs;
	};
	std::vector<Attack> attacks;
	struct Extra {
		std::string name;
		float x = 0, y = 0;
		int team = 1;
	};
	std::vector<Extra> builds, units;  // units: angle in `team`
};

// Parses the command line. Returns -1 to continue, else an exit code (bad option / --help).
int parse_app_options(int argc, char** argv, AppOptions& o);

class App : public FrontEndHost {
public:
	explicit App(Shell* shell) : shell_(shell) {}
	// The game folder: the option, the remembered / usual install, else the shell asks (false: none, quit).
	bool resolve_game_dir(const AppOptions& o);
	// Runs the options: a headless snapshot returns its exit code (>= 0); otherwise the window content is set up
	// (menu or game) and -1 is returned for the shell to enter its event loop.
	int start(const AppOptions& o);
	// A headless snapshot (no window): the shell only needs a renderer context.
	int snapshot(const AppOptions& o);

	// ---- the shell's loop
	void frame();       // LAN ticks, the menu / game swap, one drawn frame
	bool quitting() const { return quit_; }
	void shutdown();

	// ---- input (points, NSEventModifierFlags)
	void key(const KeyEvent& k);
	void text(const std::string& utf8);
	void mouse_moved(Pt p, bool left, bool right, Pt delta);
	void mouse_down(Pt p, bool right, uint32_t mods, int clicks);
	void mouse_up(Pt p, bool right, uint32_t mods);
	void scroll(Pt p, double dx, double dy, bool precise);
	void magnify(Pt p, float amount);
	void mouse_inside(bool inside);
	void modifiers(uint32_t mods);  // the modifier keys changed (scripts read them)
	void request_quit() { quit_ = true; }
	void* cursor_at(Pt p);

	// ---- FrontEndHost
	void frontEndPlay(const std::string& scenario, int difficulty) override;
	void frontEndChangeFolder() override;
	void frontEndMultiplayer() override;
	void frontEndQuit() override { quit_ = true; }
	void frontEndModsChanged() override;
	void frontEndLanguageChanged() override;
	void frontEndDisplayChanged() override;
	CtwSession* frontEndCtwSession() override;
	void frontEndCtwBattle() override { ctwBattleStart_ = true; }

	const std::string& dir() const { return dir_; }

private:
	bool showMenu(const std::string& screen);
	void startGame(const std::string& scenario, int difficulty, uint32_t seed, const std::string& load = {},
	               bool playback = false, bool editor = false);
	void frontEndLoad(const std::string& path) override;
	void frontEndPlayback(const std::string& path) override;
	void frontEndEditor(const std::string& path) override;
	std::string closeGame();  // writes the recording (record_games) and drops the game
	void frontEndReturnTo(const std::string& screen) override { menuReturn_ = screen; }
	void apply_mods();
	void apply_language();
	float uiScale();
	Pt toUi(Pt p);
	void drawFrame();
	std::string lobbyText() const;
	void lobbyChoice(int b);
	void openSetup(const std::string& scenario, int peers, int difficulty,
	               std::function<void(const std::string&, const std::vector<ron::net::Setup::Player>&,
	                                  const ron::net::Setup::Options&)> done);
	void lanTick();
	// The LAN setup lobby (lobby.hpp): NetSearchWin's Create / Join, the shared SetupWin, its start.
	void frontEndLanCreate() override;
	void frontEndLanJoin(const std::string& address) override;
	setup_screen::Texts setupTexts();
	void lobbyRefresh();          // the local screen from the lobby state (host: also sent to every client)
	void lobbyLocal(const std::vector<uint8_t>& msg);  // the local player's change / chat / ready
	void lobbyStart();            // host: Start
	void lobbyLeave(const std::string& error = {});  // back to the Game Browser
	std::unique_ptr<MapRenderer> makeGame(const AppOptions& o, bool headless, std::string* err);
	void startCtwBattle();   // the campaign's battle (g.battle), played as a game
	void finishCtwBattle();  // its outcome back to the campaign, then the campaign's window

	Shell* shell_;
	std::string dir_;
	std::unique_ptr<FrontEnd> menu_;
	std::unique_ptr<MapRenderer> game_;
	std::string menuReturn_;  // the menu screen the next game's end reopens ("" = the main menu)
	bool quit_ = false, returnToMenu_ = false, nested_ = false, displayApplied_ = false;
	enum class Lan { None, Lobby, Joined } lanState_ = Lan::None;
	std::string lobbyScenario_;
	std::string lobbyLoad_;  // a save the LAN host resumes (Load Game while hosting)
	int lobbyDifficulty_ = 2;
	std::unique_ptr<Lobby> lobby_;
	std::shared_ptr<ron::GameFiles> lobbyFiles_;
	bool lobbyShown_ = false;  // client: the setup screen is open (after the host's first state)
	bool lobbyReady_ = false;  // client: our Ready check
	std::vector<std::string> lobbyScenarios_;  // host: rules27's scenario files (Game Rules: Scenario)
	std::string lobbyScenApplied_;             // the scenario the slots were last fitted to
	void lobbyFitScenario();
	std::unique_ptr<CtwSession> ctw_;  // the Conquer the World campaign (outlives the menus and its battles)
	bool ctwBattleStart_ = false;
};
