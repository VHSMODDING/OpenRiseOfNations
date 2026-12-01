#include "renderer.hpp"


#include <algorithm>
#include <cstdio>
#include <utility>

namespace ron::gfx {

namespace {

const char* kShaderSource =
#include "combiner_shader.inc"
	;

MTLBlendFactor blend_factor(BlendMode m) {
	switch (m) {
		case BlendMode::Zero: return MTLBlendFactorZero;
		case BlendMode::One: return MTLBlendFactorOne;
		case BlendMode::SrcColor: return MTLBlendFactorSourceColor;
		case BlendMode::InvSrcColor: return MTLBlendFactorOneMinusSourceColor;
		case BlendMode::SrcAlpha: return MTLBlendFactorSourceAlpha;
		case BlendMode::InvSrcAlpha: return MTLBlendFactorOneMinusSourceAlpha;
		case BlendMode::DestAlpha: return MTLBlendFactorDestinationAlpha;
		case BlendMode::InvDestAlpha: return MTLBlendFactorOneMinusDestinationAlpha;
		case BlendMode::DestColor: return MTLBlendFactorDestinationColor;
		case BlendMode::InvDestColor: return MTLBlendFactorOneMinusDestinationColor;
		case BlendMode::SrcAlphaSat: return MTLBlendFactorSourceAlphaSaturated;
		default: return MTLBlendFactorOne;
	}
}

MTLCompareFunction compare(CompareFunc f) {
	static const MTLCompareFunction table[] = {MTLCompareFunctionNever,   MTLCompareFunctionLess,
	                                           MTLCompareFunctionEqual,   MTLCompareFunctionLessEqual,
	                                           MTLCompareFunctionGreater, MTLCompareFunctionNotEqual,
	                                           MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways};
	return table[size_t(f) & 7];
}

MTLSamplerAddressMode address(TexAddress a) {
	switch (a) {
		case TexAddress::Mirror: return MTLSamplerAddressModeMirrorRepeat;
		case TexAddress::Clamp: return MTLSamplerAddressModeClampToEdge;
		case TexAddress::Border: return MTLSamplerAddressModeClampToBorderColor;
		case TexAddress::MirrorOnce: return MTLSamplerAddressModeMirrorClampToEdge;
		default: return MTLSamplerAddressModeRepeat;
	}
}

bool uses_texture(const TextureStage& s) {
	const bool color = s.color_op != TextureOp::Disable && (s.color_arg1 == TextureArg::Texture || s.color_arg2 == TextureArg::Texture);
	const bool alpha = s.alpha_op != TextureOp::Disable && (s.alpha_arg1 == TextureArg::Texture || s.alpha_arg2 == TextureArg::Texture);
	return color || alpha || s.color_op == TextureOp::BlendTextureAlpha || s.alpha_op == TextureOp::BlendTextureAlpha;
}

// TS_STAGES as d3dgl computes it: 0 if stage 0 is fully disabled, 2 if stage 1 is also active, else 1.
int active_stages(const RenderState& rs) {
	auto off = [](const TextureStage& s) { return s.color_op == TextureOp::Disable && s.alpha_op == TextureOp::Disable; };
	if (off(rs.stage[0])) return 0;
	return off(rs.stage[1]) ? 1 : 2;
}

}  // namespace


// ------------------------------------------------------------------------------------------------- context

namespace {
struct Ctx {
	id<MTLDevice> device = nil;
	id<MTLCommandQueue> queue = nil;
	id<MTLCommandBuffer> cb = nil;
	id<MTLRenderCommandEncoder> enc = nil;
	id<MTLTexture> drawable = nil;
	MTLPixelFormat color = MTLPixelFormatInvalid, depth = MTLPixelFormatInvalid;
} g_ctx;
}  // namespace

void metal_init(id<MTLDevice> device, id<MTLCommandQueue> queue) {
	g_ctx.device = device;
	g_ctx.queue = queue;
}
id<MTLDevice> metal_device() { return g_ctx.device; }
id<MTLCommandQueue> metal_queue() { return g_ctx.queue; }
id<MTLCommandBuffer> metal_command_buffer() {
	if (!g_ctx.cb) g_ctx.cb = [g_ctx.queue commandBuffer];
	return g_ctx.cb;
}
id<MTLRenderCommandEncoder> metal_encoder() { return g_ctx.enc; }
void metal_end_pass() {
	if (g_ctx.enc) [g_ctx.enc endEncoding];
	g_ctx.enc = nil;
}
id<MTLRenderCommandEncoder> metal_begin_pass(MTLRenderPassDescriptor* rp) {
	metal_end_pass();
	g_ctx.color = rp.colorAttachments[0].texture ? rp.colorAttachments[0].texture.pixelFormat : MTLPixelFormatInvalid;
	g_ctx.depth = rp.depthAttachment.texture ? rp.depthAttachment.texture.pixelFormat : MTLPixelFormatInvalid;
	g_ctx.enc = [metal_command_buffer() renderCommandEncoderWithDescriptor:rp];
	return g_ctx.enc;
}
void metal_begin_frame(id<MTLTexture> drawable) {
	metal_flush(false);
	g_ctx.drawable = drawable;
}
void metal_end_frame(id<MTLDrawable> drawable) {
	metal_end_pass();
	if (g_ctx.cb) {
		if (drawable) [g_ctx.cb presentDrawable:drawable];
		[g_ctx.cb commit];
	}
	g_ctx.cb = nil;
	g_ctx.drawable = nil;
}
void metal_flush(bool wait) {
	metal_end_pass();
	if (!g_ctx.cb) return;
	[g_ctx.cb commit];
	if (wait) [g_ctx.cb waitUntilCompleted];
	g_ctx.cb = nil;
}
Output window_output() { return Output{g_ctx.drawable}; }

// ------------------------------------------------------------------------------------------------- resources

TexRef wrap_texture(id<MTLTexture> t) {
	auto r = std::make_shared<Texture>();
	r->tex = t;
	r->w = t ? int(t.width) : 0, r->h = t ? int(t.height) : 0;
	return r;
}

TexRef make_rgba(int w, int h, const uint8_t* rgba, bool mips) {
	w = std::max(w, 1), h = std::max(h, 1);
	MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
	                                                                             width:NSUInteger(w)
	                                                                            height:NSUInteger(h)
	                                                                         mipmapped:mips];
	d.usage = MTLTextureUsageShaderRead;
	auto t = std::make_shared<Texture>();
	t->tex = [g_ctx.device newTextureWithDescriptor:d];
	t->w = w, t->h = h, t->mips = mips;
	if (rgba) update_texture(t, 0, 0, w, h, rgba);
	return t;
}

