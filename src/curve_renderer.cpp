#include "curve_renderer.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <utility>

namespace desmic {
namespace {

// Loaded at run time, so nothing here depends on how the platform links OpenGL.
#define DESMIC_GL_FUNCTIONS(F)                                                                 \
    F(void, ActiveTexture, GLenum)                                                             \
    F(void, AttachShader, GLuint, GLuint)                                                      \
    F(void, BindBuffer, GLenum, GLuint)                                                        \
    F(void, BindFramebuffer, GLenum, GLuint)                                                   \
    F(void, BindTexture, GLenum, GLuint)                                                       \
    F(void, BindVertexArray, GLuint)                                                           \
    F(void, BlendEquation, GLenum)                                                             \
    F(void, BlendFunc, GLenum, GLenum)                                                         \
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
    F(void, DeleteShader, GLuint)                                                              \
    F(void, DeleteTextures, GLsizei, const GLuint*)                                            \
    F(void, DeleteVertexArrays, GLsizei, const GLuint*)                                        \
    F(void, Disable, GLenum)                                                                   \
    F(void, DrawArrays, GLenum, GLint, GLsizei)                                                \
    F(void, DrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)                              \
    F(void, Enable, GLenum)                                                                    \
    F(void, EnableVertexAttribArray, GLuint)                                                   \
    F(void, FramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)                       \
    F(void, GenBuffers, GLsizei, GLuint*)                                                      \
    F(void, GenFramebuffers, GLsizei, GLuint*)                                                 \
    F(void, GenTextures, GLsizei, GLuint*)                                                     \
    F(void, GenVertexArrays, GLsizei, GLuint*)                                                 \
    F(void, GetIntegerv, GLenum, GLint*)                                                       \
    F(void, GetProgramInfoLog, GLuint, GLsizei, GLsizei*, char*)                               \
    F(void, GetProgramiv, GLuint, GLenum, GLint*)                                              \
    F(void, GetShaderInfoLog, GLuint, GLsizei, GLsizei*, char*)                                \
    F(void, GetShaderiv, GLuint, GLenum, GLint*)                                               \
    F(GLint, GetUniformLocation, GLuint, const char*)                                          \
    F(void, LinkProgram, GLuint)                                                               \
    F(void, ShaderSource, GLuint, GLsizei, const char* const*, const GLint*)                   \
    F(void, TexImage2D, GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum,         \
      const void*)                                                                             \
    F(void, TexParameteri, GLenum, GLenum, GLint)                                              \
    F(void, Uniform1f, GLint, GLfloat)                                                         \
    F(void, Uniform2f, GLint, GLfloat, GLfloat)                                                \
    F(void, Uniform2fv, GLint, GLsizei, const GLfloat*)                                        \
    F(void, Uniform2i, GLint, GLint, GLint)                                                    \
    F(void, Uniform4fv, GLint, GLsizei, const GLfloat*)                                        \
    F(void, UseProgram, GLuint)                                                                \
    F(void, VertexAttribDivisor, GLuint, GLuint)                                               \
    F(void, VertexAttribPointer, GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)       \
    F(void, Viewport, GLint, GLint, GLsizei, GLsizei)

struct Gl {
#define F(ret, name, ...) ret(APIENTRY* name)(__VA_ARGS__) = nullptr;
    DESMIC_GL_FUNCTIONS(F)
#undef F
    bool load() {
        bool ok = true;
#define F(ret, name, ...)                                                                      \
    name = reinterpret_cast<ret(APIENTRY*)(__VA_ARGS__)>(SDL_GL_GetProcAddress("gl" #name));   \
    ok = ok && name;
        DESMIC_GL_FUNCTIONS(F)
#undef F
        return ok;
    }
} gl;

// Each segment is an instanced quad; the fragment shader measures the distance
// to it, which gives antialiasing, round joins and round caps.
constexpr const char* kLineVertex = R"(#version 330 core
layout(location = 0) in vec4 segment;
layout(location = 1) in vec2 extra; // Segment::start and kind
uniform vec4 transform; // scale, then offset
uniform vec2 viewport;
uniform float radius;
out vec2 position;
flat out vec4 ends;
flat out float distanceToStart;
flat out float kind;
void main() {
    vec2 a = segment.xy * transform.xy + transform.zw;
    vec2 b = segment.zw * transform.xy + transform.zw;
    vec2 d = b - a;
    float len = length(d);
    d = len > 1e-6 ? d / len : vec2(1.0, 0.0);
    vec2 n = vec2(-d.y, d.x);
    float along = (gl_VertexID & 1) == 0 ? -1.0 : 1.0;
    float side = (gl_VertexID & 2) == 0 ? -1.0 : 1.0;
    position = (along < 0.0 ? a : b) + (d * along + n * side) * (radius + 1.0);
    if (extra.y > 1.5) // the whole rectangle
        position = vec2(along < 0.0 ? a.x : b.x, side < 0.0 ? a.y : b.y)
                 + vec2(along, side) * (radius + 1.0);
    ends = vec4(a, b);
    distanceToStart = extra.x * 0.5 * (transform.x + transform.y);
    kind = extra.y;
    gl_Position = vec4(position / viewport * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr const char* kLineFragment = R"(#version 330 core
in vec2 position;
flat in vec4 ends;
flat in float distanceToStart;
flat in float kind;
uniform float radius;
uniform vec4 channel;
uniform vec2 dashes[2]; // for normal and dashed segments: length without the round
                        // caps, and period; period 0 is solid
out vec4 color;
void main() {
    vec2 d = ends.zw - ends.xy, p = position - ends.xy;
    float t = clamp(dot(p, d) / max(dot(d, d), 1e-12), 0.0, 1.0);
    float away = length(p - d * t);
    vec2 dash = kind > 0.5 ? dashes[1] : dashes[0];
    if (kind > 1.5) {
        away = length(max(max(ends.xy - position, position - ends.zw), 0.0));
    } else if (dash.y > 0.0) {
        float along = mod(distanceToStart + t * length(d), dash.y);
        if (along > dash.x) away = length(vec2(away, min(along - dash.x, dash.y - along)));
    }
    color = channel * clamp(radius + 0.5 - away, 0.0, 1.0);
}
)";
constexpr const char* kFillVertex = R"(#version 330 core
layout(location = 0) in vec2 position;
uniform vec4 transform;
uniform vec2 viewport;
void main() {
    gl_Position = vec4((position * transform.xy + transform.zw) / viewport * 2.0 - 1.0, 0.0, 1.0);
}
)";
constexpr const char* kFillFragment = R"(#version 330 core
uniform vec4 channel;
out vec4 color;
void main() { color = channel; }
)";
constexpr const char* kBlendVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";
constexpr const char* kBlendFragment = R"(#version 330 core
uniform sampler2D coverage;
uniform ivec2 origin;
uniform vec4 colors[4];
out vec4 color;
void main() {
    vec4 c = texelFetch(coverage, ivec2(gl_FragCoord.xy) - origin, 0);
    if (c == vec4(0.0)) discard;
    vec4 sum = vec4(0.0); // premultiplied, later curves on top
    for (int i = 0; i < 4; ++i) {
        float alpha = colors[i].a * c[i];
        sum = vec4(colors[i].rgb, 1.0) * alpha + sum * (1.0 - alpha);
    }
    color = sum;
}
)";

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

} // namespace

bool CurveRenderer::init() {
    if (!gl.load()) return false;
    lineProgram_ = buildProgram(kLineVertex, kLineFragment);
    blendProgram_ = buildProgram(kBlendVertex, kBlendFragment);
    fillProgram_ = buildProgram(kFillVertex, kFillFragment);
    if (!lineProgram_ || !fillProgram_ || !blendProgram_) return false;
    uFillTransform_ = gl.GetUniformLocation(fillProgram_, "transform");
    uFillViewport_ = gl.GetUniformLocation(fillProgram_, "viewport");
    uFillChannel_ = gl.GetUniformLocation(fillProgram_, "channel");
    uTransform_ = gl.GetUniformLocation(lineProgram_, "transform");
    uViewport_ = gl.GetUniformLocation(lineProgram_, "viewport");
    uRadius_ = gl.GetUniformLocation(lineProgram_, "radius");
    uChannel_ = gl.GetUniformLocation(lineProgram_, "channel");
    uDash_ = gl.GetUniformLocation(lineProgram_, "dashes");
    uColors_ = gl.GetUniformLocation(blendProgram_, "colors");
    uOrigin_ = gl.GetUniformLocation(blendProgram_, "origin");
    gl.GenVertexArrays(1, &emptyVao_);
    gl.GenFramebuffers(1, &coverageBuffer_);
    return true;
}

void CurveRenderer::shutdown() {
    for (auto& [id, b] : buffers_) release(b.shown), release(b.next);
    buffers_.clear();
    gl.DeleteTextures(1, &coverageTexture_);
    gl.DeleteFramebuffers(1, &coverageBuffer_);
    gl.DeleteVertexArrays(1, &emptyVao_);
    gl.DeleteProgram(lineProgram_);
    gl.DeleteProgram(fillProgram_);
    gl.DeleteProgram(blendProgram_);
}

void CurveRenderer::release(Buffer& b) {
    for (unsigned* buffer : {&b.lineVbo, &b.fillVbo}) gl.DeleteBuffers(1, buffer);
    for (unsigned* array : {&b.lineVao, &b.fillVao}) gl.DeleteVertexArrays(1, array);
    b = {};
}

bool CurveRenderer::send(Buffer& b) {
    // Drivers can take many times longer for the same data in one piece.
    constexpr std::size_t kPiece = 64 << 10, kLarge = 1 << 20;
    const auto& [segments, triangles] = std::tie(b.geometry->segments, b.geometry->triangles);
    const std::size_t lineBytes = segments.size() * sizeof segments[0];
    const std::size_t bytes = lineBytes + triangles.size() * sizeof triangles[0];
    if (b.sent == 0) {
        auto allocate = [](unsigned vbo, std::size_t& allocated, std::size_t needed) {
            // Keeping what's there is faster, unless it's far too large.
            if (needed <= allocated && allocated <= 8 * needed + kPiece) return;
            allocated = needed + needed / 4;
            gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
            // Small ones can stay in normal memory, which is much faster to write to.
            gl.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(allocated), nullptr,
                          allocated < kLarge ? GL_STREAM_DRAW : GL_DYNAMIC_DRAW);
        };
        allocate(b.lineVbo, b.lineBytes, lineBytes);
        allocate(b.fillVbo, b.fillBytes, bytes - lineBytes);
    }
    while (b.sent < bytes) {
        const bool fill = b.sent >= lineBytes;
        const std::size_t at = fill ? b.sent - lineBytes : b.sent;
        const std::size_t size = std::min(kPiece, (fill ? bytes : lineBytes) - b.sent);
        const void* data = fill ? static_cast<const void*>(triangles.data()) : segments.data();
        gl.BindBuffer(GL_ARRAY_BUFFER, fill ? b.fillVbo : b.lineVbo);
        gl.BufferSubData(GL_ARRAY_BUFFER, GLintptr(at), GLsizeiptr(size),
                         static_cast<const char*>(data) + at);
        b.sent += size;
        sendBytes_ -= std::min(sendBytes_, size);
        if (b.sent < bytes && (sendBytes_ == 0 || Clock::now() >= sendUntil_)) return false;
    }
    return true;
}

