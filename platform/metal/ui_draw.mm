// The Metal part of the shared UI renderer (platform/common/ui): five blend pipelines per output format, two samplers.
#include "ui.hpp"

#include <array>
#include <cstdio>
#include <map>

namespace ron::gfx {

namespace {

const char* kUiShader = R"(
#include <metal_stdlib>
using namespace metal;
struct UiVert { packed_float2 pos; packed_float2 uv; uint argb; };
struct VOut { float4 pos [[position]]; float2 uv; float4 color; };
vertex VOut ui_vertex(uint vid [[vertex_id]], const device UiVert* v [[buffer(0)]], constant float4& view [[buffer(1)]]) {
	UiVert x = v[vid];
	VOut o;
	o.pos = float4(float(x.pos[0]) / view.x * 2.0 - 1.0, 1.0 - float(x.pos[1]) / view.y * 2.0, 0.0, 1.0);
	o.uv = float2(x.uv[0], x.uv[1]) * view.zw;
	uint c = x.argb;
	o.color = float4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), float(c >> 24)) / 255.0;
	return o;
}
struct UiFrag { int mode; int test; float ref; float pad; };
fragment float4 ui_fragment(VOut in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],
                            constant UiFrag& f [[buffer(0)]]) {
	float4 tx = t.sample(s, in.uv);
	float4 d = in.color;
	float3 c;
	float a;
	switch (f.mode) {
		case 0: c = tx.rgb * d.rgb; a = tx.a * d.a; break;               // MODULATE
		case 1: c = saturate(2.0 * tx.rgb * d.rgb); a = tx.a * d.a; break; // MODULATE2X
		case 2: c = saturate(2.0 * tx.rgb * d.rgb); a = tx.a; break;       // MODULATE2X, alpha SELECTARG1(texture)
		case 3: c = d.rgb; a = d.a; break;                                 // SELECTARG2 (diffuse)
		default: c = tx.rgb; a = tx.a * d.a; break;                        // colour SELECTARG1(texture)
	}
	if (f.test == 1 && a <= f.ref) discard_fragment();
	if (f.test == 2 && a < f.ref) discard_fragment();
	return float4(c, a);
}
)";

struct MtlUi {
	id<MTLLibrary> lib = nil;
	std::map<int, std::array<id<MTLRenderPipelineState>, 5>> pipes;  // by output pixel format
	id<MTLSamplerState> linear = nil, nearest = nil;

	const std::array<id<MTLRenderPipelineState>, 5>& for_format(MTLPixelFormat color) {
		auto it = pipes.find(int(color));
		if (it != pipes.end()) return it->second;
		std::array<id<MTLRenderPipelineState>, 5> a{};
		for (int i = 0; i < 5; i++) {
			MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
			pd.vertexFunction = [lib newFunctionWithName:@"ui_vertex"];
			pd.fragmentFunction = [lib newFunctionWithName:@"ui_fragment"];
			pd.colorAttachments[0].pixelFormat = color;
			MTLRenderPipelineColorAttachmentDescriptor* ca = pd.colorAttachments[0];
			ca.blendingEnabled = i != 0;
			const MTLBlendFactor src[5] = {MTLBlendFactorOne, MTLBlendFactorSourceAlpha, MTLBlendFactorSourceAlphaSaturated,
			                               MTLBlendFactorSourceAlpha, MTLBlendFactorZero};
			const MTLBlendFactor dst[5] = {MTLBlendFactorZero, MTLBlendFactorOneMinusSourceAlpha,
			                               MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorOne, MTLBlendFactorSourceColor};
			ca.sourceRGBBlendFactor = src[i];
			ca.destinationRGBBlendFactor = dst[i];
			ca.sourceAlphaBlendFactor = MTLBlendFactorOne;  // d3dgl: alpha ONE / ZERO
			ca.destinationAlphaBlendFactor = MTLBlendFactorZero;
			NSError* err = nil;
			a[size_t(i)] = [metal_device() newRenderPipelineStateWithDescriptor:pd error:&err];
			if (!a[size_t(i)]) std::fprintf(stderr, "UI pipeline: %s\n", err.localizedDescription.UTF8String);
		}
		return pipes[int(color)] = a;
	}
};

}  // namespace

std::shared_ptr<void> ui_backend_init(std::string& error) {
	auto be = std::make_shared<MtlUi>();
	NSError* err = nil;
	be->lib = [metal_device() newLibraryWithSource:@(kUiShader) options:nil error:&err];
	if (!be->lib) {
		error = std::string("UI shader: ") + err.localizedDescription.UTF8String;
		return nullptr;
	}
	MTLSamplerDescriptor* sd = [MTLSamplerDescriptor new];
	sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
	sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
	be->linear = [metal_device() newSamplerStateWithDescriptor:sd];
	sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterNearest;
	be->nearest = [metal_device() newSamplerStateWithDescriptor:sd];
	return be;
}

void ui_backend_draw(void* backend, const std::vector<UiVert>& verts, const std::vector<UiBatch>& batches, int ui_w, int ui_h,
                     int dw, int dh) {
	(void)dw, (void)dh;
	MtlUi* be = static_cast<MtlUi*>(backend);
	id<MTLRenderCommandEncoder> enc = metal_encoder();
	if (!be || !enc || verts.empty()) return;
	const auto& pipes = be->for_format(kOutputFormat);
	id<MTLBuffer> vb = [metal_device() newBufferWithBytes:verts.data()
	                                               length:verts.size() * sizeof(UiVert)
	                                              options:MTLResourceStorageModeShared];
	[enc setCullMode:MTLCullModeNone];
	[enc setVertexBuffer:vb offset:0 atIndex:0];
	for (const UiBatch& b : batches) {
		struct {
			int mode, test;
			float ref, pad;
		} frag{b.mode, b.test, b.ref, 0};
		const float view[4] = {float(ui_w), float(ui_h), 1.0f / float(b.tex->w), 1.0f / float(b.tex->h)};
		[enc setRenderPipelineState:pipes[size_t(b.pipe)]];
		[enc setVertexBytes:view length:sizeof view atIndex:1];
		[enc setFragmentBytes:&frag length:sizeof frag atIndex:0];
		[enc setFragmentTexture:b.tex->tex ? b.tex->tex->tex : nil atIndex:0];
		[enc setFragmentSamplerState:(b.point ? be->nearest : be->linear) atIndex:0];
		[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:b.first vertexCount:b.count];
	}
}

}  // namespace ron::gfx
