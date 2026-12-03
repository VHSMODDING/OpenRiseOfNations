// OpenRiseOfNations, SDL2 + OpenGL shell (Windows, Linux, and macOS for testing): one SDL window with an OpenGL 3.3
// context. Everything else (options, menus, games, LAN) is the shared application (apps/shared/app.hpp); this file only
// opens the window, turns SDL events into App input calls and swaps the frames.
//
// Usage: see apps/shared/app.hpp.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>

#include "app.hpp"
#include "cursor.hpp"
#include "gl.hpp"
#include "sdl_keys.hpp"

namespace {

class SdlShell : public Shell {
public:
	SDL_Window* window = nullptr;
	App* app = nullptr;
	std::unique_ptr<ron::GameFiles> files;  // for the game's cursors

	// ---- Host
	void set_title(const std::string& t) override { SDL_SetWindowTitle(window, t.c_str()); }
	Sz drawable_size() override {
		int w = 1, h = 1;
		SDL_GL_GetDrawableSize(window, &w, &h);
		return Sz(w, h);
	}
	bool focused_mouse(Pt& mouse, Sz& win) override {
		if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) || SDL_GetMouseFocus() != window) return false;
		int mx = 0, my = 0, ww = 1, wh = 1;
		SDL_GetMouseState(&mx, &my);
		SDL_GetWindowSize(window, &ww, &wh);
		mouse = Pt(mx, my), win = Sz(ww, wh);
		return true;
	}
	void* game_cursor(int cid) override {
		auto it = cursors_.find(cid);
		if (it != cursors_.end()) return it->second;
		if (!files || files->root() != app->dir()) files = std::make_unique<ron::GameFiles>(app->dir());
		return cursors_[cid] = ron_game_cursor(*files, cid);
	}
	void text_input(bool on) override {
		if (on) SDL_StartTextInput();
		else SDL_StopTextInput();
	}
	std::vector<std::pair<int, int>> display_modes() override {
		std::vector<std::pair<int, int>> out;
		const int d = std::max(0, SDL_GetWindowDisplayIndex(window));
		for (int i = 0; i < SDL_GetNumDisplayModes(d); i++) {
			SDL_DisplayMode m;
			if (SDL_GetDisplayMode(d, i, &m) == 0 && m.w >= 800 && m.h >= 600) out.push_back({m.w, m.h});
		}
		std::sort(out.begin(), out.end(), [](auto a, auto b) { return a.first != b.first ? a.first > b.first : a.second > b.second; });
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out;
	}
	bool fullscreen() override { return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0; }
	void set_fullscreen(bool on) override { SDL_SetWindowFullscreen(window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
	std::string system_language() override {
#if SDL_VERSION_ATLEAST(2, 0, 14)
		std::string out;
		if (SDL_Locale* l = SDL_GetPreferredLocales()) {
			if (l[0].language) out = l[0].language;
			SDL_free(l);
		}
		return out;
#else
		return {};
#endif
	}

	// ---- Shell
	void* native_window() override { return window; }
	Sz window_size() override {
		int w = 1, h = 1;
		SDL_GetWindowSize(window, &w, &h);
		return Sz(w, h);
	}
	bool begin_frame() override { return true; }
	void end_frame() override { SDL_GL_SwapWindow(window); }
	void set_cursor(void* c) override {
		if (c && SDL_GetCursor() != c) SDL_SetCursor(static_cast<SDL_Cursor*>(c));
	}
	bool pump_events() override {
		SDL_Event e;
		while (SDL_PollEvent(&e)) handle(e);
		return !app->quitting();
	}

	void handle(const SDL_Event& e) {
		switch (e.type) {
			case SDL_QUIT: app->request_quit(); break;
			case SDL_WINDOWEVENT:
				if (e.window.event == SDL_WINDOWEVENT_ENTER) app->mouse_inside(true);
				if (e.window.event == SDL_WINDOWEVENT_LEAVE) app->mouse_inside(false);
				break;
			case SDL_TEXTINPUT: app->text(e.text.text); break;
			case SDL_KEYDOWN:
			case SDL_KEYUP: app->key(key_event(e.key)); break;
			case SDL_MOUSEMOTION:
				app->mouse_moved(Pt(e.motion.x, e.motion.y), e.motion.state & SDL_BUTTON_LMASK, e.motion.state & SDL_BUTTON_RMASK,
				                 Pt(e.motion.xrel, e.motion.yrel));
				break;
			case SDL_MOUSEBUTTONDOWN:
				if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT)
					app->mouse_down(Pt(e.button.x, e.button.y), e.button.button == SDL_BUTTON_RIGHT, current_mods(), e.button.clicks);
				break;
			case SDL_MOUSEBUTTONUP:
				if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT)
					app->mouse_up(Pt(e.button.x, e.button.y), e.button.button == SDL_BUTTON_RIGHT, current_mods());
				break;
			case SDL_MOUSEWHEEL: {
				int mx = 0, my = 0;
				SDL_GetMouseState(&mx, &my);
				const float dy = e.wheel.preciseY != 0 ? e.wheel.preciseY : float(e.wheel.y);
				// wheels and trackpads both zoom (SDL does not tell them apart reliably)
				app->scroll(Pt(mx, my), e.wheel.preciseX, dy, false);
				break;
			}
			case SDL_MULTIGESTURE:
				if (std::fabs(e.mgesture.dDist) > 0.002f) {
					int mx = 0, my = 0;
					SDL_GetMouseState(&mx, &my);
					app->magnify(Pt(mx, my), e.mgesture.dDist * 4);
				}
				break;
			default: break;
		}
	}