void CurveRenderer::upload(const Item& item) {
    auto& [shown, next] = buffers_[item.id];
    if (!shown.lineVao) {
        for (Buffer* b : {&shown, &next}) {
            gl.GenVertexArrays(1, &b->lineVao);
            gl.GenBuffers(1, &b->lineVbo);
            gl.GenVertexArrays(1, &b->fillVao);
            gl.GenBuffers(1, &b->fillVbo);
            gl.BindVertexArray(b->lineVao);
            gl.BindBuffer(GL_ARRAY_BUFFER, b->lineVbo);
            gl.EnableVertexAttribArray(0);
            gl.VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Segment), nullptr);
            gl.VertexAttribDivisor(0, 1);
            gl.EnableVertexAttribArray(1);
            gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Segment),
                                   reinterpret_cast<const void*>(offsetof(Segment, start)));
            gl.VertexAttribDivisor(1, 1);
            gl.BindVertexArray(b->fillVao);
            gl.BindBuffer(GL_ARRAY_BUFFER, b->fillVbo);
            gl.EnableVertexAttribArray(0);
            gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
        }
    }
    // What has begun gets finished, even if there's something newer. Otherwise nothing would
    // change for as long as something moves.
    while (next.geometry || shown.geometry != item.geometry) {
        if (!next.geometry) next.geometry = item.geometry, next.sent = 0;
        if (!send(next)) {
            unfinished_ = true;
            return;
        }
        std::swap(shown, next);
        next.geometry = nullptr;
    }
}

