// Metal implementation of platform/common/logo_quad.
#include "logo_quad.hpp"

#include <cstdio>
#include <map>

namespace ron::gfx {

namespace {

const char* kLogoShader = R"(
#include <metal_stdlib>
using namespace metal;
struct LogoV { float4 pos [[position]]; float2 uv; };
struct LogoQuad { float4 rect; float4 view; float4 light; };  // rect x, y, w, h (UI px); view w, h; light xyz, flip
vertex LogoV logo_vertex(uint vid [[vertex_id]], constant LogoQuad& q [[buffer(0)]]) {
	const float2 c[4] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 1)};
	float2 p = q.rect.xy + c[vid] * q.rect.zw;
	LogoV o;
	o.pos = float4(p.x / q.view.x * 2.0 - 1.0, 1.0 - p.y / q.view.y * 2.0, 0.0, 1.0);
	o.uv = c[vid];
	return o;
}
fragment float4 logo_fragment(LogoV in [[stage_in]], texture2d<float> diffuse [[texture(0)]], texture2d<float> normals [[texture(1)]],
                              sampler s [[sampler(0)]], constant LogoQuad& q [[buffer(0)]]) {
	float4 c = diffuse.sample(s, in.uv);
	float3 n = normals.sample(s, in.uv).xyz * 2.0 - 1.0;
	n.y *= q.light.w;
	n = normalize(n);
	float ndl = max(dot(n, normalize(q.light.xyz)), 0.0);
	float3 h = normalize(normalize(q.light.xyz) + float3(0, 0, 1));
	float spec = pow(max(dot(n, h), 0.0), 24.0) * 0.35;
	return float4(saturate(c.rgb * (0.42 + 0.78 * ndl) + spec * c.a), c.a);
}
fragment float4 image_fragment(LogoV in [[stage_in]], texture2d<float> t [[texture(0)]], sampler s [[sampler(0)]],
                               constant LogoQuad& q [[buffer(0)]]) {
	if (q.light.x < 0.5) return float4(0, 0, 0, t.sample(s, in.uv, level(q.light.y)).a * 0.6);
	return t.sample(s, in.uv);
}
)";

struct MtlLogo {
	id<MTLLibrary> lib = nil;
	id<MTLSamplerState> sampler = nil;
	std::map<int, id<MTLRenderPipelineState>> pipes;  // key: premultiplied
};

}  // namespace

bool LogoQuad::init(LogoShader shader, std::string& error) {
	shader_ = shader;
	auto be = std::make_shared<MtlLogo>();
	NSError* err = nil;
	be->lib = [metal_device() newLibraryWithSource:@(kLogoShader) options:nil error:&err];
	if (!be->lib) {
		error = std::string("logo shader: ") + err.localizedDescription.UTF8String;
		return false;
	}
	MTLSamplerDescriptor* sd = [MTLSamplerDescriptor new];
	sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
	sd.mipFilter = MTLSamplerMipFilterLinear;
	sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
	be->sampler = [metal_device() newSamplerStateWithDescriptor:sd];
	be_ = be;
	return true;
}

void LogoQuad::draw(const float rect[4], const float view[4], const float light[4], const TexRef& t0, const TexRef& t1,
                    bool premultiplied) {
	MtlLogo* be = static_cast<MtlLogo*>(be_.get());
	id<MTLRenderCommandEncoder> enc = metal_encoder();
	if (!be || !enc) return;
	id<MTLRenderPipelineState> p = be->pipes[premultiplied ? 1 : 0];
	if (!p) {
		MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
		pd.vertexFunction = [be->lib newFunctionWithName:@"logo_vertex"];
		pd.fragmentFunction = [be->lib newFunctionWithName:shader_ == LogoShader::Bump ? @"logo_fragment" : @"image_fragment"];
		pd.colorAttachments[0].pixelFormat = kOutputFormat;
		pd.colorAttachments[0].blendingEnabled = YES;
		pd.colorAttachments[0].sourceRGBBlendFactor = premultiplied ? MTLBlendFactorOne : MTLBlendFactorSourceAlpha;
		pd.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
		pd.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
		pd.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorZero;
		NSError* err = nil;
		p = be->pipes[premultiplied ? 1 : 0] = [metal_device() newRenderPipelineStateWithDescriptor:pd error:&err];
		if (!p) {
			std::fprintf(stderr, "logo pipeline: %s\n", err.localizedDescription.UTF8String);
			return;
		}
	}
	struct {
		float rect[4], view[4], light[4];
	} q;
	for (int i = 0; i < 4; i++) q.rect[i] = rect[i], q.view[i] = view[i], q.light[i] = light[i];
	[enc setRenderPipelineState:p];
	[enc setCullMode:MTLCullModeNone];
	[enc setVertexBytes:&q length:sizeof q atIndex:0];
	[enc setFragmentBytes:&q length:sizeof q atIndex:0];
	[enc setFragmentTexture:t0 ? t0->tex : nil atIndex:0];
	[enc setFragmentTexture:t1 ? t1->tex : nil atIndex:1];
	[enc setFragmentSamplerState:be->sampler atIndex:0];
	[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
}

}  // namespace ron::gfx
