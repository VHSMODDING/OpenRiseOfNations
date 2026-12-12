// The AppKit implementation of the per-shell part of apps/shared/platform.hpp: the clock, the preference folder,
// message boxes and the folder picker.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <mach-o/dyld.h>

#define RON_APPKIT_CONSTANTS
#include "platform.hpp"

#include <sys/stat.h>

#include <fstream>
#include <vector>

double now_seconds() { return CACurrentMediaTime(); }

// ~/Library/Application Support/OpenRiseOfNations/. On first use, the settings the earlier Mac build kept in
// NSUserDefaults (game folder, difficulty, menu screen, mods, last LAN host) are copied into settings.txt.
std::string pref_dir() {
	static std::string dir;
	if (!dir.empty()) return dir;
	NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
	NSString* base = paths.count ? paths[0] : NSHomeDirectory();
	NSString* d = [base stringByAppendingPathComponent:@"OpenRiseOfNations"];
	[NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];
	dir = std::string(d.UTF8String) + "/";
	const std::string file = dir + "settings.txt";
	struct stat st;
	if (stat(file.c_str(), &st) != 0) {
		std::ofstream out(file);
		for (NSString* key in @[@"GameDirectory", @"Difficulty", @"MenuScreen", @"ModsDir", @"ModsEnabled", @"LanLastHost"]) {
			id v = [NSUserDefaults.standardUserDefaults objectForKey:key];
			if (!v) continue;
			NSString* s = [v isKindOfClass:NSString.class] ? v : [v description];
			out << key.UTF8String << '=' << s.UTF8String << '\n';
		}
	}
	return dir;
}

void alert(void* parent, const std::string& title, const std::string& text) {
	(void)parent;
	NSAlert* a = [NSAlert new];
	a.messageText = @(title.c_str());
	a.informativeText = @(text.c_str());
	[a runModal];
}

int ask(void* parent, const std::string& title, const std::string& text, const std::vector<std::string>& buttons) {
	(void)parent;
	NSAlert* a = [NSAlert new];
	a.messageText = @(title.c_str());
	a.informativeText = @(text.c_str());
	for (const std::string& b : buttons) [a addButtonWithTitle:@(b.c_str())];
	const NSModalResponse r = [a runModal];
	const int i = int(r - NSAlertFirstButtonReturn);
	return i >= 0 && i < int(buttons.size()) ? i : -1;
}

std::string pick_folder(void* parent, const std::string& title, const std::string& start) {
	(void)parent;
	NSOpenPanel* p = [NSOpenPanel openPanel];
	p.canChooseDirectories = YES;
	p.canChooseFiles = NO;
	p.allowsMultipleSelection = NO;
	p.prompt = @"Choose";
	p.message = @(title.c_str());
	if (!start.empty()) p.directoryURL = [NSURL fileURLWithPath:@(start.c_str())];
	if ([p runModal] != NSModalResponseOK) return {};
	return p.URL.path.UTF8String;
}

std::string clipboard_text() {
	NSString* s = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
	return s ? std::string(s.UTF8String) : std::string();
}

void set_clipboard_text(const std::string& utf8) {
	NSPasteboard* pb = [NSPasteboard generalPasteboard];
	[pb clearContents];
	[pb setString:[NSString stringWithUTF8String:utf8.c_str()] forType:NSPasteboardTypeString];
}

bool open_url(const std::string& url) {
	NSURL* u = [NSURL URLWithString:@(url.c_str())];
	return u && [[NSWorkspace sharedWorkspace] openURL:u];
}

std::string exe_dir() {
	uint32_t n = 0;
	_NSGetExecutablePath(nullptr, &n);
	std::vector<char> buf(n + 1);
	if (_NSGetExecutablePath(buf.data(), &n) != 0) return "./";
	std::string p = buf.data();
	const size_t slash = p.rfind('/');
	return slash == std::string::npos ? "./" : p.substr(0, slash + 1);
}
