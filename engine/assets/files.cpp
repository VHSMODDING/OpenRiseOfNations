#include "assets/files.hpp"

#include <cctype>
#include <filesystem>
#include <stdexcept>

#include "assets/chunk.hpp"
#include "assets/mods.hpp"

namespace fs = std::filesystem;

namespace ron {

std::string to_lower(std::string s) {
	for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

std::string normalize_game_path(const std::string& p) {
	std::string s = p;
	for (char& c : s) {
		if (c == '\\') c = '/';
	}
	while (s.rfind("./", 0) == 0) s.erase(0, 2);
	return s;
}

GameFiles::GameFiles(std::string root) : root_(std::move(root)) {
	std::error_code ec;
	if (!fs::is_directory(root_, ec)) throw std::runtime_error("not a directory: " + root_);
	for (auto it = fs::recursive_directory_iterator(root_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
		if (!it->is_regular_file(ec)) continue;
		const std::string rel = fs::relative(it->path(), root_, ec).generic_string();
		by_lower_[to_lower(rel)] = it->path().string();
	}
	// Enabled mods (assets/mods.hpp): their files replace the install's, later mods winning.
	for (const std::string& mod : mods::active()) {
		for (auto it = fs::recursive_directory_iterator(mod, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
			if (!it->is_regular_file(ec)) continue;
			by_lower_[to_lower(fs::relative(it->path(), mod, ec).generic_string())] = it->path().string();
		}
		ec.clear();
	}
}

std::string GameFiles::resolve(const std::string& relative) const {
	auto it = by_lower_.find(to_lower(normalize_game_path(relative)));
	return it == by_lower_.end() ? std::string() : it->second;
}

std::vector<std::string> GameFiles::list_dir(const std::string& dir) const {
	std::string prefix = to_lower(normalize_game_path(dir));
	if (!prefix.empty() && prefix.back() != '/') prefix += '/';
	std::vector<std::string> out;
	for (auto it = by_lower_.lower_bound(prefix); it != by_lower_.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
		if (it->first.find('/', prefix.size()) == std::string::npos) out.push_back(it->first);
	}
	return out;
}

std::string GameFiles::read_text(const std::string& relative) const {
	const std::string path = resolve(relative);
	if (path.empty()) throw std::runtime_error("missing " + relative + " under " + root_);
	const Bytes b = read_file(path);
	return std::string(b.begin(), b.end());
}

}  // namespace ron
