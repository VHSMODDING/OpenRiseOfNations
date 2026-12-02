// Saved games. The simulation is deterministic (lockstep), so a save is the game's start (the Setup: scenario or
// random map, seed, difficulty, players, options) plus every command executed so far with its frame and seat, the
// way the original's .rcx replays are built (docs/replay-spec.md). Loading starts the same game and executes the
// commands again up to the saved frame. This is our own format, not the original's .rsv (a walk of the whole state).
//
// File (little endian): "RONSAVE\0", u32 version, str title, str setup blob (net::encode_setup), i32 local seat,
// i32 frame, u32 command count, then per command: i32 frame, i32 play, i32 play_who, str blob (net::encode_commands
// of that one command), u32 popup count, then per popup: i32 frame, i32 button (the answers to script popups, local
// input the simulation waits for). str = u32 length + bytes.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "net/lan.hpp"
#include "sim/commands.hpp"

namespace savegame {

struct Save {
	std::string title;  // what the load list shows
	ron::net::Setup setup;
	int32_t local_play = 0;
	int32_t frame = 0;
	std::vector<ron::sim::CommandManager::Record> commands;
	struct Popup {
		int32_t frame = 0, button = 0;
	};
	std::vector<Popup> popups;
};

// The folder that holds the saves (created on demand): Application Support/OpenRiseOfNations/Saves on the Mac,
// %APPDATA%\OpenRiseOfNations\Saves on Windows, ~/.local/share/OpenRiseOfNations/Saves elsewhere.
std::string folder();
bool write(const std::string& path, const Save& s, std::string* error);
bool read(const std::string& path, Save& s, std::string* error);
// The same from the file's bytes (a LAN host sends them in Setup.resume).
bool parse(const std::vector<uint8_t>& bytes, Save& s, std::string* error);
bool read_file(const std::string& path, std::vector<uint8_t>& bytes);

struct Entry {
	std::string path, title, detail;
};
// The saves in folder(), newest first.
std::vector<Entry> list();

}  // namespace savegame
