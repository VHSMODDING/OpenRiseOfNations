#include "assets/mods.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>

#include "assets/chunk.hpp"
#include "assets/files.hpp"
#include "assets/xml.hpp"

namespace fs = std::filesystem;

namespace ron::mods {

namespace {

std::vector<std::string>& overlay() {
	static std::vector<std::string> v;
	return v;
}

const char* const kGameDirs[] = {"data", "art", "scenario", "conquest", "sounds", "terrain art", "tribes", "mapstyles", "ai"};

bool is_game_dir(const fs::path& p) {
	const std::string n = to_lower(p.filename().string());
	return std::find(std::begin(kGameDirs), std::end(kGameDirs), n) != std::end(kGameDirs);
}

// The folder (the mod folder or one level below) whose children are game folders.
std::string find_content_root(const fs::path& mod) {
	std::error_code ec;
	auto has_game_dirs = [&](const fs::path& d) {
		for (const auto& e : fs::directory_iterator(d, ec))
			if (e.is_directory(ec) && is_game_dir(e.path())) return true;
		return false;
	};
	if (has_game_dirs(mod)) return mod.string();
	for (const auto& e : fs::directory_iterator(mod, ec))
		if (e.is_directory(ec) && has_game_dirs(e.path())) return e.path().string();
	return {};
}

std::string attr(const std::string& xml, const std::string& tag, const std::string& name) {
	const size_t t = xml.find("<" + tag);
	if (t == std::string::npos) return {};
	const size_t a = xml.find(name + "=\"", t);
	if (a == std::string::npos) return {};
	const size_t b = xml.find('"', a + name.size() + 2);
	return b == std::string::npos ? std::string() : xml.substr(a + name.size() + 2, b - a - name.size() - 2);
}

}  // namespace

std::string default_workshop_dir(const std::string& game_dir) {
	std::error_code ec;
	const fs::path p = fs::path(game_dir).parent_path().parent_path() / "workshop" / "content" / "287450";
	return fs::is_directory(p, ec) ? p.string() : std::string();
}

std::vector<Mod> scan(const std::string& dir) {
	std::vector<Mod> out;
	std::error_code ec;
	if (dir.empty() || !fs::is_directory(dir, ec)) return out;
	for (const auto& e : fs::directory_iterator(dir, ec)) {
		if (!e.is_directory(ec)) continue;
		Mod m;
		m.id = e.path().filename().string();
		m.folder = e.path().string();
		m.name = m.id;
		// info.xml (the RoN Mod Utility's manifest) names the mod.
		for (const auto& f : fs::directory_iterator(e.path(), ec)) {
			if (to_lower(f.path().filename().string()) != "info.xml") continue;
			try {
				const Bytes b = read_file(f.path().string());
				const std::string x(b.begin(), b.end());
				if (!attr(x, "INFO", "name").empty()) m.name = attr(x, "INFO", "name");
				m.description = attr(x, "INFO", "description");
				m.version = attr(x, "INFO", "version");
			} catch (const std::exception&) {
			}
		}
		m.content_root = find_content_root(e.path());
		if (m.name == m.id && !m.content_root.empty() && m.content_root != m.folder) m.name = fs::path(m.content_root).filename().string();
		bool binary_patch = false, installer = false, broken_xml = false;
		for (auto it = fs::recursive_directory_iterator(e.path(), ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (!it->is_regular_file(ec)) continue;
			const std::string ext = to_lower(it->path().extension().string());
			if (ext == ".delta" || ext == ".patch" || ext == ".xdelta") binary_patch = true;
			if (ext == ".exe" || ext == ".dll") installer = true;
		}
		if (!m.content_root.empty()) {
			const fs::path root(m.content_root);
			for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
				if (!it->is_regular_file(ec)) continue;
				const fs::path rel = fs::relative(it->path(), root, ec);
				if (rel.empty() || !is_game_dir(*rel.begin())) continue;
				m.files++;
				const std::string ext = to_lower(it->path().extension().string());
				if (ext == ".xml" && to_lower(rel.begin()->string()) == "data") {
					try {
						const Bytes b = read_file(it->path().string());
						parse_xml(std::string(b.begin(), b.end()));
					} catch (const std::exception& x) {
						broken_xml = true;
						m.notes.push_back("unreadable " + rel.generic_string() + ": " + x.what());
					}
				}
			}
		}
		if (m.content_root.empty() || m.files == 0) {
			m.level = Level::Incompatible;
			m.notes.insert(m.notes.begin(), installer ? "an installer for Windows (no game files to load)" : "no game files (art, data, scenario...)");
		} else if (broken_xml) {
			m.level = Level::Incompatible;
		} else if (binary_patch || installer) {
			m.level = Level::Partial;
			if (binary_patch) m.notes.push_back("its binary patch (.delta) needs the mod's Windows installer and is not applied");
			else m.notes.push_back("ships Windows programs that are not run");
		} else {
			m.level = Level::Compatible;
		}
		out.push_back(std::move(m));
	}
	std::sort(out.begin(), out.end(), [](const Mod& a, const Mod& b) { return to_lower(a.name) < to_lower(b.name); });
	return out;
}

std::vector<std::string> roots_for(const std::vector<Mod>& all, const std::vector<std::string>& enabled) {
	std::vector<std::string> out;
	for (const std::string& id : enabled) {
		for (const Mod& m : all) {
			if (m.id == id && m.level != Level::Incompatible && !m.content_root.empty()) out.push_back(m.content_root);
		}
	}
	return out;
}

void set_active(const std::vector<std::string>& content_roots) { overlay() = content_roots; }
const std::vector<std::string>& active() { return overlay(); }

std::string fingerprint() {
	uint32_t h = 2166136261u;
	auto mix = [&](const std::string& s) {
		for (unsigned char ch : s) h = (h ^ ch) * 16777619u;
	};
	std::error_code ec;
	std::string ids;
	for (const std::string& r : overlay()) {
		const fs::path root(r);
		ids += (ids.empty() ? "" : ",") + root.filename().string();
		std::vector<std::pair<std::string, uintmax_t>> files;
		for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (it->is_regular_file(ec)) files.push_back({to_lower(fs::relative(it->path(), root, ec).generic_string()), it->file_size(ec)});
		}
		std::sort(files.begin(), files.end());
		for (const auto& [p, n] : files) mix(p + ":" + std::to_string(n));
	}
	char buf[16];
	std::snprintf(buf, sizeof buf, "%08x", h);
	return ids.empty() ? std::string("none") : ids + "#" + buf;
}

}  // namespace ron::mods