TexRef make_texture(const Image& img, bool mips) {
	return make_rgba(img.width, img.height, img.rgba.data(), mips && (img.width > 1 || img.height > 1));
}

void update_texture(const TexRef& t, int x, int y, int w, int h, const uint8_t* rgba) {
	if (!t || !t->tex || w <= 0 || h <= 0 || !rgba) return;
	[t->tex replaceRegion:MTLRegionMake2D(NSUInteger(x), NSUInteger(y), NSUInteger(w), NSUInteger(h))
	          mipmapLevel:0
	            withBytes:rgba
	          bytesPerRow:NSUInteger(w) * 4];
	if (t->mips) {
		id<MTLCommandBuffer> cb = [g_ctx.queue commandBuffer];
		id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
		[blit generateMipmapsForTexture:t->tex];
		[blit endEncoding];
		[cb commit];
	}
}

BufRef make_buffer(const void* data, size_t bytes) {
	auto b = std::make_shared<Buffer>();
	b->size = bytes;
	const NSUInteger n = NSUInteger(std::max<size_t>(bytes, 4));
	b->buf = data ? [g_ctx.device newBufferWithBytes:data length:n options:MTLResourceStorageModeShared]
	              : [g_ctx.device newBufferWithLength:n options:MTLResourceStorageModeShared];
	return b;
}

simd_float4 unpack_abgr(uint32_t c) {
	return simd_make_float4(float(c & 0xFF), float((c >> 8) & 0xFF), float((c >> 16) & 0xFF), float(c >> 24)) / 255.0f;
}

DrawUniforms draw_uniforms(const RenderState& rs, simd_float4x4 world) {
	DrawUniforms d{};
	d.world = world;
	d.tfactor = unpack_abgr(rs.tfactor);
	d.diffuse = simd_make_float4(1, 1, 1, 1);
	d.specular = simd_make_float4(0, 0, 0, 0);
	d.mat_ambient = simd_make_float4(1, 1, 1, 1);
	d.mat_diffuse = simd_make_float4(1, 1, 1, 1);
	d.alpha_ref = float(rs.alpha_ref) / 255.0f;
	d.depth_bias = float(rs.depth_bias);
	d.tl_alpha = 1.0f;
	return d;
}

