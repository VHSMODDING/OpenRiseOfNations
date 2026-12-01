#include "renderer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <zlib.h>

namespace ron::gfx {

// ------------------------------------------------------------------------------------------------- resources

Texture::~Texture() {
	if (id) glDeleteTextures(1, &id);
}

Buffer::~Buffer() {
	if (id) glDeleteBuffers(1, &id);
}

TexRef make_rgba(int w, int h, const uint8_t* rgba, bool mips) {
	auto t = std::make_shared<Texture>();
	t->w = std::max(w, 1), t->h = std::max(h, 1);
	t->mips = mips;
	glGenTextures(1, &t->id);
	glBindTexture(GL_TEXTURE_2D, t->id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t->w, t->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	if (mips) glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (!mips) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	return t;
}

TexRef make_texture(const Image& img, bool mips) {
	return make_rgba(img.width, img.height, img.rgba.data(), mips && (img.width > 1 || img.height > 1));
}

TexRef make_target(int w, int h, GLenum internal, GLenum format, GLenum type, bool mips) {
	auto t = std::make_shared<Texture>();
	t->w = std::max(w, 1), t->h = std::max(h, 1);
	t->mips = mips;
	glGenTextures(1, &t->id);
	glBindTexture(GL_TEXTURE_2D, t->id);
	glTexImage2D(GL_TEXTURE_2D, 0, GLint(internal), t->w, t->h, 0, format, type, nullptr);
	if (mips) glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (!mips) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	return t;
}

void update_texture(const TexRef& t, int x, int y, int w, int h, const uint8_t* rgba) {
	if (!t || w <= 0 || h <= 0) return;
	glBindTexture(GL_TEXTURE_2D, t->id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	if (t->mips) glGenerateMipmap(GL_TEXTURE_2D);
}

void Buffer::sync() {
	if (!dirty) return;
	dirty = false;
	glBindBuffer(GL_ARRAY_BUFFER, id);
	glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(size), shadow.data());
}

BufRef make_buffer(const void* data, size_t bytes) {
	auto b = std::make_shared<Buffer>();
	b->size = bytes;
	if (data) b->shadow.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
	else b->shadow.assign(bytes, 0);
	glGenBuffers(1, &b->id);
	glBindBuffer(GL_ARRAY_BUFFER, b->id);
	glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes), data, GL_DYNAMIC_DRAW);
	return b;
}

GLuint make_program(const std::string& vs, const std::string& fs, std::string& error,
                    const std::vector<std::pair<int, const char*>>& attribs, const std::vector<std::pair<int, const char*>>& outputs) {
	auto compile = [&](GLenum type, const std::string& src) -> GLuint {
		GLuint s = glCreateShader(type);
		const char* p = src.c_str();
		glShaderSource(s, 1, &p, nullptr);
		glCompileShader(s);
		GLint ok = 0;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok) {
			char log[4096];
			glGetShaderInfoLog(s, sizeof log, nullptr, log);
			error = std::string(type == GL_VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
			glDeleteShader(s);
			return 0;
		}
		return s;
	};
	GLuint v = compile(GL_VERTEX_SHADER, vs);
	if (!v) return 0;
	GLuint f = compile(GL_FRAGMENT_SHADER, fs);
	if (!f) {
		glDeleteShader(v);
		return 0;
	}
	GLuint p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	for (const auto& [i, n] : attribs) glBindAttribLocation(p, GLuint(i), n);
	for (const auto& [i, n] : outputs) glBindFragDataLocation(p, GLuint(i), n);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[4096];
		glGetProgramInfoLog(p, sizeof log, nullptr, log);
		error = std::string("link: ") + log;
		glDeleteProgram(p);
		return 0;
	}
	return p;
}

// ------------------------------------------------------------------------------------------------- shaders

namespace {

const char* kVertex = R"(
in vec3 a_pos;
in vec3 a_normal;
in vec2 a_uv;
in vec4 a_color;
in vec2 a_uv1;
uniform mat4 u_view, u_proj, u_world;
uniform float u_depth_bias;
out vec3 v_view_normal;
out vec2 v_uv;
out vec2 v_uv1;
out vec4 v_color;
void main() {
	vec4 vp = u_view * (u_world * vec4(a_pos, 1.0));
	vp.z += 8.0 * u_depth_bias;  // view space: +z is toward the camera
	vec4 p = u_proj * vp;
	p.z = p.z * 2.0 - p.w;       // the projection maps depth to [0, 1] (Metal); GL clips to [-1, 1]
	gl_Position = p;
	v_view_normal = (u_view * (u_world * vec4(a_normal, 0.0))).xyz;
	v_uv = a_uv;
	v_uv1 = a_uv1;
	v_color = a_color;
}
)";

