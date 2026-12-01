#include "cursor.hpp"

#include <cstring>
#include <string>
#include <vector>

#include "assets/cursors.hpp"
#include "assets/tga.hpp"

SDL_Cursor* ron_game_cursor(const ron::GameFiles& files, int cid) {
	static std::vector<ron::CursorRow> rows;
	static std::string rows_root;
	if (rows_root != files.root()) rows = ron::load_cursors(files), rows_root = files.root();
	if (cid < 0 || size_t(cid) >= rows.size()) return SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
	const ron::CursorRow& r = rows[size_t(cid)];
	try {
		const ron::Image img = ron::parse_tga(ron::read_file(files.resolve(r.file)));
		SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, r.xs, r.ys, 32, SDL_PIXELFORMAT_RGBA32);
		if (!s) return SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
		for (int y = 0; y < r.ys; y++) {
			for (int x = 0; x < r.xs; x++) {
				const int sx = r.x + x, sy = r.y + y;
				uint8_t* d = static_cast<uint8_t*>(s->pixels) + y * s->pitch + x * 4;
				if (sx < img.width && sy < img.height) std::memcpy(d, &img.rgba[size_t(sy * img.width + sx) * 4], 4);
				else std::memset(d, 0, 4);
			}
		}
		SDL_Cursor* c = SDL_CreateColorCursor(s, r.hot_x, r.hot_y);
		SDL_FreeSurface(s);
		return c ? c : SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
	} catch (const std::exception&) {
		return SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
	}
}
