// Update check (updater.hpp). The release is read with curl, which ships with macOS and Windows 10 and later, so
// no HTTP or TLS library is linked in.
#include "updater.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#include "platform.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifndef RON_VERSION
#define RON_VERSION "0.0.0"
#endif

namespace updater {
namespace {

constexpr const char* kApi = "https://api.github.com/repos/VHSMODDING/OpenRiseOfNations/releases/latest";

std::once_flag g_started;
std::mutex g_mutex;
bool g_ready = false;
Release g_found;
std::atomic<int> g_status{int(Status::Off)};
std::atomic<int> g_install{int(Install::Idle)};
std::string g_install_error;

// The command's standard output ("" when it could not run). On Windows, without a console window.
std::string run(const std::string& cmd) {
	std::string out;
#ifdef _WIN32
	SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
	HANDLE rd = nullptr, wr = nullptr;
	if (!CreatePipe(&rd, &wr, &sa, 0)) return out;
	SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
	STARTUPINFOA si{};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = wr;
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	PROCESS_INFORMATION pi{};
	std::vector<char> line(cmd.begin(), cmd.end());
	line.push_back(0);
	if (CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
		CloseHandle(wr);
		wr = nullptr;
		char buf[4096];
		DWORD n = 0;
		while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
		WaitForSingleObject(pi.hProcess, 10000);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
	if (wr) CloseHandle(wr);
	CloseHandle(rd);
#else
	FILE* f = popen(cmd.c_str(), "r");
	if (!f) return out;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
	pclose(f);
#endif
	return out;
}

// Every string value of `key` in the JSON text, in order (enough for the release object: no escapes in these values).
std::vector<std::string> values(const std::string& json, const std::string& key) {
	std::vector<std::string> out;
	const std::string k = "\"" + key + "\"";
	for (size_t p = json.find(k); p != std::string::npos; p = json.find(k, p + 1)) {
		size_t q = json.find(':', p + k.size());
		if (q == std::string::npos) break;
		q = json.find_first_not_of(" \t\r\n", q + 1);
		if (q == std::string::npos || json[q] != '"') continue;
		const size_t e = json.find('"', q + 1);
		if (e == std::string::npos) break;
		out.push_back(json.substr(q + 1, e - q - 1));
	}
	return out;
}

bool ends_with(const std::string& s, const std::string& end) {
	return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

void check() {
	const char* api = std::getenv("RON_UPDATE_API");  // tests: another repository's releases/latest
	const std::string json = run(std::string("curl -sL -m 10 -H \"Accept: application/vnd.github+json\" ") + (api ? api : kApi));
	const std::vector<std::string> tags = values(json, "tag_name");
	const std::vector<std::string> pages = values(json, "html_url");
	if (tags.empty() || pages.empty()) {  // offline, rate-limited, or no release yet
		g_status = int(json.find("\"message\"") != std::string::npos && json.find("Not Found") != std::string::npos
		                   ? Status::UpToDate  // the repository has no release: nothing newer
		                   : Status::Failed);
		return;
	}
	Release r;
	const size_t digit = tags[0].find_first_of("0123456789");
	r.version = digit == std::string::npos ? tags[0] : tags[0].substr(digit);
	r.page_url = pages[0];  // the release's own page comes before its author's and assets'
	r.file_url = r.page_url;
	for (const std::string& u : values(json, "browser_download_url")) {
#ifdef _WIN32
		if (ends_with(u, ".zip") && u.find("windows") != std::string::npos) r.file_url = u;
#elif defined(__APPLE__)
		if (ends_with(u, ".dmg")) r.file_url = u;
#endif
	}
	if (!version_less(current_version(), r.version)) {
		g_status = int(Status::UpToDate);
		return;
	}
	std::lock_guard<std::mutex> lock(g_mutex);
	g_found = r;
	g_ready = prefs::get("SkippedUpdate") != r.version;  // the dialog; the menu's bar shows it either way
	g_status = int(Status::Newer);
}

std::vector<int> numbers(const std::string& v) {
	std::vector<int> out;
	size_t i = 0;
	while (i < v.size() && (v[i] < '0' || v[i] > '9')) ++i;  // "v1.2.0", "release-1.2.0"
	while (i < v.size()) {
		int n = 0;
		bool any = false;
		while (i < v.size() && v[i] >= '0' && v[i] <= '9') n = n * 10 + (v[i++] - '0'), any = true;
		if (!any) break;
		out.push_back(n);
		if (i < v.size() && v[i] == '.') ++i;
		else break;
	}
	return out;
}

}  // namespace

const char* current_version() { return RON_VERSION; }

bool version_less(const std::string& a, const std::string& b) {
	std::vector<int> x = numbers(a), y = numbers(b);
	const size_t n = std::max(x.size(), y.size());
	x.resize(n, 0), y.resize(n, 0);
	return x < y;
}

void start_check() {
	if (std::getenv("RON_NO_UPDATE_CHECK") || !prefs::get_int("CheckUpdates", 1)) return;
	std::call_once(g_started, [] {
		g_status = int(Status::Checking);
		std::thread(check).detach();
	});
}

Status status(Release* newest) {
	const Status st = Status(g_status.load());
	if (newest && st == Status::Newer) {
		std::lock_guard<std::mutex> lock(g_mutex);
		*newest = g_found;
	}
	return st;
}

namespace {

// The packaged app this copy runs from: the .app bundle (macOS) or the exe's folder (Windows); "" otherwise.
std::string install_target() {
	const std::string exe = exe_dir();
#ifdef _WIN32
	return exe;
#elif defined(__APPLE__)
	const size_t k = exe.find(".app/Contents/MacOS/");
	return k == std::string::npos ? std::string() : exe.substr(0, k + 4);
#else
	return {};
#endif
}

std::string temp_dir() {
#ifdef _WIN32
	char buf[MAX_PATH];
	const DWORD n = GetTempPathA(MAX_PATH, buf);
	return n ? std::string(buf, n) : std::string(".\\");
#else
	const char* t = std::getenv("TMPDIR");
	std::string d = t && *t ? t : "/tmp";
	if (d.back() != '/') d += '/';
	return d;
#endif
}

void install(Release r) {
	const std::string target = install_target(), tmp = temp_dir();
#ifdef _WIN32
	const std::string file = tmp + "OpenRiseOfNations-update.zip", script = tmp + "OpenRiseOfNations-update.ps1";
	const unsigned long pid = GetCurrentProcessId();
#else
	const std::string file = tmp + "OpenRiseOfNations-update.dmg", script = tmp + "OpenRiseOfNations-update.sh";
	const long pid = long(getpid());
#endif
	std::remove(file.c_str());
	run("curl -sL -m 600 -o \"" + file + "\" \"" + r.file_url + "\"");
	std::ifstream probe(file, std::ios::binary | std::ios::ate);
	if (!probe || probe.tellg() < 100000) {  // nothing, or an error page
		std::lock_guard<std::mutex> lock(g_mutex);
		g_install_error = "The update could not be downloaded.";
		g_install = int(Install::Failed);
		return;
	}
	probe.close();
	std::ofstream sh(script, std::ios::trunc);
#ifdef _WIN32
	// Wait for this process, unpack the zip over the exe's folder, start the new exe.
	sh << "$ErrorActionPreference = 'Stop'\n"
	   << "try { Wait-Process -Id " << pid << " -Timeout 60 } catch {}\n"
	   << "Expand-Archive -LiteralPath '" << file << "' -DestinationPath '" << target << "' -Force\n"
	   << "Remove-Item -LiteralPath '" << file << "'\n"
	   << "Start-Process -FilePath '" << target << "OpenRiseOfNations.exe' -WorkingDirectory '" << target << "'\n";
	sh.close();
	const std::string cmd = "powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script + "\"";
	std::vector<char> line(cmd.begin(), cmd.end());
	line.push_back(0);
	STARTUPINFOA si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &si,
	                    &pi)) {
		std::lock_guard<std::mutex> lock(g_mutex);
		g_install_error = "The installer could not be started.";
		g_install = int(Install::Failed);
		return;
	}
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
#else
	// Wait for this process, copy the app out of the disk image over this bundle, start it; the page if that fails.
	sh << "#!/bin/bash\n"
	   << "APP='" << target << "'; DMG='" << file << "'; URL='" << r.page_url << "'\n"
	   << "while kill -0 " << pid << " 2>/dev/null; do sleep 0.3; done\n"
	   << "MNT=$(hdiutil attach -nobrowse -readonly -noautoopen \"$DMG\" | awk -F'\\t' '/\\/Volumes\\//{print $NF}' | tail -1)\n"
	   << "NEW=$(ls -d \"$MNT\"/*.app 2>/dev/null | head -1)\n"
	   << "if [ -n \"$NEW\" ] && rm -rf \"$APP.new\" && ditto \"$NEW\" \"$APP.new\" && rm -rf \"$APP\" && mv \"$APP.new\" \"$APP\"; then\n"
	   << "  xattr -dr com.apple.quarantine \"$APP\" 2>/dev/null; hdiutil detach \"$MNT\" -quiet; rm -f \"$DMG\"; open \"$APP\"\n"
	   << "else\n"
	   << "  [ -n \"$MNT\" ] && hdiutil detach \"$MNT\" -quiet; open \"$URL\"\n"
	   << "fi\n";
	sh.close();
	run("chmod +x '" + script + "'; nohup '" + script + "' >/dev/null 2>&1 &");
#endif
	g_install = int(Install::Ready);
}

}  // namespace

bool can_install(const Release& r) {
	if (install_target().empty() || r.file_url == r.page_url) return false;
#ifdef _WIN32
	return r.file_url.size() > 4 && r.file_url.compare(r.file_url.size() - 4, 4, ".zip") == 0;
#else
	return r.file_url.size() > 4 && r.file_url.compare(r.file_url.size() - 4, 4, ".dmg") == 0;
#endif
}

void start_install(const Release& r) {
	int idle = int(Install::Idle);
	if (!g_install.compare_exchange_strong(idle, int(Install::Downloading))) return;
	std::thread(install, r).detach();
}

Install install_state(std::string* error) {
	const Install st = Install(g_install.load());
	if (error && st == Install::Failed) {
		std::lock_guard<std::mutex> lock(g_mutex);
		*error = g_install_error;
	}
	return st;
}

bool take_newer(Release& out) {
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_ready) return false;
	g_ready = false;
	out = g_found;
	return true;
}

void skip(const std::string& version) { prefs::set("SkippedUpdate", version); }

}  // namespace updater