const char* kFragment = R"(
#define OP_DISABLE 0
#define OP_SELECT1 1
#define OP_SELECT2 2
#define OP_MOD 3
#define OP_MOD2X 4
#define OP_MOD4X 5
#define OP_ADD 6
#define OP_ADDSIGNED 7
#define OP_ADDSIGNED2X 8
#define OP_SUBTRACT 9
#define OP_ADDSMOOTH 10
#define OP_BLENDDIFFUSEALPHA 11
#define OP_BLENDTEXTUREALPHA 12
#define OP_BLENDFACTORALPHA 13
#define OP_BLENDTEXTUREALPHAPM 14
#define OP_BLENDCURRENTALPHA 15
#define ARG_CURRENT 0
#define ARG_DIFFUSE 1
#define ARG_SELECTMASK 2
#define ARG_SPECULAR 3
#define ARG_TEMP 4
#define ARG_TEXTURE 5
#define ARG_TFACTOR 6
in vec3 v_view_normal;
in vec2 v_uv;
in vec2 v_uv1;
in vec4 v_color;
uniform mat4 u_view;
uniform vec4 u_light_dir, u_light_diffuse, u_ambient_light;
uniform vec4 u_tfactor, u_diffuse, u_specular, u_mat_ambient, u_mat_diffuse;
uniform float u_alpha_ref, u_tl_alpha;
uniform sampler2D t0;
uniform sampler2D t1;
out vec4 out_color;

vec4 arg(int a, int stage, vec4 cur, vec4 tex, vec4 diff) {
	if (a == ARG_CURRENT) return stage == 0 ? diff : cur;
	if (a == ARG_DIFFUSE) return diff;
	if (a == ARG_SPECULAR) return u_specular;
	if (a == ARG_TEXTURE) return tex;
	if (a == ARG_TFACTOR) return u_tfactor;
	if (a == ARG_TEMP) return vec4(0.0);
	return vec4(1.0);
}

vec4 op(int o, vec4 a1, vec4 a2, vec4 cur, vec4 tex, vec4 diff) {
	if (o == OP_SELECT1) return a1;
	if (o == OP_SELECT2) return a2;
	if (o == OP_MOD) return a1 * a2;
	if (o == OP_MOD2X) return a1 * a2 * 2.0;
	if (o == OP_MOD4X) return a1 * a2 * 4.0;
	if (o == OP_ADD) return a1 + a2;
	if (o == OP_ADDSIGNED) return a1 + a2 - 0.5;
	if (o == OP_ADDSIGNED2X) return (a1 + a2 - 0.5) * 2.0;
	if (o == OP_SUBTRACT) return a1 - a2;
	if (o == OP_ADDSMOOTH) return a1 + a2 * (1.0 - a1);
	if (o == OP_BLENDDIFFUSEALPHA) return mix(a2, a1, diff.a);
	if (o == OP_BLENDTEXTUREALPHA) return mix(a2, a1, tex.a);
	if (o == OP_BLENDFACTORALPHA) return mix(a2, a1, u_tfactor.a);
	if (o == OP_BLENDTEXTUREALPHAPM) return a1 + a2 * (1.0 - tex.a);
	if (o == OP_BLENDCURRENTALPHA) return mix(a2, a1, cur.a);
	return cur;
}

bool alpha_pass(int f, float a, float ref) {
	const float eps = 0.0001;
	if (f == 0) return false;
	if (f == 1) return a < ref;
	if (f == 2) return abs(a - ref) < eps;
	if (f == 3) return a <= ref + eps;
	if (f == 4) return a > ref;
	if (f == 5) return abs(a - ref) >= eps;
	if (f == 6) return a >= ref - eps;
	return true;
}

