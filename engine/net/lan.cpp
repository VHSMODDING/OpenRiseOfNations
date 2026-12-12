#include "net/lan.hpp"

#include "assets/mods.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
using socklen_t = int;
#define CLOSESOCK closesocket
static bool would_block() { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void set_nonblock(int fd) {
	u_long one = 1;
	ioctlsocket(fd, FIONBIO, &one);
}
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#define CLOSESOCK ::close
static bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS; }
static void set_nonblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }
#endif

namespace ron::net {

namespace {

enum Msg : uint8_t { kHello = 1, kWelcome = 2, kCmds = 3, kTurn = 4, kDesync = 5, kBye = 6, kName = 7, kLobby = 8 };

constexpr const char* kAdvertTag = "RONLAN1\n";  // a discovery datagram: the tag, then the host's text

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct W {
	std::vector<uint8_t>& b;
	void u8(uint8_t v) { b.push_back(v); }
	void u16(uint16_t v) { u8(uint8_t(v)), u8(uint8_t(v >> 8)); }
	void u32(uint32_t v) { u16(uint16_t(v)), u16(uint16_t(v >> 16)); }
	void i32(int32_t v) { u32(uint32_t(v)); }
	void str(const std::string& s) {
		u32(uint32_t(s.size()));
		b.insert(b.end(), s.begin(), s.end());
	}
	void blob(const std::vector<uint8_t>& v) {
		u32(uint32_t(v.size()));
		b.insert(b.end(), v.begin(), v.end());
	}
};

struct R {
	const uint8_t* p;
	size_t n, i = 0;
	bool ok = true;
	bool need(size_t k) {
		if (i + k > n) ok = false;
		return ok;
	}
	uint8_t u8() { return need(1) ? p[i++] : 0; }
	uint16_t u16() {
		const uint16_t lo = u8();
		return uint16_t(lo | (uint16_t(u8()) << 8));
	}
	uint32_t u32() {
		const uint32_t lo = u16();
		return lo | (uint32_t(u16()) << 16);
	}
	int32_t i32() { return int32_t(u32()); }
	std::string str() {
		const uint32_t k = u32();
		if (!need(k)) return {};
		std::string s(reinterpret_cast<const char*>(p + i), k);
		i += k;
		return s;
	}
	std::vector<uint8_t> blob() {
		const uint32_t k = u32();
		if (!need(k)) return {};
		std::vector<uint8_t> v(p + i, p + i + k);
		i += k;
		return v;
	}
};

#ifdef _WIN32
struct WsaInit {
	WsaInit() {
		WSADATA d;
		WSAStartup(MAKEWORD(2, 2), &d);
	}
} g_wsa;
#else
struct NoSigpipe {
	NoSigpipe() { signal(SIGPIPE, SIG_IGN); }
} g_nosigpipe;
#endif

void tune(int fd) {
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
#ifdef SO_NOSIGPIPE
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
	set_nonblock(fd);
}

}  // namespace

void encode_commands(const std::vector<sim::Command>& cmds, std::vector<uint8_t>& out) {
	W w{out};
	w.u16(uint16_t(cmds.size()));
	for (const sim::Command& c : cmds) {
		w.u8(uint8_t(c.verb));
		w.i32(c.who);
		w.u16(uint16_t(c.objects.size()));
		for (uint16_t o : c.objects) w.u16(o);
		for (int32_t v : {c.x, c.y, c.set_angle}) w.i32(v);
		w.u32(c.angle);
		for (int8_t v : {c.orders, c.queued, c.form, c.width, c.disembark}) w.u8(uint8_t(v));
		for (int32_t v : {c.form32, c.rotate, c.stance, c.ox, c.whom, c.ignore, c.order_kind, c.x2, c.y2, c.type, c.num,
		                  c.all, c.mask, c.set, c.action, c.add_to_end})
			w.i32(v);
		w.u16(c.uid);
		for (int32_t v : {c.good, c.amount, c.flags, c.peasants, c.peasants_wait, c.buildings}) w.i32(v);
		w.u32(c.option_flags);
		if (c.verb == sim::Verb::Chat || c.verb == sim::Verb::Spline) {
			w.u16(uint16_t(c.text.size()));
			for (char ch : c.text) w.u8(uint8_t(ch));
		}
	}
}

bool decode_commands(const uint8_t* p, size_t n, std::vector<sim::Command>& out) {
	R r{p, n};
	const uint16_t count = r.u16();
	for (uint16_t k = 0; k < count && r.ok; k++) {
		sim::Command c;
		c.verb = sim::Verb(r.u8());
		c.who = r.i32();
		const uint16_t no = r.u16();
		for (uint16_t j = 0; j < no && r.ok; j++) c.objects.push_back(r.u16());
		for (int32_t* v : {&c.x, &c.y, &c.set_angle}) *v = r.i32();
		c.angle = r.u32();
		for (int8_t* v : {&c.orders, &c.queued, &c.form, &c.width, &c.disembark}) *v = int8_t(r.u8());
		for (int32_t* v : {&c.form32, &c.rotate, &c.stance, &c.ox, &c.whom, &c.ignore, &c.order_kind, &c.x2, &c.y2,
		                   &c.type, &c.num, &c.all, &c.mask, &c.set, &c.action, &c.add_to_end})
			*v = r.i32();
		c.uid = r.u16();
		for (int32_t* v : {&c.good, &c.amount, &c.flags, &c.peasants, &c.peasants_wait, &c.buildings}) *v = r.i32();
		c.option_flags = r.u32();
		if (c.verb == sim::Verb::Chat || c.verb == sim::Verb::Spline) {
			const uint16_t len = r.u16();
			for (uint16_t j = 0; j < len && r.ok; j++) c.text += char(r.u8());
		}
		if (r.ok) out.push_back(std::move(c));
	}
	return r.ok;
}

Lan::Lan() = default;

Lan::~Lan() {
	for (Conn& c : conns_) {
		if (c.fd >= 0) {
			send_msg(c, kBye, {});
			flush(c);
			CLOSESOCK(c.fd);
		}
	}
	if (listen_fd_ >= 0) CLOSESOCK(listen_fd_);
	if (udp_fd_ >= 0) CLOSESOCK(udp_fd_);
}

void Lan::fail(const std::string& e) {
	if (error_.empty()) error_ = e;
}

bool Lan::host(uint16_t port, std::string* err) {
	host_ = true;
	index_ = 0;
	listen_fd_ = int(socket(AF_INET, SOCK_STREAM, 0));
	if (listen_fd_ < 0) {
		if (err) *err = "socket() failed";
		return false;
	}
	int one = 1;
	setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sin_port = htons(port);
	if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(listen_fd_, 8) != 0) {
		if (err) *err = "port " + std::to_string(port) + " is busy (" + std::strerror(errno) + ")";
		CLOSESOCK(listen_fd_);
		listen_fd_ = -1;
		return false;
	}
	set_nonblock(listen_fd_);
	return true;
}

