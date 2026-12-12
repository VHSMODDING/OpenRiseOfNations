// The LAN setup lobby: SetupWin with PLAYERSWINMP, the same screen on the host and on every client. The host owns
// the setup (setup_screen rows: 8 player slots, the map, the rules and the custom options); a client sees it and may
// change its own slot's nation, colour and team, tick Ready and chat. The host applies every change and sends the
// whole state back (net::Lan::lobby_send), so every screen shows the same setup.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "net/lan.hpp"
#include "setup_screen.hpp"

class Lobby {
public:
	// Slot owners: a client's connection id (> 0), the host (0), or these.
	static constexpr int kClosed = -2, kComputer = -1;

	// ---- host
	// The rows of setup_screen::build_random for a LAN game; the first slot is the host's, the second a computer.
	void init_host(std::vector<SetupRow> rows, const setup_screen::Texts& tx, const std::string& host_name);
	// The connected clients changed (Lan::lobby_peers): a newcomer takes the first computer / closed slot after the
	// host's, a leaver's slot becomes a computer. True when the setup changed.
	bool sync_peers(const std::vector<ron::net::Lan::Peer>& peers);
	// A lobby message from `from` (0 = the host's own screen). True when the setup changed.
	bool apply(int from, const std::vector<uint8_t>& msg);
	// The state every screen shows (the same for all; each client knows its id from it).
	std::vector<uint8_t> state(int to_id) const;
	bool all_ready() const;  // every client in a slot ticked Ready
	// The rows with the player cells resolved for setup_screen::read_random (ctl 0 closed, 1 computer, 2 + peer index).
	std::vector<SetupRow> rows_for_start(const std::vector<ron::net::Lan::Peer>& peers) const;

	// The host's rows and slot owners (the app fits the slots to a chosen scenario), then refresh().
	std::vector<SetupRow>& host_rows() { return rows_; }
	std::vector<int>& owners() { return owner_; }
	void refresh() {
		refresh_names();
		setup_screen::update(rows_);
	}

	// ---- client
	bool load_state(const std::vector<uint8_t>& msg);  // false on a malformed state

	// ---- both: what the local screen shows and sends
	std::vector<SetupRow> view() const;  // the rows with what the local player may change enabled
	static std::vector<uint8_t> msg_change(int row, int cell, int sel);
	static std::vector<uint8_t> msg_chat(const std::string& text);
	static std::vector<uint8_t> msg_ready(bool ready);
	const std::vector<std::string>& chat() const { return chat_; }
	bool ready_of_row(size_t row) const;  // the slot's player ticked Ready (the host and computers: always)
	bool row_is_mine(size_t row) const;
	bool row_is_human(size_t row) const;
	int my_id() const { return my_id_; }
	bool is_host() const { return my_id_ == 0; }

private:
	std::vector<SetupRow> rows_;  // as the host holds them
	std::vector<int> owner_;      // per player row
	std::map<int, std::string> names_;  // client id -> name
	std::map<int, bool> ready_;
	std::vector<std::string> chat_;
	setup_screen::Texts tx_;
	std::string host_name_;
	int my_id_ = 0;

	void refresh_names();  // the player cells' items and selections from the owners
	void add_chat(const std::string& line);
	std::string name_of(int id) const;
};
