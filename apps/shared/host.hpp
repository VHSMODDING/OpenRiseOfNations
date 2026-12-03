// The window services the shell (apps/sdl: SDL2 + OpenGL, apps/map-mac: AppKit + Metal) gives the shared game and menu
// code, so that code never names a windowing API.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "platform.hpp"

struct Host {
	virtual ~Host() = default;
	virtual void set_title(const std::string& title) = 0;
	// The drawable size in pixels.
	virtual Sz drawable_size() = 0;
	// When the window has keyboard focus and the mouse is over it: the mouse in window points and the window size in
	// points. False otherwise.
	virtual bool focused_mouse(Pt& mouse, Sz& window) = 0;
	// The game's cursor `cid` (Data/cursors.xml) as a platform cursor handle, cached by the host.
	virtual void* game_cursor(int cid) = 0;
	// Text entry (dialog input fields) on / off: the shell delivers typed text while it is on.
	virtual void text_input(bool on) = 0;
	// The screen's native modes in pixels (largest first, no duplicates): the Resolution choices of the options.
	virtual std::vector<std::pair<int, int>> display_modes() { return {}; }
	// Full screen (the window covers the screen at its native resolution) or a window.
	virtual bool fullscreen() { return false; }
	virtual void set_fullscreen(bool on) { (void)on; }
	// The language of the system ("fr", "de", ...; "" when unknown): the default language.
	virtual std::string system_language() { return {}; }
};
