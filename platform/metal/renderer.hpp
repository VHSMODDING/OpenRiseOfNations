// Metal implementation of the game's render-state draw path (Objective-C++). It exposes the same C++ API as
// platform/gl/renderer.hpp (namespace ron::gfx: TexRef, BufRef, Encoder, StateCache, PostProcess, SceneTargets,
// RenderTarget, Output), so the shared front end (apps/shared) compiles against either backend unchanged.
//
// StateCache turns a ron::RenderState into pipeline, depth-stencil, sampler and raster state, specialising one
// combiner shader per state (pipelines are keyed by the current pass's pixel formats too); PostProcess tonemaps the HDR
// scene target to the display. See docs/renderstates.md.
//
// Frames: the Mac shell calls metal_begin_frame(drawable texture) and metal_end_frame(drawable). Between them, passes
// are opened by SceneTargets::begin_scene, RenderTarget::begin, PostProcess::encode and begin_overlay; an Encoder draws
// into the pass open at the time. Work outside a frame (snapshots, the minimap) gets its own command buffer, committed
// by RenderTarget::read / metal_flush.
#pragma once

#import <Metal/Metal.h>
#include <simd/simd.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "assets/tga.hpp"
#include "render/lighting.hpp"
#include "render/png.hpp"
#include "render/renderstate.hpp"
#include "render/vertex.hpp"

namespace ron::gfx {

// ---- the Metal context (set up by the Mac shell)
void metal_init(id<MTLDevice> device, id<MTLCommandQueue> queue);
id<MTLDevice> metal_device();
id<MTLCommandQueue> metal_queue();
// Starts a frame drawing into `drawable` (window_output() until metal_end_frame).
void metal_begin_frame(id<MTLTexture> drawable);
// Ends the open pass, presents `drawable` (may be nil) and commits.
void metal_end_frame(id<MTLDrawable> drawable);
// Ends the open pass and commits the pending command buffer, waiting for it when `wait`.
void metal_flush(bool wait);
// The pass open now (nil when none) and the command buffer being recorded (created on demand).
id<MTLRenderCommandEncoder> metal_encoder();
id<MTLCommandBuffer> metal_command_buffer();
// Ends the open pass (if any) and opens one with `rp` (formats recorded for pipeline lookups).
id<MTLRenderCommandEncoder> metal_begin_pass(MTLRenderPassDescriptor* rp);
void metal_end_pass();

// Pixel formats: the window and offscreen colour targets are BGRA8; the HDR scene RGBA16F with Depth32F.
constexpr MTLPixelFormat kOutputFormat = MTLPixelFormatBGRA8Unorm;

// ---- resources
struct Texture {
	id<MTLTexture> tex = nil;
	int w = 0, h = 0;
	bool mips = false;
};
using TexRef = std::shared_ptr<Texture>;

TexRef make_texture(const Image& img, bool mips = true);
TexRef make_rgba(int w, int h, const uint8_t* rgba, bool mips = false);
void update_texture(const TexRef& t, int x, int y, int w, int h, const uint8_t* rgba);
TexRef wrap_texture(id<MTLTexture> t);

struct Buffer {
	id<MTLBuffer> buf = nil;
	size_t size = 0;
	void* contents() { return buf.contents; }  // shared storage: writes are seen by the next draw
	void sync() {}
};
using BufRef = std::shared_ptr<Buffer>;
BufRef make_buffer(const void* data, size_t bytes);

// Primitive and index types for Encoder::draw / draw_indexed (the GL backend uses the GLenum values).
constexpr uint32_t kTriangles = 4, kLines = 1, kLineStrip = 3, kTriangleStrip = 5;
constexpr uint32_t kIndexU16 = 0x1403, kIndexU32 = 0x1405;

// Must match SceneUniforms / DrawUniforms / ToneMap in combiner_shader.inc.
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

// 0xAABBGGRR (the game's tfactor layout) to a float colour.
simd_float4 unpack_abgr(uint32_t c);
// Uniforms with the state's own constants filled in (tfactor, alpha ref, depth bias) and neutral materials.
DrawUniforms draw_uniforms(const RenderState& rs, simd_float4x4 world);

// Posed: ron::PosedVertex (32 bytes). Colored: ron::ColorVertex (36 bytes). Colored2: ron::ColorVertex2 (44 bytes).
enum class VertexKind { Posed, Colored, Colored2 };

class StateCache;

// Draw calls into the pass open when it is used (buffers: vertices 0, DrawUniforms 1, SceneUniforms 2; textures and
// samplers 0 and 1).
class Encoder {
public:
	explicit Encoder(StateCache* states) : states_(states) {}
	void bind(const RenderState& rs, VertexKind kind = VertexKind::Posed, bool no_hdr = false, bool flip_cull = false);
	void scene(const SceneUniforms& s);
	void draw_uniforms(const DrawUniforms& d);
	void texture(int slot, const TexRef& t);
	void vertex_buffer(const BufRef& b, size_t offset = 0);
	void vertex_bytes(const void* data, size_t bytes);
	void draw(uint32_t prim, int start, int count);
	void draw_indexed(uint32_t prim, int count, const BufRef& indices, size_t index_offset_bytes = 0,
	                  uint32_t type = kIndexU16);
	void draw_indexed(uint32_t prim, int count, const uint16_t* indices);
	void no_cull();
	StateCache* states() const { return states_; }

private:
	StateCache* states_;
};

class StateCache {
public:
	bool init(std::string& error);
	// Pipeline (for the open pass's formats), depth, cull, fill and samplers for `rs`.
	void bind(id<MTLRenderCommandEncoder> enc, const RenderState& rs, VertexKind kind, bool no_hdr = false,
	          bool flip_cull = false);
	id<MTLLibrary> library() const { return library_; }
	const TexRef& white() const { return white_; }

private:
	id<MTLRenderPipelineState> pipeline(const RenderState& rs, VertexKind kind, bool no_hdr);
	id<MTLDepthStencilState> depth_state(const RenderState& rs);
	id<MTLSamplerState> sampler(TexAddress u, TexAddress v, bool point);

