// OpenGL 3.3 implementation of the game's render-state draw path (the port of platform/metal/renderer.*): StateCache
// turns a ron::RenderState into a GLSL program (one combiner permutation per state, as the original compiles one HLSL
// permutation), depth / blend / cull state and samplers; PostProcess tonemaps the HDR scene target to the display.
//
// Encoder mirrors the slice of MTLRenderCommandEncoder the front end uses (bind a state, set vertices, uniforms and
// textures, draw), so the Metal call sites port one for one.
//
// Conventions kept from the Metal path: projection matrices map depth to [0, 1] (the vertex shader converts to GL's
// [-1, 1]); texture row 0 is v = 0.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gl.hpp"
#include "vecmath.hpp"

#include "assets/tga.hpp"
#include "render/lighting.hpp"
#include "render/png.hpp"
#include "render/renderstate.hpp"
#include "render/vertex.hpp"

namespace ron::gfx {

struct Texture {
	GLuint id = 0;
	int w = 0, h = 0;
	bool mips = false;
	Texture() = default;
	Texture(const Texture&) = delete;
	Texture& operator=(const Texture&) = delete;
	~Texture();
};
using TexRef = std::shared_ptr<Texture>;

// RGBA8 upload; `mips` builds the chain.
TexRef make_texture(const Image& img, bool mips = true);
TexRef make_rgba(int w, int h, const uint8_t* rgba, bool mips = false);
// Empty texture of a given internal format (render targets).
TexRef make_target(int w, int h, GLenum internal, GLenum format, GLenum type, bool mips = false);
void update_texture(const TexRef& t, int x, int y, int w, int h, const uint8_t* rgba);

struct Buffer {
	GLuint id = 0;
	size_t size = 0;
	// A CPU copy for buffers the code rewrites in place (Metal shared storage): contents() marks it dirty and the next
	// draw from it uploads it.
	std::vector<uint8_t> shadow;
	bool dirty = false;
	void* contents() {
		dirty = true;
		return shadow.data();
	}
	void sync();
	Buffer() = default;
	Buffer(const Buffer&) = delete;
	Buffer& operator=(const Buffer&) = delete;
	~Buffer();
};
using BufRef = std::shared_ptr<Buffer>;
BufRef make_buffer(const void* data, size_t bytes);

struct SceneUniforms {
	simd_float4x4 view;
	simd_float4x4 proj;
	simd_float4 light_dir;
	simd_float4 light_diffuse;
	simd_float4 ambient_light;
};

struct DrawUniforms {
	simd_float4x4 world;
	simd_float4 tfactor;
	simd_float4 diffuse;
	simd_float4 specular;
	simd_float4 mat_ambient;
	simd_float4 mat_diffuse;
	float alpha_ref;
	float depth_bias;
	float tl_alpha;
	float pad;
};

struct ToneMapParams {
	simd_float4 tint;
	float exposure;
	float white_point;
	float threshold;
	float min_luminance;
	float saturation;
	float strength;
	float tightness;
	float pad;
};

simd_float4 unpack_abgr(uint32_t c);
DrawUniforms draw_uniforms(const RenderState& rs, simd_float4x4 world);

// Primitive and index types for Encoder::draw / draw_indexed (same names in the Metal backend).
constexpr GLenum kTriangles = GL_TRIANGLES, kLines = GL_LINES, kLineStrip = GL_LINE_STRIP, kTriangleStrip = GL_TRIANGLE_STRIP;
constexpr GLenum kIndexU16 = GL_UNSIGNED_SHORT, kIndexU32 = GL_UNSIGNED_INT;

// Where a frame ends up: a framebuffer (0 = the window).
struct Output {
	GLuint fbo = 0;
};
inline Output window_output() { return Output{0}; }
// Binds `out` for the post-tonemap overlays (keeps its contents).
void begin_overlay(const Output& out, int w, int h);
// Binds `out` and clears it to the colour (no depth): screens drawn without the 3D scene (menus).
void begin_clear(const Output& out, int w, int h, float r, float g, float b, float a);

// Posed: ron::PosedVertex (32 bytes). Colored: ron::ColorVertex (36 bytes). Colored2: ron::ColorVertex2 (44 bytes).
enum class VertexKind { Posed, Colored, Colored2 };

class StateCache;

// One render pass worth of draw calls (the MTLRenderCommandEncoder subset).
class Encoder {
public:
	explicit Encoder(StateCache* states) : states_(states) {}
	void bind(const RenderState& rs, VertexKind kind = VertexKind::Posed, bool no_hdr = false, bool flip_cull = false);
	void scene(const SceneUniforms& s);
	void draw_uniforms(const DrawUniforms& d);
	void texture(int slot, const TexRef& t);
	void vertex_buffer(const BufRef& b, size_t offset = 0);
	void vertex_bytes(const void* data, size_t bytes);
	void draw(GLenum prim, int start, int count);
	void draw_indexed(GLenum prim, int count, const BufRef& indices, size_t index_offset_bytes = 0, GLenum type = GL_UNSIGNED_SHORT);
	void draw_indexed(GLenum prim, int count, const uint16_t* indices);
	void no_cull();
	StateCache* states() const { return states_; }

private:
	StateCache* states_;
	BufRef vb_;
	size_t vb_offset_ = 0;
	const void* bytes_ = nullptr;
	size_t bytes_len_ = 0;
	VertexKind kind_ = VertexKind::Posed;
};

class StateCache {
public:
	bool init(std::string& error);
	// Program, depth, cull, blend and samplers for `rs`.
	void bind(const RenderState& rs, VertexKind kind, bool no_hdr = false, bool flip_cull = false);
	void set_scene(const SceneUniforms& s);
	void set_draw(const DrawUniforms& d);
	void set_texture(int slot, const TexRef& t);
	// Streams vertices (owned by the caller for the call) and binds the attribute layout of `kind`.
	void use_vertices(const void* data, size_t bytes, VertexKind kind);
	void use_buffer(const BufRef& b, size_t offset, VertexKind kind);
	GLuint white() const { return white_ ? white_->id : 0; }

private:
	struct Program {
		GLuint id = 0;
		GLint u_view = -1, u_proj = -1, u_light_dir = -1, u_light_diffuse = -1, u_ambient = -1;
		GLint u_world = -1, u_tfactor = -1, u_diffuse = -1, u_specular = -1, u_mat_ambient = -1, u_mat_diffuse = -1;
		GLint u_alpha_ref = -1, u_depth_bias = -1, u_tl_alpha = -1;
	};
	Program* program(const RenderState& rs, VertexKind kind, bool no_hdr);
	GLuint sampler(TexAddress u, TexAddress v, bool point);
	void upload_scene();
	void upload_draw();
	void layout(VertexKind kind, size_t base);

