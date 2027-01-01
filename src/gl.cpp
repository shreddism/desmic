#include "gl.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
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

PixelBox PixelBox::around(double x0, double y0, double x1, double y1, int width, int height) {
    auto within = [](double v, int most) { return int(std::clamp(v, 0.0, double(most))); };
    return {within(std::floor(x0), width), within(std::floor(y0), height), within(std::ceil(x1), width),
            within(std::ceil(y1), height)};
}

void PixelBox::scissor(int x, int y) const {
    gl.Scissor(x + x0, y + y0, x1 - x0, y1 - y0);
    gl.Enable(GL_SCISSOR_TEST);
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

void Sender::clear() {
    for (auto& [id, b] : buffers_) release(b);
    buffers_.clear();
}

void Sender::release(Buffers& both) {
    for (const Buffer* b : {&both.shown, &both.next}) {
        gl.DeleteBuffers(GLsizei(b->ids.size()), b->ids.data());
        gl.DeleteVertexArrays(GLsizei(b->arrays.size()), b->arrays.data());
    }
}

bool Sender::sendOne(Buffers& b, const std::shared_ptr<const Geometry>& geometry) {
    auto& [shown, next] = b;
    if (!shown.arrays[0]) {
        for (Buffer* made : {&shown, &next}) {
            gl.GenVertexArrays(GLsizei(made->arrays.size()), made->arrays.data());
            gl.GenBuffers(GLsizei(made->ids.size()), made->ids.data());
            setUp_(*made);
        }
        gl.BindVertexArray(0);
    }
    // What has begun gets finished, even if there's something newer. Otherwise nothing would
    // change for as long as something moves.
    while (next.geometry || shown.geometry != geometry) {
        if (!next.geometry) next.geometry = geometry, next.sent = 0;
        if (!sendMore(next)) return false;
        std::swap(shown, next);
        next.geometry = nullptr;
    }
    return true;
}

bool Sender::sendMore(Buffer& b) {
    // Drivers can take many times longer for the same data in one piece.
    constexpr std::size_t kPiece = 64 << 10, kLarge = 1 << 20;
    const Parts parts = partsOf_(*b.geometry);
    std::size_t& sent = b.sent;
    if (sent == 0) {
        for (std::size_t i = 0; i < parts.size(); ++i) {
            // Keeping what's there is faster, unless it's far too large.
            const std::size_t needed = parts[i].bytes;
            std::size_t& allocated = b.allocated[i];
            if (needed <= allocated && allocated <= 8 * needed + kPiece) continue;
            allocated = needed + needed / 4;
            gl.BindBuffer(GL_ARRAY_BUFFER, b.ids[i]);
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
            gl.BindBuffer(GL_ARRAY_BUFFER, b.ids[i]);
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
