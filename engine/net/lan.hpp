// LAN multiplayer: deterministic lockstep over TCP with the host as relay (OpenRiseOfNations protocol; it does NOT
// talk to the original game).
//
// Every peer runs the whole simulation. Player commands are not executed when issued: each peer sends the commands
// it issued during frame F, stamped for frame F + delay, to the host. When the host holds every peer's packet for a
// frame it broadcasts one TURN (the packets in peer order) and every peer, the host included, executes that TURN
// before Game::do_frame of that frame. Frames [base, base + delay) carry no commands. Each packet also carries a
// checksum of the sender's state; the host compares them per frame and flags a desync.
//
// Lobby: the host listens (kPort), clients connect, the host picks the scenario and calls start(), which sends each
// client the Setup and its peer index. The scenario's first human seat belongs to the host (peer 0); peer i >= 1 takes
// setup.seats[i], a seat that every peer turns human before Game::load.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sim/commands.hpp"

namespace ron::net {

constexpr uint16_t kPort = 47624;
constexpr uint16_t kDiscoveryPort = 47625;  // UDP: hosts broadcast their game (NetSearchWin's session list)
constexpr uint32_t kProtocol = 10;  // 10: the setup lobby (names, setup state, chat) and LAN discovery

struct Setup {
	std::string scenario;            // path relative to the install
	uint32_t seed = 12345;
	int32_t difficulty = -1;
	int32_t delay = 4;               // frames between issue and execution (4 x 67 ms)
	std::vector<int32_t> seats;      // seats[i] = leader played by peer i
	// Skirmish setup per scenario player (empty: the scenario as authored).
	struct Player {
		int32_t who = 0;
		int32_t peer = -1;        // -1 computer, else the peer index that plays it (0 = host / solo player)
		int32_t tribe = -1;       // -1 keep the scenario's
		int32_t team = -1;        // -1 keep the scenario's diplomacy; same team = allied, else at war
		int32_t difficulty = -1;  // computer players, 0..5; -1 the game's
		int32_t color = -1;       // team colour slot 0..8; -1 the map's
	};
	std::vector<Player> players;
	// Game options (indexes into the rules.xml lists; -1 keeps the map's own setting).
	struct Options {
		int32_t resources = -1;    // startingresources: 0 Low, 1 Standard, 2 x2, 3 x3, 4 x5, 5 x10, 6 x20, 7 Deathmatch
		int32_t tech_cost = -1;    // techcosts (3 Normal)
		int32_t reveal = -1;       // revealmaps
		int32_t pop_limit = -1;    // poplimits (5 = 200)
		int32_t rush = -1;         // rushrules
		int32_t start_age = -1;    // startingtechs: 0 Ancient .. 7 Information
		int32_t end_age = -1;      // endingtechs
		int32_t elimination = -1;  // eliminations
		int32_t victory = -1;      // victories
		int32_t wonderwin = -1;    // wonderwins
		int32_t popwin = -1;       // popwins (territory goal)
		int32_t cannon_times = -1; // cannontimes (0 None)
	} options;
	std::string mods;  // the host's mod fingerprint (assets/mods.hpp); peers must match it
	// A LAN game resumed from a save: the whole .ronsave file (empty for a new game). Not kept in save files.
	std::vector<uint8_t> resume;
};

// Applies the skirmish setup to the scenario players before Game::load (every peer does the same) and returns the
// seat of each peer (index = peer).


using Turn = std::vector<std::pair<int32_t, std::vector<sim::Command>>>;  // (seat, commands) in peer order

// The Setup as sent in WELCOME (after the protocol and peer index) and kept in save files: append / parse; decode
// returns the bytes used, 0 on a malformed buffer.
void encode_setup(const Setup& s, std::vector<uint8_t>& out);
size_t decode_setup(const uint8_t* p, size_t n, Setup& out);

void encode_commands(const std::vector<sim::Command>& cmds, std::vector<uint8_t>& out);
bool decode_commands(const uint8_t* p, size_t n, std::vector<sim::Command>& out);

class Lan {
public:
	Lan();
	~Lan();
	Lan(const Lan&) = delete;
	Lan& operator=(const Lan&) = delete;

