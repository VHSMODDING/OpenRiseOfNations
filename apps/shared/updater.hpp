// Update check: the latest GitHub release of the project against this build's version (VERSION, passed to the
// compiler as RON_VERSION). The check runs once in the background; the main menu offers the download when a newer
// release exists (the .dmg on macOS, the Windows zip on Windows), opened in the browser.
#pragma once

#include <string>

namespace updater {

struct Release {
	std::string version;   // "1.2.0" (the tag from its first digit: "v1.2.0" -> "1.2.0")
	std::string page_url;  // the release page
	std::string file_url;  // this OS's download, or the page when the release has none
};

enum class Status { Off, Checking, UpToDate, Newer, Failed };

const char* current_version();
// Where the check stands (the main menu's update bar); `newest` is set once it is Newer (skipped or not).
Status status(Release* newest = nullptr);
// Starts the check (once per run; nothing when RON_NO_UPDATE_CHECK is set or the CheckUpdates pref is 0).
void start_check();
// True once, when the check found a release newer than this build and not skipped by the player.
bool take_newer(Release& out);
// "Skip this version": the release is not offered again.
void skip(const std::string& version);
// Installs `r` in place: downloads this OS's file in the background, then a small script waits for the app to quit,
// puts the new version where this one is (the .app bundle on macOS, the exe's folder on Windows) and starts it.
// False when this copy cannot replace itself (not a packaged app, no download for this OS): open the page instead.
bool can_install(const Release& r);
void start_install(const Release& r);
enum class Install { Idle, Downloading, Ready, Failed };
Install install_state(std::string* error = nullptr);  // Ready: quit the app now, the script takes over

// a < b on dotted numbers ("1.10.0" > "1.9.2"); what comes before the first digit ("v", "release-") is ignored.
bool version_less(const std::string& a, const std::string& b);

}  // namespace updater