void main() {
	vec4 tex0 = FC_TEX0 ? texture(t0, v_uv) : vec4(1.0);
	vec4 tex1 = FC_TEX1 ? texture(t1, v_uv1) : vec4(1.0);
	vec4 diff = u_diffuse * v_color;
	vec4 cur = vec4(1.0);
	if (FC_STAGES >= 1) {
		vec4 c = op(FC_S0_COP, arg(FC_S0_CA1, 0, cur, tex0, diff), arg(FC_S0_CA2, 0, cur, tex0, diff), cur, tex0, diff);
		vec4 a = op(FC_S0_AOP, arg(FC_S0_AA1, 0, cur, tex0, diff), arg(FC_S0_AA2, 0, cur, tex0, diff), cur, tex0, diff);
		cur = vec4(c.rgb, a.a);
	}
	if (FC_STAGES >= 2) {
		vec4 c = op(FC_S1_COP, arg(FC_S1_CA1, 1, cur, tex1, diff), arg(FC_S1_CA2, 1, cur, tex1, diff), cur, tex1, diff);
		vec4 a = op(FC_S1_AOP, arg(FC_S1_AA1, 1, cur, tex1, diff), arg(FC_S1_AA2, 1, cur, tex1, diff), cur, tex1, diff);
		cur = vec4(c.rgb, a.a);
	}
	vec4 color = clamp(cur, 0.0, 1.0);
	float hdr = FC_NO_HDR ? 1.0 : 5.0;
	if (FC_LIGHTING) {
		vec3 n = normalize(v_view_normal);
		vec3 l = (u_view * vec4(-normalize(u_light_dir.xyz), 0.0)).xyz;
		float ndl = dot(n, l);
		vec3 ambient = max(vec3(0.0), hdr * u_mat_ambient.rgb * u_ambient_light.rgb);
		vec3 diffuse = max(vec3(0.0), hdr * 0.318309886 * u_mat_diffuse.rgb * u_light_diffuse.rgb * ndl);
		color.rgb = FC_NO_HDR ? color.rgb * (diffuse + ambient) : pow(color.rgb, vec3(1.45)) * (diffuse + ambient);
	} else if (FC_TL_FAKE) {
		color.rgb = pow(color.rgb, vec3(1.9)) * hdr;
		color.a *= u_tl_alpha;
	}
	color = max(vec4(0.0), color);
	if (!alpha_pass(FC_ALPHA_FUNC, color.a, u_alpha_ref)) discard;
	out_color = FC_NO_HDR ? clamp(color, 0.0, 1.0) : color;
}
)";

GLenum blend_factor(BlendMode m) {
	switch (m) {
		case BlendMode::Zero: return GL_ZERO;
		case BlendMode::One: return GL_ONE;
		case BlendMode::SrcColor: return GL_SRC_COLOR;
		case BlendMode::InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
		case BlendMode::SrcAlpha: return GL_SRC_ALPHA;
		case BlendMode::InvSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
		case BlendMode::DestAlpha: return GL_DST_ALPHA;
		case BlendMode::InvDestAlpha: return GL_ONE_MINUS_DST_ALPHA;
		case BlendMode::DestColor: return GL_DST_COLOR;
		case BlendMode::InvDestColor: return GL_ONE_MINUS_DST_COLOR;
		case BlendMode::SrcAlphaSat: return GL_SRC_ALPHA_SATURATE;
		default: return GL_ONE;
	}
}

GLenum compare(CompareFunc f) {
	static const GLenum table[] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
	return table[size_t(f) & 7];
}

GLenum address(TexAddress a) {
	switch (a) {
		case TexAddress::Mirror: return GL_MIRRORED_REPEAT;
		case TexAddress::Clamp: return GL_CLAMP_TO_EDGE;
		case TexAddress::Border: return GL_CLAMP_TO_BORDER;
		case TexAddress::MirrorOnce: return GL_MIRRORED_REPEAT;
		default: return GL_REPEAT;
	}
}

bool uses_texture(const TextureStage& s) {
	const bool color = s.color_op != TextureOp::Disable && (s.color_arg1 == TextureArg::Texture || s.color_arg2 == TextureArg::Texture);
	const bool alpha = s.alpha_op != TextureOp::Disable && (s.alpha_arg1 == TextureArg::Texture || s.alpha_arg2 == TextureArg::Texture);
	return color || alpha || s.color_op == TextureOp::BlendTextureAlpha || s.alpha_op == TextureOp::BlendTextureAlpha;
}

int active_stages(const RenderState& rs) {
	auto off = [](const TextureStage& s) { return s.color_op == TextureOp::Disable && s.alpha_op == TextureOp::Disable; };
	if (off(rs.stage[0])) return 0;
	return off(rs.stage[1]) ? 1 : 2;
}

const std::vector<std::pair<int, const char*>> kAttribs = {{0, "a_pos"}, {1, "a_normal"}, {2, "a_uv"}, {3, "a_color"}, {4, "a_uv1"}};

}  // namespace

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

// ------------------------------------------------------------------------------------------------- StateCache

bool StateCache::init(std::string& error) {
	glGenVertexArrays(1, &vao_);
	glBindVertexArray(vao_);
	glGenBuffers(1, &stream_);
	const uint8_t w[4] = {255, 255, 255, 255};
	white_ = make_rgba(1, 1, w);
	// Compile one representative permutation now so a broken driver is reported at start-up.
	RenderState probe{};
	probe.name = "probe";
	if (!program(probe, VertexKind::Posed, false)) {
		error = "OpenGL shader compile failed (see the log)";
		return false;
	}
	return true;
}

