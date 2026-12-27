// gl_api.h — the OpenGL 3.3 core / GLES 3.0 subset the renderer uses, on every platform.
//
// macOS links GL directly (system headers). Windows and Linux load the entry points at runtime
// through SDL_GL_GetProcAddress (gl_api.c): no loader library to vendor, and the list below is
// the whole GL surface the renderer is allowed to touch. The shaders stay inside the GL 3.3 core
// ∩ GLES 3.0 intersection (slosh src/gfx.c), which keeps a GLES port open.
#pragma once

#if defined(__ANDROID__)
#include <GLES3/gl32.h>
#include "gl_android.h"
#define GFX_GLSL_PRELUDE "#version 300 es\nprecision highp float;\nprecision highp int;\n"
#define SM_GL_DIRECT 1
#elif defined(__APPLE__)
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/gl3.h>
#define GFX_GLSL_PRELUDE "#version 330 core\n"
#define SM_GL_DIRECT 1
#else
#include <SDL3/SDL_opengl.h>
#define GFX_GLSL_PRELUDE "#version 330 core\n"

// X(name, PFN type) for every entry point we use.
#define SM_GL_FUNCS(X)                                                        \
    X(glActiveTexture, PFNGLACTIVETEXTUREPROC)                                \
    X(glAttachShader, PFNGLATTACHSHADERPROC)                                  \
    X(glBindBuffer, PFNGLBINDBUFFERPROC)                                      \
    X(glBindFramebuffer, PFNGLBINDFRAMEBUFFERPROC)                            \
    X(glBindVertexArray, PFNGLBINDVERTEXARRAYPROC)                            \
    X(glBlendEquation, PFNGLBLENDEQUATIONPROC)                                \
    X(glBlendEquationSeparate, PFNGLBLENDEQUATIONSEPARATEPROC)                \
    X(glBlendFuncSeparate, PFNGLBLENDFUNCSEPARATEPROC)                        \
    X(glBufferData, PFNGLBUFFERDATAPROC)                                      \
    X(glBufferSubData, PFNGLBUFFERSUBDATAPROC)                                \
    X(glCompileShader, PFNGLCOMPILESHADERPROC)                                \
    X(glCompressedTexImage3D, PFNGLCOMPRESSEDTEXIMAGE3DPROC)                  \
    X(glCompressedTexSubImage3D, PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC)            \
    X(glCreateProgram, PFNGLCREATEPROGRAMPROC)                                \
    X(glCreateShader, PFNGLCREATESHADERPROC)                                  \
    X(glDeleteBuffers, PFNGLDELETEBUFFERSPROC)                                \
    X(glDeleteProgram, PFNGLDELETEPROGRAMPROC)                                \
    X(glDeleteShader, PFNGLDELETESHADERPROC)                                  \
    X(glDeleteVertexArrays, PFNGLDELETEVERTEXARRAYSPROC)                      \
    X(glEnableVertexAttribArray, PFNGLENABLEVERTEXATTRIBARRAYPROC)            \
    X(glGenBuffers, PFNGLGENBUFFERSPROC)                                      \
    X(glGenVertexArrays, PFNGLGENVERTEXARRAYSPROC)                            \
    X(glGetProgramInfoLog, PFNGLGETPROGRAMINFOLOGPROC)                        \
    X(glGetProgramiv, PFNGLGETPROGRAMIVPROC)                                  \
    X(glGetShaderInfoLog, PFNGLGETSHADERINFOLOGPROC)                          \
    X(glGetShaderiv, PFNGLGETSHADERIVPROC)                                    \
    X(glGetStringi, PFNGLGETSTRINGIPROC)                                      \
    X(glGetUniformLocation, PFNGLGETUNIFORMLOCATIONPROC)                      \
    X(glLinkProgram, PFNGLLINKPROGRAMPROC)                                    \
    X(glShaderSource, PFNGLSHADERSOURCEPROC)                                  \
    X(glTexImage3D, PFNGLTEXIMAGE3DPROC)                                      \
    X(glTexSubImage3D, PFNGLTEXSUBIMAGE3DPROC)                                \
    X(glUniform1f, PFNGLUNIFORM1FPROC)                                        \
    X(glUniform1i, PFNGLUNIFORM1IPROC)                                        \
    X(glUniform2i, PFNGLUNIFORM2IPROC)                                        \
    X(glUniform3fv, PFNGLUNIFORM3FVPROC)                                      \
    X(glUniform4fv, PFNGLUNIFORM4FVPROC)                                      \
    X(glUniform4iv, PFNGLUNIFORM4IVPROC)                                      \
    X(glUniformMatrix4fv, PFNGLUNIFORMMATRIX4FVPROC)                          \
    X(glUseProgram, PFNGLUSEPROGRAMPROC)                                      \
    X(glBindRenderbuffer, PFNGLBINDRENDERBUFFERPROC)                          \
    X(glCheckFramebufferStatus, PFNGLCHECKFRAMEBUFFERSTATUSPROC)              \
    X(glDeleteFramebuffers, PFNGLDELETEFRAMEBUFFERSPROC)                      \
    X(glDeleteRenderbuffers, PFNGLDELETERENDERBUFFERSPROC)                    \
    X(glFramebufferRenderbuffer, PFNGLFRAMEBUFFERRENDERBUFFERPROC)            \
    X(glFramebufferTexture2D, PFNGLFRAMEBUFFERTEXTURE2DPROC)                  \
    X(glGenFramebuffers, PFNGLGENFRAMEBUFFERSPROC)                            \
    X(glGenRenderbuffers, PFNGLGENRENDERBUFFERSPROC)                          \
    X(glRenderbufferStorage, PFNGLRENDERBUFFERSTORAGEPROC)                    \
    X(glUniform2fv, PFNGLUNIFORM2FVPROC)                                      \
    X(glUniform2iv, PFNGLUNIFORM2IVPROC)                                      \
    X(glUniform2f, PFNGLUNIFORM2FPROC)                                        \
    X(glUniform3f, PFNGLUNIFORM3FPROC)                                        \
    X(glUniform4f, PFNGLUNIFORM4FPROC)                                        \
    X(glBlitFramebuffer, PFNGLBLITFRAMEBUFFERPROC)                            \
    X(glMapBufferRange, PFNGLMAPBUFFERRANGEPROC)                              \
    X(glUnmapBuffer, PFNGLUNMAPBUFFERPROC)                                    \
    X(glGenerateMipmap, PFNGLGENERATEMIPMAPPROC)                              \
    X(glDetachShader, PFNGLDETACHSHADERPROC) \
    X(glGenQueries, PFNGLGENQUERIESPROC) \
    X(glDeleteQueries, PFNGLDELETEQUERIESPROC) \
    X(glBeginQuery, PFNGLBEGINQUERYPROC) \
    X(glEndQuery, PFNGLENDQUERYPROC) \
    X(glGetQueryObjectiv, PFNGLGETQUERYOBJECTIVPROC) \
    X(glGetQueryObjectui64v, PFNGLGETQUERYOBJECTUI64VPROC) \
    X(glQueryCounter, PFNGLQUERYCOUNTERPROC) \
    X(glFenceSync, PFNGLFENCESYNCPROC) \
    X(glClientWaitSync, PFNGLCLIENTWAITSYNCPROC) \
    X(glDeleteSync, PFNGLDELETESYNCPROC) \
    X(glVertexAttribPointer, PFNGLVERTEXATTRIBPOINTERPROC)

