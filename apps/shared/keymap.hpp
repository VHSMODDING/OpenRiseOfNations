// The hotkey table in use: KeyMap's defaults (keymap_table.hpp, re/tools/keymap.mjs) with the player's rebinds from
// Options > Hotkeys (OptionsWinHotkeys; prefs "Hotkey.<NAME>" = the key word in hex, "0" = no key). Dependent entries
// (Ctrl+N / Shift+N beside N) keep their modifiers and follow the key of the entry they depend on.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "keymap_table.hpp"
#include "platform.hpp"

namespace keymap {
const std::vector<Entry>& active();
void reload();  // after the options change the bindings
// The parent (non-dependent) entry index of `i` in kDefaults, or i itself.
int parent_of(int i);
// "Ctrl+Shift+A", "F10", "Middle"... (KeyMap::get_hotkey_string); "" when unbound.
std::string key_name(int32_t word, int mouse = 0);
// The key word of a key event (Windows VK | 0x10000 Shift | 0x20000 Ctrl | 0x40000 Alt), -1 when not a mapped key.
int32_t word(const KeyEvent& e);
// The first key of the entry that runs `option` (with `param`, or any when -1), for tooltips; "" when none.
std::string hotkey_for(int option, int param = -1);
constexpr int kNumGroups = 23;
}  // namespace keymap
