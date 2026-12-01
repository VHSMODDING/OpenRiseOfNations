// The main menu's screen-space logo quads (TopMenu::draw_logo): the bump-mapped EE logo lit toward the mouse, or the
// project's premultiplied menu logo with its drop shadow. Implemented by each backend (platform/gl/logo_quad.cpp,
// platform/metal/logo_quad.mm); drawn into the open pass / bound framebuffer.
#pragma once

#include <memory>
#include <string>

#include "renderer.hpp"

namespace ron::gfx {

enum class LogoShader {
	Bump,   // t0 diffuse, t1 normal map; light = xyz toward the light, w = normal y flip
	Image,  // t0 premultiplied image; light.x 0 = shadow (alpha of mip light.y at 60 %), 1 = the image
};

class LogoQuad {
public:
	bool init(LogoShader shader, std::string& error);
	bool ready() const { return be_ != nullptr; }
	// rect x, y, w, h and view w, h in UI pixels.
	void draw(const float rect[4], const float view[4], const float light[4], const TexRef& t0, const TexRef& t1,
	          bool premultiplied);

private:
	std::shared_ptr<void> be_;
	LogoShader shader_ = LogoShader::Bump;
};

}  // namespace ron::gfx
