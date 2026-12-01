// The OpenGL part of the shared UI renderer (platform/common/ui): one program, five blend setups, two samplers.
#include "ui.hpp"

namespace ron::gfx {

namespace {

const char* kUiVs = R"(#version 330 core
in vec2 a_pos;
in vec2 a_uv;
in vec4 a_color;  // BGRA bytes of the 0xAARRGGBB colour
uniform vec4 u_view;  // UI width, height, 1 / texture width, 1 / texture height
out vec2 v_uv;
out vec4 v_color;
void main() {
	gl_Position = vec4(a_pos.x / u_view.x * 2.0 - 1.0, 1.0 - a_pos.y / u_view.y * 2.0, 0.0, 1.0);
	v_uv = a_uv * u_view.zw;
	v_color = a_color.bgra;
}
)";

const char* kUiFs = R"(#version 330 core
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D t;
uniform int u_mode;
uniform int u_test;
uniform float u_ref;
out vec4 out_color;
void main() {
	vec4 tx = texture(t, v_uv);
	vec4 d = v_color;
	vec3 c;
	float a;
	if (u_mode == 0) { c = tx.rgb * d.rgb; a = tx.a * d.a; }
	else if (u_mode == 1) { c = clamp(2.0 * tx.rgb * d.rgb, 0.0, 1.0); a = tx.a * d.a; }
	else if (u_mode == 2) { c = clamp(2.0 * tx.rgb * d.rgb, 0.0, 1.0); a = tx.a; }
	else if (u_mode == 3) { c = d.rgb; a = d.a; }
	else { c = tx.rgb; a = tx.a * d.a; }
	if (u_test == 1 && a <= u_ref) discard;
	if (u_test == 2 && a < u_ref) discard;
	out_color = vec4(c, a);
}
)";

struct GlUi {
	GLuint program = 0, vao = 0, vbo = 0, linear = 0, nearest = 0;
	GLint u_view = -1, u_mode = -1, u_test = -1, u_ref = -1;
};

}  // namespace

std::shared_ptr<void> ui_backend_init(std::string& error) {
	auto be = std::make_shared<GlUi>();
	std::string err;
	be->program = make_program(kUiVs, kUiFs, err, {{0, "a_pos"}, {1, "a_uv"}, {2, "a_color"}});
	if (!be->program) {
		error = "UI shader: " + err;
		return nullptr;
	}
	glUseProgram(be->program);
	glUniform1i(glGetUniformLocation(be->program, "t"), 0);
	be->u_view = glGetUniformLocation(be->program, "u_view");
	be->u_mode = glGetUniformLocation(be->program, "u_mode");
	be->u_test = glGetUniformLocation(be->program, "u_test");
	be->u_ref = glGetUniformLocation(be->program, "u_ref");
	glGenVertexArrays(1, &be->vao);
	glGenBuffers(1, &be->vbo);
	for (GLuint* s : {&be->linear, &be->nearest}) {
		glGenSamplers(1, s);
		glSamplerParameteri(*s, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glSamplerParameteri(*s, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		const GLint f = s == &be->linear ? GL_LINEAR : GL_NEAREST;
		glSamplerParameteri(*s, GL_TEXTURE_MIN_FILTER, f);
		glSamplerParameteri(*s, GL_TEXTURE_MAG_FILTER, f);
	}
	return be;
}

void ui_backend_draw(void* backend, const std::vector<UiVert>& verts, const std::vector<UiBatch>& batches, int ui_w, int ui_h,
                     int dw, int dh) {
	GlUi* be = static_cast<GlUi*>(backend);
	if (!be || verts.empty()) return;
	glViewport(0, 0, dw, dh);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDepthMask(GL_FALSE);
	glUseProgram(be->program);
	glBindVertexArray(be->vao);
	glBindBuffer(GL_ARRAY_BUFFER, be->vbo);
	glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(UiVert)), verts.data(), GL_STREAM_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(UiVert), reinterpret_cast<const void*>(0));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(UiVert), reinterpret_cast<const void*>(8));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(UiVert), reinterpret_cast<const void*>(16));
	glActiveTexture(GL_TEXTURE0);
	// Pipelines: 0 none, 1 alpha, 2 alphasat, 3 add, 4 multiply (alpha always ONE / ZERO, as d3dgl).
	static const GLenum src[5] = {GL_ONE, GL_SRC_ALPHA, GL_SRC_ALPHA_SATURATE, GL_SRC_ALPHA, GL_ZERO};
	static const GLenum dst[5] = {GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_SRC_COLOR};
	for (const UiBatch& b : batches) {
		if (b.pipe == 0) {
			glDisable(GL_BLEND);
		} else {
			glEnable(GL_BLEND);
			glBlendFuncSeparate(src[b.pipe], dst[b.pipe], GL_ONE, GL_ZERO);
		}
		glUniform4f(be->u_view, float(ui_w), float(ui_h), 1.0f / float(b.tex->w), 1.0f / float(b.tex->h));
		glUniform1i(be->u_mode, b.mode);
		glUniform1i(be->u_test, b.test);
		glUniform1f(be->u_ref, b.ref);
		glBindTexture(GL_TEXTURE_2D, b.tex->tex ? b.tex->tex->id : 0);
		glBindSampler(0, b.point ? be->nearest : be->linear);
		glDrawArrays(GL_TRIANGLES, GLint(b.first), GLsizei(b.count));
	}
	glBindSampler(0, 0);
	glDisable(GL_BLEND);
}

}  // namespace ron::gfx
