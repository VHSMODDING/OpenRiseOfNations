// The small platform layer the shared front end (apps/shared) uses: geometry (CGPoint / CGRect stand-ins), key and
// scroll events in one shape for every shell (macOS virtual key codes, the NS*FunctionKey character codes,
// NSEventModifierFlag bits), a monotonic clock, persistent preferences, message boxes and the folder picker.
// Common parts: apps/shared/platform.cpp. Per shell: apps/sdl/platform.cpp (SDL2) and apps/map-mac/platform_mac.mm
// (AppKit) implement now_seconds, pref_dir, alert, ask, pick_folder, exe_dir.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

struct Pt {
	double x = 0, y = 0;
	Pt() = default;
	Pt(double x_, double y_) : x(x_), y(y_) {}
};
struct Sz {
	double width = 0, height = 0;
	Sz() = default;
	Sz(double w, double h) : width(w), height(h) {}
};
struct UiRect {
	Pt origin;
	Sz size;
	UiRect() = default;
	UiRect(double x, double y, double w, double h) : origin(x, y), size(w, h) {}
};
inline double CGRectGetMinX(const UiRect& r) { return r.size.width < 0 ? r.origin.x + r.size.width : r.origin.x; }
inline double CGRectGetMinY(const UiRect& r) { return r.size.height < 0 ? r.origin.y + r.size.height : r.origin.y; }
inline double CGRectGetMaxX(const UiRect& r) { return r.size.width < 0 ? r.origin.x : r.origin.x + r.size.width; }
inline double CGRectGetMaxY(const UiRect& r) { return r.size.height < 0 ? r.origin.y : r.origin.y + r.size.height; }
inline double CGRectGetWidth(const UiRect& r) { return r.size.width < 0 ? -r.size.width : r.size.width; }
inline double CGRectGetHeight(const UiRect& r) { return r.size.height < 0 ? -r.size.height : r.size.height; }
inline UiRect CGRectStandardize(const UiRect& r) {
	return UiRect(CGRectGetMinX(r), CGRectGetMinY(r), CGRectGetWidth(r), CGRectGetHeight(r));
}
inline bool CGRectContainsPoint(const UiRect& r, Pt p) {
	return p.x >= CGRectGetMinX(r) && p.x < CGRectGetMaxX(r) && p.y >= CGRectGetMinY(r) && p.y < CGRectGetMaxY(r);
}

// The AppKit constants the shared code tests (same values as AppKit's; the Mac shell, which includes AppKit, defines
// RON_APPKIT_CONSTANTS so they are not declared twice).
#ifndef RON_APPKIT_CONSTANTS
// NSEventModifierFlags bits (the values do not matter, only that the ported tests agree with them).
constexpr uint32_t NSEventModifierFlagShift = 1u << 17, NSEventModifierFlagControl = 1u << 18,
                   NSEventModifierFlagOption = 1u << 19, NSEventModifierFlagCommand = 1u << 20,
                   NSEventModifierFlagCapsLock = 1u << 16;

// NSEvent function-key characters (NSUpArrowFunctionKey ...).
constexpr uint32_t NSUpArrowFunctionKey = 0xF700, NSDownArrowFunctionKey = 0xF701, NSLeftArrowFunctionKey = 0xF702,
                   NSRightArrowFunctionKey = 0xF703, NSF1FunctionKey = 0xF704, NSF10FunctionKey = 0xF70D,
                   NSHomeFunctionKey = 0xF729, NSEndFunctionKey = 0xF72B, NSPageUpFunctionKey = 0xF72C,
                   NSPageDownFunctionKey = 0xF72D, NSDeleteFunctionKey = 0xF728;
#endif

// A key press / release as AppKit reported it: keyCode is the macOS virtual key code (kVK_*), ch the first character
// of charactersIgnoringModifiers (lower case for letters; NS*FunctionKey for arrows and the like).
struct KeyEvent {
	int keyCode = -1;
	uint32_t ch = 0;
	uint32_t modifierFlags = 0;
	bool repeat = false;
	bool down = true;
};

// A scroll gesture: precise = a trackpad (pixel deltas), else wheel notches.
struct ScrollEvent {
	double dx = 0, dy = 0;
	bool precise = false;
};

// CACurrentMediaTime.
double now_seconds();

// printf into a std::string.
std::string strf(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// Preferences: a key = value file (settings.txt) in pref_dir(), the user's preference folder of the shell.
std::string pref_dir();  // with a trailing separator
namespace prefs {
bool has(const std::string& key);
std::string get(const std::string& key, const std::string& dflt = "");
int get_int(const std::string& key, int dflt = 0);
void set(const std::string& key, const std::string& value);
void set_int(const std::string& key, int value);
}  // namespace prefs

// Message boxes (parent: the native window, may be null). ask() returns the index of the pressed button (-1 when closed).
void alert(void* parent, const std::string& title, const std::string& text);
int ask(void* parent, const std::string& title, const std::string& text, const std::vector<std::string>& buttons);

// A native folder picker where the platform has one (Windows); "" when cancelled or unavailable.
std::string pick_folder(void* parent, const std::string& title, const std::string& start);

// The directory of the running executable (resources next to it), with a trailing separator.
std::string exe_dir();

// The system clipboard as UTF-8 text ("" when it holds no text).
std::string clipboard_text();
void set_clipboard_text(const std::string& utf8);

// Opens a web address in the user's browser (the update download). False when it could not.
bool open_url(const std::string& url);
