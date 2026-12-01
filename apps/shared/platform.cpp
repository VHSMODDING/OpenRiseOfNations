// The shell-independent part of apps/shared/platform.hpp: strf and the preferences file.
#include "platform.hpp"

#include <cstdarg>
#include <cstdlib>
#include <fstream>
#include <map>

std::string strf(const char* fmt, ...) {
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	return buf;
}

// ---------------------------------------------------------------- prefs

namespace prefs {

namespace {

std::string path() {
	static std::string p;
	if (p.empty()) {
		p = pref_dir() + "settings.txt";
	}
	return p;
}

std::map<std::string, std::string>& store() {
	static std::map<std::string, std::string> m;
	static bool loaded = false;
	if (!loaded) {
		loaded = true;
		std::ifstream in(path());
		std::string line;
		while (std::getline(in, line)) {
			const size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			std::string v = line.substr(eq + 1);
			if (!v.empty() && v.back() == '\r') v.pop_back();
			m[line.substr(0, eq)] = v;
		}
	}
	return m;
}

void save() {
	std::ofstream out(path(), std::ios::trunc);
	for (const auto& [k, v] : store()) out << k << '=' << v << '\n';
}

}  // namespace

bool has(const std::string& key) { return store().count(key) != 0; }
std::string get(const std::string& key, const std::string& dflt) {
	auto it = store().find(key);
	return it == store().end() ? dflt : it->second;
}
int get_int(const std::string& key, int dflt) {
	auto it = store().find(key);
	return it == store().end() ? dflt : std::atoi(it->second.c_str());
}
void set(const std::string& key, const std::string& value) {
	store()[key] = value;
	save();
}
void set_int(const std::string& key, int value) { set(key, std::to_string(value)); }

}  // namespace prefs

