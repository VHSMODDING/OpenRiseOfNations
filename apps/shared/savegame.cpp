#include "savegame.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <zlib.h>

namespace fs = std::filesystem;

namespace savegame {
namespace {

constexpr char kMagic[8] = {'R', 'O', 'N', 'S', 'A', 'V', 'E', 0};
constexpr uint32_t kVersion = 3;  // 2: interface inputs and is_on_screen answers; 3: state snapshot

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
	void u8(uint8_t v) { b.push_back(v); }
	void f32(float f) {
		uint32_t v;
		std::memcpy(&v, &f, 4);
		u32(v);
	}
	void rect(const ron::sim::ScriptRect& r) { i32(r.left), i32(r.right), i32(r.top), i32(r.bottom); }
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
	uint8_t u8() {
		if (i >= b.size()) {
			ok = false;
			return 0;
		}
		return b[i++];
	}
	float f32() {
		const uint32_t v = u32();
		float f;
		std::memcpy(&f, &v, 4);
		return f;
	}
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

static fs::path base_folder() {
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
	return base;
}

std::string folder() {
	const fs::path dir = base_folder() / "Saves";
	std::error_code ec;
	fs::create_directories(dir, ec);
	return dir.string();
}

std::string user_folder(const std::string& name) {
	const fs::path dir = base_folder() / name;
	std::error_code ec;
	fs::create_directories(dir, ec);
	return dir.string();
}

std::string records_folder(bool multi) {
	fs::path dir = base_folder() / "Recorded Games";
	if (multi) dir /= "Multi";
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
	w.u32(uint32_t(s.inputs.size()));
	for (const Save::Input& in : s.inputs) w.i32(in.frame), w.bytes(in.change);
	w.u32(uint32_t(s.looks.size()));
	for (const Save::Look& l : s.looks) w.i32(l.frame), w.u8(l.value);
	std::vector<uint8_t> packed;
	if (!s.snapshot.empty()) {
		uLongf n = compressBound(uLong(s.snapshot.size()));
		packed.resize(n);
		if (compress2(packed.data(), &n, s.snapshot.data(), uLong(s.snapshot.size()), 6) == Z_OK) packed.resize(n);
		else packed.clear();
	}
	w.u32(packed.empty() ? 0 : s.snapshot_layout);
	w.u32(packed.empty() ? 0 : uint32_t(s.snapshot.size()));
	w.bytes(packed);
	return write_atomic(path, {reinterpret_cast<const char*>(b.data()), b.size()}, error);
}

bool write_atomic(const std::string& path, std::string_view data, std::string* error) {
	const std::string tmp = path + ".tmp";
	std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
	if (!f) {
		if (error) *error = "cannot open " + tmp;
		return false;
	}
	f.write(data.data(), std::streamsize(data.size()));
	f.close();  // The last buffered write can fail here, e.g. on a full disk.
	std::error_code ec;
	if (!f) {
		if (error) *error = "cannot write " + tmp;
		fs::remove(tmp, ec);
		return false;
	}
	fs::rename(tmp, path, ec);
	if (ec) {
		if (error) *error = "cannot write " + path + ": " + ec.message();
		fs::remove(tmp, ec);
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
	const uint32_t version = r.u32();
	if (version < 1 || version > kVersion) {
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
	if (version >= 2) {
		const uint32_t ni = r.u32();
		for (uint32_t k = 0; k < ni && r.ok; k++) {
			Save::Input in;
			in.frame = r.i32();
			in.change = r.bytes();
			out.inputs.push_back(std::move(in));
		}
		const uint32_t nl = r.u32();
		for (uint32_t k = 0; k < nl && r.ok; k++) {
			Save::Look l;
			l.frame = r.i32();
			l.value = r.u8();
			out.looks.push_back(l);
		}
	}
	if (version >= 3) {
		out.snapshot_layout = r.u32();
		const uint32_t raw = r.u32();
		const std::vector<uint8_t> packed = r.bytes();
		if (r.ok && raw && !packed.empty()) {
			out.snapshot.resize(raw);
			uLongf n = raw;
			if (uncompress(out.snapshot.data(), &n, packed.data(), uLong(packed.size())) != Z_OK || n != raw)
				out.snapshot.clear(), out.snapshot_layout = 0;  // unreadable: the commands are replayed instead
		}
	}
	if (!r.ok) {
		if (error) *error = "the file is cut short";
		return false;
	}
	s = std::move(out);
	return true;
}

std::vector<uint8_t> encode_input(const ron::sim::ScriptInput& in, uint32_t warnings) {
	// Fixed-size fields first, so a frame-to-frame change is a few short byte runs.
	std::vector<uint8_t> b;
	W w{b};
	w.u8(in.attached), w.i32(in.select_who), w.i32(in.option), w.i32(in.option_object), w.i32(in.mode_data);
	w.u8(in.selecting_spot), w.u8(in.build_options), w.i32(in.cursor_tx), w.i32(in.cursor_ty), w.u8(in.cursor_over_iface);
	w.i32(in.screen_w), w.i32(in.screen_h), w.rect(in.objectives_rect), w.f32(in.camera_x), w.f32(in.camera_y);
	w.i32(in.zoom_level), w.u8(in.camera_panning), w.u32(warnings), w.i32(in.sound_state), w.i32(in.graphic_clock);
	b.insert(b.end(), in.keystate.begin(), in.keystate.end());
	w.str(in.player_profile_name);
	w.u32(uint32_t(in.selected.size()));
	for (int32_t o : in.selected) w.i32(o);
	w.u32(uint32_t(in.iface_rects.size()));
	for (const auto& [name, r] : in.iface_rects) w.str(name), w.rect(r);
	return b;
}

bool diff_input(const std::vector<uint8_t>& prev, const std::vector<uint8_t>& state, std::vector<uint8_t>& out) {
	out.clear();
	if (prev == state) return false;
	if (prev.size() != state.size()) {
		out.push_back(0);
		out.insert(out.end(), state.begin(), state.end());
		return true;
	}
	out.push_back(1);
	W w{out};
	for (size_t i = 0; i < state.size();) {
		if (prev[i] == state[i]) {
			i++;
			continue;
		}
		size_t j = i;  // a run ends after 8 equal bytes (a new run header costs 8)
		for (size_t same = 0; j < state.size() && same < 8; j++) same = prev[j] == state[j] ? same + 1 : 0;
		while (j > i && prev[j - 1] == state[j - 1]) j--;
		w.u32(uint32_t(i)), w.u32(uint32_t(j - i));
		out.insert(out.end(), state.begin() + long(i), state.begin() + long(j));
		i = j;
	}
	return true;
}

bool apply_input(std::vector<uint8_t>& state, const std::vector<uint8_t>& change, ron::sim::ScriptInput& in) {
	if (change.empty()) {  // no change this frame: fill from the running state
	} else if (change[0] == 0) {
		state.assign(change.begin() + 1, change.end());
	} else {
		R c{change, 1};
		while (c.ok && c.i < change.size()) {
			const uint32_t off = c.u32(), len = c.u32();
			if (!c.ok || c.i + len > change.size() || size_t(off) + len > state.size()) return false;
			std::memcpy(state.data() + off, change.data() + c.i, len);
			c.i += len;
		}
	}
	R r{state};
	in.attached = r.u8() != 0;
	in.select_who = r.i32(), in.option = r.i32(), in.option_object = r.i32(), in.mode_data = r.i32();
	in.selecting_spot = r.u8() != 0, in.build_options = r.u8() != 0;
	in.cursor_tx = r.i32(), in.cursor_ty = r.i32(), in.cursor_over_iface = r.u8() != 0;
	in.screen_w = r.i32(), in.screen_h = r.i32();
	auto rect = [&r]() { return ron::sim::ScriptRect{r.i32(), r.i32(), r.i32(), r.i32()}; };
	in.objectives_rect = rect();
	in.camera_x = r.f32(), in.camera_y = r.f32();
	in.zoom_level = r.i32(), in.camera_panning = r.u8() != 0;
	in.user_warnings |= r.u32();
	in.sound_state = r.i32(), in.graphic_clock = r.i32();
	for (uint8_t& k : in.keystate) k = r.u8();
	in.player_profile_name = r.str();
	in.selected.clear();
	for (uint32_t n = r.u32(), k = 0; k < n && r.ok; k++) in.selected.push_back(r.i32());
	in.iface_rects.clear();
	for (uint32_t n = r.u32(), k = 0; k < n && r.ok; k++) {
		std::string name = r.str();
		in.iface_rects[name] = rect();
	}
	return r.ok;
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