StateCache::Program* StateCache::program(const RenderState& rs, VertexKind kind, bool no_hdr) {
	(void)kind;
	const int stages = active_stages(rs);
	const TextureStage& a = rs.stage[0];
	const TextureStage& b = rs.stage[1];
	const int alpha_func = rs.has(rs_enable::kAlphaTest) ? int(rs.alpha_func) : int(CompareFunc::Always);
	const bool lighting = rs.has(rs_enable::kLighting), tl_fake = rs.has(rs_enable::kTLFakeLight);
	const bool tex0 = stages >= 1 && uses_texture(a), tex1 = stages >= 2 && uses_texture(b);
	const int ints[13] = {stages,
	                      int(a.color_op), int(a.color_arg1), int(a.color_arg2), int(a.alpha_op), int(a.alpha_arg1), int(a.alpha_arg2),
	                      int(b.color_op), int(b.color_arg1), int(b.color_arg2), int(b.alpha_op), int(b.alpha_arg1), int(b.alpha_arg2)};
	char key[160];
	std::snprintf(key, sizeof key, "%d:%d,%d,%d,%d,%d,%d:%d,%d,%d,%d,%d,%d:%d:%d%d%d%d%d", ints[0], ints[1], ints[2], ints[3], ints[4],
	              ints[5], ints[6], ints[7], ints[8], ints[9], ints[10], ints[11], ints[12], alpha_func, lighting, tl_fake, no_hdr, tex0,
	              tex1);
	auto it = programs_.find(key);
	if (it != programs_.end()) return it->second.id ? &it->second : nullptr;

	static const char* names[13] = {"FC_STAGES", "FC_S0_COP", "FC_S0_CA1", "FC_S0_CA2", "FC_S0_AOP", "FC_S0_AA1", "FC_S0_AA2",
	                                "FC_S1_COP", "FC_S1_CA1", "FC_S1_CA2", "FC_S1_AOP", "FC_S1_AA1", "FC_S1_AA2"};
	std::string defs = "#version 330 core\n";
	for (int i = 0; i < 13; i++) defs += "#define " + std::string(names[i]) + " " + std::to_string(ints[i]) + "\n";
	defs += "#define FC_ALPHA_FUNC " + std::to_string(alpha_func) + "\n";
	defs += std::string("#define FC_LIGHTING ") + (lighting ? "true" : "false") + "\n";
	defs += std::string("#define FC_TL_FAKE ") + (tl_fake ? "true" : "false") + "\n";
	defs += std::string("#define FC_NO_HDR ") + (no_hdr ? "true" : "false") + "\n";
	defs += std::string("#define FC_TEX0 ") + (tex0 ? "true" : "false") + "\n";
	defs += std::string("#define FC_TEX1 ") + (tex1 ? "true" : "false") + "\n";
	std::string err;
	Program p;
	p.id = make_program(std::string("#version 330 core\n") + kVertex, defs + kFragment, err, kAttribs);
	if (!p.id) {
		std::fprintf(stderr, "program for render state '%s' failed: %s\n", rs.name ? rs.name : "?", err.c_str());
		programs_[key] = p;
		return nullptr;
	}
	auto loc = [&](const char* n) { return glGetUniformLocation(p.id, n); };
	p.u_view = loc("u_view"), p.u_proj = loc("u_proj"), p.u_light_dir = loc("u_light_dir");
	p.u_light_diffuse = loc("u_light_diffuse"), p.u_ambient = loc("u_ambient_light");
	p.u_world = loc("u_world"), p.u_tfactor = loc("u_tfactor"), p.u_diffuse = loc("u_diffuse"), p.u_specular = loc("u_specular");
	p.u_mat_ambient = loc("u_mat_ambient"), p.u_mat_diffuse = loc("u_mat_diffuse");
	p.u_alpha_ref = loc("u_alpha_ref"), p.u_depth_bias = loc("u_depth_bias"), p.u_tl_alpha = loc("u_tl_alpha");
	glUseProgram(p.id);
	glUniform1i(loc("t0"), 0);
	glUniform1i(loc("t1"), 1);
	return &(programs_[key] = p);
}

GLuint StateCache::sampler(TexAddress u, TexAddress v, bool point) {
	const uint32_t key = uint32_t(u) | uint32_t(v) << 4 | (point ? 0x100u : 0u);
	auto it = samplers_.find(key);
	if (it != samplers_.end()) return it->second;
	GLuint s = 0;
	glGenSamplers(1, &s);
	glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, point ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR);
	glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, point ? GL_NEAREST : GL_LINEAR);
	glSamplerParameterf(s, GL_TEXTURE_MAX_ANISOTROPY_EXT, point ? 1.0f : 16.0f);
	glSamplerParameteri(s, GL_TEXTURE_WRAP_S, GLint(address(u)));
	glSamplerParameteri(s, GL_TEXTURE_WRAP_T, GLint(address(v)));
	glGetError();  // anisotropy may be unsupported
	return samplers_[key] = s;
}