	std::map<std::string, Program> programs_;
	std::map<uint32_t, GLuint> samplers_;
	Program* cur_ = nullptr;
	SceneUniforms scene_{};
	DrawUniforms draw_{};
	bool scene_dirty_ = true;
	GLuint vao_ = 0, stream_ = 0;
	size_t stream_cap_ = 0;
	TexRef white_;
	TexRef bound_[2];
};

// HDR scene target -> display (docs/lighting-spec.md section 8).
class PostProcess {
public:
	bool init(std::string& error);
	// Draws into `output_fbo` (0 = the window) of size w x h.
	void encode(GLuint hdr_tex, int w, int h, const Output& out, const ToneMapParams& params, bool bloom);

private:
	void ensure(int w, int h);
	GLuint luminance_ = 0, tonemap_ = 0, blur_ = 0, blend_ = 0, copy_ = 0;
	GLuint vao_ = 0, fbo_ = 0, sampler_ = 0;
	TexRef lum_, toned_, bright_, ping_;
	int w_ = 0, h_ = 0;
};

ToneMapParams tonemap_params(const ToneMapSettings& s);

// The HDR scene colour target and depth buffer, recreated when the size changes.
class SceneTargets {
public:
	void ensure(int w, int h);
	// Binds the scene framebuffer, clears colour to `clear` and depth to 1.
	void begin_scene(float r, float g, float b, float a);
	GLuint hdr() const { return hdr_ ? hdr_->id : 0; }
	int width() const { return w_; }
	int height() const { return h_; }

private:
	TexRef hdr_;
	GLuint depth_ = 0, fbo_ = 0;
	int w_ = 0, h_ = 0;
};

// An offscreen colour (+ optional depth) target. Images rendered into it for sampling as textures must flip their
// projection's y (GL targets have row 0 at the bottom; the Metal code assumed the top).
class RenderTarget {
public:
	void ensure(int w, int h, bool depth = false);
	void begin(float r, float g, float b, float a);  // bind, viewport, clear
	Output output() const { return Output{fbo_}; }
	const TexRef& color() const { return color_; }
	int width() const { return w_; }
	int height() const { return h_; }
	// RGBA8 pixels, top row first.
	std::vector<uint8_t> read() const;

private:
	TexRef color_;
	GLuint depth_ = 0, fbo_ = 0;
	int w_ = 0, h_ = 0;
	GLenum internal_ = 0;
	bool has_depth_ = false;
};
// Rendering into a RenderTarget for sampling: GL keeps row 0 at the bottom, so such projections flip y.
constexpr bool kTargetFlipY = true;

// Compiles a program from GLSL 330 sources (attribute and output names bound before linking).
GLuint make_program(const std::string& vs, const std::string& fs, std::string& error,
                    const std::vector<std::pair<int, const char*>>& attribs = {},
                    const std::vector<std::pair<int, const char*>>& outputs = {{0, "out_color"}});

// PNG writer (engine/render/png).
using ::ron::write_png_rgba;

}  // namespace ron::gfx