	// ---- lobby
	bool host(uint16_t port, std::string* err);
	bool join(const std::string& address, uint16_t port, std::string* err);  // blocking connect (5 s)
	bool is_host() const { return host_; }
	int clients() const;                 // host: connected clients
	void poll();                         // pumps the sockets (lobby and game)
	void start(const Setup& s);          // host: send WELCOME to every client
	bool setup_received() const { return have_setup_; }  // client
	const Setup& setup() const { return setup_; }
	int index() const { return index_; }  // 0 = host
	int peers() const { return int(setup_.seats.size()); }
	void set_seats(std::vector<int32_t> s) { setup_.seats = std::move(s); }
	int32_t seat() const { return setup_.seats.empty() ? 0 : setup_.seats[size_t(index_)]; }

	// ---- the setup lobby (SetupWin in a LAN game; the payloads are the front end's)
	struct Peer {
		int id = 0;         // stable for the connection (the index changes when an earlier client leaves)
		std::string name;   // the player's profile name (empty until its NAME arrived)
	};
	std::vector<Peer> lobby_peers() const;  // host: the connected clients in index order (index = position + 1)
	void send_name(const std::string& name);  // client: the profile name shown on the host's screen
	// host: to the client `id` (0 = every client); client: to the host (id ignored).
	void lobby_send(int id, const std::vector<uint8_t>& payload);
	// The lobby messages received since the last call: (sender id, payload); a client's sender is 0 (the host).
	std::vector<std::pair<int, std::vector<uint8_t>>> lobby_take();
	// host: broadcasts `info` on the LAN (UDP kDiscoveryPort) at most once a second while the lobby is open.
	void advertise(const std::string& info);

	// ---- game
	void begin(int32_t base_frame);
	// The local commands issued while `frame` was current (executed at frame + delay) and the state checksum.
	void submit(int32_t frame, const std::vector<sim::Command>& cmds, uint32_t checksum);
	bool ready(int32_t frame);   // the TURN for `frame` is here (polls)
	Turn take(int32_t frame);

	bool failed() const { return !error_.empty(); }
	const std::string& error() const { return error_; }
	bool desync() const { return desync_frame_ >= 0; }
	int32_t desync_frame() const { return desync_frame_; }

	static std::vector<std::string> local_addresses();

private:
	struct Conn {
		int fd = -1;
		std::vector<uint8_t> in, out;
		int index = 0;
		int id = 0;
		std::string name;
	};
	void send_msg(Conn& c, uint8_t type, const std::vector<uint8_t>& payload);
	void flush(Conn& c);
	void read(Conn& c);
	void handle(Conn& c, uint8_t type, const uint8_t* p, size_t n);
	void host_packet(int index, int32_t frame, uint32_t checksum, std::vector<uint8_t> blob);
	void fail(const std::string& e);
	void lost(Conn& c, const char* why);  // a connection closed: in game, a host drops that client; else fail(why)
	void host_complete();                 // host: emits the TURNs every remaining peer has sent

	bool host_ = false;
	int listen_fd_ = -1;
	std::vector<Conn> conns_;  // host: clients; client: [0] = host
	Setup setup_;
	bool have_setup_ = false;
	int index_ = 0;
	int32_t base_ = 0;
	std::string error_;
	int32_t desync_frame_ = -1;
	bool started_ = false;            // begin() was called: the game runs
	bool completing_ = false;
	std::set<int> dropped_;           // host: peers whose connection was lost in game
	std::vector<int> drop_pending_;   // host: dropped peers whose Drop command is not in a TURN yet
	struct Pending {
		std::map<int, std::pair<uint32_t, std::vector<uint8_t>>> by_peer;
	};
	std::map<int32_t, Pending> pending_;  // host: packets per frame
	std::map<int32_t, Turn> turns_;       // ready TURNs
	int next_id_ = 1;
	std::vector<std::pair<int, std::vector<uint8_t>>> lobby_in_;
	int udp_fd_ = -1;
	double last_advert_ = -10;
};

// NetSearchWin's session list: the games hosts advertise on the LAN (Lan::advertise).
class LanBrowser {
public:
	LanBrowser();
	~LanBrowser();
	LanBrowser(const LanBrowser&) = delete;
	LanBrowser& operator=(const LanBrowser&) = delete;
	struct Session {
		std::string address;  // the host's IPv4 address
		std::string info;     // its advertised text
		double seen = 0;      // when it was last heard (seconds)
	};
	void poll();  // reads the adverts; drops sessions not heard for 4 seconds
	const std::vector<Session>& sessions() const { return sessions_; }
	bool listening() const { return fd_ >= 0; }

private:
	int fd_ = -1;
	std::vector<Session> sessions_;
};

}  // namespace ron::net