#define SM_GL_DECLARE(name, type) extern type sm_##name;
SM_GL_FUNCS(SM_GL_DECLARE)
#undef SM_GL_DECLARE
#define glActiveTexture sm_glActiveTexture
#define glUniform2iv sm_glUniform2iv
#define glDetachShader sm_glDetachShader
#define glGenQueries sm_glGenQueries
#define glDeleteQueries sm_glDeleteQueries
#define glBeginQuery sm_glBeginQuery
#define glEndQuery sm_glEndQuery
#define glGetQueryObjectiv sm_glGetQueryObjectiv
#define glGetQueryObjectui64v sm_glGetQueryObjectui64v
#define glQueryCounter sm_glQueryCounter
#define glFenceSync sm_glFenceSync
#define glClientWaitSync sm_glClientWaitSync
#define glDeleteSync sm_glDeleteSync
#define glUniform2f sm_glUniform2f
#define glUniform3f sm_glUniform3f
#define glUniform4f sm_glUniform4f
#define glBlitFramebuffer sm_glBlitFramebuffer
#define glMapBufferRange sm_glMapBufferRange
#define glUnmapBuffer sm_glUnmapBuffer
#define glGenerateMipmap sm_glGenerateMipmap
#define glUniform2fv sm_glUniform2fv
#define glRenderbufferStorage sm_glRenderbufferStorage
#define glGenRenderbuffers sm_glGenRenderbuffers
#define glGenFramebuffers sm_glGenFramebuffers
#define glFramebufferTexture2D sm_glFramebufferTexture2D
#define glFramebufferRenderbuffer sm_glFramebufferRenderbuffer
#define glDeleteRenderbuffers sm_glDeleteRenderbuffers
#define glDeleteFramebuffers sm_glDeleteFramebuffers
#define glCheckFramebufferStatus sm_glCheckFramebufferStatus
#define glBindRenderbuffer sm_glBindRenderbuffer
#define glAttachShader sm_glAttachShader
#define glBindBuffer sm_glBindBuffer
#define glBindFramebuffer sm_glBindFramebuffer
#define glBindVertexArray sm_glBindVertexArray
#define glBlendEquation sm_glBlendEquation
#define glBlendEquationSeparate sm_glBlendEquationSeparate
#define glBlendFuncSeparate sm_glBlendFuncSeparate
#define glBufferData sm_glBufferData
#define glBufferSubData sm_glBufferSubData
#define glCompileShader sm_glCompileShader
#define glCompressedTexImage3D sm_glCompressedTexImage3D
#define glCompressedTexSubImage3D sm_glCompressedTexSubImage3D
#define glCreateProgram sm_glCreateProgram
#define glCreateShader sm_glCreateShader
#define glDeleteBuffers sm_glDeleteBuffers
#define glDeleteProgram sm_glDeleteProgram
#define glDeleteShader sm_glDeleteShader
#define glDeleteVertexArrays sm_glDeleteVertexArrays
#define glEnableVertexAttribArray sm_glEnableVertexAttribArray
#define glGenBuffers sm_glGenBuffers
#define glGenVertexArrays sm_glGenVertexArrays
#define glGetProgramInfoLog sm_glGetProgramInfoLog
#define glGetProgramiv sm_glGetProgramiv
#define glGetShaderInfoLog sm_glGetShaderInfoLog
#define glGetShaderiv sm_glGetShaderiv
#define glGetStringi sm_glGetStringi
#define glGetUniformLocation sm_glGetUniformLocation
#define glLinkProgram sm_glLinkProgram
#define glShaderSource sm_glShaderSource
#define glTexImage3D sm_glTexImage3D
#define glTexSubImage3D sm_glTexSubImage3D
#define glUniform1f sm_glUniform1f
#define glUniform1i sm_glUniform1i
#define glUniform2i sm_glUniform2i
#define glUniform3fv sm_glUniform3fv
#define glUniform4fv sm_glUniform4fv
#define glUniform4iv sm_glUniform4iv
#define glUniformMatrix4fv sm_glUniformMatrix4fv
#define glUseProgram sm_glUseProgram
#define glVertexAttribPointer sm_glVertexAttribPointer
// GL 1.1 entry points (glClear, glViewport, glDrawArrays, glEnable, glReadPixels, ...) are
// exported by the system GL library and linked directly.
#endif

#include <stdbool.h>
// Load the entry points for the current context. Call once after the context is current.
bool gl_api_load(void);