id<MTLRenderPipelineState> StateCache::pipeline(const RenderState& rs, VertexKind kind, bool no_hdr) {
	const int stages = active_stages(rs);
	const TextureStage& a = rs.stage[0];
	const TextureStage& b = rs.stage[1];
	const int alpha_func = rs.has(rs_enable::kAlphaTest) ? int(rs.alpha_func) : int(CompareFunc::Always);
	const bool lighting = rs.has(rs_enable::kLighting), tl_fake = rs.has(rs_enable::kTLFakeLight);
	const bool tex0 = stages >= 1 && uses_texture(a), tex1 = stages >= 2 && uses_texture(b);
	const bool blend = rs.has(rs_enable::kAlphaBlend);
	const int ints[13] = {stages,
	                      int(a.color_op), int(a.color_arg1), int(a.color_arg2), int(a.alpha_op), int(a.alpha_arg1), int(a.alpha_arg2),
	                      int(b.color_op), int(b.color_arg1), int(b.color_arg2), int(b.alpha_op), int(b.alpha_arg1), int(b.alpha_arg2)};
	char key[160];
	std::snprintf(key, sizeof key, "%d:%d,%d,%d,%d,%d,%d:%d,%d,%d,%d,%d,%d:%d:%d%d%d%d%d:%d,%d,%d:%d", ints[0], ints[1], ints[2], ints[3],
	              ints[4], ints[5], ints[6], ints[7], ints[8], ints[9], ints[10], ints[11], ints[12], alpha_func, lighting, tl_fake,
	              no_hdr, tex0, tex1, blend, int(rs.src_blend), int(rs.dst_blend), int(kind));
	std::string skey = std::string(key) + ":" + std::to_string(int(g_ctx.color)) + "," + std::to_string(int(g_ctx.depth));
	auto it = pipelines_.find(skey);
	if (it != pipelines_.end()) return it->second;

	MTLFunctionConstantValues* fc = [MTLFunctionConstantValues new];
	for (NSUInteger i = 0; i < 13; i++) [fc setConstantValue:&ints[i] type:MTLDataTypeInt atIndex:i];
	[fc setConstantValue:&alpha_func type:MTLDataTypeInt atIndex:13];
	[fc setConstantValue:&lighting type:MTLDataTypeBool atIndex:14];
	[fc setConstantValue:&tl_fake type:MTLDataTypeBool atIndex:15];
	[fc setConstantValue:&no_hdr type:MTLDataTypeBool atIndex:16];
	[fc setConstantValue:&tex0 type:MTLDataTypeBool atIndex:17];
	[fc setConstantValue:&tex1 type:MTLDataTypeBool atIndex:18];
	NSError* err = nil;
	MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
	NSString* vfn = kind == VertexKind::Colored ? @"rs_vertex_color" : kind == VertexKind::Colored2 ? @"rs_vertex_color2" : @"rs_vertex";
	pd.vertexFunction = [library_ newFunctionWithName:vfn];
	pd.fragmentFunction = [library_ newFunctionWithName:@"rs_fragment" constantValues:fc error:&err];
	pd.colorAttachments[0].pixelFormat = g_ctx.color;
	pd.depthAttachmentPixelFormat = g_ctx.depth;
	MTLRenderPipelineColorAttachmentDescriptor* ca = pd.colorAttachments[0];
	ca.blendingEnabled = blend;
	if (blend) {
		// d3dgl: RGB uses the state's factors; alpha is always ONE / ZERO.
		ca.sourceRGBBlendFactor = blend_factor(rs.src_blend);
		ca.destinationRGBBlendFactor = blend_factor(rs.dst_blend);
		ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
		ca.destinationAlphaBlendFactor = MTLBlendFactorZero;
	}
	id<MTLRenderPipelineState> p = pd.fragmentFunction ? [g_ctx.device newRenderPipelineStateWithDescriptor:pd error:&err] : nil;
	if (!p) std::fprintf(stderr, "pipeline for render state '%s' failed: %s\n", rs.name, err.localizedDescription.UTF8String);
	pipelines_[skey] = p;
	return p;
}

