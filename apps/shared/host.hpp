// The window services the shell (apps/sdl: SDL2 + OpenGL, apps/map-mac: AppKit + Metal) gives the shared game and menu
// code, so that code never names a windowing API.
#pragma once

#include <string>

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
};
