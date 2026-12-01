#include "gl.hpp"

#include <SDL.h>

#ifndef RON_GL_DIRECT
#define RON_GL_DEFINE(type, name) type ron_##name = nullptr;
RON_GL_FUNCS(RON_GL_DEFINE)
#undef RON_GL_DEFINE
#endif

namespace ron::gfx {

bool gl_load(const char** missing) {
#ifndef RON_GL_DIRECT
#define RON_GL_LOAD(type, name)                                                     \
	ron_##name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name));              \
	if (!ron_##name) {                                                              \
		if (missing) *missing = #name;                                              \
		return false;                                                               \
	}
	RON_GL_FUNCS(RON_GL_LOAD)
#undef RON_GL_LOAD
#endif
	(void)missing;
	return true;
}

}  // namespace ron::gfx