	id<MTLLibrary> library_ = nil;
	std::map<std::string, id<MTLRenderPipelineState>> pipelines_;
	std::map<uint32_t, id<MTLDepthStencilState>> depth_states_;
	std::map<uint32_t, id<MTLSamplerState>> samplers_;
	TexRef white_;
};

// Where a frame ends up: the window's drawable or an offscreen target.
struct Output {
	id<MTLTexture> tex = nil;
};
Output window_output();
// Opens the post-tonemap overlay pass over `out` (keeps its contents, no depth).
void begin_overlay(const Output& out, int w, int h);
// Opens a pass over `out` that clears it to the colour (no depth): screens drawn without the 3D scene (menus).
void begin_clear(const Output& out, int w, int h, float r, float g, float b, float a);

// HDR scene target -> display: the original post chain (docs/lighting-spec.md section 8).
class PostProcess {
public:
	bool init(std::string& error);
	void encode(id<MTLTexture> hdr, int w, int h, const Output& out, const ToneMapParams& params, bool bloom);

private:
	void ensure(NSUInteger w, NSUInteger h);
	id<MTLRenderPipelineState> make(NSString* frag, std::initializer_list<MTLPixelFormat> formats);
	id<MTLLibrary> library_ = nil;
	id<MTLRenderPipelineState> luminance_, tonemap_, blur_;
	std::map<int, id<MTLRenderPipelineState>> blend_, copy_;  // by output pixel format
	id<MTLTexture> lum_, toned_, bright_, ping_;
};

ToneMapParams tonemap_params(const ToneMapSettings& s);

// The HDR scene colour target and depth buffer, recreated when the size changes.
class SceneTargets {
public:
	void ensure(int w, int h);
	// Opens the scene pass: colour cleared to the colour, depth to 1.
	void begin_scene(float r, float g, float b, float a);
	id<MTLTexture> hdr() const { return hdr_; }
	int width() const { return w_; }
	int height() const { return h_; }

private:
	id<MTLTexture> hdr_ = nil, depth_ = nil;
	int w_ = 0, h_ = 0;
};

// An offscreen BGRA8 colour (+ optional depth) target, CPU-readable.
class RenderTarget {
public:
	void ensure(int w, int h, bool depth = false);
	void begin(float r, float g, float b, float a);  // opens a pass that clears it
	Output output() const { return Output{color_ ? color_->tex : nil}; }
	const TexRef& color() const { return color_; }
	int width() const { return w_; }
	int height() const { return h_; }
	// Finishes the pending GPU work and returns RGBA8 pixels, top row first.
	std::vector<uint8_t> read() const;

private:
	TexRef color_;
	id<MTLTexture> depth_ = nil;
	int w_ = 0, h_ = 0;
	bool has_depth_ = false;
};
// Rendering into a RenderTarget for sampling: Metal keeps row 0 at the top (the GL backend needs a y flip).
constexpr bool kTargetFlipY = false;

using ::ron::write_png_rgba;  // engine/render/png

}  // namespace ron::gfx