bool Lan::join(const std::string& address, uint16_t port, std::string* err) {
	host_ = false;
	addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(address.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
		if (err) *err = "unknown address " + address;
		return false;
	}
	const int fd = int(socket(AF_INET, SOCK_STREAM, 0));
	set_nonblock(fd);
	connect(fd, res->ai_addr, socklen_t(res->ai_addrlen));
	freeaddrinfo(res);
	fd_set ws;
	FD_ZERO(&ws);
	FD_SET(fd, &ws);
	timeval tv{5, 0};
	int soerr = 0;
	socklen_t len = sizeof soerr;
	if (select(fd + 1, nullptr, &ws, nullptr, &tv) <= 0 ||
	    getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &len) != 0 || soerr != 0) {
		if (err) *err = "could not reach " + address + ":" + std::to_string(port);
		CLOSESOCK(fd);
		return false;
	}
	tune(fd);
	conns_.push_back(Conn{fd, {}, {}, 0, 0, {}});
	std::vector<uint8_t> b;
	W w{b};
	w.u32(kProtocol);
	send_msg(conns_[0], kHello, b);
	flush(conns_[0]);
	return true;
}

int Lan::clients() const {
	int n = 0;
	for (const Conn& c : conns_) n += c.fd >= 0;
	return n;
}