void StateCache::upload_scene() {
	if (!cur_) return;
	glUniformMatrix4fv(cur_->u_view, 1, GL_FALSE, &scene_.view.columns[0].x);
	glUniformMatrix4fv(cur_->u_proj, 1, GL_FALSE, &scene_.proj.columns[0].x);
	glUniform4fv(cur_->u_light_dir, 1, &scene_.light_dir.x);
	glUniform4fv(cur_->u_light_diffuse, 1, &scene_.light_diffuse.x);
	glUniform4fv(cur_->u_ambient, 1, &scene_.ambient_light.x);
}

void StateCache::upload_draw() {
	if (!cur_) return;
	glUniformMatrix4fv(cur_->u_world, 1, GL_FALSE, &draw_.world.columns[0].x);
	glUniform4fv(cur_->u_tfactor, 1, &draw_.tfactor.x);
	glUniform4fv(cur_->u_diffuse, 1, &draw_.diffuse.x);
	glUniform4fv(cur_->u_specular, 1, &draw_.specular.x);
	glUniform4fv(cur_->u_mat_ambient, 1, &draw_.mat_ambient.x);
	glUniform4fv(cur_->u_mat_diffuse, 1, &draw_.mat_diffuse.x);
	glUniform1f(cur_->u_alpha_ref, draw_.alpha_ref);
	glUniform1f(cur_->u_depth_bias, draw_.depth_bias);
	glUniform1f(cur_->u_tl_alpha, draw_.tl_alpha);
}

void StateCache::bind(const RenderState& rs, VertexKind kind, bool no_hdr, bool flip_cull) {
	cur_ = program(rs, kind, no_hdr);
	glUseProgram(cur_ ? cur_->id : 0);
	upload_scene();
	upload_draw();
	const bool test = rs.has(rs_enable::kDepthTest);
	const bool write = test && rs.has(rs_enable::kDepthWrite);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(test ? compare(rs.depth_func) : GL_ALWAYS);
	glDepthMask(write ? GL_TRUE : GL_FALSE);
	if (rs.has(rs_enable::kAlphaBlend)) {
		glEnable(GL_BLEND);
		glBlendFuncSeparate(blend_factor(rs.src_blend), blend_factor(rs.dst_blend), GL_ONE, GL_ZERO);
	} else {
		glDisable(GL_BLEND);
	}
	glFrontFace(GL_CCW);
	if (rs.cull == CullMode::None) {
		glDisable(GL_CULL_FACE);
	} else {
		glEnable(GL_CULL_FACE);
		const bool back = (rs.cull == CullMode::CW) != flip_cull;
		glCullFace(back ? GL_BACK : GL_FRONT);
	}
	const bool point = rs.has(rs_enable::kPointSampling);
	glBindSampler(0, sampler(rs.stage[0].address_u, rs.stage[0].address_v, point));
	glBindSampler(1, sampler(rs.stage[1].address_u, rs.stage[1].address_v, point));
}

void StateCache::set_scene(const SceneUniforms& s) {
	scene_ = s;
	upload_scene();
}

void StateCache::set_draw(const DrawUniforms& d) {
	draw_ = d;
	upload_draw();
}

void StateCache::set_texture(int slot, const TexRef& t) {
	glActiveTexture(GLenum(GL_TEXTURE0 + slot));
	glBindTexture(GL_TEXTURE_2D, t ? t->id : white_->id);
	bound_[slot & 1] = t;
	glActiveTexture(GL_TEXTURE0);
}

void StateCache::layout(VertexKind kind, size_t base) {
	glBindVertexArray(vao_);
	const auto off = [&](size_t o) { return reinterpret_cast<const void*>(base + o); };
	const GLsizei stride = kind == VertexKind::Posed ? 32 : kind == VertexKind::Colored ? 36 : 44;
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, off(0));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, off(12));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, off(24));
	if (kind == VertexKind::Posed) {
		glDisableVertexAttribArray(3);
		glVertexAttrib4f(3, 1, 1, 1, 1);
	} else {
		glEnableVertexAttribArray(3);
		glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, off(32));
	}
	glEnableVertexAttribArray(4);
	glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, stride, off(kind == VertexKind::Colored2 ? 36 : 24));
}

void StateCache::use_vertices(const void* data, size_t bytes, VertexKind kind) {
	glBindVertexArray(vao_);
	glBindBuffer(GL_ARRAY_BUFFER, stream_);
	if (bytes > stream_cap_) {
		stream_cap_ = std::max(bytes, stream_cap_ * 2);
		glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(stream_cap_), nullptr, GL_STREAM_DRAW);
	} else {
		glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(stream_cap_), nullptr, GL_STREAM_DRAW);  // orphan
	}
	glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(bytes), data);
	layout(kind, 0);
}