id<MTLDepthStencilState> StateCache::depth_state(const RenderState& rs) {
	const bool test = rs.has(rs_enable::kDepthTest);
	const bool write = test && rs.has(rs_enable::kDepthWrite);
	const uint32_t key = (test ? uint32_t(rs.depth_func) : 7u) | (write ? 0x10u : 0u);
	auto it = depth_states_.find(key);
	if (it != depth_states_.end()) return it->second;
	MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
	dd.depthCompareFunction = test ? compare(rs.depth_func) : MTLCompareFunctionAlways;
	dd.depthWriteEnabled = write;
	return depth_states_[key] = [g_ctx.device newDepthStencilStateWithDescriptor:dd];
}

id<MTLSamplerState> StateCache::sampler(TexAddress u, TexAddress v, bool point) {
	const uint32_t key = uint32_t(u) | uint32_t(v) << 4 | (point ? 0x100u : 0u);
	auto it = samplers_.find(key);
	if (it != samplers_.end()) return it->second;
	// d3dgl ignores the state's filters: 16x anisotropic, or point sampling when the state asks for it.
	MTLSamplerDescriptor* sd = [MTLSamplerDescriptor new];
	const MTLSamplerMinMagFilter f = point ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
	sd.minFilter = sd.magFilter = f;
	sd.mipFilter = point ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
	sd.maxAnisotropy = point ? 1 : 16;
	sd.sAddressMode = address(u);
	sd.tAddressMode = address(v);
	sd.rAddressMode = MTLSamplerAddressModeClampToEdge;
	return samplers_[key] = [g_ctx.device newSamplerStateWithDescriptor:sd];
}


bool StateCache::init(std::string& error) {
	NSError* err = nil;
	library_ = [g_ctx.device newLibraryWithSource:@(kShaderSource) options:nil error:&err];
	if (!library_) {
		error = std::string("Metal shader compile failed: ") + err.localizedDescription.UTF8String;
		return false;
	}
	const uint8_t px[4] = {255, 255, 255, 255};
	white_ = make_rgba(1, 1, px, false);
	return true;
}

void StateCache::bind(id<MTLRenderCommandEncoder> enc, const RenderState& rs, VertexKind kind, bool no_hdr, bool flip_cull) {
	if (!enc) return;
	id<MTLRenderPipelineState> p = pipeline(rs, kind, no_hdr);
	if (p) [enc setRenderPipelineState:p];
	if (g_ctx.depth != MTLPixelFormatInvalid) [enc setDepthStencilState:depth_state(rs)];
	[enc setFrontFacingWinding:MTLWindingCounterClockwise];
	MTLCullMode cull = MTLCullModeNone;
	if (rs.cull == CullMode::CW) cull = flip_cull ? MTLCullModeFront : MTLCullModeBack;
	if (rs.cull == CullMode::CCW) cull = flip_cull ? MTLCullModeBack : MTLCullModeFront;
	[enc setCullMode:cull];
	[enc setTriangleFillMode:rs.fill == FillMode::Wireframe || rs.fill == FillMode::Point ? MTLTriangleFillModeLines
	                                                                                        : MTLTriangleFillModeFill];
	const bool point = rs.has(rs_enable::kPointSampling);
	[enc setFragmentSamplerState:sampler(rs.stage[0].address_u, rs.stage[0].address_v, point) atIndex:0];
	[enc setFragmentSamplerState:sampler(rs.stage[1].address_u, rs.stage[1].address_v, point) atIndex:1];
}

// ------------------------------------------------------------------------------------------------- Encoder

namespace {
MTLPrimitiveType prim_type(uint32_t p) {
	switch (p) {
		case kLines: return MTLPrimitiveTypeLine;
		case kLineStrip: return MTLPrimitiveTypeLineStrip;
		case kTriangleStrip: return MTLPrimitiveTypeTriangleStrip;
		default: return MTLPrimitiveTypeTriangle;
	}
}
}  // namespace

