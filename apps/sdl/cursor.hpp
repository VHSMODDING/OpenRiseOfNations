// The game's cursors (Data/cursors.xml rows cut from their TGA sheets) as SDL colour cursors.
#pragma once

#include <SDL.h>

#include "assets/files.hpp"

// The game's cursor `cid` (the system arrow when missing). Cached by the caller.
SDL_Cursor* ron_game_cursor(const ron::GameFiles& files, int cid);