private:
	std::map<int, void*> cursors_;
};

}  // namespace

int main(int argc, char** argv) {
	AppOptions opts;
	if (const int r = parse_app_options(argc, argv, opts); r >= 0) return r;
	const bool headless = !opts.snapshot.empty();
	if (!headless && opts.w == 1600 && opts.h == 1000) opts.w = 1280, opts.h = 800;

	SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
	SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
		std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
		return 1;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);  // the scene has its own depth target; overlays draw without one
	SDL_Window* window = SDL_CreateWindow("OpenRiseOfNations", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, opts.w, opts.h,
	                                      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
	                                          (headless ? SDL_WINDOW_HIDDEN : 0));
	if (!window) {
		std::fprintf(stderr, "window: %s\n", SDL_GetError());
		return 1;
	}
	SDL_GLContext ctx = SDL_GL_CreateContext(window);
	if (!ctx) {
		const std::string msg = std::string("OpenGL 3.3 is required: ") + SDL_GetError();
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenRiseOfNations", msg.c_str(), window);
		return 1;
	}
	const char* missing = nullptr;
	if (!ron::gfx::gl_load(&missing)) {
		const std::string msg = std::string("Your graphics driver lacks OpenGL 3.3 (missing ") + (missing ? missing : "?") + ").";
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenRiseOfNations", msg.c_str(), window);
		return 1;
	}
	SDL_GL_SetSwapInterval(1);
	std::printf("OpenGL %s (%s)\n", reinterpret_cast<const char*>(glGetString(GL_VERSION)),
	            reinterpret_cast<const char*>(glGetString(GL_RENDERER)));

	SdlShell shell;
	shell.window = window;
	App app(&shell);
	shell.app = &app;
	int code = 0;
	if (app.resolve_game_dir(opts)) {
		code = app.start(opts);
		if (code < 0) {
			code = 0;
			while (!app.quitting()) {
				shell.pump_events();
				app.frame();
			}
		}
	}
	app.shutdown();
	SDL_GL_DeleteContext(ctx);
	SDL_DestroyWindow(window);
	SDL_Quit();
	return code;
}