void Encoder::bind(const RenderState& rs, VertexKind kind, bool no_hdr, bool flip_cull) {
	states_->bind(g_ctx.enc, rs, kind, no_hdr, flip_cull);
}
void Encoder::scene(const SceneUniforms& s) {
	if (!g_ctx.enc) return;
	[g_ctx.enc setVertexBytes:&s length:sizeof s atIndex:2];
	[g_ctx.enc setFragmentBytes:&s length:sizeof s atIndex:2];
}
void Encoder::draw_uniforms(const DrawUniforms& d) {
	if (!g_ctx.enc) return;
	[g_ctx.enc setVertexBytes:&d length:sizeof d atIndex:1];
	[g_ctx.enc setFragmentBytes:&d length:sizeof d atIndex:1];
}
void Encoder::texture(int slot, const TexRef& t) {
	if (!g_ctx.enc) return;
	id<MTLTexture> tex = t && t->tex ? t->tex : states_->white()->tex;
	[g_ctx.enc setFragmentTexture:tex atIndex:NSUInteger(slot)];
}
void Encoder::vertex_buffer(const BufRef& b, size_t offset) {
	if (g_ctx.enc && b) [g_ctx.enc setVertexBuffer:b->buf offset:offset atIndex:0];
}
void Encoder::vertex_bytes(const void* data, size_t bytes) {
	if (!g_ctx.enc || !bytes) return;
	if (bytes <= 4096) {
		[g_ctx.enc setVertexBytes:data length:bytes atIndex:0];
	} else {
		id<MTLBuffer> b = [g_ctx.device newBufferWithBytes:data length:bytes options:MTLResourceStorageModeShared];
		[g_ctx.enc setVertexBuffer:b offset:0 atIndex:0];
	}
}
void Encoder::no_cull() {
	if (g_ctx.enc) [g_ctx.enc setCullMode:MTLCullModeNone];
}
void Encoder::draw(uint32_t prim, int start, int count) {
	if (!g_ctx.enc || count <= 0) return;
	[g_ctx.enc drawPrimitives:prim_type(prim) vertexStart:NSUInteger(start) vertexCount:NSUInteger(count)];
}
void Encoder::draw_indexed(uint32_t prim, int count, const BufRef& indices, size_t index_offset_bytes, uint32_t type) {
	if (!g_ctx.enc || count <= 0 || !indices) return;
	[g_ctx.enc drawIndexedPrimitives:prim_type(prim)
	                      indexCount:NSUInteger(count)
	                       indexType:type == kIndexU32 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16
	                     indexBuffer:indices->buf
	               indexBufferOffset:index_offset_bytes];
}
void Encoder::draw_indexed(uint32_t prim, int count, const uint16_t* indices) {
	if (count <= 0) return;
	draw_indexed(prim, count, make_buffer(indices, size_t(count) * 2), 0, kIndexU16);
}

// ------------------------------------------------------------------------------------------------- passes

void begin_overlay(const Output& out, int w, int h) {
	(void)w, (void)h;
	if (!out.tex) return;
	MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
	rp.colorAttachments[0].texture = out.tex;
	rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
	rp.colorAttachments[0].storeAction = MTLStoreActionStore;
	metal_begin_pass(rp);
}

void begin_clear(const Output& out, int w, int h, float r, float g, float b, float a) {
	(void)w, (void)h;
	if (!out.tex) return;
	MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
	rp.colorAttachments[0].texture = out.tex;
	rp.colorAttachments[0].loadAction = MTLLoadActionClear;
	rp.colorAttachments[0].storeAction = MTLStoreActionStore;
	rp.colorAttachments[0].clearColor = MTLClearColorMake(r, g, b, a);
	metal_begin_pass(rp);
}

id<MTLRenderPipelineState> PostProcess::make(NSString* frag, std::initializer_list<MTLPixelFormat> formats) {
	MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
	pd.vertexFunction = [library_ newFunctionWithName:@"quad_vertex"];
	pd.fragmentFunction = [library_ newFunctionWithName:frag];
	NSUInteger i = 0;
	for (MTLPixelFormat f : formats) pd.colorAttachments[i++].pixelFormat = f;
	NSError* err = nil;
	id<MTLRenderPipelineState> p = [g_ctx.device newRenderPipelineStateWithDescriptor:pd error:&err];
	if (!p) std::fprintf(stderr, "post pipeline %s: %s\n", frag.UTF8String, err.localizedDescription.UTF8String);
	return p;
}

bool PostProcess::init(std::string& error) {
	NSError* err = nil;
	library_ = [g_ctx.device newLibraryWithSource:@(kShaderSource) options:nil error:&err];
	if (!library_) {
		error = std::string("Metal shader compile failed: ") + err.localizedDescription.UTF8String;
		return false;
	}
	luminance_ = make(@"luminance_fragment", {MTLPixelFormatR16Float});
	tonemap_ = make(@"tonemap_fragment", {MTLPixelFormatRGBA8Unorm, MTLPixelFormatRGB10A2Unorm});
	blur_ = make(@"blur_fragment", {MTLPixelFormatRGB10A2Unorm});
	if (!(luminance_ && tonemap_ && blur_)) error = "post pipelines failed";
	return luminance_ && tonemap_ && blur_;
}

