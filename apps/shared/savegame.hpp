// Saved games. The simulation is deterministic (lockstep), so a save is the game's start (the Setup: scenario or
// random map, seed, difficulty, players, options) plus every command executed so far with its frame and seat, the
// way the original's .rcx replays are built (docs/replay-spec.md). Loading starts the same game and executes the
// commands again up to the saved frame. This is our own format, not the original's .rsv (a walk of the whole state).
//
// File (little endian): "RONSAVE\0", u32 version, str title, str setup blob (net::encode_setup), i32 local seat,
// i32 frame, u32 command count, then per command: i32 frame, i32 play, i32 play_who, str blob (net::encode_commands
// of that one command), u32 popup count, then per popup: i32 frame, i32 button (the answers to script popups, local
// input the simulation waits for). Version 2 adds, after the popups: u32 count, then per record: i32 frame, str
// change (what the scripts read of the interface, see Input), then u32 count, then per answer: i32 frame, u8 value
// (is_on_screen answers). Version 3 adds: u32 snapshot layout (ron::sim::snapshot_layout of the build that wrote it,
// 0 = none), u32 snapshot size, str snapshot (zlib): the whole simulation state at the saved frame, so loading skips
// the replay when this build can read it (the commands stay the fallback, and the history of later saves).
// str = u32 length + bytes.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "net/lan.hpp"
#include "sim/commands.hpp"
#include "sim/script_ui.hpp"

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
	// The interface state scripts read (ScriptInput: selection, armed command, cursor, camera, keys, panels...),
	// recorded each frame it changes so a resumed tutorial sees what the player saw. `change` is a full state
	// (first byte 0) or the byte runs that differ from the previous one (first byte 1).
	struct Input {
		int32_t frame = 0;
		std::vector<uint8_t> change;
	};
	std::vector<Input> inputs;
	struct Look {  // one is_on_screen answer, in call order
		int32_t frame = 0;
		uint8_t value = 0;
	};
	std::vector<Look> looks;
	// ron::sim::snapshot_save at `frame` (uncompressed in memory; empty = none) and the layout it was written with.
	std::vector<uint8_t> snapshot;
	uint32_t snapshot_layout = 0;
};

// ScriptInput state as bytes (every field but the on_screen and popup callbacks; `warnings` stands for the
// user_warnings bits the interface raised this frame, which are or-ed in).
std::vector<uint8_t> encode_input(const ron::sim::ScriptInput& in, uint32_t warnings);
// Records `state` after `prev` (empty = none) into `out` when it differs; returns false when nothing changed.
bool diff_input(const std::vector<uint8_t>& prev, const std::vector<uint8_t>& state, std::vector<uint8_t>& out);
// Applies a recorded change (empty: none) to the running state, then fills `in` from it (warnings or-ed into user_warnings).
bool apply_input(std::vector<uint8_t>& state, const std::vector<uint8_t>& change, ron::sim::ScriptInput& in);

// The folder that holds the saves (created on demand): Application Support/OpenRiseOfNations/Saves on the Mac,
// %APPDATA%\OpenRiseOfNations\Saves on Windows, ~/.local/share/OpenRiseOfNations/Saves elsewhere.
std::string folder();
// PlayerProfile::get_record_game_directory: the recorded games ("Recorded Games" beside "Saves"; multiplayer games
// in its "Multi" sub-folder, loc 0xf118), created on demand.
std::string records_folder(bool multi);
// A folder of the user's data beside "Saves" (the script editor's "Scripts"), created on demand.
std::string user_folder(const std::string& name);
// Replace an existing save only after all bytes, including the final buffered write, reached the file.
bool write_atomic(const std::string& path, std::string_view data, std::string* error = nullptr);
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
