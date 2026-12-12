// The application shared by every edition; see app.hpp.
#include "app.hpp"
#include "updater.hpp"
#include "assets/strings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <chrono>

#include "assets/mods.hpp"
#include "launcher.hpp"
#include "mapgen/mapgen.hpp"
#include "net/ctw_setup.hpp"
#include "net/lan.hpp"
#include "sim/ctw_tactical.hpp"
#include "setup_screen.hpp"
#include "sim/rules.hpp"
#include "sim/script_host.hpp"
#include "sim/rules_xml.hpp"

// ---------------------------------------------------------------- options

namespace {

// "WHO:o1,o2,...<end>" -> who and the objects before `end` (npos: to the end).
void parse_objs(const std::string& spec, size_t end, int& who, std::vector<int32_t>& objs) {
	who = std::atoi(spec.c_str());
	const size_t colon = spec.find(':');
	if (end == std::string::npos) end = spec.size();
	for (size_t q = colon == std::string::npos ? end : colon + 1; q < end;) {
		objs.push_back(int32_t(std::strtol(spec.c_str() + q, nullptr, 0)));
		const size_t comma = spec.find(',', q);
		if (comma == std::string::npos || comma > end) break;
		q = comma + 1;
	}
}

bool is_map_arg(const std::string& a) {
	if (a.rfind("random:", 0) == 0) return true;
	if (a.size() < 4) return false;
	std::string ext = a.substr(a.size() - 4);
	std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
	return ext == ".scx";
}

}  // namespace

int parse_app_options(int argc, char** argv, AppOptions& o) {
	std::vector<std::string> positional;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		const bool more = i + 1 < argc;
		if (a == "--zoom" && more) {
			o.zoom = std::atoi(argv[++i]);
		} else if (a == "--at" && more) {
			std::sscanf(argv[++i], "%f,%f", &o.at_x, &o.at_y);
		} else if (a == "--snapshot" && more) {
			o.snapshot = argv[++i];
		} else if (a == "--size" && more) {
			std::sscanf(argv[++i], "%dx%d", &o.w, &o.h);
		} else if ((a == "--build" || a == "--unit") && more) {
			// NAME@X,Y[@TEAM] / NAME@X,Y[@ANGLE]
			const std::string spec = argv[++i];
			const size_t at = spec.find('@');
			AppOptions::Extra e{spec.substr(0, at), 0, 0, a == "--build" ? 1 : 0};
			if (at != std::string::npos) std::sscanf(spec.c_str() + at + 1, "%f,%f@%d", &e.x, &e.y, &e.team);
			(a == "--build" ? o.builds : o.units).push_back(e);
		} else if (a == "--farm-time" && more) {
			o.farm_time = float(std::atof(argv[++i]));
		} else if (a == "--select-all") {
			o.select_all = true;
		} else if (a == "--no-sim") {
			o.simulate = false;
		} else if (a == "--seed" && more) {
			o.seed = uint32_t(std::strtoul(argv[++i], nullptr, 0));
		} else if (a == "--frames" && more) {
			o.frames = std::atoi(argv[++i]);
		} else if (a == "--move" && more) {
			// WHO:o1,o2,...@X,Y[@FRAME]
			const std::string spec = argv[++i];
			const size_t colon = spec.find(':'), at = spec.find('@');
			if (colon == std::string::npos || at == std::string::npos || at < colon) {
				std::fprintf(stderr, "bad --move %s (WHO:o1,o2@X,Y[@FRAME])\n", spec.c_str());
				return 2;
			}
			AppOptions::Move m;
			parse_objs(spec, at, m.who, m.objs);
			std::sscanf(spec.c_str() + at + 1, "%d,%d@%d", &m.x, &m.y, &m.frame);
			o.moves.push_back(m);
		} else if (a == "--attack" && more) {
			// WHO:o1,o2,...@TWHO:TO[@FRAME]
			const std::string spec = argv[++i];
			const size_t colon = spec.find(':'), at = spec.find('@');
			if (colon == std::string::npos || at == std::string::npos || at < colon) {
				std::fprintf(stderr, "bad --attack %s (WHO:o1,o2@TWHO:TO[@FRAME])\n", spec.c_str());
				return 2;
			}
			AppOptions::Attack k;
			parse_objs(spec, at, k.who, k.objs);
			std::sscanf(spec.c_str() + at + 1, "%d:%d@%d", &k.twho, &k.to, &k.frame);
			o.attacks.push_back(k);
		} else if (a == "--no-hud") {
			o.hud = false;
		} else if (a == "--ui-scale" && more) {
			o.ui_scale = float(std::atof(argv[++i]));
		} else if ((a == "--select" || a == "--select-build") && more) {
			// WHO:o1,o2,...[@FRAME]: with a frame, a selection made then (the scripts see it from then on)
			const std::string spec = argv[++i];
			AppOptions::Select t;
			t.builds = a == "--select-build";
			const size_t at = spec.find('@');
			parse_objs(spec, at, t.who, t.objs);
			if (at != std::string::npos) t.frame = std::atoi(spec.c_str() + at + 1);
			o.selects.push_back(t);
		} else if (a == "--option" && more) {
			// N[:MENU[:TYPE]]@FRAME
			const std::string spec = argv[++i];
			AppOptions::Option t;
			const size_t at = spec.find('@');
			std::sscanf(spec.c_str(), "%d:%d:%d", &t.option, &t.menu, &t.type);
			if (at != std::string::npos) t.frame = std::atoi(spec.c_str() + at + 1);
			o.options.push_back(t);
		} else if (a == "--key" && more) {
			std::string spec = argv[++i];
			AppOptions::Key t;
			const size_t at = spec.rfind('@');
			if (at != std::string::npos && at > 0) t.frame = std::atoi(spec.c_str() + at + 1), spec = spec.substr(0, at);
			for (;;) {
				if (spec.rfind("shift+", 0) == 0) t.e.modifierFlags |= NSEventModifierFlagShift, spec = spec.substr(6);
				else if (spec.rfind("ctrl+", 0) == 0) t.e.modifierFlags |= NSEventModifierFlagControl, spec = spec.substr(5);
				else if (spec.rfind("alt+", 0) == 0) t.e.modifierFlags |= NSEventModifierFlagOption, spec = spec.substr(4);
				else break;
			}
			if (spec.size() > 1 && spec[0] == 'k') {
				t.e.keyCode = std::atoi(spec.c_str() + 1);
			} else if (!spec.empty()) {
				static const char* punct = ".,/;'[]\\-=`";
				static const int codes[] = {47, 43, 44, 41, 39, 33, 30, 42, 27, 24, 50};
				t.e.ch = uint32_t(std::tolower(spec[0]));
				for (int k = 0; punct[k]; k++) {
					if (punct[k] == spec[0]) t.e.keyCode = codes[k];
				}
			}
			o.keys.push_back(t);
		} else if (a == "--load" && more) {
			o.load = argv[++i];
		} else if (a == "--editor" && more) {
			o.scenario = argv[++i], o.editor = true;
		} else if (a == "--playback" && more) {
			o.load = argv[++i], o.playback = true;
		} else if (a == "--save" && more) {
			// PATH@FRAME: write a save after the frame's inputs (frame 0 by default)
			const std::string spec = argv[++i];
			AppOptions::Save t;
			const size_t at = spec.rfind('@');
			t.path = spec.substr(0, at);
			if (at != std::string::npos) t.frame = std::atoi(spec.c_str() + at + 1);
			o.saves.push_back(t);
		} else if (a == "--stock" && more) {
			o.stock = std::atoi(argv[++i]);
		} else if (a == "--diplo") {
			o.diplo = true;
		} else if (a == "--end-tech" && more) {
			o.end_tech = std::atoi(argv[++i]);
		} else if (a == "--spawn-build" && more) {
			AppOptions::Spawn t;
			std::sscanf(argv[++i], "%d@%d@%d,%d", &t.who, &t.type, &t.x, &t.y);
			o.spawn_builds.push_back(t);
		} else if (a == "--spawn-unit" && more) {
			AppOptions::Spawn t;
			std::sscanf(argv[++i], "%d@%d@%d,%d", &t.who, &t.type, &t.x, &t.y);
			o.spawn_units.push_back(t);
		} else if (a == "--tech" && more) {
			o.techs.push_back(std::atoi(argv[++i]));
		} else if (a == "--click" && more) {
			AppOptions::At t;
			std::sscanf(argv[++i], "%f,%f@%d", &t.x, &t.y, &t.frame);
			o.clicks.push_back(t);
		} else if ((a == "--cursor" || a == "--look") && more) {
			AppOptions::At t;
			std::sscanf(argv[++i], "%f,%f@%d", &t.x, &t.y, &t.frame);
			(a == "--cursor" ? o.cursors : o.looks).push_back(t);
		} else if (a == "--hover" && more) {
			std::sscanf(argv[++i], "%d,%d", &o.hover_x, &o.hover_y);
		} else if (a == "--zoom-at" && more) {
			AppOptions::Zoom t;
			std::sscanf(argv[++i], "%d@%d", &t.level, &t.frame);
			o.zooms.push_back(t);
		} else if (a == "--script-log") {
			o.script_log = true;
		} else if (a == "--place-click") {
			o.place_click = true;
		} else if (a == "--queue" && more) {
			// WHO:O@TYPE[*N]
			AppOptions::Queue q;
			std::sscanf(argv[++i], "%d:%d@%d*%d", &q.who, &q.o, &q.type, &q.n);
			o.queues.push_back(q);
		} else if (a == "--play" && more) {
			o.play = std::atoi(argv[++i]);
		} else if (a == "--build-page" && more) {
			o.build_page = std::atoi(argv[++i]);
		} else if (a == "--place" && more) {
			std::sscanf(argv[++i], "%d@%f,%f", &o.place_type, &o.place_x, &o.place_y);
		} else if (a == "--difficulty" && more) {
			o.difficulty = std::atoi(argv[++i]);
		} else if (a == "--no-fog") {
			o.fog = false;
		} else if (a == "--advanced") {
			o.advanced = true;  // the Advanced Menu for this run (not saved)
		} else if (a == "--no-bloom") {
			o.bloom = false;
		} else if (a == "--menu") {
			o.menu = true;
			static const char* const screens[] = {"main", "tutorials", "skirmish", "scenarios", "quit-popup", "mods", "setup", "load",
			                                      "options", "credits", "solo", "multi", "tools", "ctw", "about", "skilltest", "recorded", "mp_recorded", "scripteditor", "editor", "netsearch", "lobby", "join"};
			for (const char* s : screens) {
				if (more && std::strcmp(argv[i + 1], s) == 0) o.menu_screen = argv[++i];
			}
		} else if (a.rfind("-psn_", 0) == 0) {
			continue;  // Finder's process serial number
		} else if (a.rfind("--", 0) == 0) {
			std::printf("usage: %s [game-dir] [--menu [main|tutorials|skirmish|scenarios|quit-popup|mods|ctw]] [--snapshot out.png [--size WxH]]\n"
			            "       %s [game-dir] <scenario.scx | random:...> [options]   (see apps/shared/app.hpp)\n",
			            argv[0], argv[0]);
			return a == "--help" ? 0 : 2;
		} else {
			positional.push_back(a);
		}
	}
	for (const std::string& p : positional) {
		if (is_map_arg(p)) o.scenario = p;
		else if (o.dir.empty()) o.dir = p;
		else o.scenario = p;  // a second argument is the scenario whatever its name
	}
	if (o.scenario.empty() && o.load.empty()) o.menu = true;
	return -1;
}

