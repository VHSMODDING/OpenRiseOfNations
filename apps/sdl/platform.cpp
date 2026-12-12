#include "platform.hpp"
#include "sdl_keys.hpp"

#include <cstdarg>
#include <fstream>
#include <map>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#endif

// ---------------------------------------------------------------- keys

namespace {

// SDL scancodes -> macOS virtual key codes (kVK_*), for the keys the ported code tests by code.
int mac_keycode(SDL_Scancode s) {
	switch (s) {
		case SDL_SCANCODE_A: return 0;
		case SDL_SCANCODE_S: return 1;
		case SDL_SCANCODE_D: return 2;
		case SDL_SCANCODE_F: return 3;
		case SDL_SCANCODE_H: return 4;
		case SDL_SCANCODE_G: return 5;
		case SDL_SCANCODE_Z: return 6;
		case SDL_SCANCODE_X: return 7;
		case SDL_SCANCODE_C: return 8;
		case SDL_SCANCODE_V: return 9;
		case SDL_SCANCODE_B: return 11;
		case SDL_SCANCODE_Q: return 12;
		case SDL_SCANCODE_W: return 13;
		case SDL_SCANCODE_E: return 14;
		case SDL_SCANCODE_R: return 15;
		case SDL_SCANCODE_Y: return 16;
		case SDL_SCANCODE_T: return 17;
		case SDL_SCANCODE_1: return 18;
		case SDL_SCANCODE_2: return 19;
		case SDL_SCANCODE_3: return 20;
		case SDL_SCANCODE_4: return 21;
		case SDL_SCANCODE_6: return 22;
		case SDL_SCANCODE_5: return 23;
		case SDL_SCANCODE_EQUALS: return 24;
		case SDL_SCANCODE_9: return 25;
		case SDL_SCANCODE_7: return 26;
		case SDL_SCANCODE_MINUS: return 27;
		case SDL_SCANCODE_8: return 28;
		case SDL_SCANCODE_0: return 29;
		case SDL_SCANCODE_RIGHTBRACKET: return 30;
		case SDL_SCANCODE_O: return 31;
		case SDL_SCANCODE_U: return 32;
		case SDL_SCANCODE_LEFTBRACKET: return 33;
		case SDL_SCANCODE_I: return 34;
		case SDL_SCANCODE_P: return 35;
		case SDL_SCANCODE_RETURN: return 36;
		case SDL_SCANCODE_L: return 37;
		case SDL_SCANCODE_J: return 38;
		case SDL_SCANCODE_K: return 40;
		case SDL_SCANCODE_N: return 45;
		case SDL_SCANCODE_M: return 46;
		case SDL_SCANCODE_TAB: return 48;
		case SDL_SCANCODE_SPACE: return 49;
		case SDL_SCANCODE_BACKSPACE: return 51;
		case SDL_SCANCODE_ESCAPE: return 53;
		case SDL_SCANCODE_KP_PERIOD: return 65;
		case SDL_SCANCODE_KP_PLUS: return 69;
		case SDL_SCANCODE_KP_ENTER: return 76;
		case SDL_SCANCODE_KP_MINUS: return 78;
		case SDL_SCANCODE_KP_0: return 82;
		case SDL_SCANCODE_KP_1: return 83;
		case SDL_SCANCODE_KP_2: return 84;
		case SDL_SCANCODE_KP_3: return 85;
		case SDL_SCANCODE_KP_4: return 86;
		case SDL_SCANCODE_KP_5: return 87;
		case SDL_SCANCODE_KP_6: return 88;
		case SDL_SCANCODE_KP_7: return 89;
		case SDL_SCANCODE_KP_8: return 91;
		case SDL_SCANCODE_KP_9: return 92;
		case SDL_SCANCODE_F5: return 96;
		case SDL_SCANCODE_F6: return 97;
		case SDL_SCANCODE_F7: return 98;
		case SDL_SCANCODE_F3: return 99;
		case SDL_SCANCODE_F8: return 100;
		case SDL_SCANCODE_F9: return 101;
		case SDL_SCANCODE_F11: return 103;
		case SDL_SCANCODE_F10: return 109;
		case SDL_SCANCODE_F12: return 111;
		case SDL_SCANCODE_HOME: return 115;
		case SDL_SCANCODE_PAGEUP: return 116;
		case SDL_SCANCODE_DELETE: return 117;
		case SDL_SCANCODE_F4: return 118;
		case SDL_SCANCODE_END: return 119;
		case SDL_SCANCODE_F2: return 120;
		case SDL_SCANCODE_PAGEDOWN: return 121;
		case SDL_SCANCODE_F1: return 122;
		case SDL_SCANCODE_LEFT: return 123;
		case SDL_SCANCODE_RIGHT: return 124;
		case SDL_SCANCODE_DOWN: return 125;
		case SDL_SCANCODE_UP: return 126;
		default: return -1;
	}
}

uint32_t mods_of(Uint16 m) {
	uint32_t f = 0;
	if (m & KMOD_SHIFT) f |= NSEventModifierFlagShift;
	if (m & KMOD_CTRL) f |= NSEventModifierFlagControl;
	if (m & KMOD_ALT) f |= NSEventModifierFlagOption;
	if (m & KMOD_GUI) f |= NSEventModifierFlagCommand;
	if (m & KMOD_CAPS) f |= NSEventModifierFlagCapsLock;
	return f;
}

}  // namespace

