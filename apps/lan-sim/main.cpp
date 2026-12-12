// ron-lan-sim: a headless LAN game between processes (or machines), for checking that the lockstep stays in sync across
// builds and CPU architectures (an Apple Silicon host against an x86-64 client, a Mac against a Windows PC). Each peer
// loads the scenario exactly as the game does (net::apply_setup), plays its own leader with a move order every 30
// frames to a pseudo-random point, and exchanges commands and state checksums through net::Lan.
//
// Usage: ron-lan-sim <game dir> <scenario.scx> --host [--peers N] [--frames F] [--save FILE] [--load FILE]
//        ron-lan-sim <game dir> <scenario.scx> --join ADDRESS [--frames F] [--save FILE]
// --save writes a saved game at the end (as the game's Save Game); --load (host) resumes one on every peer through
// Setup.resume, replaying its commands up to the saved frame, then plays --frames more.
// Prints the final frame, the state checksum and whether a desync was detected (exit code 2 on desync).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "assets/scenario.hpp"
#include "net/lan.hpp"
#include "../shared/savegame.hpp"
#include "net/setup.hpp"
#include "mapgen/mapgen.hpp"
#include "sim/snapshot.hpp"
#include "sim/anim_assets.hpp"
#include "sim/commands.hpp"
#include "sim/game.hpp"
#include "sim/rules.hpp"
#include "sim/script_host.hpp"
#include "sim/view.hpp"

using namespace ron;