void Lan::send_msg(Conn& c, uint8_t type, const std::vector<uint8_t>& payload) {
	if (c.fd < 0) return;
	W w{c.out};
	w.u32(uint32_t(payload.size() + 1));
	w.u8(type);
	c.out.insert(c.out.end(), payload.begin(), payload.end());
}

void Lan::flush(Conn& c) {
	while (c.fd >= 0 && !c.out.empty()) {
		const auto k = ::send(c.fd, reinterpret_cast<const char*>(c.out.data()), int(c.out.size()), 0);
		if (k > 0) {
			c.out.erase(c.out.begin(), c.out.begin() + k);
		} else {
			if (k < 0 && would_block()) return;
			CLOSESOCK(c.fd);
			c.fd = -1;
			lost(c, host_ ? "a player left the game" : "connection to the host lost");
		}
	}
}

void Lan::lost(Conn& c, const char* why) {
	if (c.fd >= 0) {
		CLOSESOCK(c.fd);
		c.fd = -1;
	}
	if (!host_ || !started_) {
		fail(why);
		return;
	}
	if (dropped_.insert(c.index).second) {
		drop_pending_.push_back(c.index);
		// Its packets for frames no TURN has carried yet are discarded: no peer executed them.
		for (auto& [f, pd] : pending_) pd.by_peer.erase(c.index);
	}
	host_complete();
}

void Lan::read(Conn& c) {
	uint8_t buf[16384];
	while (c.fd >= 0) {
		const auto k = ::recv(c.fd, reinterpret_cast<char*>(buf), sizeof buf, 0);
		if (k > 0) {
			c.in.insert(c.in.end(), buf, buf + k);
			continue;
		}
		if (k < 0 && would_block()) break;
		lost(c, host_ ? "a player left the game" : "connection to the host lost");
	}
	size_t at = 0;
	while (c.in.size() - at >= 4) {
		const uint32_t len = uint32_t(c.in[at]) | uint32_t(c.in[at + 1]) << 8 | uint32_t(c.in[at + 2]) << 16 |
		                     uint32_t(c.in[at + 3]) << 24;
		if (len == 0 || len > (16u << 20)) {
			fail("bad network message");
			break;
		}
		if (c.in.size() - at - 4 < len) break;
		handle(c, c.in[at + 4], c.in.data() + at + 5, len - 1);
		at += 4 + len;
	}
	c.in.erase(c.in.begin(), c.in.begin() + long(at));
}

void Lan::poll() {
	if (host_ && listen_fd_ >= 0) {
		for (;;) {
			const int fd = int(accept(listen_fd_, nullptr, nullptr));
			if (fd < 0) break;
			if (have_setup_) {  // game already started
				CLOSESOCK(fd);
				continue;
			}
			tune(fd);
			conns_.push_back(Conn{fd, {}, {}, int(conns_.size()) + 1, next_id_++, {}});
		}
	}
	for (Conn& c : conns_) {
		read(c);
		flush(c);
	}
	if (host_ && !have_setup_) {  // drop clients that left the lobby
		std::vector<Conn> keep;
		for (Conn& c : conns_)
			if (c.fd >= 0) keep.push_back(std::move(c));
		for (size_t i = 0; i < keep.size(); i++) keep[i].index = int(i) + 1;
		conns_ = std::move(keep);
		error_.clear();
	}
}

void encode_setup(const Setup& s, std::vector<uint8_t>& b) {
	W w{b};
	w.str(s.scenario);
	w.u32(s.seed);
	w.i32(s.difficulty);
	w.i32(s.delay);
	w.u32(uint32_t(s.seats.size()));
	for (int32_t seat : s.seats) w.i32(seat);
	{
		const Setup::Options& o = s.options;
		for (int32_t v : {o.resources, o.tech_cost, o.reveal, o.pop_limit, o.rush, o.start_age, o.end_age, o.elimination, o.victory, o.wonderwin, o.popwin}) w.i32(v);
	}
	w.str(s.mods);
	w.u32(uint32_t(s.players.size()));
	for (const Setup::Player& pl : s.players) {
		for (int32_t v : {pl.who, pl.peer, pl.tribe, pl.team, pl.difficulty, pl.color}) w.i32(v);
	}
	w.u32(uint32_t(s.resume.size()));
	b.insert(b.end(), s.resume.begin(), s.resume.end());
	w.i32(s.options.cannon_times);  // protocol 7 (after the resume blob: older save files end before it)
}