void PostProcess::ensure(NSUInteger w, NSUInteger h) {
	auto mk = [&](MTLPixelFormat f, NSUInteger tw, NSUInteger th, bool mips) {
		MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:tw height:th mipmapped:mips];
		d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		d.storageMode = MTLStorageModePrivate;
		return [g_ctx.device newTextureWithDescriptor:d];
	};
	if (!lum_) lum_ = mk(MTLPixelFormatR16Float, 512, 512, true);
	if (toned_ && toned_.width == w && toned_.height == h) return;
	toned_ = mk(MTLPixelFormatRGBA8Unorm, w, h, false);
	bright_ = mk(MTLPixelFormatRGB10A2Unorm, w, h, false);
	ping_ = mk(MTLPixelFormatRGB10A2Unorm, std::max<NSUInteger>(w / 2, 1), std::max<NSUInteger>(h / 2, 1), false);
}

void PostProcess::encode(id<MTLTexture> hdr, int w_, int h_, const Output& out, const ToneMapParams& params, bool bloom) {
	(void)w_, (void)h_;
	metal_end_pass();
	if (!hdr || !out.tex) return;
	const NSUInteger w = hdr.width, h = hdr.height;
	ensure(w, h);
	const int fmt = int(out.tex.pixelFormat);
	if (!blend_.count(fmt)) blend_[fmt] = make(@"blend_fragment", {out.tex.pixelFormat});
	if (!copy_.count(fmt)) copy_[fmt] = make(@"copy_fragment", {out.tex.pixelFormat});
	id<MTLCommandBuffer> cb = metal_command_buffer();
	auto pass = [&](std::initializer_list<id<MTLTexture>> targets) {
		MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
		NSUInteger i = 0;
		for (id<MTLTexture> t : targets) {
			rp.colorAttachments[i].texture = t;
			rp.colorAttachments[i].loadAction = MTLLoadActionLoad;
			rp.colorAttachments[i].storeAction = MTLStoreActionStore;
			i++;
		}
		id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
		[enc setCullMode:MTLCullModeNone];
		return enc;
	};
	auto draw = [](id<MTLRenderCommandEncoder> enc) {
		[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
		[enc endEncoding];
	};

	id<MTLRenderCommandEncoder> enc = pass({lum_});
	[enc setRenderPipelineState:luminance_];
	[enc setFragmentTexture:hdr atIndex:0];
	draw(enc);
	id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
	[blit generateMipmapsForTexture:lum_];
	[blit endEncoding];

	enc = pass({toned_, bright_});
	[enc setRenderPipelineState:tonemap_];
	[enc setFragmentBytes:&params length:sizeof params atIndex:0];
	[enc setFragmentTexture:hdr atIndex:0];
	[enc setFragmentTexture:lum_ atIndex:1];
	draw(enc);

	if (!bloom) {
		enc = pass({out.tex});
		[enc setRenderPipelineState:copy_[fmt]];
		[enc setFragmentTexture:toned_ atIndex:0];
		draw(enc);
		return;
	}
	struct Blur {
		simd_float2 screen_size, direction;
	} blur{simd_make_float2(float(w), float(h)), simd_make_float2(1, 0)};
	const MTLViewport half{0, 0, double(w / 2), double(h / 2), 0, 1};
	enc = pass({ping_});
	[enc setRenderPipelineState:blur_];
	[enc setFragmentBytes:&blur length:sizeof blur atIndex:0];
	[enc setFragmentTexture:bright_ atIndex:0];
	draw(enc);
	blur.direction = simd_make_float2(0, 1);
	enc = pass({bright_});  // the vertical pass lands in the bright target's top-left quarter, as in the original
	[enc setViewport:half];
	[enc setRenderPipelineState:blur_];
	[enc setFragmentBytes:&blur length:sizeof blur atIndex:0];
	[enc setFragmentTexture:ping_ atIndex:0];
	draw(enc);
	enc = pass({out.tex});
	[enc setRenderPipelineState:blend_[fmt]];
	[enc setFragmentTexture:bright_ atIndex:0];
	[enc setFragmentTexture:toned_ atIndex:1];
	draw(enc);
}

ToneMapParams tonemap_params(const ron::ToneMapSettings& s) {
	ToneMapParams p{};
	p.tint = simd_make_float4(s.tint[0], s.tint[1], s.tint[2], s.tint[3]);
	p.exposure = s.exposure;
	p.white_point = s.white_point;
	p.threshold = s.threshold;
	p.min_luminance = s.min_luminance;
	p.saturation = s.saturation;
	p.strength = s.bloom_strength;
	p.tightness = s.bloom_tightness;
	return p;
}

void SceneTargets::ensure(int w, int h) {
	if (hdr_ && w_ == w && h_ == h) return;
	w_ = w, h_ = h;
	MTLTextureDescriptor* cd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float
	                                                                              width:NSUInteger(w)
	                                                                             height:NSUInteger(h)
	                                                                          mipmapped:NO];
	cd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	cd.storageMode = MTLStorageModePrivate;
	hdr_ = [g_ctx.device newTextureWithDescriptor:cd];
	MTLTextureDescriptor* dd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
	                                                                              width:NSUInteger(w)
	                                                                             height:NSUInteger(h)
	                                                                          mipmapped:NO];
	dd.usage = MTLTextureUsageRenderTarget;
	dd.storageMode = MTLStorageModePrivate;
	depth_ = [g_ctx.device newTextureWithDescriptor:dd];
}

