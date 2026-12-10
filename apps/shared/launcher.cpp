#include "launcher.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "platform.hpp"

namespace fs = std::filesystem;

namespace launcher {

const char* const kDefGameDir = "GameDirectory";
const char* const kDefDifficulty = "Difficulty";
const char* const kDefScreen = "MenuScreen";

namespace {

std::string lower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

fs::path u8path(const std::string& s) {
#if defined(_WIN32)
	return fs::u8path(s);
#else
	return fs::path(s);
#endif
}

std::string to_u8(const fs::path& p) {
#if defined(_WIN32)
	const auto s = p.u8string();
	return std::string(s.begin(), s.end());
#else
	return p.string();
#endif
}

}  // namespace

bool looks_like_install(const std::string& dir) {
	if (dir.empty()) return false;
	std::error_code ec;
	const fs::path p = u8path(dir);
	if (!fs::is_directory(p, ec)) return false;
	bool data = false, scen = false;
	for (const auto& e : fs::directory_iterator(p, ec)) {
		const std::string n = lower(to_u8(e.path().filename()));
		if (n == "data") data = true;
		if (n == "scenario") scen = true;
	}
	return data && scen;
}

std::string guess_install() {
	std::vector<std::string> candidates;
	const char* home = std::getenv("HOME");
#ifdef _WIN32
	const char* userprofile = std::getenv("USERPROFILE");
	if (userprofile) home = userprofile;
	std::vector<std::string> steam_roots;
	for (const char* env : {"ProgramFiles(x86)", "ProgramFiles"}) {
		if (const char* pf = std::getenv(env)) steam_roots.push_back(std::string(pf) + "\\Steam");
	}
	steam_roots.push_back("C:\\Program Files (x86)\\Steam");
	// Extra Steam libraries listed in libraryfolders.vdf ("path"		"D:\\SteamLibrary").
	std::vector<std::string> libs = steam_roots;
	for (const std::string& root : steam_roots) {
		std::ifstream vdf(root + "\\steamapps\\libraryfolders.vdf");
		std::string line;
		while (std::getline(vdf, line)) {
			const size_t k = line.find("\"path\"");
			if (k == std::string::npos) continue;
			const size_t a = line.find('"', k + 6), b = a == std::string::npos ? a : line.find('"', a + 1);
			if (a == std::string::npos || b == std::string::npos) continue;
			std::string p = line.substr(a + 1, b - a - 1), clean;
			for (size_t i = 0; i < p.size(); i++) {
				if (p[i] == '\\' && i + 1 < p.size() && p[i + 1] == '\\') i++;
				clean += p[i];
			}
			libs.push_back(clean);
		}
	}
	for (const std::string& l : libs) candidates.push_back(l + "\\steamapps\\common\\Rise of Nations");
	for (const char* drive : {"C:", "D:", "E:"}) candidates.push_back(std::string(drive) + "\\Games\\Rise of Nations");
#endif
	if (home) {
		const std::string h = home;
		candidates.push_back(h + "/Games/RiseOfNations");
		candidates.push_back(h + "/Games/Rise of Nations");
		candidates.push_back(h + "/Library/Application Support/Steam/steamapps/common/Rise of Nations");
		candidates.push_back(h + "/.steam/steam/steamapps/common/Rise of Nations");
		candidates.push_back(h + "/.local/share/Steam/steamapps/common/Rise of Nations");
	}
	for (const std::string& c : candidates) {
		if (looks_like_install(c)) return c;
	}
	return {};
}

std::string saved_or_guessed_install() {
	const std::string dir = prefs::get(kDefGameDir);
	return looks_like_install(dir) ? dir : guess_install();
}

void remember_install(const std::string& dir) {
	if (looks_like_install(dir)) prefs::set(kDefGameDir, dir);
}

namespace {

// The path of `rel` inside the install, matching folder and file names case-insensitively; "" if missing.
std::string find_in_install(const std::string& dir, const std::string& rel) {
	fs::path cur = u8path(dir);
	std::string out;
	size_t start = 0;
	std::error_code ec;
	while (start <= rel.size()) {
		size_t slash = rel.find('/', start);
		const std::string part = rel.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
		std::string match;
		for (const auto& e : fs::directory_iterator(cur, ec)) {
			const std::string n = to_u8(e.path().filename());
			if (lower(n) == lower(part)) {
				match = n;
				break;
			}
		}
		if (match.empty()) return {};
		cur /= u8path(match);
		out += (out.empty() ? "" : "/") + match;
		if (slash == std::string::npos) break;
		start = slash + 1;
	}
	return out;
}

}  // namespace

std::vector<Entry> entries_for(Mode m, const std::string& dir) {
	std::vector<Entry> out;
	auto add = [&](const char* title, const char* detail, const std::string& rel) {
		const std::string p = find_in_install(dir, rel);
		if (!p.empty()) out.push_back({title, detail, p});
	};
	if (m == Mode::Tutorials) {
		add("Tutorial 1: Getting Around", "Select and move units, scroll and zoom the map.", "scenario/Tutorial1/tut1.scx");
		add("Tutorial 2: Building", "Citizens, military buildings and building in groups.", "scenario/Tutorial2/tut2.scx");
		add("Tutorial 3: Combat", "Lead your army against a city and its defenders.", "scenario/Tutorial3/tut3.scx");
		add("Tutorial 4: Cities", "The alarm, the library and founding new cities.", "scenario/Tutorial4/tut4.scx");
		add("Tutorial 5: Growing Your Nation", "Gather resources, build farms and advance an age.", "scenario/Tutorial5/tut5.scx");
		add("Tutorial 6: Diplomacy", "War, peace and alliances.", "scenario/Tutorial6/tut6.scx");
	} else if (m == Mode::Skirmish) {
		out.push_back({"Random Map", "A new map from the game's map styles (style, size and start chosen next).", "random:"});
		add("Skirmish", "Ready-made map with computer opponents.", "scenario/Custom/skirmish/skirmish.scx");
		add("Caribbean", "Islands and coasts.", "scenario/Custom/caribbean/caribbean.scx");
		add("Europe", "Eight nations across Europe.", "scenario/Custom/europe/europe.scx");
		add("Italy", "A crowded peninsula.", "scenario/Custom/italy_mp/italy_mp.scx");
		add("Capture", "Take the enemy's cities.", "scenario/Custom/capture/capture.scx");
		add("Missile", "Modern-age warfare.", "scenario/Custom/missile/missile.scx");
	} else {
		// Load a Scenario: the install's custom maps (the Quick Battle setup itself starts on a random map), then the
		// chess exercises and the campaign battles.
		add("Skirmish", "Ready-made map with computer opponents.", "scenario/Custom/skirmish/skirmish.scx");
		add("Caribbean", "Islands and coasts.", "scenario/Custom/caribbean/caribbean.scx");
		add("Europe", "Eight nations across Europe.", "scenario/Custom/europe/europe.scx");
		add("Italy", "A crowded peninsula.", "scenario/Custom/italy_mp/italy_mp.scx");
		add("Capture", "Take the enemy's cities.", "scenario/Custom/capture/capture.scx");
		add("Missile", "Modern-age warfare.", "scenario/Custom/missile/missile.scx");
		const std::pair<const char*, const char*> chess[] = {
		    {"ceaging1", "Chess Exercise: Ages 1"}, {"ceaging2", "Chess Exercise: Ages 2"},
		    {"ceaging3", "Chess Exercise: Ages 3"}, {"cegeneral3", "Chess Exercise: General"},
		    {"cehotkey1", "Chess Exercise: Hotkeys"}, {"cemicrowars", "Chess Exercise: Micro Wars"},
		    {"ceraiding1", "Chess Exercise: Raiding"}, {"cewonder", "Chess Exercise: Wonder"}};
		for (const auto& c : chess) add(c.second, "A short challenge.", std::string("scenario/Chess Exercise/") + c.first + ".scx");
		const std::string conquest = find_in_install(dir, "conquest");
		if (!conquest.empty()) {
			const fs::path root = u8path(dir) / u8path(conquest);
			std::vector<std::string> maps;
			std::error_code ec;
			for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
				if (ec) break;
				if (lower(to_u8(it->path().extension())) == ".scx") {
					std::string rel = to_u8(fs::relative(it->path(), root, ec));
					std::replace(rel.begin(), rel.end(), '\\', '/');
					maps.push_back(rel);
				}
			}
			std::sort(maps.begin(), maps.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
			for (const std::string& rel : maps) {
				const std::string campaign = rel.substr(0, rel.find('/'));
				std::string file = rel.substr(rel.rfind('/') + 1);
				file = file.substr(0, file.rfind('.'));
				out.push_back({campaign + ": " + file, "Campaign battle (experimental: some end early without the campaign map).",
				               conquest + "/" + rel});
			}
		}
	}
	return out;
}

}  // namespace launcher