size_t decode_setup(const uint8_t* p, size_t n, Setup& out) {
	R r{p, n};
	Setup s;
	s.scenario = r.str();
	s.seed = r.u32();
	s.difficulty = r.i32();
	s.delay = r.i32();
	const uint32_t k = r.u32();
	for (uint32_t i = 0; i < k && r.ok && i < 8; i++) s.seats.push_back(r.i32());
	{
		Setup::Options& o = s.options;
		for (int32_t* v : {&o.resources, &o.tech_cost, &o.reveal, &o.pop_limit, &o.rush, &o.start_age, &o.end_age, &o.elimination, &o.victory, &o.wonderwin, &o.popwin}) *v = r.i32();
	}
	s.mods = r.str();
	const uint32_t np = r.u32();
	for (uint32_t i = 0; i < np && r.ok && i < 16; i++) {
		Setup::Player pl;
		for (int32_t* v : {&pl.who, &pl.peer, &pl.tribe, &pl.team, &pl.difficulty, &pl.color}) *v = r.i32();
		s.players.push_back(pl);
	}
	if (!r.ok) return 0;
	// The resume blob (older save files end before it).
	if (r.i + 4 <= n) {
		const uint32_t len = r.u32();
		if (r.i + len > n) return 0;
		s.resume.assign(p + r.i, p + r.i + len);
		r.i += len;
	}
	if (r.i + 4 <= n) s.options.cannon_times = r.i32();
	out = std::move(s);
	return r.i;
}

void Lan::start(const Setup& s) {
	setup_ = s;
	setup_.mods = mods::fingerprint();
	have_setup_ = true;
	if (listen_fd_ >= 0) {
		CLOSESOCK(listen_fd_);
		listen_fd_ = -1;
	}
	if (udp_fd_ >= 0) {  // the game started: no longer listed
		CLOSESOCK(udp_fd_);
		udp_fd_ = -1;
	}
	for (Conn& c : conns_) {
		std::vector<uint8_t> b;
		W w{b};
		w.u32(kProtocol);
		w.i32(c.index);
		encode_setup(setup_, b);
		send_msg(c, kWelcome, b);
		flush(c);
	}
}

void Lan::handle(Conn& c, uint8_t type, const uint8_t* p, size_t n) {
	R r{p, n};
	switch (type) {
		case kHello:
			if (r.u32() != kProtocol) fail("a player runs another version");
			break;
		case kWelcome: {
			if (r.u32() != kProtocol) {
				fail("the host runs another version");
				return;
			}
			index_ = r.i32();
			const size_t used = decode_setup(r.p + r.i, r.n - r.i, setup_);
			if (!used) {
				fail("bad game setup from the host");
				return;
			}
			if (setup_.mods != mods::fingerprint()) {
				fail("the host plays with other mods (" + setup_.mods.substr(0, setup_.mods.find('#')) + "); enable the same mods");
				return;
			}
			r.i += used;
			have_setup_ = true;
			break;
		}
		case kCmds: {  // host: a client's packet
			const int32_t frame = r.i32();
			const uint32_t sum = r.u32();
			std::vector<uint8_t> blob = r.blob();
			if (r.ok) host_packet(c.index, frame, sum, std::move(blob));
			break;
		}
		case kTurn: {  // client
			const int32_t frame = r.i32();
			const uint32_t k = r.u32();
			Turn t;
			for (uint32_t i = 0; i < k && r.ok; i++) {
				const int32_t seat = r.i32();
				std::vector<uint8_t> blob = r.blob();
				std::vector<sim::Command> cmds;
				if (!decode_commands(blob.data(), blob.size(), cmds)) r.ok = false;
				t.emplace_back(seat, std::move(cmds));
			}
			if (r.ok) turns_[frame] = std::move(t);
			else fail("bad turn from the host");
			break;
		}
		case kDesync:
			if (desync_frame_ < 0) desync_frame_ = r.i32();
			break;
		case kBye:
			lost(c, host_ ? "a player left the game" : "the host left the game");
			break;
		case kName: {
			const std::string name = r.str();
			if (r.ok && host_) c.name = name.substr(0, 64);
			break;
		}
		case kLobby: {
			std::vector<uint8_t> blob = r.blob();
			if (r.ok) lobby_in_.emplace_back(host_ ? c.id : 0, std::move(blob));
			break;
		}
		default: break;
	}
}