int main(int argc, char** argv) {
	if (argc < 4) {
		std::fprintf(stderr, "usage: %s <game dir> <scenario.scx> --host [--peers N] | --join ADDRESS [--frames F]\n", argv[0]);
		return 1;
	}
	const std::string dir = argv[1], scen = argv[2];
	bool host = false;
	std::string join;
	int peers = 2, frames = 600;
	std::string save_to, load_from;
	for (int i = 3; i < argc; i++) {
		const std::string a = argv[i];
		if (a == "--host") host = true;
		else if (a == "--join" && i + 1 < argc) join = argv[++i];
		else if (a == "--peers" && i + 1 < argc) peers = std::atoi(argv[++i]);
		else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
		else if (a == "--save" && i + 1 < argc) save_to = argv[++i];
		else if (a == "--load" && i + 1 < argc) load_from = argv[++i];
	}
	auto sleep_ms = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
	net::Lan lan;
	std::string err;
	if (host) {
		if (!lan.host(net::kPort, &err)) {
			std::fprintf(stderr, "host: %s\n", err.c_str());
			return 1;
		}
		std::printf("hosting, waiting for %d client(s)...\n", peers - 1);
		while (lan.clients() < peers - 1) lan.poll(), sleep_ms(5);
		net::Setup s;
		s.scenario = scen;
		s.seed = 4242;
		s.difficulty = 2;
		if (!load_from.empty()) {
			savegame::Save sv;
			if (!savegame::read_file(load_from, s.resume) || !savegame::parse(s.resume, sv, &err)) {
				std::fprintf(stderr, "load: %s\n", err.c_str());
				return 1;
			}
			std::vector<uint8_t> bytes = std::move(s.resume);
			s = sv.setup;
			s.resume = std::move(bytes);
		}
		s.seats.assign(size_t(peers), -1);
		lan.start(s);
	} else {
		if (!lan.join(join, net::kPort, &err)) {
			std::fprintf(stderr, "join: %s\n", err.c_str());
			return 1;
		}
		while (!lan.setup_received() && !lan.failed()) lan.poll(), sleep_ms(5);
		if (lan.failed()) {
			std::fprintf(stderr, "join: %s\n", lan.error().c_str());
			return 1;
		}
	}
	const net::Setup setup = lan.setup();
	GameFiles files(dir);
	std::string path = setup.scenario;
	if (!files.resolve(path).empty()) path = files.resolve(path);
	Scenario sc = mapgen::load_scenario(files, path);
	const std::vector<int32_t> seats = net::apply_setup(sc, setup, lan.peers());
	lan.set_seats(seats);
	sim::Rules rules = sim::load_rules(files);
	sim::start_game(rules, sim::GameSetup());
	auto art = sim::load_anim_source(files, rules);
	auto g = std::make_unique<sim::Game>();
	g->anims = art.get();
	if (setup.difficulty >= 0) g->info.difficulty = uint8_t(setup.difficulty);
	net::apply_game_options(*g, setup, true);
	g->load(files, sc, rules, setup.seed);
	sim::script_host_load(*g, files, path, sc);
	const int32_t me = lan.seat();
	std::printf("peer %d of %d plays seat %d\n", lan.index(), lan.peers(), me);

	sim::CommandManager cm;
	cm.repeat_groups = false;
	std::vector<sim::Command> local;
	cm.sink = [&](int32_t play, std::vector<sim::Command>&& cmds) {
		if (play != me) return;
		for (auto& c : cmds) local.push_back(std::move(c));
	};
	if (!setup.resume.empty()) {  // resume: every peer replays the save's commands up to its frame
		savegame::Save sv;
		if (!savegame::parse(setup.resume, sv, &err)) {
			std::fprintf(stderr, "resume: %s\n", err.c_str());
			return 1;
		}
		size_t k = 0;
		if (!sv.snapshot.empty() && sv.snapshot_layout == sim::snapshot_layout() && !getenv("RON_NO_SNAPSHOT")) {
			if (!sim::snapshot_load(*g, sv.snapshot, &err)) {
				std::fprintf(stderr, "resume: %s\n", err.c_str());
				return 1;
			}
			cm.recorded = sv.commands, k = sv.commands.size();
			std::printf("resumed at frame %d from the snapshot\n", g->frame);
		} else {
			auto run = [&]() {
				while (k < sv.commands.size() && sv.commands[k].frame <= g->frame) cm.replay(*g, sv.commands[k++]);
			};
			while (g->frame < sv.frame) {
				run();
				const int32_t before = g->frame;
				g->do_frame();
				if (g->frame == before) { std::fprintf(stderr, "resume ended before the saved frame\n"); return 1; }
			}
			run();
			std::printf("resumed at frame %d (%zu commands)\n", g->frame, k);
		}
	}
	lan.begin(g->frame);
	sim::GameView view = sim::make_view(*g);
	const int32_t end = g->frame + frames;
	while (g->frame < end) {
		const int32_t f = g->frame;
		if (f % 30 == 0) {  // a move order for our idle-or-not units
			std::vector<int32_t> mine;
			for (const sim::UnitView& u : view.units)
				if (u.alive && u.who == me) mine.push_back(u.o);
			if (!mine.empty()) {
				uint32_t rng = 0x9E3779B9u ^ uint32_t(me * 7919) ^ uint32_t(f) * 2654435761u;  // from the frame: resumable
				rng = rng * 1664525u + 1013904223u;
				const int32_t x = int32_t((rng >> 8) % uint32_t(std::max(1, g->world.xs * 768)));
				rng = rng * 1664525u + 1013904223u;
				const int32_t y = int32_t((rng >> 8) % uint32_t(std::max(1, g->world.ys * 768)));
				cm.play = cm.play_who = me;
				if (cm.issue_move_to(*g, mine, x, y)) cm.process_turn(*g);
			}
		}
		lan.submit(f + setup.delay, local, net::state_checksum(*g, view));
		local.clear();
		const auto t0 = std::chrono::steady_clock::now();
		while (!lan.ready(f)) {
			if (lan.failed()) {
				std::fprintf(stderr, "frame %d: %s\n", f, lan.error().c_str());
				return 1;
			}
			if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(30)) {
				std::fprintf(stderr, "frame %d: timed out\n", f);
				return 1;
			}
			sleep_ms(1);
		}
		const size_t ev0 = g->events.size();
		for (const auto& [seat, cmds] : lan.take(f)) cm.execute(*g, seat, cmds);
		g->do_frame();
		for (size_t i = ev0; i < g->events.size(); i++) {  // Player::drop (a lost peer): "$PLAYERNAME0 dropped."
			const sim::GameEvent& e = g->events[i];
			if (e.kind == 29 && e.value == 0xf0f0) std::printf("frame %d: leader %d dropped\n", e.frame, e.other);
		}
		view = sim::make_view(*g);
		if (lan.desync()) break;
	}
	if (!save_to.empty()) {
		savegame::Save sv;
		sv.title = "lan-sim";
		sv.setup = setup;
		sv.local_play = me;
		sv.frame = g->frame;
		sv.commands = cm.recorded;
		sv.snapshot = sim::snapshot_save(*g);
		sv.snapshot_layout = sim::snapshot_layout();
		if (!savegame::write(save_to, sv, &err)) std::fprintf(stderr, "save: %s\n", err.c_str());
	}
	// Let the last packets (and a late desync report) arrive.
	for (int i = 0; i < 50; i++) lan.poll(), sleep_ms(2);
	std::printf("final frame %d checksum %08x rng %08x commands %zu %s\n", g->frame, net::state_checksum(*g, view), g->rng.seed(),
	            cm.recorded.size(), lan.desync() ? "DESYNC" : "in sync");
	if (lan.desync()) std::printf("desync first seen at frame %d\n", lan.desync_frame());
	return lan.desync() ? 2 : 0;
}
