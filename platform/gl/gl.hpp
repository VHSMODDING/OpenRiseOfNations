// OpenGL 3.3 core entry points. macOS links them directly (OpenGL.framework, core profile 4.1); Windows and Linux load
// everything above GL 1.1 at start-up through SDL_GL_GetProcAddress (gl_load()).
#pragma once

#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/gl3.h>
#define RON_GL_DIRECT 1
#else
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <GL/gl.h>
#include <GL/glext.h>

// Functions above OpenGL 1.1 (opengl32.dll on Windows exports only 1.1).
#define RON_GL_FUNCS(X)                                                        \
	X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                                 \
	X(PFNGLGENBUFFERSPROC, glGenBuffers)                                       \
	X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                                 \
	X(PFNGLBINDBUFFERPROC, glBindBuffer)                                       \
	X(PFNGLBUFFERDATAPROC, glBufferData)                                       \
	X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                                 \
	X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                             \
	X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                             \
	X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)                       \
	X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)             \
	X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)           \
	X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                     \
	X(PFNGLVERTEXATTRIB4FPROC, glVertexAttrib4f)                               \
	X(PFNGLCREATESHADERPROC, glCreateShader)                                   \
	X(PFNGLSHADERSOURCEPROC, glShaderSource)                                   \
	X(PFNGLCOMPILESHADERPROC, glCompileShader)                                 \
	X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                     \
	X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                           \
	X(PFNGLDELETESHADERPROC, glDeleteShader)                                   \
	X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                                 \
	X(PFNGLATTACHSHADERPROC, glAttachShader)                                   \
	X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                     \
	X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                   \
	X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                         \
	X(PFNGLUSEPROGRAMPROC, glUseProgram)                                       \
	X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                                 \
	X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                       \
	X(PFNGLBINDFRAGDATALOCATIONPROC, glBindFragDataLocation)                   \
	X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                       \
	X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex)                   \
	X(PFNGLUNIFORMBLOCKBINDINGPROC, glUniformBlockBinding)                     \
	X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase)                               \
	X(PFNGLUNIFORM1IPROC, glUniform1i)                                         \
	X(PFNGLUNIFORM1FPROC, glUniform1f)                                         \
	X(PFNGLUNIFORM2FPROC, glUniform2f)                                         \
	X(PFNGLUNIFORM4FPROC, glUniform4f)                                         \
	X(PFNGLUNIFORM4FVPROC, glUniform4fv)                                       \
	X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv)                           \
	X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                               \
	X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                             \
	X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                       \
	X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                             \
	X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                   \
	X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)               \
	X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers)                           \
	X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers)                     \
	X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer)                           \
	X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage)                     \
	X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)             \
	X(PFNGLDRAWBUFFERSPROC, glDrawBuffers)                                     \
	X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)                         \
	X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                             \
	X(PFNGLGENSAMPLERSPROC, glGenSamplers)                                     \
	X(PFNGLBINDSAMPLERPROC, glBindSampler)                                     \
	X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri)                         \
	X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf)                         \
	X(PFNGLDRAWELEMENTSBASEVERTEXPROC, glDrawElementsBaseVertex)

#define RON_GL_DECLARE(type, name) extern type ron_##name;
RON_GL_FUNCS(RON_GL_DECLARE)
#undef RON_GL_DECLARE

// The rest of the code calls the usual names.
#define glActiveTexture ron_glActiveTexture
#define glGenBuffers ron_glGenBuffers
#define glDeleteBuffers ron_glDeleteBuffers
#define glBindBuffer ron_glBindBuffer
#define glBufferData ron_glBufferData
#define glBufferSubData ron_glBufferSubData
#define glGenVertexArrays ron_glGenVertexArrays
#define glBindVertexArray ron_glBindVertexArray
#define glDeleteVertexArrays ron_glDeleteVertexArrays
#define glEnableVertexAttribArray ron_glEnableVertexAttribArray
#define glDisableVertexAttribArray ron_glDisableVertexAttribArray
#define glVertexAttribPointer ron_glVertexAttribPointer
#define glVertexAttrib4f ron_glVertexAttrib4f
#define glCreateShader ron_glCreateShader
#define glShaderSource ron_glShaderSource
#define glCompileShader ron_glCompileShader
#define glGetShaderiv ron_glGetShaderiv
#define glGetShaderInfoLog ron_glGetShaderInfoLog
#define glDeleteShader ron_glDeleteShader
#define glCreateProgram ron_glCreateProgram
#define glAttachShader ron_glAttachShader
#define glLinkProgram ron_glLinkProgram
#define glGetProgramiv ron_glGetProgramiv
#define glGetProgramInfoLog ron_glGetProgramInfoLog
#define glUseProgram ron_glUseProgram
#define glDeleteProgram ron_glDeleteProgram
#define glBindAttribLocation ron_glBindAttribLocation
#define glBindFragDataLocation ron_glBindFragDataLocation
#define glGetUniformLocation ron_glGetUniformLocation
#define glGetUniformBlockIndex ron_glGetUniformBlockIndex
#define glUniformBlockBinding ron_glUniformBlockBinding
#define glBindBufferBase ron_glBindBufferBase
#define glUniform1i ron_glUniform1i
#define glUniform1f ron_glUniform1f
#define glUniform2f ron_glUniform2f
#define glUniform4f ron_glUniform4f
#define glUniform4fv ron_glUniform4fv
#define glUniformMatrix4fv ron_glUniformMatrix4fv
#define glGenerateMipmap ron_glGenerateMipmap
#define glGenFramebuffers ron_glGenFramebuffers
#define glDeleteFramebuffers ron_glDeleteFramebuffers
#define glBindFramebuffer ron_glBindFramebuffer
#define glFramebufferTexture2D ron_glFramebufferTexture2D
#define glCheckFramebufferStatus ron_glCheckFramebufferStatus
#define glGenRenderbuffers ron_glGenRenderbuffers
#define glDeleteRenderbuffers ron_glDeleteRenderbuffers
#define glBindRenderbuffer ron_glBindRenderbuffer
#define glRenderbufferStorage ron_glRenderbufferStorage
#define glFramebufferRenderbuffer ron_glFramebufferRenderbuffer
#define glDrawBuffers ron_glDrawBuffers
#define glBlendFuncSeparate ron_glBlendFuncSeparate
#define glBlitFramebuffer ron_glBlitFramebuffer
#define glGenSamplers ron_glGenSamplers
#define glBindSampler ron_glBindSampler
#define glSamplerParameteri ron_glSamplerParameteri
#define glSamplerParameterf ron_glSamplerParameterf
#define glDrawElementsBaseVertex ron_glDrawElementsBaseVertex
#endif

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace ron::gfx {
// Loads the entry points (after the context is current). Returns false and names the first missing one.
bool gl_load(const char** missing);
}  // namespace ron::gfx
