#include "savegame.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace savegame {
namespace {

constexpr char kMagic[8] = {'R', 'O', 'N', 'S', 'A', 'V', 'E', 0};
constexpr uint32_t kVersion = 1;

struct W {
	std::vector<uint8_t>& b;
	void u32(uint32_t v) {
		for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
	}
	void i32(int32_t v) { u32(uint32_t(v)); }
	void bytes(const std::vector<uint8_t>& v) {
		u32(uint32_t(v.size()));
		b.insert(b.end(), v.begin(), v.end());
	}
	void str(const std::string& s) { bytes(std::vector<uint8_t>(s.begin(), s.end())); }
};

struct R {
	const std::vector<uint8_t>& b;
	size_t i = 0;
	bool ok = true;
	uint32_t u32() {
		if (i + 4 > b.size()) {
			ok = false;
			return 0;
		}
		uint32_t v = 0;
		for (int k = 0; k < 4; k++) v |= uint32_t(b[i + size_t(k)]) << (8 * k);
		i += 4;
		return v;
	}
	int32_t i32() { return int32_t(u32()); }
	std::vector<uint8_t> bytes() {
		const uint32_t n = u32();
		if (!ok || i + n > b.size()) {
			ok = false;
			return {};
		}
		std::vector<uint8_t> v(b.begin() + long(i), b.begin() + long(i + n));
		i += n;
		return v;
	}
	std::string str() {
		const std::vector<uint8_t> v = bytes();
		return std::string(v.begin(), v.end());
	}
};

}  // namespace

std::string folder() {
	fs::path base;
#if defined(_WIN32)
	if (const char* a = std::getenv("APPDATA")) base = fs::path(a) / "OpenRiseOfNations";
#elif defined(__APPLE__)
	if (const char* h = std::getenv("HOME")) base = fs::path(h) / "Library" / "Application Support" / "OpenRiseOfNations";
#else
	if (const char* x = std::getenv("XDG_DATA_HOME")) base = fs::path(x) / "OpenRiseOfNations";
	else if (const char* h = std::getenv("HOME")) base = fs::path(h) / ".local" / "share" / "OpenRiseOfNations";
#endif
	if (base.empty()) base = fs::current_path();
	const fs::path dir = base / "Saves";
	std::error_code ec;
	fs::create_directories(dir, ec);
	return dir.string();
}

bool write(const std::string& path, const Save& s, std::string* error) {
	std::vector<uint8_t> b(kMagic, kMagic + 8);
	W w{b};
	w.u32(kVersion);
	w.str(s.title);
	std::vector<uint8_t> setup;
	ron::net::Setup st = s.setup;
	st.resume.clear();
	ron::net::encode_setup(st, setup);
	w.bytes(setup);
	w.i32(s.local_play);
	w.i32(s.frame);
	w.u32(uint32_t(s.commands.size()));
	for (const auto& r : s.commands) {
		w.i32(r.frame), w.i32(r.play), w.i32(r.play_who);
		std::vector<uint8_t> blob;
		ron::net::encode_commands({r.cmd}, blob);
		w.bytes(blob);
	}
	w.u32(uint32_t(s.popups.size()));
	for (const Save::Popup& p : s.popups) w.i32(p.frame), w.i32(p.button);
	const std::string tmp = path + ".tmp";
	{
		std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
		if (!f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()))) {
			if (error) *error = "cannot write " + tmp;
			return false;
		}
	}
	std::error_code ec;
	fs::rename(tmp, path, ec);
	if (ec) {
		if (error) *error = "cannot write " + path + ": " + ec.message();
		return false;
	}
	return true;
}

bool read_file(const std::string& path, std::vector<uint8_t>& bytes) {
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	return true;
}

bool read(const std::string& path, Save& s, std::string* error) {
	std::vector<uint8_t> b;
	if (!read_file(path, b)) {
		if (error) *error = "cannot open " + path;
		return false;
	}
	return parse(b, s, error);
}

bool parse(const std::vector<uint8_t>& b, Save& s, std::string* error) {
	if (b.size() < 12 || std::memcmp(b.data(), kMagic, 8) != 0) {
		if (error) *error = "not a saved game";
		return false;
	}
	R r{b, 8};
	if (r.u32() != kVersion) {
		if (error) *error = "saved by another version";
		return false;
	}
	Save out;
	out.title = r.str();
	const std::vector<uint8_t> setup = r.bytes();
	if (!r.ok || !ron::net::decode_setup(setup.data(), setup.size(), out.setup)) {
		if (error) *error = "damaged game setup";
		return false;
	}
	out.local_play = r.i32();
	out.frame = r.i32();
	const uint32_t n = r.u32();
	for (uint32_t k = 0; k < n && r.ok; k++) {
		ron::sim::CommandManager::Record rec;
		rec.frame = r.i32(), rec.play = r.i32(), rec.play_who = r.i32();
		const std::vector<uint8_t> blob = r.bytes();
		std::vector<ron::sim::Command> cmds;
		if (!r.ok || !ron::net::decode_commands(blob.data(), blob.size(), cmds) || cmds.size() != 1) {
			if (error) *error = "damaged command list";
			return false;
		}
		rec.cmd = std::move(cmds[0]);
		out.commands.push_back(std::move(rec));
	}
	const uint32_t np = r.u32();
	for (uint32_t k = 0; k < np && r.ok; k++) {
		Save::Popup p;
		p.frame = r.i32(), p.button = r.i32();
		out.popups.push_back(p);
	}
	if (!r.ok) {
		if (error) *error = "the file is cut short";
		return false;
	}
	s = std::move(out);
	return true;
}

std::vector<Entry> list() {
	struct E {
		Entry e;
		fs::file_time_type t;
	};
	std::vector<E> v;
	std::error_code ec;
	for (const fs::directory_entry& d : fs::directory_iterator(folder(), ec)) {
		if (!d.is_regular_file() || d.path().extension() != ".ronsave") continue;
		Save s;
		if (!read(d.path().string(), s, nullptr)) continue;
		const int secs = s.frame / 15;  // 15 simulation frames per second
		char detail[160];
		std::string map = s.setup.scenario;
		if (const size_t k = map.find_last_of("/\\"); k != std::string::npos) map = map.substr(k + 1);
		std::snprintf(detail, sizeof detail, "%s, %d:%02d:%02d of play", map.c_str(), secs / 3600, secs / 60 % 60, secs % 60);
		v.push_back({{d.path().string(), s.title.empty() ? d.path().stem().string() : s.title, detail}, d.last_write_time(ec)});
	}
	std::sort(v.begin(), v.end(), [](const E& a, const E& b) { return a.t > b.t; });
	std::vector<Entry> out;
	for (E& e : v) out.push_back(std::move(e.e));
	return out;
}

}  // namespace savegame