// ---------------------------------------------------------------- start-up

bool App::resolve_game_dir(const AppOptions& o) {
	dir_ = launcher::looks_like_install(o.dir) ? o.dir : launcher::saved_or_guessed_install();
	while (!launcher::looks_like_install(dir_)) {
		const int r = ask(shell_ ? shell_->native_window() : nullptr, "Where is Rise of Nations?",
		                  "OpenRiseOfNations plays with the art and data of your own copy of Rise of Nations: Extended Edition. "
		                  "Choose the game's folder (the one with Data and scenario in it).",
		                  {"Choose Folder…", "Quit"});
		if (r != 0) return false;
		const std::string d = pick_folder(shell_ ? shell_->native_window() : nullptr, "Choose the Rise of Nations folder", "");
		if (d.empty()) {
			alert(shell_ ? shell_->native_window() : nullptr, "Game folder",
			      "Start OpenRiseOfNations with the game folder as its first argument.");
			return false;
		}
		if (launcher::looks_like_install(d)) dir_ = d;
		else alert(shell_ ? shell_->native_window() : nullptr, "Not a Rise of Nations folder",
		           "The folder must contain the game's Data and scenario folders.");
	}
	launcher::remember_install(dir_);
	apply_mods();
	apply_language();
	g_pump_frame = [this]() {
		nested_ = true;
		const bool ok = shell_ && shell_->pump_events();
		if (ok) frame();
		nested_ = false;
		return ok && !quit_;
	};
	return true;
}