void StateCache::use_buffer(const BufRef& b, size_t offset, VertexKind kind) {
	glBindVertexArray(vao_);
	if (b) b->sync();
	glBindBuffer(GL_ARRAY_BUFFER, b ? b->id : 0);
	layout(kind, offset);
}

// ------------------------------------------------------------------------------------------------- Encoder

void Encoder::bind(const RenderState& rs, VertexKind kind, bool no_hdr, bool flip_cull) {
	kind_ = kind;
	states_->bind(rs, kind, no_hdr, flip_cull);
}
void Encoder::scene(const SceneUniforms& s) { states_->set_scene(s); }
void Encoder::draw_uniforms(const DrawUniforms& d) { states_->set_draw(d); }
void Encoder::texture(int slot, const TexRef& t) { states_->set_texture(slot, t); }
void Encoder::vertex_buffer(const BufRef& b, size_t offset) {
	vb_ = b, vb_offset_ = offset, bytes_ = nullptr, bytes_len_ = 0;
}
void Encoder::vertex_bytes(const void* data, size_t bytes) {
	bytes_ = data, bytes_len_ = bytes, vb_.reset();
}
void Encoder::no_cull() { glDisable(GL_CULL_FACE); }

void Encoder::draw(GLenum prim, int start, int count) {
	if (count <= 0) return;
	if (bytes_) states_->use_vertices(bytes_, bytes_len_, kind_);
	else states_->use_buffer(vb_, vb_offset_, kind_);
	glDrawArrays(prim, start, count);
}

void Encoder::draw_indexed(GLenum prim, int count, const BufRef& indices16, size_t index_offset_bytes, GLenum type) {
	if (count <= 0 || !indices16) return;
	if (bytes_) states_->use_vertices(bytes_, bytes_len_, kind_);
	else states_->use_buffer(vb_, vb_offset_, kind_);
	indices16->sync();
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices16->id);
	glDrawElements(prim, count, type, reinterpret_cast<const void*>(index_offset_bytes));
}

void Encoder::draw_indexed(GLenum prim, int count, const uint16_t* indices) {
	if (count <= 0) return;
	auto ib = make_buffer(indices, size_t(count) * 2);  // buffers are untyped: bound as the element buffer when drawing
	draw_indexed(prim, count, ib, 0);
}

// ------------------------------------------------------------------------------------------------- post

namespace {

const char* kQuadVs = R"(#version 330 core
out vec2 v_uv;
void main() {
	vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
	gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
	v_uv = p;  // GL render targets have their origin at the bottom left
}
)";

const char* kPostCommon = R"(#version 330 core
in vec2 v_uv;
const vec3 kLuminance = vec3(0.3, 0.59, 0.11);
uniform vec4 u_tint;
uniform float u_exposure, u_white_point, u_threshold, u_min_luminance, u_saturation, u_strength, u_tightness;
uniform vec2 u_screen_size, u_direction;
uniform sampler2D s0;
uniform sampler2D s1;
)";

const char* kLuminanceFs = R"(
out vec4 out_color;
void main() { out_color = vec4(max(0.0, dot(texture(s0, v_uv).rgb, kLuminance))); }
)";

const char* kTonemapFs = R"(
layout(location = 0) out vec4 out_toned;
layout(location = 1) out vec4 out_bright;
vec3 filmic(vec3 x) { return ((0.15 * x + 0.05) * x + 0.004) / ((0.15 * x + 0.5) * x + 0.06) - (0.02 / 0.3); }
void main() {
	vec3 src = texture(s0, v_uv).rgb;
	float avg = max(textureLod(s1, vec2(0.5), 9.0).r, u_min_luminance);  // the 512 x 512 target's 1 x 1 mip
	vec3 c = filmic(u_exposure * src) / filmic(vec3(avg * u_white_point));
	float l = dot(c, kLuminance);
	out_toned = vec4(clamp(mix(vec3(l), c, u_saturation) * mix(vec3(1.0), u_tint.rgb, u_tint.w), 0.0, 1.0), 1.0);
	vec3 b = l > 0.0 ? u_strength * pow(max(c, vec3(0.0)), vec3(u_tightness)) * max(0.0, l - u_threshold) / l : vec3(0.0);
	out_bright = vec4(clamp(b, 0.0, 1.0), 1.0);
}
)";

const char* kBlurFs = R"(
out vec4 out_color;
const float kKernel[9] = float[9](0.0001338302257648854, 0.004431848411938008, 0.05399096651318806, 0.24197072451914337,
                                  0.3989422804014327, 0.24197072451914337, 0.05399096651318806, 0.004431848411938008,
                                  0.0001338302257648854);