void SceneTargets::begin_scene(float r, float g, float b, float a) {
	MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
	rp.colorAttachments[0].texture = hdr_;
	rp.colorAttachments[0].loadAction = MTLLoadActionClear;
	rp.colorAttachments[0].storeAction = MTLStoreActionStore;
	rp.colorAttachments[0].clearColor = MTLClearColorMake(r, g, b, a);
	rp.depthAttachment.texture = depth_;
	rp.depthAttachment.loadAction = MTLLoadActionClear;
	rp.depthAttachment.storeAction = MTLStoreActionDontCare;
	rp.depthAttachment.clearDepth = 1.0;
	metal_begin_pass(rp);
}

void RenderTarget::ensure(int w, int h, bool depth) {
	if (color_ && w_ == w && h_ == h && has_depth_ == depth) return;
	w_ = w, h_ = h, has_depth_ = depth;
	MTLTextureDescriptor* cd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kOutputFormat
	                                                                              width:NSUInteger(w)
	                                                                             height:NSUInteger(h)
	                                                                          mipmapped:NO];
	cd.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	cd.storageMode = MTLStorageModeShared;  // Apple silicon: CPU-readable render target
	color_ = wrap_texture([g_ctx.device newTextureWithDescriptor:cd]);
	depth_ = nil;
	if (depth) {
		MTLTextureDescriptor* dd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float
		                                                                              width:NSUInteger(w)
		                                                                             height:NSUInteger(h)
		                                                                          mipmapped:NO];
		dd.usage = MTLTextureUsageRenderTarget;
		dd.storageMode = MTLStorageModePrivate;
		depth_ = [g_ctx.device newTextureWithDescriptor:dd];
	}
}

void RenderTarget::begin(float r, float g, float b, float a) {
	MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
	rp.colorAttachments[0].texture = color_->tex;
	rp.colorAttachments[0].loadAction = MTLLoadActionClear;
	rp.colorAttachments[0].storeAction = MTLStoreActionStore;
	rp.colorAttachments[0].clearColor = MTLClearColorMake(r, g, b, a);
	if (depth_) {
		rp.depthAttachment.texture = depth_;
		rp.depthAttachment.loadAction = MTLLoadActionClear;
		rp.depthAttachment.storeAction = MTLStoreActionDontCare;
		rp.depthAttachment.clearDepth = 1.0;
	}
	metal_begin_pass(rp);
}

std::vector<uint8_t> RenderTarget::read() const {
	metal_flush(true);
	std::vector<uint8_t> px(size_t(w_) * size_t(h_) * 4);
	if (!color_) return px;
	[color_->tex getBytes:px.data()
	          bytesPerRow:NSUInteger(w_) * 4
	           fromRegion:MTLRegionMake2D(0, 0, NSUInteger(w_), NSUInteger(h_))
	          mipmapLevel:0];
	for (size_t i = 0; i < size_t(w_) * size_t(h_); i++) {
		std::swap(px[i * 4], px[i * 4 + 2]);  // BGRA -> RGBA
		px[i * 4 + 3] = 255;
	}
	return px;
}

}  // namespace ron::gfx
