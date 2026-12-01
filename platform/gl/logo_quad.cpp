// OpenGL implementation of platform/common/logo_quad.
#include "logo_quad.hpp"

#include <cstdio>

namespace ron::gfx {

namespace {

const char* kLogoVs = R"(#version 330 core
uniform vec4 u_rect;   // x, y, w, h (UI px)
uniform vec4 u_view;   // view w, h
out vec2 v_uv;
void main() {
	vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
	vec2 p = u_rect.xy + c * u_rect.zw;
	gl_Position = vec4(p.x / u_view.x * 2.0 - 1.0, 1.0 - p.y / u_view.y * 2.0, 0.0, 1.0);
	v_uv = c;
}
)";
const char* kLogoFs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D diffuse_tex;
uniform sampler2D normal_tex;
uniform vec4 u_light;  // xyz, flip
out vec4 out_color;
void main() {
	vec4 c = texture(diffuse_tex, v_uv);
	vec3 n = texture(normal_tex, v_uv).xyz * 2.0 - 1.0;
	n.y *= u_light.w;
	n = normalize(n);
	float ndl = max(dot(n, normalize(u_light.xyz)), 0.0);
	vec3 h = normalize(normalize(u_light.xyz) + vec3(0, 0, 1));
	float spec = pow(max(dot(n, h), 0.0), 24.0) * 0.35;
	out_color = vec4(clamp(c.rgb * (0.42 + 0.78 * ndl) + spec * c.a, 0.0, 1.0), c.a);
}
)";
const char* kImageFs = R"(#version 330 core
in vec2 v_uv;
uniform sampler2D diffuse_tex;
uniform vec4 u_light;
out vec4 out_color;
void main() {
	if (u_light.x < 0.5) out_color = vec4(0.0, 0.0, 0.0, textureLod(diffuse_tex, v_uv, u_light.y).a * 0.6);
	else out_color = texture(diffuse_tex, v_uv);
}
)";

struct GlLogo {
	GLuint program = 0, sampler = 0, vao = 0;
};

}  // namespace

bool LogoQuad::init(LogoShader shader, std::string& error) {
	shader_ = shader;
	auto be = std::make_shared<GlLogo>();
	be->program = make_program(kLogoVs, shader == LogoShader::Bump ? kLogoFs : kImageFs, error);
	if (!be->program) return false;
	glUseProgram(be->program);
	glUniform1i(glGetUniformLocation(be->program, "diffuse_tex"), 0);
	glUniform1i(glGetUniformLocation(be->program, "normal_tex"), 1);
	glGenSamplers(1, &be->sampler);
	glSamplerParameteri(be->sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glSamplerParameteri(be->sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glSamplerParameteri(be->sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glSamplerParameteri(be->sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenVertexArrays(1, &be->vao);
	be_ = be;
	return true;
}

void LogoQuad::draw(const float rect[4], const float view[4], const float light[4], const TexRef& t0, const TexRef& t1,
                    bool premultiplied) {
	GlLogo* be = static_cast<GlLogo*>(be_.get());
	if (!be) return;
	glUseProgram(be->program);
	glUniform4fv(glGetUniformLocation(be->program, "u_rect"), 1, rect);
	glUniform4fv(glGetUniformLocation(be->program, "u_view"), 1, view);
	glUniform4fv(glGetUniformLocation(be->program, "u_light"), 1, light);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glBlendFuncSeparate(premultiplied ? GL_ONE : GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t0 ? t0->id : 0);
	glBindSampler(0, be->sampler);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, t1 ? t1->id : 0);
	glBindSampler(1, be->sampler);
	glActiveTexture(GL_TEXTURE0);
	glBindVertexArray(be->vao);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glBindSampler(0, 0);
	glBindSampler(1, 0);
	glDisable(GL_BLEND);
}

}  // namespace ron::gfx