// The scenario with every option applied: static extras, the selection / card / placement state, then the scripted
// inputs frame by frame for `frames` simulation frames (headless checks; the window opens after them).
std::unique_ptr<MapRenderer> App::makeGame(const AppOptions& o_in, bool headless, std::string* err) {
	AppOptions o = o_in;
	savegame::Save save;
	const bool resume = !o.load.empty();
	if (resume) {  // --load FILE: the save's game, then its commands
		if (!savegame::read(o.load, save, err)) return nullptr;
		g_setup = save.setup;
		o.scenario = save.setup.scenario, o.seed = save.setup.seed, o.difficulty = save.setup.difficulty;
	}
	g_difficulty = o.difficulty;
	auto r = std::make_unique<MapRenderer>();
	r->host = headless ? nullptr : shell_;
	if (!r->init(dir_, o.scenario, o.simulate, o.seed, err)) return nullptr;
	if (o.editor && !r->startEditor(o.scenario, err)) return nullptr;
	if (resume && o.playback) {  // a recorded game: from its start, its commands at their frames
		r->startPlayback(std::make_unique<savegame::Save>(std::move(save)));
	} else if (resume) {
		std::string w;
		bool resumed = r->resumeFrom(save, &w);
		if (!resumed && !save.snapshot.empty()) {
			// A snapshot that does not load leaves a half-loaded game: start it again and replay the commands.
			std::fprintf(stderr, "load: %s; replaying the commands\n", w.c_str());
			save.snapshot.clear(), w.clear();
			r = std::make_unique<MapRenderer>();
			r->host = headless ? nullptr : shell_;
			if (!r->init(dir_, o.scenario, o.simulate, o.seed, err)) return nullptr;
			resumed = r->resumeFrom(save, &w);
		}
		if (!resumed) { if (err) *err = w.empty() ? "saved game could not be resumed" : w; return nullptr; }
		if (!w.empty()) std::fprintf(stderr, "load: %s\n", w.c_str());
		std::printf("load: resumed %s at frame %d\n", save.title.c_str(), save.frame);
	}
	if (o.zoom >= 0) r->_zoom = o.zoom;
	if (o.at_x >= 0) r->lookAtX_y(o.at_x, o.at_y);
	r->_bloom = o.bloom;
	r->_fogOn = o.fog;
	if (o.advanced) r->_advancedMenu = true;
	if (o.farm_time > 0) r->advanceFarmsTo(uint32_t(o.farm_time * 15.0f));
	for (const AppOptions::Extra& b : o.builds) r->placeBuilding_x_y_team(b.name, b.x, b.y, b.team);
	for (const AppOptions::Extra& u : o.units) r->placeUnit_x_y_angle_team(u.name, u.x, u.y, float(u.team), 1);
	r->_hudOn = r->_hudOn && o.hud;
	if (headless) {
		r->setUiWidth_height_scale(o.w, o.h, o.ui_scale);  // the UI the scripts query before any frame is drawn
	} else {
		const Sz d = shell_->drawable_size();
		r->setUiWidth_height_scale(int(d.width), int(d.height), uiScale());
	}
	r->setScriptLog(o.script_log);
	if (const char* t = std::getenv("RON_POPUP_TEST")) r->testPopup(t);
	if (const char* t = std::getenv("RON_CHAT_TEST")) r->testChat(t);
	if (std::getenv("RON_PING_TEST")) r->testPingPath();  // snapshot check: a dragged ping path  // snapshot check: a sent line, a ping, the open box
	if (const char* t = std::getenv("RON_GAME_MENU")) r->openGameMenu(std::atoi(t));  // 1 the game menu, 2 game over, 5 the statistics
	if (o.play >= 0) r->setLocalPlayer(o.play);
	for (const AppOptions::Select& s : o.selects) {
		if (s.frame < 0) r->selectWho_objects_buildings(s.who, s.objs, s.builds);
	}
	if (o.build_page >= 0) r->setBuildPage(o.build_page);
	if (o.place_type >= 0) {
		r->startPlacement(o.place_type);
		r->previewPlacementAtWorldX_y(o.place_x, o.place_y);
		if (o.place_click) r->placeAtWorldX_y_modifiers(o.place_x, o.place_y, 0);
	}
	if (o.end_tech >= 0) r->testSetEndTech(o.end_tech);
	for (int32_t t : o.techs) r->testGrantTech(t);
	for (const AppOptions::Spawn& b : o.spawn_builds) std::printf("spawn-build %d@%d -> o %d\n", b.who, b.type, r->testSpawnBuild(b.who, b.type, b.x, b.y));
	for (const AppOptions::Spawn& b : o.spawn_units) std::printf("spawn-unit %d@%d -> o %d\n", b.who, b.type, r->testSpawnUnit(b.who, b.type, b.x, b.y));
	if (o.diplo) r->testOpenDiplo();
	if (o.stock >= 0) r->testSetStock(o.stock);
	for (const AppOptions::Queue& q : o.queues) r->queueWho_building_type_count(q.who, q.o, q.type, q.n);
	for (int f = 0; f <= o.frames && r->simulating(); f++) {
		for (const AppOptions::Move& m : o.moves) {
			if (m.frame == f && !r->issueMoveWho_objects_x_y(m.who, m.objs, m.x, m.y))
				std::fprintf(stderr, "--move for leader %d issued nothing\n", m.who);
		}
		for (const AppOptions::Attack& k : o.attacks) {
			if (k.frame == f && !r->issueAttackWho_objects_targetWho_target(k.who, k.objs, k.twho, k.to))
				std::fprintf(stderr, "--attack for leader %d issued nothing\n", k.who);
		}
		for (const AppOptions::Select& s : o.selects) {
			if (s.frame == f) r->selectWho_objects_buildings(s.who, s.objs, s.builds);
		}
		for (const AppOptions::Option& t : o.options) {
			if (t.frame != f) continue;
			// As the card runs it: the option's button, then the page and the building button.
			// --option 57:GOOD@F / 60:GOOD@F (market), 47:TYPE@F / 48:TYPE@F (train / research at the selected buildings)
			if (t.option == hud::kOptBuy || t.option == hud::kOptSell || t.option == hud::kOptTrain || t.option == hud::kOptResearch) {
				r->runCardOption_object(t.option, t.menu);
				continue;
			}
			r->runCardOption_object(t.option < 0 ? hud::kOptCancel : t.option, -1);
			if (t.menu >= 0) r->setBuildPage(t.menu);
			if (t.type >= 0) r->runCardOption_object(1000, t.type);
		}
		for (const AppOptions::Key& k : o.keys) {
			if (k.frame == f) r->handleKey(k.e);
		}
		for (const AppOptions::At& t : o.clicks) {
			if (t.frame != f) continue;
			r->testClick(int(t.x), int(t.y));
		}
		for (const AppOptions::At& t : o.cursors) {
			if (t.frame == f) r->setCursorWorldX_y(t.x, t.y);
		}
		for (const AppOptions::At& t : o.looks) {
			if (t.frame == f) r->lookAtX_y(t.x, t.y);
		}
		for (const AppOptions::Zoom& t : o.zooms) {
			if (t.frame == f) r->_zoom = t.level;
		}
		for (const AppOptions::Save& sv : o.saves) {
			if (sv.frame != f) continue;
			std::string e;
			if (r->saveGame(sv.path, &e)) std::printf("save: wrote %s at frame %d\n", sv.path.c_str(), r->simFrame());
			else std::fprintf(stderr, "save: %s\n", e.c_str());
		}
		if (f < o.frames) r->stepSimulation(1);
	}
	if (resume || !o.saves.empty()) std::printf("state checksum at frame %d: %08x, script %08x\n", r->simFrame(), r->stateChecksum(), r->scriptChecksum());
	if (o.hover_x >= 0) r->hoverNow(o.hover_x, o.hover_y);
	if (o.select_all) r->selectAll();
	r->onExit = [this](bool q) {
		if (q) quit_ = true;
		else returnToMenu_ = true;  // swapped after the event that asked for it
	};
	return r;
}