void Lan::begin(int32_t base_frame) {
	base_ = base_frame;
	started_ = true;
	pending_.clear();
	turns_.clear();
}

void Lan::host_packet(int index, int32_t frame, uint32_t checksum, std::vector<uint8_t> blob) {
	if (dropped_.count(index)) return;
	pending_[frame].by_peer[index] = {checksum, std::move(blob)};
	host_complete();
}

void Lan::host_complete() {
	if (completing_) return;  // a flush below lost a connection: the outer loop goes on
	completing_ = true;
	while (!pending_.empty()) {
		const int32_t frame = pending_.begin()->first;
		Pending& pd = pending_.begin()->second;
		if (int(pd.by_peer.size()) < peers() - int(dropped_.size())) break;
		// Compare the checksums (all were taken at frame - delay).
		const uint32_t ref = pd.by_peer.begin()->second.first;
		for (const auto& [i, v] : pd.by_peer) {
			if (v.first != ref && desync_frame_ < 0) {
				desync_frame_ = frame - setup_.delay;
				std::vector<uint8_t> b;
				W w{b};
				w.i32(desync_frame_);
				for (Conn& c : conns_) send_msg(c, kDesync, b);
			}
		}
		// A dropped peer: a Drop command as its seat in this TURN (Player::drop on every remaining peer, same frame).
		std::vector<std::pair<int32_t, std::vector<uint8_t>>> entries;
		for (const auto& [i, v] : pd.by_peer) entries.emplace_back(setup_.seats[size_t(i)], v.second);
		for (int i : drop_pending_) {
			sim::Command c;
			c.verb = sim::Verb::Drop;
			c.who = setup_.seats[size_t(i)];
			std::vector<uint8_t> blob;
			encode_commands({c}, blob);
			entries.emplace_back(c.who, std::move(blob));
		}
		drop_pending_.clear();
		std::vector<uint8_t> msg;
		W w{msg};
		w.i32(frame);
		w.u32(uint32_t(entries.size()));
		Turn t;
		for (const auto& [seat, blob] : entries) {
			w.i32(seat);
			w.blob(blob);
			std::vector<sim::Command> cmds;
			decode_commands(blob.data(), blob.size(), cmds);
			t.emplace_back(seat, std::move(cmds));
		}
		pending_.erase(pending_.begin());
		turns_[frame] = std::move(t);
		for (Conn& c : conns_) {
			send_msg(c, kTurn, msg);
			flush(c);
		}
	}
	completing_ = false;
}

void Lan::submit(int32_t frame, const std::vector<sim::Command>& cmds, uint32_t checksum) {
	std::vector<uint8_t> blob;
	encode_commands(cmds, blob);
	if (host_) {
		host_packet(0, frame, checksum, std::move(blob));
	} else if (!conns_.empty()) {
		std::vector<uint8_t> b;
		W w{b};
		w.i32(frame);
		w.u32(checksum);
		w.blob(blob);
		send_msg(conns_[0], kCmds, b);
		flush(conns_[0]);
	}
}

bool Lan::ready(int32_t frame) {
	if (frame < base_ + setup_.delay) return true;
	if (turns_.count(frame)) return true;
	poll();
	return turns_.count(frame) != 0;
}

Turn Lan::take(int32_t frame) {
	auto it = turns_.find(frame);
	if (it == turns_.end()) return {};
	Turn t = std::move(it->second);
	turns_.erase(it);
	return t;
}

std::vector<Lan::Peer> Lan::lobby_peers() const {
	std::vector<Peer> out;
	if (!host_) return out;
	for (const Conn& c : conns_)
		if (c.fd >= 0) out.push_back({c.id, c.name});
	return out;
}

void Lan::send_name(const std::string& name) {
	if (host_ || conns_.empty()) return;
	std::vector<uint8_t> b;
	W w{b};
	w.str(name);
	send_msg(conns_[0], kName, b);
	flush(conns_[0]);
}