void main() {
	vec2 st = 3.0 / u_screen_size;
	vec3 sum = vec3(0.0);
	for (int i = 0; i < 9; i++) {
		// Metal's v grows downward; GL's upward: mirror the vertical smear so it still runs down the screen.
		vec2 dir = vec2(u_direction.x, -u_direction.y);
		vec2 uv = clamp(v_uv + dir * st * float(i - 4) * (float(i) / 2.0), 0.0, 1.0);
		sum += kKernel[i] * texture(s0, uv).rgb;
	}
	out_color = vec4(sum, 1.0);
}
)";

// The bloom sits in the bright target's quarter that the vertical pass drew into (GL: bottom left = Metal's top left).
const char* kBlendFs = R"(
out vec4 out_color;
void main() {
	vec3 c = 1.0 - (1.0 - texture(s0, v_uv * 0.5).rgb) * (1.0 - texture(s1, v_uv).rgb);
	out_color = vec4(c, 1.0);
}
)";

const char* kCopyFs = R"(
out vec4 out_color;
void main() { out_color = vec4(texture(s0, v_uv).rgb, 1.0); }
)";

}  // namespace

bool PostProcess::init(std::string& error) {
	auto make = [&](const char* fs, std::vector<std::pair<int, const char*>> outs = {{0, "out_color"}}) {
		std::string err;
		GLuint p = make_program(kQuadVs, std::string(kPostCommon) + fs, err, {}, outs);
		if (!p && error.empty()) error = "post shader: " + err;
		if (p) {
			glUseProgram(p);
			glUniform1i(glGetUniformLocation(p, "s0"), 0);
			glUniform1i(glGetUniformLocation(p, "s1"), 1);
		}
		return p;
	};
	luminance_ = make(kLuminanceFs);
	tonemap_ = make(kTonemapFs, {});
	blur_ = make(kBlurFs);
	blend_ = make(kBlendFs);
	copy_ = make(kCopyFs);
	glGenVertexArrays(1, &vao_);
	glGenFramebuffers(1, &fbo_);
	glGenSamplers(1, &sampler_);
	glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
	glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	return luminance_ && tonemap_ && blur_ && blend_ && copy_;
}

void PostProcess::ensure(int w, int h) {
	if (!lum_) lum_ = make_target(512, 512, GL_R16F, GL_RED, GL_FLOAT, true);
	if (toned_ && w_ == w && h_ == h) return;
	w_ = w, h_ = h;
	toned_ = make_target(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
	bright_ = make_target(w, h, GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV);
	ping_ = make_target(std::max(w / 2, 1), std::max(h / 2, 1), GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV);
}

void PostProcess::encode(GLuint hdr, int w, int h, const Output& out, const ToneMapParams& t, bool bloom) {
	const GLuint output_fbo = out.fbo;
	ensure(w, h);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_CULL_FACE);
	glDepthMask(GL_FALSE);
	glBindVertexArray(vao_);
	glBindSampler(0, sampler_);
	glBindSampler(1, sampler_);
	auto target = [&](std::initializer_list<GLuint> texs, int vw, int vh) {
		glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
		GLenum bufs[2];
		int i = 0;
		for (GLuint tx : texs) {
			glFramebufferTexture2D(GL_FRAMEBUFFER, GLenum(GL_COLOR_ATTACHMENT0 + i), GL_TEXTURE_2D, tx, 0);
			bufs[i] = GLenum(GL_COLOR_ATTACHMENT0 + i);
			i++;
		}
		if (i < 2) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
		glDrawBuffers(i, bufs);
		glViewport(0, 0, vw, vh);
	};
	auto tex = [](int slot, GLuint id) {
		glActiveTexture(GLenum(GL_TEXTURE0 + slot));
		glBindTexture(GL_TEXTURE_2D, id);
	};
	auto draw = [] { glDrawArrays(GL_TRIANGLES, 0, 3); };

	target({lum_->id}, 512, 512);
	glUseProgram(luminance_);
	tex(0, hdr);
	draw();
	glBindTexture(GL_TEXTURE_2D, lum_->id);
	glGenerateMipmap(GL_TEXTURE_2D);

	target({toned_->id, bright_->id}, w, h);
	glUseProgram(tonemap_);
	auto u = [&](GLuint p, const char* n) { return glGetUniformLocation(p, n); };
	glUniform4fv(u(tonemap_, "u_tint"), 1, &t.tint.x);
	glUniform1f(u(tonemap_, "u_exposure"), t.exposure);
	glUniform1f(u(tonemap_, "u_white_point"), t.white_point);
	glUniform1f(u(tonemap_, "u_threshold"), t.threshold);
	glUniform1f(u(tonemap_, "u_min_luminance"), t.min_luminance);
	glUniform1f(u(tonemap_, "u_saturation"), t.saturation);
	glUniform1f(u(tonemap_, "u_strength"), t.strength);
	glUniform1f(u(tonemap_, "u_tightness"), t.tightness);
	tex(0, hdr);
	tex(1, lum_->id);
	draw();

	auto to_output = [&] {
		glBindFramebuffer(GL_FRAMEBUFFER, output_fbo);
		if (output_fbo == 0) glDrawBuffer(GL_BACK);
		glViewport(0, 0, w, h);
	};
	if (!bloom) {
		to_output();
		glUseProgram(copy_);
		tex(0, toned_->id);
		draw();
	} else {
		target({ping_->id}, w / 2, h / 2);
		glUseProgram(blur_);
		glUniform2f(u(blur_, "u_screen_size"), float(w), float(h));
		glUniform2f(u(blur_, "u_direction"), 1, 0);
		tex(0, bright_->id);
		draw();
		target({bright_->id}, w / 2, h / 2);
		glUniform2f(u(blur_, "u_direction"), 0, 1);
		tex(0, ping_->id);
		draw();
		to_output();
		glUseProgram(blend_);
		tex(0, bright_->id);
		tex(1, toned_->id);
		draw();
	}
	glActiveTexture(GL_TEXTURE0);
	glBindSampler(0, 0);
	glBindSampler(1, 0);
}