int App::snapshot(const AppOptions& o) {
	if (o.menu) {
		auto fe = std::make_unique<FrontEnd>();
		std::string err;
		if (!fe->init(dir_, &err)) {
			std::fprintf(stderr, "%s\n", err.c_str());
			return 1;
		}
		fe->host = this;
		menu_ = std::move(fe);
		const bool lan = o.menu_screen == "lobby" || o.menu_screen == "join";
		menu_->showScreen(o.menu_screen.empty() || o.menu_screen == "setup" ? std::string("main") : lan ? std::string("netsearch") : o.menu_screen);
		// LAN lobby checks: "lobby" hosts, "join" joins RON_JOIN (127.0.0.1); RON_LOBBY_WAIT seconds of lobby traffic
		// before the snapshot, RON_LOBBY_CHAT a chat line, RON_LOBBY_READY the client's Ready.
		if (o.menu_screen == "lobby") frontEndLanCreate();
		if (o.menu_screen == "join") frontEndLanJoin(std::getenv("RON_JOIN") ? std::getenv("RON_JOIN") : "127.0.0.1");
		if (lan) {
			const double wait = std::getenv("RON_LOBBY_WAIT") ? std::atof(std::getenv("RON_LOBBY_WAIT")) : 1.0;
			bool chatted = false, readied = false;
			for (int i = 0; i < int(wait * 20); i++) {
				lanTick();
				menu_->tick();
				const bool open = menu_->setupOpen() && lobby_;
				if (open && !chatted && std::getenv("RON_LOBBY_CHAT")) {
					chatted = true;
					lobbyLocal(Lobby::msg_chat(std::getenv("RON_LOBBY_CHAT")));
				}
				if (open && i == 10 && std::getenv("RON_LOBBY_SCENARIO") && g_lan && g_lan->is_host()) {
					// Game Rules -> Scenario, then rules27's N-th scenario (a host check)
					const std::vector<SetupRow>& rows = lobby_->host_rows();
					for (size_t r = 0; r < rows.size(); r++)
						if (rows[r].rule == 6)
							for (size_t v = 0; v < rows[r].values.size(); v++)
								if (rows[r].values[v] == 10) lobbyLocal(Lobby::msg_change(int(r), 0, int(v)));
					for (size_t r = 0; r < rows.size(); r++)
						if (rows[r].rule == 27) lobbyLocal(Lobby::msg_change(int(r), 0, std::atoi(std::getenv("RON_LOBBY_SCENARIO"))));
				}
				if (open && !readied && std::getenv("RON_LOBBY_READY") && g_lan && !g_lan->is_host()) {
					readied = true;
					lobbyReady_ = true;
					lobbyLocal(Lobby::msg_ready(true));
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
			}
		}
		if (o.menu_screen == "mods") menu_->showMods();
		if (o.menu_screen == "ctw" && std::getenv("RON_CTW_CAMPAIGN")) menu_->ctwTestStart(std::atoi(std::getenv("RON_CTW_CAMPAIGN")));
		if (o.menu_screen == "ctw" && ctw_ && ctw_->game && ctw_->battle_pending && std::getenv("RON_CTW_TEST") &&
		    std::string(std::getenv("RON_CTW_TEST")).rfind("battle", 0) == 0) {  // the battle's first frame: ConquestStartWin
			ctw_->battle_pending = false;
			g_setup = ron::net::ctw_battle_setup(*ctw_->game);
			g_ctw = ctw_->game.get();
			AppOptions go = o;
			go.menu = false, go.scenario = g_setup.scenario, go.difficulty = ctw_->game->difficulty, go.seed = ctw_->game->seed;
			std::string err;
			auto r = makeGame(go, true, &err);
			if (!r) {
				std::fprintf(stderr, "%s\n", err.c_str());
				return 1;
			}
			if (std::string(std::getenv("RON_CTW_TEST")) == "battle-pointer") r->testCtwCloseObjectives();
			return r->snapshotTo_width_height_scale(o.snapshot, o.w, o.h, o.ui_scale) ? 0 : 1;
		}
		if (o.menu_screen == "setup")
			openSetup(std::getenv("RON_SETUP_MAP") ? std::getenv("RON_SETUP_MAP") : "scenario/Custom/skirmish/skirmish.scx",
			          std::getenv("RON_SETUP_PEERS") ? std::atoi(std::getenv("RON_SETUP_PEERS")) : 2, 2,
			          [](const auto&, const auto&, const auto&) {});  // look check
		// RON_UPDATE_WAIT: the update check runs and answers before the snapshot (the main menu's update bar).
		if (std::getenv("RON_UPDATE_WAIT")) {
			updater::start_check();
			for (int i = 0; i < 150 && updater::status() == updater::Status::Checking; ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		// RON_MENU_MOVE="x,y": the mouse moved there (no click) before the snapshot (hover checks).
		if (const char* m = std::getenv("RON_MENU_MOVE")) {
			double x = 0, y = 0;
			if (std::sscanf(m, "%lf,%lf", &x, &y) == 2) menu_->mouseMoved(Pt(x, y));
		}
		// RON_MENU_CLICKS="x,y;x,y": left clicks at those 1024 x 768 canvas points before the snapshot (input checks).
		if (const char* c = std::getenv("RON_MENU_CLICKS")) {
			for (const char* q = c; q && *q;) {
				double x = 0, y = 0;
				if (std::sscanf(q, "%lf,%lf", &x, &y) != 2) break;
				menu_->mouseMoved(Pt(x, y));
				menu_->mouseDown_clicks(Pt(x, y), 1);
				menu_->mouseUp(Pt(x, y));
				q = std::strchr(q, ';');
				if (q) ++q;
			}
		}
		return menu_->snapshotTo(o.snapshot, o.w, o.h, o.ui_scale) ? 0 : 1;
	}
	std::string err;
	auto r = makeGame(o, true, &err);
	if (!r) {
		std::fprintf(stderr, "%s\n", err.c_str());
		return 1;
	}
	return r->snapshotTo_width_height_scale(o.snapshot, o.w, o.h, o.ui_scale) ? 0 : 1;
}

int App::start(const AppOptions& o) {
	if (!o.snapshot.empty()) return snapshot(o);
	if (o.menu) {
		const std::string s = o.menu_screen == "setup" ? "main" : o.menu_screen;
		if (!showMenu(s)) return 1;
		if (o.menu_screen == "mods") menu_->showMods();
		if (o.menu_screen == "setup")
			openSetup(std::getenv("RON_SETUP_MAP") ? std::getenv("RON_SETUP_MAP") : "scenario/Custom/skirmish/skirmish.scx",
			          std::getenv("RON_SETUP_PEERS") ? std::atoi(std::getenv("RON_SETUP_PEERS")) : 2, 2,
			          [](const auto&, const auto&, const auto&) {});
		return -1;
	}
	std::string err;
	game_ = makeGame(o, false, &err);
	if (!game_) {
		std::fprintf(stderr, "%s\n", err.c_str());
		alert(shell_->native_window(), "Could not load the scenario", err);
		return 1;
	}
	game_->updateTitle();
	game_->startInteractive();
	return -1;
}

std::string App::closeGame() {
	if (!game_) return {};
	std::string e;
	const std::string rec = game_->writeRecording(&e);
	if (!rec.empty()) std::printf("recorded game: %s\n", rec.c_str());
	else if (!e.empty()) std::fprintf(stderr, "recorded game: %s\n", e.c_str());
	game_.reset();
	return rec;
}

void App::shutdown() {
	closeGame();
	menu_.reset();
	g_lan.reset();
}

// ---------------------------------------------------------------- menu <-> game

bool App::showMenu(const std::string& screen) {
	closeGame();  // before g_lan goes: the recording goes to the Multi folder for a LAN game
	g_lan.reset();
	lanState_ = Lan::None;
	auto m = std::make_unique<FrontEnd>();
	std::string err;
	if (!m->init(dir_, &err)) {
		alert(shell_->native_window(), "Could not open the menu", err);
		return false;
	}
	m->host = this;
	m->win = shell_;
	m->showScreen(screen.empty() ? std::string("main") : screen);  // the game opens on its Main Menu
	m->startInteractive();
	menu_ = std::move(m);
	shell_->set_title("OpenRiseOfNations");
	return true;
}

// The game's screen resolution (Options > Graphics > Resolution, prefs "Resolution" = "WxH"): the UI is laid out in
// that many pixels (the original has no UI scaling: a higher resolution shows more map) and the frame is scaled to the
// window. "" (the default) uses the window's own points.
float App::uiScale() {
	const Sz w = shell_->window_size(), d = shell_->drawable_size();
	const float backing = w.width > 0 ? float(d.width / w.width) : 1.0f;
	int rw = 0, rh = 0;
	if (std::sscanf(prefs::get("Resolution").c_str(), "%dx%d", &rw, &rh) == 2 && rw >= 640 && rh >= 480 && d.width > 0) {
		// Fit the chosen resolution inside the drawable (the other axis gets more map, as a wider screen would).
		return std::min(float(d.width) / float(rw), float(d.height) / float(rh));
	}
	return backing;
}

// The language (Options > Game > Language, prefs "Language"): the saved choice, else the system's when the install
// has it, else English (LocalizationManager falls back the same way from Steam's language).
void App::apply_language() {
	try {
		const ron::GameFiles files(dir_);
		const std::vector<ron::Language> avail = ron::available_languages(files);
		std::string want = std::getenv("RON_LANG") ? std::getenv("RON_LANG") : prefs::get("Language");  // RON_LANG: checks
		if (want.empty() && shell_) want = shell_->system_language();
		ron::Language l = ron::parse_language(want);
		if (std::find(avail.begin(), avail.end(), l) == avail.end()) l = ron::Language::English;
		ron::set_current_language(l);
	} catch (const std::exception&) {
		ron::set_current_language(ron::Language::English);
	}
}

// Window points -> UI pixels.
Pt App::toUi(Pt p) {
	const Sz w = shell_->window_size(), d = shell_->drawable_size();
	const float backing = w.width > 0 ? float(d.width / w.width) : 1.0f;
	const double f = double(backing) / double(uiScale());
	return Pt(p.x * f, p.y * f);
}

void App::frontEndLoad(const std::string& path) {
	if (g_lan && g_lan->is_host() && !g_lan->setup_received()) {  // hosting: resume the save with the LAN players
		g_setup = ron::net::Setup();
		lobbyLoad_ = path;
		lanState_ = Lan::Lobby;
		menu_->openDialog(lobbyText(), {"Start", "Cancel"}, [this](int b, const std::string&) { lobbyChoice(b); });
		return;
	}
	g_lan.reset();
	startGame({}, -1, 0, path);  // makeGame takes the scenario, seed, difficulty and setup from the save
}

// RecordGame::init_playback then Game::run_playback: the chosen recording, played back solo.
void App::frontEndPlayback(const std::string& path) {
	g_lan.reset();
	startGame({}, -1, 0, path, true);
}

// TopMenu "editor": ScenarioEditor::load_map, the chosen scenario in the editor (its end reopens the list).
void App::frontEndEditor(const std::string& path) {
	g_lan.reset();
	startGame(path, -1, 12345, {}, false, true);
}

void App::startGame(const std::string& scenario, int difficulty, uint32_t seed, const std::string& load, bool playback, bool editor) {
	// The scripts' open_file / close_file profile files (skilltestresults.xml ...) live in the preferences folder.
	ron::sim::set_script_profile_dir(pref_dir());
	if (menu_) {
		menu_->setBusy("Loading…");
		drawFrame();
	}
	AppOptions o;
	o.scenario = scenario;
	o.difficulty = difficulty;
	o.seed = seed;
	o.load = load;
	o.playback = playback;
	o.editor = editor;
	std::string err;
	auto r = makeGame(o, false, &err);
	if (!r) {
		g_lan.reset();
		if (menu_) {
			menu_->setBusy(nullptr);
			menu_->showError((load.empty() ? "Could not load the scenario: " : playback ? "Could not play the recorded game: " : "Could not load the saved game: ") + err);
		}
		return;
	}
	if (menu_) menu_->stopAudio();
	menu_.reset();
	game_ = std::move(r);
	game_->updateTitle();
	game_->startInteractive();
}

// The enabled mods (Steam Workshop window: prefs ModsOrder / ModsEnabled) as the file overlay.
void App::apply_mods() {
	std::vector<std::string> ids;
	const std::vector<ron::mods::Mod> all = WorkshopWin::installed(dir_, &ids);
	ron::mods::set_active(ids.empty() ? std::vector<std::string>{} : ron::mods::roots_for(all, ids));
}

// ---------------------------------------------------------------- FrontEndHost

void App::frontEndChangeFolder() {
	const std::string d = pick_folder(shell_->native_window(), "Choose the Rise of Nations folder", dir_);
	if (d.empty()) {
		menu_->openDialog("Folder of Rise of Nations (with Data and scenario in it):", {"OK", "Cancel"},
		                  [this](int b, const std::string& value) {
			                  shell_->text_input(false);
			                  if (b != 0 || value.empty()) return;
			                  if (!launcher::looks_like_install(value)) {
				                  menu_->showError("The folder must contain the game's Data and scenario folders.");
				                  return;
			                  }
			                  launcher::remember_install(value);
			                  dir_ = value;
			                  showMenu("main");
		                  },
		                  true, dir_);
		return;
	}
	if (!launcher::looks_like_install(d)) {
		alert(shell_->native_window(), "Not a Rise of Nations folder", "The folder must contain the game's Data and scenario folders.");
		return;
	}
	launcher::remember_install(d);
	dir_ = d;
	showMenu("main");
}

// WorkshopWin closed with changed mods (or Reload Assets): the original restarts itself; here the overlay is applied
// and the menu rebuilt over the new files.
void App::frontEndModsChanged() {
	apply_mods();
	showMenu("main");
}

// Options > Player > Display Language: the new language at once (the menu is rebuilt with its strings and fonts).
void App::frontEndLanguageChanged() {
	apply_language();
	showMenu("options");
}

// Options > Graphics: full screen now; the resolution is read every frame (uiScale).
void App::frontEndDisplayChanged() {
	shell_->set_fullscreen(prefs::get_int("Fullscreen", 0) != 0);
}

// TopMenu "lan": the Game Browser (NetSearchWin; frontEndLanCreate / frontEndLanJoin below).
void App::frontEndMultiplayer() {
	g_lan.reset();
	lobby_.reset();
	if (menu_) menu_->showNetSearch();
}

// ---------------------------------------------------------------- the LAN setup lobby (lobby.hpp)

setup_screen::Texts App::setupTexts() {
	setup_screen::Texts tx;
	tx.you = prefs::get("PlayerName", "Player");
	tx.computer = menu_->locString(0x10298, tx.computer);
	tx.closed = menu_->locString(0x10234, tx.closed);
	tx.human = menu_->locString(0x1020c, tx.human);
	tx.random = setup_screen::trim(menu_->locString(0x102d4, tx.random));
	tx.scenario = menu_->locString(0x10338, tx.scenario);
	const uint32_t heads[5] = {0x108c4, 0x108d8, 0x108ec, 0x10914, 0x10928};  // SetupWinPlayers::on_redraw
	for (int k = 0; k < 5; k++) tx.headers[size_t(k)] = menu_->locString(heads[k], tx.headers[size_t(k)]);
	return tx;
}

// NetSearchWin Create: NetSys host, then SetupWin with PLAYERSWINMP on a random map (the Quick Battle rules); the
// clients join it from their Game Browser.
void App::frontEndLanCreate() {
	g_lan.reset();
	lobby_.reset();
	auto lan = std::make_unique<ron::net::Lan>();
	std::string err;
	if (!lan->host(ron::net::kPort, &err)) {
		menu_->showError("Could not host: " + err);
		return;
	}
	auto files = std::make_shared<ron::GameFiles>(dir_);
	auto rules = std::make_shared<ron::sim::Rules>();
	std::vector<std::string> tribes;
	try {
		ron::sim::LoadOptions lo;
		lo.lang_suffix = ron::language_suffix(ron::current_language());
		lo.masks = false;
		*rules = ron::sim::load_rules(*files, lo);
		tribes = setup_screen::nation_names(*rules);
	} catch (const std::exception& e) {
		menu_->showError(std::string("Could not read the rules: ") + e.what());
		return;
	}
	const setup_screen::Texts tx = setupTexts();
	std::vector<int32_t> whos;
	std::vector<SetupRow> rows = setup_screen::build_random(*files, tribes, rules.get(), tx, 2, 2, whos);
	// A LAN game may also play a scenario: Game Rules gets "Scenario" (10) and rules27 lists the scenario files
	// (SetupWin::filetype_combo 0x4b: the install's scenarios, by name).
	lobbyScenarios_.clear();
	lobbyScenApplied_.clear();
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const fs::path root = fs::path(dir_) / "scenario" / "Custom";
		for (fs::recursive_directory_iterator it(root, ec), e; !ec && it != e; it.increment(ec)) {
			std::string ext = it->path().extension().string();
			for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
			if (ext == ".scx") lobbyScenarios_.push_back(fs::relative(it->path(), dir_, ec).generic_string());
		}
		std::sort(lobbyScenarios_.begin(), lobbyScenarios_.end());
	}
	if (SetupRow* gr = setup_screen::find_rule(rows, 6); gr && !lobbyScenarios_.empty()) {
		*gr = setup_screen::rule_row(rules.get(), 6, "game_rules", 12, 0, {0, 1, 2, 3, 4, 5, 9, 10});
		setup_screen::alphabetize(*gr, 2);
		SetupRow scen;
		scen.rule = 27;
		scen.label = tx.scenario;
		scen.cells = {{}};
		for (const std::string& p : lobbyScenarios_) scen.cells[0].push_back(setup_screen::map_title(p));
		scen.sel = {0};
		rows.push_back(scen);
		setup_screen::update(rows);
	}
	lobby_ = std::make_unique<Lobby>();
	lobby_->init_host(std::move(rows), tx, tx.you);
	lobbyFiles_ = files;
	g_lan = std::move(lan);
	menu_->openSetup(true, tx.headers, lobby_->view(), [this](bool start) {
		if (!start) lobbyLeave();
	});
	FrontEnd::SetupLobby hooks;
	hooks.edit = [this](int row, int cell, int sel) { lobbyLocal(Lobby::msg_change(row, cell, sel)); };
	hooks.chat = [this](const std::string& t) { lobbyLocal(Lobby::msg_chat(t)); };
	hooks.start = [this]() { lobbyStart(); };
	menu_->setSetupLobby(hooks);
	lobbyRefresh();
}

// NetSearchWin Join / Join IP: connect, send the profile name; the setup opens with the host's first state.
void App::frontEndLanJoin(const std::string& address) {
	g_lan.reset();
	lobby_.reset();
	menu_->setBusy("…");
	drawFrame();
	auto lan = std::make_unique<ron::net::Lan>();
	std::string err;
	const bool ok = lan->join(address, ron::net::kPort, &err);
	menu_->setBusy(nullptr);
	if (!ok) {
		menu_->showError("Could not join: " + err);
		return;
	}
	lan->send_name(prefs::get("PlayerName", "Player"));
	g_lan = std::move(lan);
	lobby_ = std::make_unique<Lobby>();
	lobbyShown_ = false, lobbyReady_ = false;
	lanState_ = Lan::Joined;
}

// The local player's message: the host applies it at once, a client sends it to the host.
void App::lobbyLocal(const std::vector<uint8_t>& msg) {
	if (!g_lan || !lobby_) return;
	if (g_lan->is_host()) {
		if (lobby_->apply(0, msg)) {
			lobbyFitScenario();
			lobbyRefresh();
		}
	} else {
		g_lan->lobby_send(0, msg);
	}
}

void App::lobbyRefresh() {
	if (!lobby_ || !menu_) return;
	const bool host = g_lan && g_lan->is_host();
	if (host)
		for (const auto& p : g_lan->lobby_peers()) g_lan->lobby_send(p.id, lobby_->state(p.id));
	FrontEnd::SetupLobby st;
	std::vector<SetupRow> rows = lobby_->view();
	for (size_t r = 0; r < rows.size(); r++) {
		st.ready.push_back(lobby_->ready_of_row(r));
		st.mine.push_back(lobby_->row_is_mine(r));
		st.human.push_back(lobby_->row_is_human(r));
	}
	st.lines = lobby_->chat();
	if (!host)  // our Ready as the host last sent it (the host clears it when it changes the game)
		for (size_t r = 0; r < rows.size(); r++)
			if (st.mine[r]) lobbyReady_ = st.ready[r];
	st.isHost = host;
	st.canStart = host && lobby_->all_ready();
	menu_->updateSetupLobby(std::move(rows), st);
}

// SetupWin Start (host): the rows read back as for a random map, the peers in their connection order.
void App::lobbyStart() {
	if (!g_lan || !lobby_ || !g_lan->is_host() || !lobbyFiles_) return;
	const auto peers = g_lan->lobby_peers();
	const int npeers = int(peers.size()) + 1;
	const std::vector<SetupRow> rows = lobby_->rows_for_start(peers);
	std::vector<ron::net::Setup::Player> players;
	ron::net::Setup::Options o;
	std::string path;
	const uint32_t seed = std::random_device{}();
	std::string err;
	if (!lobbyScenApplied_.empty()) {
		// A scenario: slot k plays the scenario's k-th nation; its own settings (no option is sent).
		path = lobbyScenApplied_;
		std::vector<int32_t> whos;
		try {
			ron::GameFiles files(dir_);
			for (const ron::ScenarioPlayer& p : ron::mapgen::load_scenario(files, path).players)
				if (p.who != ron::sim::kGaiaWho) whos.push_back(p.who);
		} catch (const std::exception& e) {
			err = e.what();
		}
		std::vector<int> count(size_t(npeers), 0);
		size_t k = 0;
		for (const SetupRow& r : rows) {
			if (r.rule >= 0) continue;
			const size_t slot = k++;
			if (!r.visible || slot >= whos.size()) continue;
			ron::net::Setup::Player pl;
			pl.who = whos[slot];
			pl.peer = r.sel[0] >= 2 ? r.sel[0] - 2 : -1;
			pl.tribe = r.sel[1], pl.color = r.sel[2], pl.difficulty = r.sel[3];
			pl.team = r.sel[4] > 0 ? r.sel[4] - 1 : -1;
			if (pl.peer >= 0 && pl.peer < npeers) count[size_t(pl.peer)]++;
			players.push_back(pl);
		}
		if (err.empty() && !std::all_of(count.begin(), count.end(), [](int c) { return c == 1; }))
			err = "Every human player (you and each LAN player) must play exactly one nation.";
	} else {
		err = setup_screen::read_random(rows, npeers, seed, *lobbyFiles_, path, players, o);
	}
	if (!err.empty()) {
		menu_->showError(err);
		return;
	}
	const int difficulty = 2;
	lobby_.reset();
	lobbyFiles_.reset();
	if (peers.empty()) {  // nobody joined: a solo game with this setup
		g_lan.reset();
		g_setup = ron::net::Setup();
		g_setup.players = players;
		g_setup.scenario = path;
		g_setup.options = o;
		startGame(path, difficulty, seed);
		return;
	}
	ron::net::Setup s;
	s.scenario = path;
	s.seed = seed;
	s.difficulty = difficulty;
	s.seats.assign(size_t(npeers), -1);
	s.players = players;
	s.options = o;
	g_lan->start(s);
	startGame(path, difficulty, s.seed);
}

// SetupWin::do_scen_changes: Game Rules "Scenario" fits the slots to the chosen scenario: as many slots as it has
// nations (their nation and colour from the file), the humans in the slots past it moved to a free one, the rest
// closed. Back to a random map: every slot again.
void App::lobbyFitScenario() {
	if (!lobby_ || !g_lan || !g_lan->is_host()) return;
	std::vector<SetupRow>& rows = lobby_->host_rows();
	std::vector<int>& own = lobby_->owners();
	const bool scen = setup_screen::value_of(rows, 6, 0) == 10 && !lobbyScenarios_.empty();
	const std::string path = scen ? lobbyScenarios_[size_t(std::clamp(setup_screen::value_of(rows, 27, 0), 0, int(lobbyScenarios_.size()) - 1))] : "";
	if (path == lobbyScenApplied_) return;
	lobbyScenApplied_ = path;
	std::vector<ron::ScenarioPlayer> sp;
	if (!path.empty()) {
		try {
			ron::GameFiles files(dir_);
			for (const ron::ScenarioPlayer& p : ron::mapgen::load_scenario(files, path).players)
				if (p.who != ron::sim::kGaiaWho) sp.push_back(p);
		} catch (const std::exception& e) {
			std::fprintf(stderr, "lobby: %s: %s\n", path.c_str(), e.what());
		}
	}
	const size_t n = path.empty() ? own.size() : std::min(sp.size(), own.size());
	size_t k = 0;
	for (SetupRow& r : rows) {
		if (r.rule >= 0) continue;
		const size_t slot = k++;
		r.visible = slot < n;
		if (!path.empty() && slot < n) {
			r.sel[1] = std::clamp(sp[slot].tribe, 0, std::max(0, int(r.cells[1].size()) - 1));
			r.sel[2] = std::clamp(sp[slot].color, 0, 8);
			if (own[slot] == Lobby::kClosed) own[slot] = Lobby::kComputer;  // a scenario's nations all play
		}
	}
	for (size_t s = n; s < own.size(); s++) {
		if (own[s] >= 0)  // a human past the scenario's nations: the first computer slot in it
			for (size_t t = 0; t < n; t++)
				if (own[t] == Lobby::kComputer) {
					own[t] = own[s];
					break;
				}
		own[s] = Lobby::kClosed;
	}
	lobby_->refresh();
}

void App::lobbyLeave(const std::string& error) {
	g_lan.reset();
	lobby_.reset();
	lobbyFiles_.reset();
	lobbyShown_ = false;
	lanState_ = Lan::None;
	if (!menu_) return;
	if (menu_->setupOpen()) menu_->showNetSearch();
	if (!error.empty()) menu_->showError(error);
}

void App::frontEndPlay(const std::string& scenario, int difficulty) {
	g_setup = ron::net::Setup();
	if (g_lan && g_lan->is_host() && !g_lan->setup_received()) {
		lobbyLoad_.clear();
		lobbyScenario_ = scenario;
		lobbyDifficulty_ = difficulty;
		lanState_ = Lan::Lobby;
		menu_->openDialog(lobbyText(), {"Start", "Cancel"}, [this](int b, const std::string&) { lobbyChoice(b); });
		return;
	}
	if (difficulty < 0) {  // tutorials: as authored
		startGame(scenario, difficulty, 12345);
		return;
	}
	openSetup(scenario, 1, difficulty,
	          [this, difficulty](const std::string& path, const std::vector<ron::net::Setup::Player>& players,
	                             const ron::net::Setup::Options& o) {
		          g_setup.players = players;
		          g_setup.scenario = path;
		          g_setup.options = o;
		          startGame(path, difficulty, 12345);
	          });
}

// ---------------------------------------------------------------- Conquer the World

CtwSession* App::frontEndCtwSession() {
	if (!ctw_) {
		auto s = std::make_unique<CtwSession>();
		std::string err;
		if (!s->load(dir_, &err)) {
			std::fprintf(stderr, "ctw: %s\n", err.c_str());
			return nullptr;
		}
		ctw_ = std::move(s);
	}
	return ctw_.get();
}

// ConquestWin's battle: Game::run_solo -> Setup::build_game with the campaign's setup (net::ctw_battle_setup), the
// campaign's layer added by MapRenderer::init through g_ctw.
void App::startCtwBattle() {
	if (!ctw_ || !ctw_->game || !ctw_->battle_pending) return;
	ron::sim::CtwGame& g = *ctw_->game;
	ctw_->battle_pending = false;
	std::string err;
	try {
		g_setup = ron::net::ctw_battle_setup(g);
	} catch (const std::exception& e) {
		err = e.what();
	}
	if (err.empty()) {
		g_lan.reset();
		g_ctw = &g;
		ctw_->in_battle = true;
		startGame(g_setup.scenario, g.difficulty, g.seed);
	}
	if (!game_) {  // not started: the battle counts as lost, and the campaign goes on
		std::fprintf(stderr, "ctw: the battle could not be started%s%s\n", err.empty() ? "" : ": ", err.c_str());
		g_ctw = nullptr;
		g_setup = ron::net::Setup();
		ctw_->in_battle = false;
		const ron::sim::CtwOp op = ron::sim::ctw_battle_op(g, ron::sim::CtwBattleResult());
		ctw_->journal.ops.push_back(op);
		ron::sim::ctw_apply_op(g, op);
	}
}

// ConquestGame::process_results then ConquestWin::exec(1): the battle's outcome read from the game, then the map.
void App::finishCtwBattle() {
	ron::sim::CtwGame& g = *ctw_->game;
	ron::sim::CtwBattleResult r;
	if (game_ && game_->simGame()) r = ron::sim::ctw_read_battle(*game_->simGame(), g);
	ctw_->in_battle = false;
	g_ctw = nullptr;
	g_setup = ron::net::Setup();
	game_.reset();
	const ron::sim::CtwOp op = ron::sim::ctw_battle_op(g, r);
	ctw_->journal.ops.push_back(op);
	ron::sim::ctw_apply_op(g, op);
	ctw_->autosave();
	showMenu("ctw");
}

// ---------------------------------------------------------------- LAN lobby

std::string App::lobbyText() const {
	std::string ips;
	for (const std::string& ip : ron::net::Lan::local_addresses()) ips += (ips.empty() ? "" : ", ") + ip;
	return strf("Hosting a LAN game. Players join with this address: %s\n\nPlayers connected: %d (plus you). Press Start "
	            "when everyone is in.",
	            ips.empty() ? "?" : ips.c_str(), g_lan ? g_lan->clients() : 0);
}

void App::lobbyChoice(int b) {
	lanState_ = Lan::None;
	if (b != 0 || !g_lan) {
		lobbyLoad_.clear();
		g_lan.reset();
		return;
	}
	const std::string scenario = lobbyScenario_;
	const int difficulty = lobbyDifficulty_;
	const int peers = g_lan->clients() + 1;
	if (!lobbyLoad_.empty()) {
		// A saved game: as many players as when it was saved; every peer gets the file and replays it.
		const std::string path = lobbyLoad_;
		lobbyLoad_.clear();
		if (peers == 1) {  // nobody joined: a normal load
			g_lan.reset();
			startGame({}, -1, 0, path);
			return;
		}
		std::vector<uint8_t> bytes;
		savegame::Save save;
		std::string err;
		if (!savegame::read_file(path, bytes) || !savegame::parse(bytes, save, &err)) {
			g_lan.reset();
			menu_->showError("Could not load the saved game: " + (err.empty() ? path : err));
			return;
		}
		int need = 1;
		for (const ron::net::Setup::Player& pl : save.setup.players) need = std::max(need, pl.peer + 1);
		if (need != peers) {
			g_lan.reset();
			menu_->showError(strf("This game was saved with %d players; %d are connected.", need, peers));
			return;
		}
		ron::net::Setup s = save.setup;
		s.seats.assign(size_t(peers), -1);
		s.resume = std::move(bytes);
		g_lan->start(s);
		startGame({}, -1, 0, path);
		return;
	}
	if (peers == 1) {
		g_lan.reset();
		frontEndPlay(scenario, difficulty);  // nobody joined: a normal game
		return;
	}
	openSetup(scenario, peers, difficulty,
	          [this, difficulty, peers](const std::string& path, const std::vector<ron::net::Setup::Player>& players,
	                                    const ron::net::Setup::Options& o) {
		          if (!g_lan) return;
		          ron::net::Setup s;
		          s.scenario = path;
		          s.seed = std::random_device{}();
		          s.difficulty = difficulty;
		          s.seats.assign(size_t(peers), -1);
		          s.players = players;
		          s.options = o;
		          g_lan->start(s);
		          startGame(path, difficulty, s.seed);
	          });
}

// The game setup screen (apps/shared/setup_screen.hpp): players, nations, colours, difficulty, teams, options; for
// "random:" also the map style, size and start. `done` gets the map path (a generated map's random:... path).
void App::openSetup(const std::string& scenario, int peers, int difficulty,
                    std::function<void(const std::string&, const std::vector<ron::net::Setup::Player>&,
                                       const ron::net::Setup::Options&)> done) {
	const bool random = scenario == setup_screen::kRandomPath;
	ron::Scenario sc;
	std::vector<std::string> tribes;
	auto files = std::make_shared<ron::GameFiles>(dir_);
	auto rules = std::make_shared<ron::sim::Rules>();
	try {
		if (!random) sc = ron::mapgen::load_scenario(*files, scenario);
		ron::sim::LoadOptions lo;
		lo.lang_suffix = ron::language_suffix(ron::current_language());  // the categories and nations as displayed
		lo.masks = false;
		*rules = ron::sim::load_rules(*files, lo);
		tribes = setup_screen::nation_names(*rules);
	} catch (const std::exception& e) {
		menu_->showError(std::string("Could not read the map: ") + e.what());
		return;
	}
	const setup_screen::Texts tx = setupTexts();
	auto whos = std::make_shared<std::vector<int32_t>>();
	std::vector<SetupRow> rows =
	    random ? setup_screen::build_random(*files, tribes, rules.get(), tx, peers, difficulty, *whos)
	           : setup_screen::build(sc, setup_screen::map_title(scenario), tribes, rules.get(), tx, peers, difficulty, *whos);
	if (setup_screen::find_rule(rows, 5)) setup_screen::set_value(rows, 5, std::clamp(opt::get("game_speed"), 0, 3));
	menu_->openSetup(peers > 1, tx.headers, rows,
	                 [this, whos, peers, done, random, scenario, files](bool start) {
		                 if (!start) {
			                 g_lan.reset();
			                 return;
		                 }
		                 std::vector<ron::net::Setup::Player> players;
		                 ron::net::Setup::Options o;
		                 std::string path = scenario;
		                 const std::vector<SetupRow>& rows = menu_->setupRows();
		                 const std::string err =
		                     random ? setup_screen::read_random(rows, peers, std::random_device{}(), *files, path, players, o)
		                            : setup_screen::read(rows, *whos, peers, players, o);
		                 if (!err.empty()) {
			                 menu_->showError(err);
			                 return;
		                 }
		                 // Game Speed (rules5, solo): the speed the game starts at (Game::_speed reads the option).
		                 const int speed = setup_screen::value_of(rows, 5, -1);
		                 if (speed >= 0) prefs::set_int("opt.game_speed", speed);
		                 done(path, players, o);
	                 });
}

void App::lanTick() {
	if (!menu_ || !g_lan) return;
	g_lan->poll();
	if (lobby_ && g_lan->is_host()) {  // the host's lobby: arrivals, departures, the clients' messages, the advert
		bool changed = lobby_->sync_peers(g_lan->lobby_peers());
		for (const auto& [from, msg] : g_lan->lobby_take()) changed |= lobby_->apply(from, msg);
		if (changed) lobbyFitScenario();
		g_lan->advertise(NetSearchWin::advert(prefs::get("PlayerName", "Player"), int(g_lan->lobby_peers().size()) + 1, "Random Map"));
		if (changed) lobbyRefresh();
		return;
	}
	if (lanState_ == Lan::Lobby) {
		menu_->setDialogText(lobbyText());
	} else if (lanState_ == Lan::Joined) {
		if (g_lan->setup_received()) {
			lanState_ = Lan::None;
			lobby_.reset();
			lobbyShown_ = false;
			menu_->closeDialog();
			const ron::net::Setup s = g_lan->setup();
			if (!s.resume.empty()) {  // the host resumes a save: keep a copy and load it
				const std::string path = savegame::folder() + "/LAN game.ronsave";
				std::ofstream f(path, std::ios::binary | std::ios::trunc);
				f.write(reinterpret_cast<const char*>(s.resume.data()), std::streamsize(s.resume.size()));
				f.close();
				startGame({}, -1, 0, path);
				return;
			}
			startGame(s.scenario, s.difficulty, s.seed);
			return;
		}
		if (g_lan->failed()) {
			lobbyLeave(g_lan->error());
			return;
		}
		// The client's lobby: the host's state opens / refreshes the shared setup screen.
		bool changed = false;
		for (const auto& [from, msg] : g_lan->lobby_take()) changed |= lobby_ && lobby_->load_state(msg);
		if (changed && lobby_) {
			if (!lobbyShown_) {
				lobbyShown_ = true;
				const setup_screen::Texts tx = setupTexts();
				menu_->openSetup(true, tx.headers, lobby_->view(), [this](bool start) {
					if (!start) lobbyLeave();
				});
				FrontEnd::SetupLobby hooks;
				hooks.edit = [this](int row, int cell, int sel) { lobbyLocal(Lobby::msg_change(row, cell, sel)); };
				hooks.chat = [this](const std::string& t) { lobbyLocal(Lobby::msg_chat(t)); };
				hooks.toggleReady = [this]() {
					lobbyReady_ = !lobbyReady_;
					lobbyLocal(Lobby::msg_ready(lobbyReady_));
				};
				menu_->setSetupLobby(hooks);
			}
			lobbyRefresh();
		}
	}
}

// ---------------------------------------------------------------- frames and input

void App::drawFrame() {
	if (!shell_->begin_frame()) return;
	const Sz w = shell_->window_size(), d = shell_->drawable_size();
	if (game_) {
		game_->_uiScale = uiScale();
		game_->_ptToUi = float(toUi(Pt(1, 1)).x);
		game_->drawFrame(int(d.width), int(d.height));
	} else if (menu_) {
		menu_->drawFrame(int(d.width), int(d.height), w);
	}
	shell_->end_frame();
}

void App::frame() {
	if (!displayApplied_) {  // the saved full-screen choice, once the window is on screen
		displayApplied_ = true;
		if (prefs::get_int("Fullscreen", 0)) shell_->set_fullscreen(true);
	}
	if (menu_ && !nested_) menu_->tick();  // the campaign's step (its popups run nested frames)
	if (ctwBattleStart_ && !nested_) {
		ctwBattleStart_ = false;
		startCtwBattle();
	}
	if (returnToMenu_ && !nested_) {
		returnToMenu_ = false;
		if (ctw_ && ctw_->in_battle) finishCtwBattle();
		else if (game_ && game_->wantsPlayback()) {  // EndGameWin View Playback
			const bool multi = g_lan != nullptr;
			const std::string rec = closeGame();
			menuReturn_.clear();
			if (rec.empty()) showMenu("main");
			else {
				menuReturn_ = multi ? "mp_recorded" : "recorded";
				frontEndPlayback(rec);
				if (!game_) showMenu(menuReturn_);  // it did not start: its list
			}
		} else {
			const std::string back = menuReturn_.empty() ? std::string("main") : menuReturn_;
			menuReturn_.clear();
			showMenu(back);
		}
	}
	lanTick();
	drawFrame();
}

void* App::cursor_at(Pt p) { return game_ ? game_->cursorAt(toUi(p)) : menu_ ? menu_->cursor() : nullptr; }

void App::key(const KeyEvent& k) {
	if (menu_) {
		if (k.down) menu_->keyDown(k);
	} else if (game_) {
		game_->scriptFlags(k.modifierFlags);
		game_->scriptKey_down(k, k.down);
		if (k.down) game_->handleKey(k);
	}
}

void App::text(const std::string& utf8) {
	if (menu_) menu_->textInput(utf8.c_str());
	else if (game_) game_->textInput(utf8);
}

void App::mouse_moved(Pt p, bool left, bool right, Pt delta) {
	if (menu_) {
		if (left) menu_->mouseDragged(p);
		else menu_->mouseMoved(p);
	} else if (game_) {
		if (left || right) game_->uiMouseDragged_right_delta(toUi(p), !left && right, toUi(delta));
		else game_->uiMouseMoved(toUi(p));
	}
	shell_->set_cursor(cursor_at(p));
}

void App::mouse_down(Pt p, bool right, uint32_t mods, int clicks) {
	if (menu_) {
		if (!right) menu_->mouseDown_clicks(p, clicks);
		else menu_->mouseDownRight(p);
	} else if (game_) {
		game_->uiMouseDown_right_modifiers_clicks(toUi(p), right, mods, clicks);
	}
}

void App::mouse_up(Pt p, bool right, uint32_t mods) {
	if (menu_) {
		if (!right) menu_->mouseUp(p);
	} else if (game_) {
		game_->uiMouseUp_right_modifiers(toUi(p), right, mods);
	}
	shell_->set_cursor(cursor_at(p));
}

void App::scroll(Pt p, double dx, double dy, bool precise) {
	if (menu_) {
		menu_->scrollWheel_at(float(precise ? dy / 24.0 : dy), p);  // trackpad pixels -> wheel notches
	} else if (game_) {
		ScrollEvent s;
		s.dx = dx, s.dy = dy;
		s.precise = precise;
		game_->uiScrollWheel_at(s, toUi(p));
	}
}

void App::magnify(Pt p, float amount) {
	if (game_) game_->uiMagnify_at(amount, toUi(p));
}

void App::modifiers(uint32_t mods) {
	if (game_) game_->scriptFlags(mods);
}

void App::mouse_inside(bool inside) {
	if (game_) game_->setMouseInside(inside);
}