void CurveRenderer::resize(int width, int height) {
    if (width == width_ && height == height_) return;
    if (!coverageTexture_) gl.GenTextures(1, &coverageTexture_);
    gl.BindTexture(GL_TEXTURE_2D, coverageTexture_);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                  nullptr);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.BindFramebuffer(GL_FRAMEBUFFER, coverageBuffer_);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                            coverageTexture_, 0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        SDL_Log("The curve framebuffer is incomplete");
    width_ = width;
    height_ = height;
}

void CurveRenderer::draw(const std::vector<Item>& items, const View& view, int x, int y,
                         int width, int height, int framebufferHeight, float pixelScale,
                         std::chrono::duration<double> frameTime) {
    unfinished_ = false;
    // Free the buffers of curves that are no longer shown.
    std::erase_if(buffers_, [&](auto& entry) {
        if (std::any_of(items.begin(), items.end(),
                        [&](const Item& i) { return i.id == entry.first; }))
            return false;
        release(entry.second.shown);
        release(entry.second.next);
        return true;
    });
    if (items.empty() || width <= 0 || height <= 0) return;

    GLint target = 0;
    gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.Disable(GL_SCISSOR_TEST);
    resize(width, height);
    // Afterwards, the graphics card still has to copy it: about 5 MB per millisecond with one that
    // isn't slow. This leaves most of the frame for drawing.
    constexpr double kBytesPerSecond = 1e9;
    sendBytes_ = std::size_t(kBytesPerSecond * frameTime.count());
    sendUntil_ = Clock::now() + std::chrono::duration_cast<Clock::duration>(frameTime / 4);
    for (const Item& item : items) upload(item);

    // A region and its edges have different opacities, so they're separate layers.
    struct Layer {
        const Item* item;
        bool fill;
    };
    std::vector<Layer> layers;
    for (const Item& item : items) {
        const auto& shown = buffers_[item.id].shown.geometry;
        // One from before an axis became logarithmic would end up somewhere else.
        if (!shown || shown->logX != view.logX || shown->logY != view.logY) continue;
        if (!shown->triangles.empty() && item.fillOpacity > 0)
            layers.push_back({&item, true});
        layers.push_back({&item, false});
    }

    // Overlapping antialiased segments would darken each other's edges if they were
    // blended directly. Instead, keep the maximum coverage per layer in one channel
    // of a texture, four layers at a time, and then blend each layer once.
    const int bottom = framebufferHeight - y - height;
    for (std::size_t first = 0; first < layers.size(); first += 4) {
        const std::size_t count = std::min<std::size_t>(4, layers.size() - first);
        gl.BindFramebuffer(GL_FRAMEBUFFER, coverageBuffer_);
        gl.Viewport(0, 0, width, height);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.Enable(GL_BLEND);
        gl.BlendEquation(GL_MAX);
        float colors[16] = {};
        for (std::size_t i = 0; i < count; ++i) {
            const Item& item = *layers[first + i].item;
            const bool fill = layers[first + i].fill;
            std::copy(item.color.begin(), item.color.end(), colors + 4 * i);
            if (fill) colors[4 * i + 3] *= item.fillOpacity;

            const Buffer& buffer = buffers_[item.id].shown;
            const Geometry& g = *buffer.geometry;
            const double toPixelsX = pixelScale / view.unitsX, toPixelsY = pixelScale / view.unitsY;
            const float transform[4] = {float(g.unitsX * toPixelsX), float(g.unitsY * toPixelsY),
                                        float((g.originX - view.cx) * toPixelsX + width / 2.0),
                                        float((g.originY - view.cy) * toPixelsY + height / 2.0)};
            const float channel[4] = {float(i == 0), float(i == 1), float(i == 2), float(i == 3)};
            if (fill) {
                gl.UseProgram(fillProgram_);
                gl.Uniform4fv(uFillTransform_, 1, transform);
                gl.Uniform2f(uFillViewport_, float(width), float(height));
                gl.Uniform4fv(uFillChannel_, 1, channel);
                gl.BindVertexArray(buffer.fillVao);
                gl.DrawArrays(GL_TRIANGLES, 0, GLsizei(g.triangles.size()));
            }

            // Hairlines along a region's edges antialias its fill.
            const float lineWidth = fill ? 0.01f : item.width * pixelScale;
            const float solid[2] = {0, 0}, dashed[2] = {3 * lineWidth, 6 * lineWidth},
                        dotted[2] = {0, 2.5f * lineWidth};
            const float* normal = fill || item.style == LineStyle::Solid ? solid
                                  : item.style == LineStyle::Dashed      ? dashed
                                                                         : dotted;
            // Strict inequalities have dashed edges unless another style was chosen.
            const float* strict = !fill && item.style == LineStyle::Solid ? dashed : normal;
            const float dashes[4] = {normal[0], normal[1], strict[0], strict[1]};
            gl.UseProgram(lineProgram_);
            gl.Uniform4fv(uTransform_, 1, transform);
            gl.Uniform2f(uViewport_, float(width), float(height));
            gl.Uniform4fv(uChannel_, 1, channel);
            gl.Uniform1f(uRadius_, lineWidth / 2);
            gl.Uniform2fv(uDash_, 2, dashes);
            gl.BindVertexArray(buffer.lineVao);
            gl.DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(g.segments.size()));
        }

        gl.BindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
        gl.Viewport(x, bottom, width, height);
        gl.BlendEquation(GL_FUNC_ADD);
        gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl.UseProgram(blendProgram_);
        gl.Uniform2i(uOrigin_, x, bottom);
        gl.Uniform4fv(uColors_, 4, colors);
        gl.BindTexture(GL_TEXTURE_2D, coverageTexture_);
        gl.BindVertexArray(emptyVao_);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
    }
}

} // namespace desmic
