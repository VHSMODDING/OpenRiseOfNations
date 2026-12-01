// Mods: folders of game files (art/, data/, scenario/, conquest/, sounds/ ...) laid over the install, as Steam Workshop
// mods for Rise of Nations: Extended Edition are (steamapps/workshop/content/287450/<id>). Enabled mods are an overlay
// every GameFiles consults: a file a mod provides replaces the install's file of the same game path; later mods in the
// list win.
#pragma once

#include <string>
#include <vector>

namespace ron::mods {

enum class Level { Compatible, Partial, Incompatible };

struct Mod {
	std::string id;            // folder name (the Workshop item id)
	std::string name, description, version;
	std::string folder;        // absolute
	std::string content_root;  // the folder holding art/ data/ ...: the mod folder or a sub-folder ("" when none)
	Level level = Level::Incompatible;
	std::vector<std::string> notes;  // why the mod is partial / incompatible
	size_t files = 0;                // game files it provides
};

// The Workshop folder of the install `game_dir` (…/steamapps/common/Rise of Nations -> …/steamapps/workshop/content/
// 287450), or "" when it does not exist.
std::string default_workshop_dir(const std::string& game_dir);

// The mods in `dir` (one per sub-folder), each checked: game-file folders present, every data XML parses, no binary
// patches or installers it depends on.
std::vector<Mod> scan(const std::string& dir);

// The content roots of the mods in `all` whose ids are in `enabled` (in that order), skipping incompatible ones.
std::vector<std::string> roots_for(const std::vector<Mod>& all, const std::vector<std::string>& enabled);

// The overlay used by every GameFiles constructed afterwards (content roots, lowest priority first).
void set_active(const std::vector<std::string>& content_roots);
const std::vector<std::string>& active();

// A short fingerprint of the active overlay (mod ids and file sizes) that LAN peers compare.
std::string fingerprint();

}  // namespace ron::mods