void Lan::lobby_send(int id, const std::vector<uint8_t>& payload) {
	std::vector<uint8_t> b;
	W w{b};
	w.blob(payload);
	for (Conn& c : conns_) {
		if (c.fd < 0 || (host_ && id != 0 && c.id != id)) continue;
		send_msg(c, kLobby, b);
		flush(c);
	}
}

std::vector<std::pair<int, std::vector<uint8_t>>> Lan::lobby_take() {
	std::vector<std::pair<int, std::vector<uint8_t>>> out;
	out.swap(lobby_in_);
	return out;
}

void Lan::advertise(const std::string& info) {
	if (!host_ || have_setup_) return;
	const double t = now_s();
	if (t - last_advert_ < 1.0) return;
	last_advert_ = t;
	if (udp_fd_ < 0) {
		udp_fd_ = int(socket(AF_INET, SOCK_DGRAM, 0));
		if (udp_fd_ < 0) return;
		int one = 1;
		setsockopt(udp_fd_, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&one), sizeof one);
		set_nonblock(udp_fd_);
	}
	const std::string msg = std::string(kAdvertTag) + info;
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(kDiscoveryPort);
	// The limited broadcast, then this computer itself (a browser on the same machine).
	for (uint32_t addr : {uint32_t(INADDR_BROADCAST), uint32_t(INADDR_LOOPBACK)}) {
		a.sin_addr.s_addr = htonl(addr);
		sendto(udp_fd_, msg.data(), int(msg.size()), 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
	}
}

LanBrowser::LanBrowser() {
	fd_ = int(socket(AF_INET, SOCK_DGRAM, 0));
	if (fd_ < 0) return;
	int one = 1;
	setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
#ifdef SO_REUSEPORT
	setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&one), sizeof one);
#endif
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sin_port = htons(kDiscoveryPort);
	if (bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
		CLOSESOCK(fd_);
		fd_ = -1;
		return;
	}
	set_nonblock(fd_);
}

LanBrowser::~LanBrowser() {
	if (fd_ >= 0) CLOSESOCK(fd_);
}

void LanBrowser::poll() {
	const double t = now_s();
	const size_t tag = std::strlen(kAdvertTag);
	char buf[2048];
	while (fd_ >= 0) {
		sockaddr_in from{};
		socklen_t len = sizeof from;
		const auto k = recvfrom(fd_, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
		if (k <= 0) break;
		const std::string msg(buf, size_t(k));
		if (msg.compare(0, tag, kAdvertTag) != 0) continue;
		char ip[INET_ADDRSTRLEN] = {};
		inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
		std::string addr = ip;
		// The same host heard through the loopback and the LAN: keep the LAN address.
		if (addr.rfind("127.", 0) == 0) {
			const auto mine = Lan::local_addresses();
			if (!mine.empty()) addr = mine[0];
		}
		bool found = false;
		for (Session& s : sessions_)
			if (s.address == addr) s.info = msg.substr(tag), s.seen = t, found = true;
		if (!found) sessions_.push_back({addr, msg.substr(tag), t});
	}
	sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(), [t](const Session& s) { return t - s.seen > 4.0; }),
	                sessions_.end());
}

std::vector<std::string> Lan::local_addresses() {
	std::vector<std::string> out;
#ifndef _WIN32
	ifaddrs* ifs = nullptr;
	if (getifaddrs(&ifs) != 0) return out;
	for (ifaddrs* i = ifs; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
		char buf[INET_ADDRSTRLEN];
		inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr, buf, sizeof buf);
		if (std::strncmp(buf, "127.", 4) != 0) out.push_back(buf);
	}
	freeifaddrs(ifs);
#else
	char host[256] = {};
	if (gethostname(host, sizeof host) != 0) return out;
	addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET;
	if (getaddrinfo(host, nullptr, &hints, &res) != 0) return out;
	for (addrinfo* i = res; i; i = i->ai_next) {
		char buf[INET_ADDRSTRLEN] = {};
		inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(i->ai_addr)->sin_addr, buf, sizeof buf);
		if (std::strncmp(buf, "127.", 4) != 0) out.push_back(buf);
	}
	freeaddrinfo(res);
#endif
	return out;
}

}  // namespace ron::net
