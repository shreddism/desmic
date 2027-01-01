// The functions of OpenGL 3.3 that are used. On Windows, this brings in windows.h with its macros,
// so it's only for source files.
#pragma once
#include <SDL3/SDL_opengl.h>

#include <cstddef>

namespace desmic {

// Loaded at run time, so nothing here depends on how the platform links OpenGL.
#define DESMIC_GL_FUNCTIONS(F)                                                                 \
    F(void, ActiveTexture, GLenum)                                                             \
    F(void, AttachShader, GLuint, GLuint)                                                      \
    F(void, BindBuffer, GLenum, GLuint)                                                        \
    F(void, BindFramebuffer, GLenum, GLuint)                                                   \
    F(void, BindRenderbuffer, GLenum, GLuint)                                                  \
    F(void, BindTexture, GLenum, GLuint)                                                       \
    F(void, BindVertexArray, GLuint)                                                           \
    F(void, BlendEquation, GLenum)                                                             \
    F(void, BlendFunc, GLenum, GLenum)                                                         \
    F(void, BlendFuncSeparate, GLenum, GLenum, GLenum, GLenum)                                 \
    F(void, BlitFramebuffer, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint,           \
      GLbitfield, GLenum)                                                                      \
    F(void, BufferData, GLenum, GLsizeiptr, const void*, GLenum)                               \
    F(void, BufferSubData, GLenum, GLintptr, GLsizeiptr, const void*)                          \
    F(GLenum, CheckFramebufferStatus, GLenum)                                                  \
    F(void, Clear, GLbitfield)                                                                 \
    F(void, ClearColor, GLfloat, GLfloat, GLfloat, GLfloat)                                    \
    F(void, CompileShader, GLuint)                                                             \
    F(GLuint, CreateProgram)                                                                   \
    F(GLuint, CreateShader, GLenum)                                                            \
    F(void, DeleteBuffers, GLsizei, const GLuint*)                                             \
    F(void, DeleteFramebuffers, GLsizei, const GLuint*)                                        \
    F(void, DeleteProgram, GLuint)                                                             \
    F(void, DeleteRenderbuffers, GLsizei, const GLuint*)                                       \
    F(void, DeleteShader, GLuint)                                                              \
    F(void, DeleteTextures, GLsizei, const GLuint*)                                            \
    F(void, DeleteVertexArrays, GLsizei, const GLuint*)                                        \
    F(void, DepthFunc, GLenum)                                                                 \
    F(void, DepthMask, GLboolean)                                                              \
    F(void, Disable, GLenum)                                                                   \
    F(void, DisableVertexAttribArray, GLuint)                                                  \
    F(void, DrawArrays, GLenum, GLint, GLsizei)                                                \
    F(void, DrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)                              \
    F(void, DrawBuffers, GLsizei, const GLenum*)                                               \
    F(void, DrawElements, GLenum, GLsizei, GLenum, const void*)                                \
    F(void, Enable, GLenum)                                                                    \
    F(void, EnableVertexAttribArray, GLuint)                                                   \
    F(void, FramebufferRenderbuffer, GLenum, GLenum, GLenum, GLuint)                           \
    F(void, FramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)                       \
    F(void, GenBuffers, GLsizei, GLuint*)                                                      \
    F(void, GenFramebuffers, GLsizei, GLuint*)                                                 \
    F(void, GenRenderbuffers, GLsizei, GLuint*)                                                \
    F(void, GenTextures, GLsizei, GLuint*)                                                     \
    F(void, GenVertexArrays, GLsizei, GLuint*)                                                 \
    F(void, GetIntegerv, GLenum, GLint*)                                                       \
    F(void, GetProgramInfoLog, GLuint, GLsizei, GLsizei*, char*)                               \
    F(void, GetProgramiv, GLuint, GLenum, GLint*)                                              \
    F(void, GetShaderInfoLog, GLuint, GLsizei, GLsizei*, char*)                                \
    F(void, GetShaderiv, GLuint, GLenum, GLint*)                                               \
    F(GLint, GetUniformLocation, GLuint, const char*)                                          \
    F(void, LinkProgram, GLuint)                                                               \
    F(void, ReadBuffer, GLenum)                                                                \
    F(void, RenderbufferStorageMultisample, GLenum, GLsizei, GLenum, GLsizei, GLsizei)         \
    F(void, Scissor, GLint, GLint, GLsizei, GLsizei)                                           \
    F(void, ShaderSource, GLuint, GLsizei, const char* const*, const GLint*)                   \
    F(void, TexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum,         \
      const void*)                                                                             \
    F(void, TexParameteri, GLenum, GLenum, GLint)                                              \
    F(void, Uniform1f, GLint, GLfloat)                                                         \
    F(void, Uniform1i, GLint, GLint)                                                           \
    F(void, Uniform2f, GLint, GLfloat, GLfloat)                                                \
    F(void, Uniform2fv, GLint, GLsizei, const GLfloat*)                                        \
    F(void, Uniform2i, GLint, GLint, GLint)                                                    \
    F(void, Uniform3f, GLint, GLfloat, GLfloat, GLfloat)                                       \
    F(void, Uniform4fv, GLint, GLsizei, const GLfloat*)                                        \
    F(void, UniformMatrix4fv, GLint, GLsizei, GLboolean, const GLfloat*)                       \
    F(void, UseProgram, GLuint)                                                                \
    F(void, VertexAttrib1f, GLuint, GLfloat)                                                   \
    F(void, VertexAttrib4fv, GLuint, const GLfloat*)                                           \
    F(void, VertexAttribDivisor, GLuint, GLuint)                                               \
    F(void, VertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)       \
    F(void, Viewport, GLint, GLint, GLsizei, GLsizei)

struct Gl {
#define F(ret, name, ...) ret(APIENTRY* name)(__VA_ARGS__) = nullptr;
    DESMIC_GL_FUNCTIONS(F)
#undef F
    bool load(); // needs a current context
};
extern Gl gl;

GLuint buildProgram(const char* vertex, const char* fragment); // 0 if that fails
// A triangle that covers everything, for glDrawArrays with 3 vertices
inline constexpr const char* kCoveringVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

} // namespace desmic
