// SDL key events in the shared KeyEvent shape (apps/shared/platform.hpp).
#pragma once

#include <SDL.h>

#include "platform.hpp"

KeyEvent key_event(const SDL_KeyboardEvent& e);
uint32_t current_mods();  // NSEventModifierFlags of the current keyboard state
