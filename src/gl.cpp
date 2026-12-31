#include "gl.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <utility>

#include "sender.h"

namespace desmic {

Gl gl;

bool Gl::load() {
    bool ok = true;
#define F(ret, name, ...)                                                                      \
    name = reinterpret_cast<ret(APIENTRY*)(__VA_ARGS__)>(SDL_GL_GetProcAddress("gl" #name));   \
    ok = ok && name;
    DESMIC_GL_FUNCTIONS(F)
#undef F
    return ok;
}

GLuint buildProgram(const char* vertex, const char* fragment) {
    const GLuint program = gl.CreateProgram();
    char log[1024] = "";
    for (const auto& [type, source] :
         {std::pair(GL_VERTEX_SHADER, vertex), std::pair(GL_FRAGMENT_SHADER, fragment)}) {
        const GLuint shader = gl.CreateShader(type);
        gl.ShaderSource(shader, 1, &source, nullptr);
        gl.CompileShader(shader);
        GLint ok = 0;
        gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            gl.GetShaderInfoLog(shader, sizeof log, nullptr, log);
            SDL_Log("Shader error: %s", log);
        }
        gl.AttachShader(program, shader);
        gl.DeleteShader(shader);
    }
    gl.LinkProgram(program);
    GLint ok = 0;
    gl.GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok) return program;
    gl.GetProgramInfoLog(program, sizeof log, nullptr, log);
    SDL_Log("Shader link error: %s", log);
    gl.DeleteProgram(program);
    return 0;
}

void Sender::begin(std::chrono::duration<double> frameTime) {
    // Afterwards, the graphics card still has to copy it: about 5 MB per millisecond with one that
    // isn't slow. This leaves most of the frame for drawing.
    constexpr double kBytesPerSecond = 1e9;
    bytes_ = std::size_t(kBytesPerSecond * frameTime.count());
    until_ = Clock::now() + std::chrono::duration_cast<Clock::duration>(frameTime / 4);
}

bool Sender::send(Buffers& buffers, const Parts& parts, std::size_t& sent) {
    // Drivers can take many times longer for the same data in one piece.
    constexpr std::size_t kPiece = 64 << 10, kLarge = 1 << 20;
    if (sent == 0) {
        for (std::size_t i = 0; i < parts.size(); ++i) {
            // Keeping what's there is faster, unless it's far too large.
            const std::size_t needed = parts[i].bytes;
            std::size_t& allocated = buffers.allocated[i];
            if (!buffers.ids[i] || (needed <= allocated && allocated <= 8 * needed + kPiece)) continue;
            allocated = needed + needed / 4;
            gl.BindBuffer(GL_ARRAY_BUFFER, buffers.ids[i]);
            // Small ones can stay in normal memory, which is much faster to write to.
            gl.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(allocated), nullptr,
                          allocated < kLarge ? GL_STREAM_DRAW : GL_DYNAMIC_DRAW);
        }
    }
    std::size_t before = 0, total = 0;
    for (const Part& p : parts) total += p.bytes;
    for (std::size_t i = 0; i < parts.size(); before += parts[i++].bytes) {
        while (sent < before + parts[i].bytes) {
            const std::size_t at = sent - before, size = std::min(kPiece, parts[i].bytes - at);
            gl.BindBuffer(GL_ARRAY_BUFFER, buffers.ids[i]);
            gl.BufferSubData(GL_ARRAY_BUFFER, GLintptr(at), GLsizeiptr(size),
                             static_cast<const char*>(parts[i].data) + at);
            sent += size;
            bytes_ -= std::min(bytes_, size);
            if (sent < total && (bytes_ == 0 || Clock::now() >= until_)) return false;
        }
    }
    return true;
}

} // namespace desmic
