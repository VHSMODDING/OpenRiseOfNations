// Game-folder detection and the front end's map lists (the port of apps/map-mac/launcher.*).
#pragma once

#include <string>
#include <vector>

namespace launcher {

// Preference keys.
extern const char* const kDefGameDir;
extern const char* const kDefDifficulty;
extern const char* const kDefScreen;

bool looks_like_install(const std::string& dir);
// Likely install locations (Steam libraries, ~/Games/RiseOfNations). "" if none.
std::string guess_install();
std::string saved_or_guessed_install();
void remember_install(const std::string& dir);

struct Entry {
	std::string title;
	std::string detail;
	std::string path;  // relative to the install
};
enum class Mode { Tutorials, Skirmish, Scenarios };
std::vector<Entry> entries_for(Mode m, const std::string& dir);

}  // namespace launcher