ToneMapParams tonemap_params(const ToneMapSettings& s) {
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

// ------------------------------------------------------------------------------------------------- targets

void SceneTargets::ensure(int w, int h) {
	if (hdr_ && w_ == w && h_ == h) return;
	w_ = w, h_ = h;
	hdr_ = make_target(w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT);
	if (!fbo_) glGenFramebuffers(1, &fbo_);
	if (depth_) glDeleteRenderbuffers(1, &depth_);
	glGenRenderbuffers(1, &depth_);
	glBindRenderbuffer(GL_RENDERBUFFER, depth_);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, w, h);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdr_->id, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) std::fprintf(stderr, "scene framebuffer incomplete\n");
}

void begin_overlay(const Output& out, int w, int h) {
	glBindFramebuffer(GL_FRAMEBUFFER, out.fbo);
	glViewport(0, 0, w, h);
}

void begin_clear(const Output& out, int w, int h, float r, float g, float b, float a) {
	glBindFramebuffer(GL_FRAMEBUFFER, out.fbo);
	glViewport(0, 0, w, h);
	glClearColor(r, g, b, a);
	glClear(GL_COLOR_BUFFER_BIT);
}

void SceneTargets::begin_scene(float r, float g, float b, float a) {
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	const GLenum buf = GL_COLOR_ATTACHMENT0;
	glDrawBuffers(1, &buf);
	glViewport(0, 0, w_, h_);
	glDepthMask(GL_TRUE);
	glClearColor(r, g, b, a);
	glClearDepth(1.0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void RenderTarget::ensure(int w, int h, bool depth) {
	const GLenum internal = GL_RGBA8;
	if (color_ && w_ == w && h_ == h && internal_ == internal && has_depth_ == depth) return;
	w_ = w, h_ = h, internal_ = internal, has_depth_ = depth;
	const GLenum type = internal == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
	color_ = make_target(w, h, internal, GL_RGBA, type);
	if (!fbo_) glGenFramebuffers(1, &fbo_);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_->id, 0);
	if (depth_) glDeleteRenderbuffers(1, &depth_), depth_ = 0;
	if (depth) {
		glGenRenderbuffers(1, &depth_);
		glBindRenderbuffer(GL_RENDERBUFFER, depth_);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, w, h);
	}
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
}

void RenderTarget::begin(float r, float g, float b, float a) {
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	const GLenum buf = GL_COLOR_ATTACHMENT0;
	glDrawBuffers(1, &buf);
	glViewport(0, 0, w_, h_);
	glDepthMask(GL_TRUE);
	glClearColor(r, g, b, a);
	glClearDepth(1.0);
	glClear(GL_COLOR_BUFFER_BIT | (has_depth_ ? GL_DEPTH_BUFFER_BIT : 0));
}

std::vector<uint8_t> RenderTarget::read() const {
	std::vector<uint8_t> px(size_t(w_) * size_t(h_) * 4), out(px.size());
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
	for (int y = 0; y < h_; y++) std::memcpy(&out[size_t(y) * size_t(w_) * 4], &px[size_t(h_ - 1 - y) * size_t(w_) * 4], size_t(w_) * 4);
	for (size_t i = 3; i < out.size(); i += 4) out[i] = 255;  // opaque, as the Metal backend's read()
	return out;
}

}  // namespace ron::gfx
