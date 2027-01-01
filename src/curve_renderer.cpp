#include "curve_renderer.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <utility>

#include "gl.h"

namespace desmic {
namespace {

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

enum { kLines, kFills };

void setUp(const Sender::Buffer& b) {
    gl.BindVertexArray(b.arrays[kLines]);
    gl.BindBuffer(GL_ARRAY_BUFFER, b.ids[kLines]);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Segment), nullptr);
    gl.VertexAttribDivisor(0, 1);
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Segment),
                           reinterpret_cast<const void*>(offsetof(Segment, start)));
    gl.VertexAttribDivisor(1, 1);
    gl.BindVertexArray(b.arrays[kFills]);
    gl.BindBuffer(GL_ARRAY_BUFFER, b.ids[kFills]);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
}

Sender::Parts partsOf(const Geometry& g) {
    return {{{g.segments.data(), g.segments.size() * sizeof g.segments[0]},
             {g.triangles.data(), g.triangles.size() * sizeof g.triangles[0]},
             {}}};
}

} // namespace

CurveRenderer::CurveRenderer() : sender_(setUp, partsOf) {}

bool CurveRenderer::init() {
    lineProgram_ = buildProgram(kLineVertex, kLineFragment);
    blendProgram_ = buildProgram(kCoveringVertex, kBlendFragment);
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
    return true;
}

void CurveRenderer::shutdown() {
    sender_.clear();
    releaseTargets();
    gl.DeleteVertexArrays(1, &emptyVao_);
    gl.DeleteProgram(lineProgram_);
    gl.DeleteProgram(fillProgram_);
    gl.DeleteProgram(blendProgram_);
}

void CurveRenderer::releaseTargets() {
    for (const Target& t : targets_) gl.DeleteTextures(1, &t.texture), gl.DeleteFramebuffers(1, &t.buffer);
    targets_.clear();
}

void CurveRenderer::resize(int width, int height, std::size_t passes) {
    const std::size_t count = passes > kMostTargets ? 1 : std::max<std::size_t>(passes, 1);
    if (width == width_ && height == height_ && count == targets_.size()) return;
    releaseTargets();
    for (std::size_t i = 0; i < count; ++i) {
        Target t;
        gl.GenTextures(1, &t.texture);
        gl.BindTexture(GL_TEXTURE_2D, t.texture);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.GenFramebuffers(1, &t.buffer);
        gl.BindFramebuffer(GL_FRAMEBUFFER, t.buffer);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            SDL_Log("The curve framebuffer is incomplete");
        targets_.push_back(t);
    }
    width_ = width;
    height_ = height;
    isDrawn_ = false;
}