KeyEvent key_event(const SDL_KeyboardEvent& e) {
	KeyEvent k;
	k.keyCode = mac_keycode(e.keysym.scancode);
	k.modifierFlags = mods_of(e.keysym.mod);
	k.repeat = e.repeat != 0;
	k.down = e.type == SDL_KEYDOWN;
	const SDL_Keycode sym = e.keysym.sym;
	switch (e.keysym.scancode) {
		case SDL_SCANCODE_UP: k.ch = NSUpArrowFunctionKey; break;
		case SDL_SCANCODE_DOWN: k.ch = NSDownArrowFunctionKey; break;
		case SDL_SCANCODE_LEFT: k.ch = NSLeftArrowFunctionKey; break;
		case SDL_SCANCODE_RIGHT: k.ch = NSRightArrowFunctionKey; break;
		case SDL_SCANCODE_HOME: k.ch = NSHomeFunctionKey; break;
		case SDL_SCANCODE_END: k.ch = NSEndFunctionKey; break;
		case SDL_SCANCODE_PAGEUP: k.ch = NSPageUpFunctionKey; break;
		case SDL_SCANCODE_PAGEDOWN: k.ch = NSPageDownFunctionKey; break;
		case SDL_SCANCODE_DELETE: k.ch = NSDeleteFunctionKey; break;
		case SDL_SCANCODE_RETURN:
		case SDL_SCANCODE_KP_ENTER: k.ch = '\r'; break;
		case SDL_SCANCODE_ESCAPE: k.ch = 27; break;
		case SDL_SCANCODE_BACKSPACE: k.ch = 127; break;
		case SDL_SCANCODE_TAB: k.ch = '\t'; break;
		default:
			if (e.keysym.scancode >= SDL_SCANCODE_F1 && e.keysym.scancode <= SDL_SCANCODE_F12)
				k.ch = NSF1FunctionKey + uint32_t(e.keysym.scancode - SDL_SCANCODE_F1);
			else if (sym >= 32 && sym < 127) k.ch = uint32_t(sym);  // SDL keycodes are the unshifted character
			else if (e.keysym.scancode == SDL_SCANCODE_KP_PLUS) k.ch = '+';
			else if (e.keysym.scancode == SDL_SCANCODE_KP_MINUS) k.ch = '-';
			break;
	}
	return k;
}

uint32_t current_mods() { return mods_of(Uint16(SDL_GetModState())); }

double now_seconds() { return double(SDL_GetPerformanceCounter()) / double(SDL_GetPerformanceFrequency()); }

std::string pref_dir() {
	char* base = SDL_GetPrefPath("OpenRiseOfNations", "OpenRiseOfNations");
	std::string p = base ? base : "./";
	if (base) SDL_free(base);
	return p;
}

// ---------------------------------------------------------------- dialogs

void alert(void* parent, const std::string& title, const std::string& text) {
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title.c_str(), text.c_str(), static_cast<SDL_Window*>(parent));
}

int ask(void* parent, const std::string& title, const std::string& text, const std::vector<std::string>& buttons) {
	std::vector<SDL_MessageBoxButtonData> bd;
	for (size_t i = 0; i < buttons.size(); i++) {
		SDL_MessageBoxButtonData b{};
		b.buttonid = int(i);
		b.text = buttons[i].c_str();
		if (i == 0) b.flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
		if (i + 1 == buttons.size()) b.flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
		bd.push_back(b);
	}
	SDL_MessageBoxData d{};
	d.flags = SDL_MESSAGEBOX_INFORMATION;
	d.window = static_cast<SDL_Window*>(parent);
	d.title = title.c_str();
	d.message = text.c_str();
	d.numbuttons = int(bd.size());
	d.buttons = bd.data();
	int pressed = -1;
	if (SDL_ShowMessageBox(&d, &pressed) != 0) return -1;
	return pressed;
}

std::string pick_folder(void* parent, const std::string& title, const std::string& start) {
#ifdef _WIN32
	(void)start;
	HWND owner = nullptr;
	(void)parent;
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	BROWSEINFOA bi{};
	bi.hwndOwner = owner;
	bi.lpszTitle = title.c_str();
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	PIDLIST_ABSOLUTE pidl = SHBrowseForFolderA(&bi);
	if (!pidl) return {};
	char buf[MAX_PATH];
	std::string out;
	if (SHGetPathFromIDListA(pidl, buf)) out = buf;
	CoTaskMemFree(pidl);
	return out;
#else
	(void)parent, (void)title, (void)start;
	return {};
#endif
}

bool open_url(const std::string& url) { return SDL_OpenURL(url.c_str()) == 0; }

std::string clipboard_text() {
	char* t = SDL_GetClipboardText();
	std::string s = t ? t : "";
	if (t) SDL_free(t);
	return s;
}

void set_clipboard_text(const std::string& utf8) { SDL_SetClipboardText(utf8.c_str()); }

std::string exe_dir() {
	char* base = SDL_GetBasePath();
	std::string p = base ? base : "./";
	if (base) SDL_free(base);
	return p;
}
