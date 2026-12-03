#include "keymap.hpp"

#include <cstdio>
#include <cstdlib>

namespace keymap {

namespace {
std::vector<Entry> g_active;
bool g_loaded = false;
}  // namespace

int parent_of(int i) {
	int p = i;
	while (p > 0 && kDefaults[p].dep) p--;
	return p;
}

void reload() {
	const int n = int(sizeof(kDefaults) / sizeof(kDefaults[0]));
	g_active.assign(kDefaults, kDefaults + n);
	for (int i = 0; i < n; i++) {
		if (kDefaults[i].dep) continue;
		const std::string v = prefs::get(std::string("Hotkey.") + kDefaults[i].name);
		if (v.empty()) continue;
		const long w = std::strtol(v.c_str(), nullptr, 16);
		g_active[size_t(i)].key = int32_t(w), g_active[size_t(i)].mouse = 0;
	}
	for (int i = 0; i < n; i++) {
		if (!kDefaults[i].dep) continue;
		const Entry& p = g_active[size_t(parent_of(i))];
		const int32_t base = p.key & 0xFFFF;
		g_active[size_t(i)].key = base ? ((kDefaults[i].key & 0x70000) | base) : 0;
		g_active[size_t(i)].mouse = p.mouse;
	}
	g_loaded = true;
}

const std::vector<Entry>& active() {
	if (!g_loaded) reload();
	return g_active;
}

std::string key_name(int32_t key, int mouse) {
	static const char* const kMouse[] = {"", "Wheel Up", "Wheel Down", "Middle Button", "Mouse 4", "Mouse 5", "Mouse 6",
	                                     "Mouse 7", "Mouse 8", "Mouse 9", "Mouse 10", "Mouse 11"};
	std::string out;
	if (key & 0x20000) out += "Ctrl+";
	if (key & 0x40000) out += "Alt+";
	if (key & 0x10000) out += "Shift+";
	const int b = key & 0xFFFF;
	if (mouse > 0 && mouse < 12) return out + kMouse[mouse];
	if (!b) return {};
	char buf[16];
	switch (b) {
		case 8: return out + "Backspace";
		case 9: return out + "Tab";
		case 13: return out + "Enter";
		case 0x13: return out + "Pause";
		case 0x1b: return out + "Esc";
		case 0x20: return out + "Space";
		case 0x21: return out + "Page Up";
		case 0x22: return out + "Page Down";
		case 0x23: return out + "End";
		case 0x24: return out + "Home";
		case 0x25: return out + "Left";
		case 0x26: return out + "Up";
		case 0x27: return out + "Right";
		case 0x28: return out + "Down";
		case 0x2d: return out + "Insert";
		case 0x2e: return out + "Delete";
		case 0x6a: return out + "Num *";
		case 0x6b: return out + "Num +";
		case 0x6d: return out + "Num -";
		case 0x6e: return out + "Num .";
		case 0x6f: return out + "Num /";
		case 0xba: return out + ";";
		case 0xbb: return out + "=";
		case 0xbc: return out + ",";
		case 0xbd: return out + "-";
		case 0xbe: return out + ".";
		case 0xbf: return out + "/";
		case 0xc0: return out + "`";
		case 0xdb: return out + "[";
		case 0xdc: return out + "\\";
		case 0xdd: return out + "]";
		case 0xde: return out + "'";
		default: break;
	}
	if ((b >= 0x30 && b <= 0x39) || (b >= 0x41 && b <= 0x5a)) return out + char(b);
	if (b >= 0x60 && b <= 0x69) {
		std::snprintf(buf, sizeof buf, "Num %d", b - 0x60);
		return out + buf;
	}
	if (b >= 0x70 && b <= 0x87) {
		std::snprintf(buf, sizeof buf, "F%d", b - 0x6f);
		return out + buf;
	}
	std::snprintf(buf, sizeof buf, "#%02X", b);
	return out + buf;
}

std::string hotkey_for(int option, int param) {
	for (const Entry& e : active()) {
		if (e.option != option || e.mode != 0 || (param >= 0 && e.param != param)) continue;
		const std::string s = key_name(e.key, e.mouse);
		if (!s.empty()) return s;
	}
	return {};
}

// The KeyMap key word of an event: Windows VK | 0x10000 Shift | 0x20000 Ctrl | 0x40000 Alt. Letters come from the
// character (layout-aware, as VkKeyScan); the rest from the key position (US layout, as the original's VK_OEM_*).
int32_t word(const KeyEvent& e) {
	int vk = -1;
	const uint32_t ch = e.ch;
	if (ch >= 'a' && ch <= 'z') vk = int(ch - 32);
	else {
		switch (e.keyCode) {
			case 18: vk = '1'; break; case 19: vk = '2'; break; case 20: vk = '3'; break; case 21: vk = '4'; break;
			case 23: vk = '5'; break; case 22: vk = '6'; break; case 26: vk = '7'; break; case 28: vk = '8'; break;
			case 25: vk = '9'; break; case 29: vk = '0'; break;
			case 24: vk = 0xbb; break; case 27: vk = 0xbd; break; case 30: vk = 0xdd; break; case 33: vk = 0xdb; break;
			case 39: vk = 0xde; break; case 41: vk = 0xba; break; case 42: vk = 0xdc; break; case 43: vk = 0xbc; break;
			case 44: vk = 0xbf; break; case 47: vk = 0xbe; break; case 50: vk = 0xc0; break;
			case 36: case 76: vk = 0x0d; break; case 48: vk = 0x09; break; case 49: vk = 0x20; break;
			case 51: vk = 0x08; break; case 53: vk = 0x1b; break; case 117: vk = 0x2e; break; case 114: vk = 0x2d; break;
			case 115: vk = 0x24; break; case 119: vk = 0x23; break; case 116: vk = 0x21; break; case 121: vk = 0x22; break;
			case 123: vk = 0x25; break; case 124: vk = 0x27; break; case 125: vk = 0x28; break; case 126: vk = 0x26; break;
			case 69: vk = 0x6b; break; case 78: vk = 0x6d; break; case 67: vk = 0x6a; break; case 75: vk = 0x6f; break;
			case 65: vk = 0x6e; break;
			case 82: vk = 0x60; break; case 83: vk = 0x61; break; case 84: vk = 0x62; break; case 85: vk = 0x63; break;
			case 86: vk = 0x64; break; case 87: vk = 0x65; break; case 88: vk = 0x66; break; case 89: vk = 0x67; break;
			case 91: vk = 0x68; break; case 92: vk = 0x69; break;
			case 122: vk = 0x70; break; case 120: vk = 0x71; break; case 99: vk = 0x72; break; case 118: vk = 0x73; break;
			case 96: vk = 0x74; break; case 97: vk = 0x75; break; case 98: vk = 0x76; break; case 100: vk = 0x77; break;
			case 101: vk = 0x78; break; case 109: vk = 0x79; break; case 103: vk = 0x7a; break; case 111: vk = 0x7b; break;
			default: break;
		}
	}
	if (vk < 0) return -1;
	const uint32_t m = e.modifierFlags;
	int32_t w = vk;
	if (m & NSEventModifierFlagShift) w |= 0x10000;
	if (m & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) w |= 0x20000;
	if (m & NSEventModifierFlagOption) w |= 0x40000;
	return w;
}


}  // namespace keymap