void CurveRenderer::draw(const std::vector<Item>& items, const View& view, int x, int y,
                         int width, int height, int framebufferHeight, float pixelScale,
                         std::chrono::duration<double> frameTime) {
    unfinished_ = false;
    sender_.keepOnly(items);
    if (items.empty() || width <= 0 || height <= 0) {
        scene_ = {}, isDrawn_ = false; // it would keep the plots
        return;
    }

    GLint target = 0;
    gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.Disable(GL_SCISSOR_TEST);
    Scene scene{items, view, width, height, pixelScale};
    if (!(scene == scene_)) scene_ = std::move(scene), isDrawn_ = false;
    if (!isDrawn_) unfinished_ = !sender_.send(items, frameTime);

    // A region and its edges have different opacities, so they're separate layers.
    struct Layer {
        const Item* item;
        bool fill;
        float transform[4];
        PixelBox box;
    };
    std::vector<Layer> layers;
    for (const Item& item : items) {
        const auto& shown = sender_.shown(item.id).geometry;
        // One from before an axis became logarithmic would end up somewhere else.
        if (!shown || shown->space || shown->logX != view.logX || shown->logY != view.logY) continue;
        const Geometry& g = *shown;
        const double toPixelsX = pixelScale / view.unitsX, toPixelsY = pixelScale / view.unitsY;
        Layer layer{&item, false,
                    {float(g.unitsX * toPixelsX), float(g.unitsY * toPixelsY),
                     float((g.originX - view.cx) * toPixelsX + width / 2.0),
                     float((g.originY - view.cy) * toPixelsY + height / 2.0)},
                    {0, 0, width, height}};
        if (!g.triangles.empty()) {
            if (item.fillOpacity > 0) {
                layer.fill = true;
                layers.push_back(layer);
                layer.fill = false;
            }
        } else if (g.extents.empty()) {
            continue;
        } else {
            Geometry::Extent all = g.extents[0];
            for (const Geometry::Extent& e : g.extents) {
                all.x0 = std::min(all.x0, e.x0), all.y0 = std::min(all.y0, e.y0);
                all.x1 = std::max(all.x1, e.x1), all.y1 = std::max(all.y1, e.y1);
            }
            const float* t = layer.transform;
            const float more = item.width * pixelScale / 2 + 2;
            layer.box = PixelBox::around(all.x0 * t[0] + t[2] - more, all.y0 * t[1] + t[3] - more,
                                         all.x1 * t[0] + t[2] + more, all.y1 * t[1] + t[3] + more, width, height);
            if (layer.box.isEmpty()) continue;
        }
        layers.push_back(layer);
    }

    // Overlapping antialiased segments would darken each other's edges if they were
    // blended directly. Instead, keep the maximum coverage per layer in one channel
    // of a texture, four layers at a time, and then blend each layer once.
    if (layers.empty()) return;
    const std::size_t passes = (layers.size() + 3) / 4;
    resize(width, height, passes);
    const int bottom = framebufferHeight - y - height;
    for (std::size_t pass = 0; pass < passes; ++pass) {
        const std::size_t first = 4 * pass, count = std::min<std::size_t>(4, layers.size() - first);
        const Target& own = targets_[pass % targets_.size()];
        if (!isDrawn_) {
            gl.BindFramebuffer(GL_FRAMEBUFFER, own.buffer);
            gl.Viewport(0, 0, width, height);
            gl.ClearColor(0, 0, 0, 0);
            gl.Clear(GL_COLOR_BUFFER_BIT);
            gl.Enable(GL_BLEND);
            gl.BlendEquation(GL_MAX);
        }
        float colors[16] = {};
        PixelBox box{width, height, 0, 0};
        for (std::size_t i = 0; i < count; ++i) {
            const auto& [layerItem, fill, transform, covered] = layers[first + i];
            const Item& item = *layerItem;
            std::copy(item.color.begin(), item.color.end(), colors + 4 * i);
            if (fill) colors[4 * i + 3] *= item.fillOpacity;
            box = {std::min(box.x0, covered.x0), std::min(box.y0, covered.y0), std::max(box.x1, covered.x1),
                   std::max(box.y1, covered.y1)};
            if (isDrawn_) continue;

            const Sender::Buffer& buffer = sender_.shown(item.id);
            const Geometry& g = *buffer.geometry;
            const float channel[4] = {float(i == 0), float(i == 1), float(i == 2), float(i == 3)};
            if (fill) {
                gl.UseProgram(fillProgram_);
                gl.Uniform4fv(uFillTransform_, 1, transform);
                gl.Uniform2f(uFillViewport_, float(width), float(height));
                gl.Uniform4fv(uFillChannel_, 1, channel);
                gl.BindVertexArray(buffer.arrays[kFills]);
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
            gl.BindVertexArray(buffer.arrays[kLines]);
            gl.DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(g.segments.size()));
        }

        gl.BindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
        gl.Viewport(x, bottom, width, height);
        gl.BlendEquation(GL_FUNC_ADD);
        gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        gl.UseProgram(blendProgram_);
        gl.Uniform2i(uOrigin_, x, bottom);
        gl.Uniform4fv(uColors_, 4, colors);
        gl.BindTexture(GL_TEXTURE_2D, own.texture);
        gl.BindVertexArray(emptyVao_);
        box.scissor(x, bottom); // blending empty pixels takes time, too
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
        gl.Disable(GL_SCISSOR_TEST);
    }
    isDrawn_ = !unfinished_ && passes <= kMostTargets;
}

} // namespace desmic
