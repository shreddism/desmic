#include "scene_renderer.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <tuple>
#include <utility>

#include "gl.h"

namespace desmic {
namespace {

constexpr float kOpaque = 0.999f;
constexpr double kEdge = kSpacePixels / 2 + 0.05; // surfaces are cut already, at the very edge

constexpr const char* kMeshVertex = R"(#version 330 core
layout(location = 0) in vec3 at;
layout(location = 1) in vec3 facing;
layout(location = 2) in float isFill;
uniform mat4 matrix;
uniform vec3 scale;
uniform vec3 offset;
out vec3 normal;
out float fill;
out float gl_ClipDistance[6];
void main() {
    vec3 p = at * scale + offset;
    for (int i = 0; i < 3; ++i) {
        gl_ClipDistance[2 * i] = 400.05 - p[i];
        gl_ClipDistance[2 * i + 1] = 400.05 + p[i];
    }
    normal = facing / scale;
    fill = isFill;
    gl_Position = matrix * vec4(p, 1.0);
}
)";
// What's translucent is added up in any order, with more weight for what's closer: "Weighted
// Blended Order-Independent Transparency" by McGuire and Bavoil. Sorting triangles would take too
// long while the graph is being rotated.
constexpr const char* kMeshFragment = R"(#version 330 core
in vec3 normal;
in float fill;
uniform vec4 color;
uniform float fillOpacity;
uniform vec3 light;
uniform vec3 viewer;
uniform bool translucent;
layout(location = 0) out vec4 first;
layout(location = 1) out vec4 sum;
layout(location = 2) out float weights;
void main() {
    float size = length(normal);
    // Both sides are lit in the same way.
    vec3 n = size > 0.0 ? normal / size : viewer;
    if (dot(n, viewer) < 0.0) n = -n;
    float bright = 0.62 + 0.42 * max(dot(n, light), 0.0);
    float shine = pow(max(dot(n, normalize(light + viewer)), 0.0), 40.0);
    vec3 lit = min(color.rgb * bright + 0.12 * shine, 1.0);
    float alpha = color.a * mix(1.0, fillOpacity, fill);
    first = vec4(lit, 1.0);
    float w = alpha * clamp(3000.0 * pow(1.0 - gl_FragCoord.z, 3.0), 0.01, 3000.0);
    sum = vec4(lit * w, alpha);
    weights = w;
}
)";

// Like the lines of a plane graph: each is a rectangle on the screen, and the fragment shader
// measures the distance to it. Points are lines without a length.
constexpr const char* kLineVertex = R"(#version 330 core
layout(location = 0) in vec3 from;
layout(location = 1) in vec3 to;
layout(location = 2) in vec2 extra; // Mesh::Line::start and kind
layout(location = 3) in vec4 tint;
layout(location = 4) in vec3 shape; // radius, Mark::Kind and reach
uniform mat4 matrix;
uniform vec3 scale;
uniform vec3 offset;
uniform vec2 viewport;
uniform float pixels; // on the screen for one of the plot
noperspective out vec2 position;
flat out vec4 ends;
flat out vec4 color;
flat out vec2 run; // where along the whole line it starts and ends
flat out vec3 style; // radius, Mark::Kind, dashes
void main() {
    vec3 a = from * scale + offset, b = to * scale + offset;
    // Only the part in the cube
    float t0 = 0.0, t1 = 1.0;
    for (int i = 0; i < 3; ++i) {
        float d = b[i] - a[i];
        if (abs(d) < 1e-9) {
            if (abs(a[i]) > shape.z) t1 = -1.0;
            continue;
        }
        float p = (-shape.z - a[i]) / d, q = (shape.z - a[i]) / d;
        t0 = max(t0, min(p, q));
        t1 = min(t1, max(p, q));
    }
    if (t1 < t0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        position = vec2(0.0), ends = vec4(0.0), color = vec4(0.0), run = vec2(0.0), style = vec3(0.0);
        return;
    }
    float whole = length(b - a) * pixels;
    run = extra.x * pixels + vec2(t0, t1) * whole;
    vec4 clipA = matrix * vec4(mix(a, b, t0), 1.0), clipB = matrix * vec4(mix(a, b, t1), 1.0);
    vec3 pa = clipA.xyz / clipA.w, pb = clipB.xyz / clipB.w;
    vec2 sa = (pa.xy * 0.5 + 0.5) * viewport, sb = (pb.xy * 0.5 + 0.5) * viewport;
    vec2 d = sb - sa;
    float len = length(d);
    d = len > 1e-6 ? d / len : vec2(1.0, 0.0);
    vec2 n = vec2(-d.y, d.x);
    float along = (gl_VertexID & 1) == 0 ? -1.0 : 1.0;
    float side = (gl_VertexID & 2) == 0 ? -1.0 : 1.0;
    position = (along < 0.0 ? sa : sb) + (d * along + n * side) * (shape.x + 1.0);
    ends = vec4(sa, sb);
    color = tint;
    style = vec3(shape.x, shape.y, extra.y);
    // A bit closer than it is, so that lines on a surface are visible.
    // Small points are all equally close, so that one can be the outline of another.
    // It also goes on beyond the ends as before, or lines in the same place would flicker.
    float depth = (along < 0.0 ? pa.z : pb.z) - (3.0 + (shape.y > 0.5 ? max(shape.x, 8.0) : shape.x)) / 700.0;
    if (len > 1.0) depth += (pb.z - pa.z) / len * along * (shape.x + 1.0);
    gl_Position = vec4(position / viewport * 2.0 - 1.0, depth, 1.0);
}
)";
constexpr const char* kLineFragment = R"(#version 330 core
noperspective in vec2 position;
flat in vec4 ends;
flat in vec4 color;
flat in vec2 run;
flat in vec3 style;
uniform vec2 dashes[2]; // as for plane graphs, times the radius
uniform bool translucent;
layout(location = 0) out vec4 first;
layout(location = 1) out vec4 sum;
layout(location = 2) out float weights;
void main() {
    float radius = style.x;
    vec2 d = ends.zw - ends.xy, p = position - ends.xy;
    float at = dot(p, d) / max(dot(d, d), 1e-12), t = clamp(at, 0.0, 1.0);
    float away = length(p - d * t);
    vec3 shown = color.rgb;
    if (style.y > 0.5) {
        p = (position - ends.xy) / radius;
        float r = length(p);
        if (style.y > 2.5) { // cross
            vec2 q = vec2(abs(p.x + p.y), abs(p.x - p.y)) * 0.7071;
            away = max(min(q.x, q.y) - 0.2, max(q.x, q.y) - 0.95) * radius + radius;
        } else if (style.y > 1.5) { // ring
            away = max(r, 1.6 - r) * radius;
        } else {
            away = r * radius;
            float up = sqrt(max(1.0 - r * r, 0.0));
            float bright = 0.62 + 0.42 * max(dot(vec3(p, up), vec3(-0.35, 0.55, 0.76)), 0.0);
            shown = min(shown * bright + 0.25 * pow(max(dot(vec3(p, up), vec3(-0.2, 0.32, 0.926)), 0.0), 30.0), 1.0);
        }
    } else {
        // Where translucent ones overlap at a joint, it would show.
        if (translucent && (at < 0.0 || at > 1.0)) discard;
        vec2 dash = (style.z > 0.5 ? dashes[1] : dashes[0]) * radius;
        if (dash.y > 0.0) {
            float along = mod(mix(run.x, run.y, t), dash.y);
            if (along > dash.x) away = length(vec2(away, min(along - dash.x, dash.y - along)));
        }
    }
    float coverage = clamp(radius + 0.5 - away, 0.0, 1.0);
    if (coverage <= 0.0) discard;
    first = vec4(shown, coverage);
    float alpha = color.a * coverage;
    float w = alpha * clamp(3000.0 * pow(1.0 - gl_FragCoord.z, 3.0), 0.01, 3000.0);
    sum = vec4(shown * w, alpha);
    weights = w;
}
)";

constexpr const char* kBlendVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";
constexpr const char* kBlendFragment = R"(#version 330 core
uniform sampler2D opaque;
uniform sampler2D sum;
uniform sampler2D weights;
uniform ivec2 origin;
uniform bool translucent;
out vec4 color;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) - origin;
    color = texelFetch(opaque, p, 0); // premultiplied
    if (!translucent) return;
    vec4 s = texelFetch(sum, p, 0);
    float weight = texelFetch(weights, p, 0).r;
    if (weight <= 0.0) return;
    float cover = 1.0 - s.a;
    color = vec4(s.rgb / weight, 1.0) * cover + color * (1.0 - cover);
}
)";

constexpr GLenum kFormats[] = {GL_RGBA8, GL_RGBA16F, GL_R16F};

const void* offsetIn(std::size_t bytes) { return reinterpret_cast<const void*>(bytes); }

} // namespace

struct SceneRenderer::Placement {
    float scale[3], offset[3];
};

bool SceneRenderer::init() {
    meshProgram_ = buildProgram(kMeshVertex, kMeshFragment);
    lineProgram_ = buildProgram(kLineVertex, kLineFragment);
    blendProgram_ = buildProgram(kBlendVertex, kBlendFragment);
    if (!meshProgram_ || !lineProgram_ || !blendProgram_) return false;
    auto find = [](unsigned program, const char* name) { return gl.GetUniformLocation(program, name); };
    mesh_ = {find(meshProgram_, "matrix"),      find(meshProgram_, "scale"),
             find(meshProgram_, "offset"),      find(meshProgram_, "color"),
             find(meshProgram_, "fillOpacity"), find(meshProgram_, "light"),
             find(meshProgram_, "viewer"),      find(meshProgram_, "translucent")};
    line_ = {find(lineProgram_, "matrix"),   find(lineProgram_, "scale"),
             find(lineProgram_, "offset"),   find(lineProgram_, "viewport"),
             find(lineProgram_, "dashes"),   find(lineProgram_, "pixels"),
             find(lineProgram_, "translucent")};
    blend_ = {find(blendProgram_, "origin"), find(blendProgram_, "translucent")};
    gl.UseProgram(blendProgram_);
    for (int i = 0; const char* name : {"opaque", "sum", "weights"}) gl.Uniform1i(find(blendProgram_, name), i++);
    gl.GenVertexArrays(1, &emptyVao_);
    gl.GenVertexArrays(1, &markVao_);
    gl.GenBuffers(1, &markBuffer_);
    gl.BindVertexArray(markVao_);
    gl.BindBuffer(GL_ARRAY_BUFFER, markBuffer_);
    auto attribute = [](GLuint index, GLint count, std::size_t offset) {
        gl.EnableVertexAttribArray(index);
        gl.VertexAttribPointer(index, count, GL_FLOAT, GL_FALSE, sizeof(Mark), offsetIn(offset));
        gl.VertexAttribDivisor(index, 1);
    };
    attribute(0, 3, offsetof(Mark, ax));
    attribute(1, 3, offsetof(Mark, bx));
    attribute(3, 4, offsetof(Mark, color));
    attribute(4, 3, offsetof(Mark, radius));
    return true;
}

void SceneRenderer::shutdown() {
    clear();
    gl.DeleteVertexArrays(1, &emptyVao_);
    gl.DeleteVertexArrays(1, &markVao_);
    gl.DeleteBuffers(1, &markBuffer_);
    for (const unsigned program : {meshProgram_, lineProgram_, blendProgram_}) gl.DeleteProgram(program);
}

void SceneRenderer::clear() {
    unfinished_ = false;
    for (auto& [id, b] : buffers_) release(b.shown), release(b.next);
    buffers_.clear();
    scene_ = {};
    isDrawn_ = false;
    if (width_ > 0) releaseTargets();
}

void SceneRenderer::release(Buffer& b) {
    gl.DeleteBuffers(3, b.buffers.ids.data());
    for (unsigned* array : {&b.meshVao, &b.lineVao}) gl.DeleteVertexArrays(1, array);
    b = {};
}

void SceneRenderer::releaseTargets() {
    for (unsigned* buffer : {&manyBuffer_, &oneBuffer_}) gl.DeleteFramebuffers(1, buffer), *buffer = 0;
    gl.DeleteRenderbuffers(1, &depth_);
    gl.DeleteRenderbuffers(3, samples_.data());
    gl.DeleteTextures(3, textures_.data());
    depth_ = 0, samples_ = {}, textures_ = {};
    width_ = height_ = 0;
    hasTranslucent_ = false;
}

void SceneRenderer::resize(int width, int height, bool translucent) {
    // The images for what's translucent take a lot of memory, so they're only made if they're needed.
    if (width == width_ && height == height_ && (hasTranslucent_ || !translucent)) return;
    if (width_ > 0) releaseTargets();
    GLint samples = 4, most = 0;
    gl.GetIntegerv(GL_MAX_SAMPLES, &most);
    samples = std::min(samples, most);
    const GLsizei images = translucent ? 3 : 1;
    gl.GenFramebuffers(1, &manyBuffer_);
    gl.GenFramebuffers(1, &oneBuffer_);
    gl.GenRenderbuffers(1, &depth_);
    gl.GenRenderbuffers(images, samples_.data());
    gl.GenTextures(images, textures_.data());

    gl.BindFramebuffer(GL_FRAMEBUFFER, manyBuffer_);
    gl.BindRenderbuffer(GL_RENDERBUFFER, depth_);
    gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, width, height);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    for (GLsizei i = 0; i < images; ++i) {
        gl.BindRenderbuffer(GL_RENDERBUFFER, samples_[std::size_t(i)]);
        gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, kFormats[i], width, height);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GLenum(GL_COLOR_ATTACHMENT0 + i), GL_RENDERBUFFER,
                                   samples_[std::size_t(i)]);
    }
    const bool many = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl.BindFramebuffer(GL_FRAMEBUFFER, oneBuffer_);
    for (GLsizei i = 0; i < images; ++i) {
        gl.BindTexture(GL_TEXTURE_2D, textures_[std::size_t(i)]);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GLint(kFormats[i]), width, height, 0, i == 2 ? GL_RED : GL_RGBA,
                      GL_FLOAT, nullptr);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GLenum(GL_COLOR_ATTACHMENT0 + i), GL_TEXTURE_2D,
                                textures_[std::size_t(i)], 0);
    }
    if (!many || gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        SDL_Log("The framebuffer for 3D is incomplete");
    width_ = width;
    height_ = height;
    hasTranslucent_ = translucent;
}

void SceneRenderer::upload(const Item& item) {
    auto& [shown, next] = buffers_[item.id];
    if (!shown.meshVao) {
        for (Buffer* b : {&shown, &next}) {
            gl.GenVertexArrays(1, &b->meshVao);
            gl.GenVertexArrays(1, &b->lineVao);
            gl.GenBuffers(3, b->buffers.ids.data());
            gl.BindVertexArray(b->meshVao);
            gl.BindBuffer(GL_ARRAY_BUFFER, b->buffers.ids[0]);
            gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, b->buffers.ids[1]);
            constexpr GLsizei kVertex = sizeof(Mesh::Vertex), kLine = sizeof(Mesh::Line);
            for (GLuint i = 0; i < 3; ++i) gl.EnableVertexAttribArray(i);
            gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kVertex, nullptr);
            gl.VertexAttribPointer(1, 3, GL_SHORT, GL_TRUE, kVertex, offsetIn(offsetof(Mesh::Vertex, nx)));
            gl.VertexAttribPointer(2, 1, GL_SHORT, GL_FALSE, kVertex, offsetIn(offsetof(Mesh::Vertex, isFill)));
            gl.BindVertexArray(b->lineVao);
            gl.BindBuffer(GL_ARRAY_BUFFER, b->buffers.ids[2]);
            for (GLuint i = 0; i < 3; ++i) gl.EnableVertexAttribArray(i), gl.VertexAttribDivisor(i, 1);
            gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kLine, nullptr);
            gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, kLine, offsetIn(offsetof(Mesh::Line, bx)));
            gl.VertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, kLine, offsetIn(offsetof(Mesh::Line, start)));
        }
        gl.BindVertexArray(0);
    }
    // As in CurveRenderer: what has begun gets finished.
    while (next.geometry || shown.geometry != item.geometry) {
        if (!next.geometry) next.geometry = item.geometry, next.sent = 0;
        const Mesh& m = next.geometry->mesh;
        if (!sender_.send(next.buffers,
                          {{{m.vertices.data(), m.vertices.size() * sizeof m.vertices[0]},
                            {m.triangles.data(), m.triangles.size() * sizeof m.triangles[0]},
                            {m.lines.data(), m.lines.size() * sizeof m.lines[0]}}},
                          next.sent)) {
            unfinished_ = true;
            return;
        }
        std::swap(shown, next);
        next.geometry = nullptr;
    }
}

void SceneRenderer::drawMesh(const Item& item, const Buffer& b, const Placement& at, bool translucent) {
    const auto unit = [](const Projection::Point& p) {
        const double size = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        return std::array{float(p[0] / size), float(p[1] / size), float(p[2] / size)};
    };
    // From above the left shoulder
    Projection::Point toLight{};
    for (std::size_t i = 0; i < 3; ++i)
        toLight[i] = scene_.projection.toViewer()[i] + 0.7 * scene_.projection.up()[i] - 0.45 * scene_.projection.right()[i];
    const auto light = unit(toLight), viewer = unit(scene_.projection.toViewer());
    gl.UseProgram(meshProgram_);
    gl.UniformMatrix4fv(mesh_.matrix, 1, GL_FALSE, scene_.projection.matrix().data());
    gl.Uniform3f(mesh_.scale, at.scale[0], at.scale[1], at.scale[2]);
    gl.Uniform3f(mesh_.offset, at.offset[0], at.offset[1], at.offset[2]);
    gl.Uniform4fv(mesh_.color, 1, item.color.data());
    gl.Uniform1f(mesh_.fillOpacity, item.fillOpacity);
    gl.Uniform3f(mesh_.light, light[0], light[1], light[2]);
    gl.Uniform3f(mesh_.viewer, viewer[0], viewer[1], viewer[2]);
    gl.Uniform1i(mesh_.translucent, translucent);
    gl.BindVertexArray(b.meshVao);
    for (GLenum i = 0; i < 6; ++i) gl.Enable(GL_CLIP_DISTANCE0 + i);
    gl.DrawElements(GL_TRIANGLES, GLsizei(b.geometry->mesh.triangles.size()), GL_UNSIGNED_INT, nullptr);
    for (GLenum i = 0; i < 6; ++i) gl.Disable(GL_CLIP_DISTANCE0 + i);
}

void SceneRenderer::drawLines(const Item& item, const Buffer& b, const Placement& at, bool translucent) {
    // Relative to the radius, as in CurveRenderer
    static constexpr float kSolid[] = {0, 0}, kDashed[] = {6, 12}, kDotted[] = {0, 5};
    const float* normal = item.style == LineStyle::Solid    ? kSolid
                          : item.style == LineStyle::Dashed ? kDashed
                                                            : kDotted;
    const float* strict = item.style == LineStyle::Solid ? kDashed : normal;
    const float dashes[4] = {normal[0], normal[1], strict[0], strict[1]};
    gl.UseProgram(lineProgram_);
    gl.UniformMatrix4fv(line_.matrix, 1, GL_FALSE, scene_.projection.matrix().data());
    gl.Uniform3f(line_.scale, at.scale[0], at.scale[1], at.scale[2]);
    gl.Uniform3f(line_.offset, at.offset[0], at.offset[1], at.offset[2]);
    gl.Uniform2f(line_.viewport, float(width_), float(height_));
    gl.Uniform2fv(line_.dashes, 2, dashes);
    gl.Uniform1f(line_.pixels, float(scene_.projection.scale()) * scene_.pixelScale);
    gl.Uniform1i(line_.translucent, translucent);
    gl.BindVertexArray(b.lineVao);
    gl.VertexAttrib4fv(3, item.color.data());
    const float shape[4] = {item.width * scene_.pixelScale / 2, 0, float(kEdge), 0};
    gl.VertexAttrib4fv(4, shape);
    gl.DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(b.geometry->mesh.lines.size()));
}

// Its surfaces are either all fills or none.
bool SceneRenderer::hasFill(const Item& item) {
    const auto& g = buffers_[item.id].shown.geometry;
    return g && !g->mesh.vertices.empty() && g->mesh.vertices[0].isFill;
}

void SceneRenderer::drawItems(Part part, bool translucent) {
    const View& view = scene_.view;
    for (const Item& item : scene_.items) {
        const Buffer& b = buffers_[item.id].shown;
        if (!b.geometry || !b.geometry->space) continue;
        const Geometry& g = *b.geometry;
        const float opacity = item.color[3] * (part == Part::Surfaces && hasFill(item) ? item.fillOpacity : 1);
        if (opacity <= 0 || (opacity < kOpaque) != translucent) continue;
        const Placement at{
            {float(g.unitsX / view.unitsX), float(g.unitsY / view.unitsY), float(g.unitsZ / view.unitsZ)},
            {float((g.originX - view.cx) / view.unitsX), float((g.originY - view.cy) / view.unitsY),
             float((g.originZ - view.cz) / view.unitsZ)}};
        if (part == Part::Surfaces && !g.mesh.triangles.empty()) drawMesh(item, b, at, translucent);
        if (part == Part::Lines && !g.mesh.lines.empty()) drawLines(item, b, at, translucent);
    }
}

void SceneRenderer::draw(const std::vector<Item>& items, const std::vector<Mark>& marks, const View& view,
                         const Projection& projection, int x, int y, int width, int height,
                         int framebufferHeight, float pixelScale, std::chrono::duration<double> frameTime) {
    unfinished_ = false;
    std::erase_if(buffers_, [&](auto& entry) {
        if (std::any_of(items.begin(), items.end(), [&](const Item& i) { return i.id == entry.first; }))
            return false;
        release(entry.second.shown);
        release(entry.second.next);
        return true;
    });
    if (width <= 0 || height <= 0) return;

    Scene scene{items, marks, view, projection, width, height, pixelScale};
    GLint target = 0;
    gl.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    gl.Disable(GL_SCISSOR_TEST);
    gl.Disable(GL_CULL_FACE);
    if (!isDrawn_ || !(scene == scene_)) {
        scene_ = std::move(scene);
        gl.ActiveTexture(GL_TEXTURE0);
        sender_.begin(frameTime);
        for (const Item& item : items) upload(item);
        drawScene();
        isDrawn_ = !unfinished_;
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
    drawImage(x, framebufferHeight - y - height);
}

void SceneRenderer::drawScene() {
    const auto& [items, marks, view, projection, width, height, pixelScale] = scene_;
    const bool translucent = std::any_of(items.begin(), items.end(), [&](const Item& i) {
        return i.color[3] < kOpaque || (i.fillOpacity < kOpaque && hasFill(i));
    }) || std::any_of(marks.begin(), marks.end(), [](const Mark& m) { return m.color[3] < kOpaque; });
    resize(width, height, translucent);
    hasSums_ = translucent;
    gl.BindBuffer(GL_ARRAY_BUFFER, markBuffer_);
    // Those that are opaque come first.
    std::vector<Mark> sorted = marks;
    const auto clear = std::stable_partition(sorted.begin(), sorted.end(),
                                             [](const Mark& m) { return m.color[3] >= kOpaque; });
    for (Mark& m : sorted) m.radius *= pixelScale;
    gl.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(sorted.size() * sizeof(Mark)), sorted.data(), GL_STREAM_DRAW);
    auto drawMarks = [&](std::size_t first, std::size_t count, bool isClear) {
        if (count == 0) return;
        static constexpr float kNone[4] = {};
        gl.UseProgram(lineProgram_);
        gl.UniformMatrix4fv(line_.matrix, 1, GL_FALSE, scene_.projection.matrix().data());
        gl.Uniform3f(line_.scale, 1, 1, 1);
        gl.Uniform3f(line_.offset, 0, 0, 0);
        gl.Uniform2f(line_.viewport, float(width), float(height));
        gl.Uniform2fv(line_.dashes, 2, kNone);
        gl.Uniform1f(line_.pixels, 1);
        gl.Uniform1i(line_.translucent, isClear);
        gl.BindVertexArray(markVao_);
        gl.BindBuffer(GL_ARRAY_BUFFER, markBuffer_);
        for (const auto& [index, size, offset] :
             {std::tuple(0u, 3, offsetof(Mark, ax)), {1u, 3, offsetof(Mark, bx)},
              {3u, 4, offsetof(Mark, color)}, {4u, 3, offsetof(Mark, radius)}})
            gl.VertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(Mark), offsetIn(first * sizeof(Mark) + offset));
        gl.DrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(count));
    };
    const std::size_t opaqueMarks = std::size_t(clear - sorted.begin());

    static constexpr GLenum kImages[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
    static constexpr GLenum kOnlySums[] = {GL_NONE, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
    gl.BindFramebuffer(GL_FRAMEBUFFER, manyBuffer_);
    gl.Viewport(0, 0, width, height);
    gl.Enable(GL_MULTISAMPLE);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LEQUAL);
    gl.DepthMask(GL_TRUE);
    gl.Disable(GL_BLEND);
    gl.DrawBuffers(1, kImages);
    gl.ClearColor(0, 0, 0, 0);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    drawItems(Part::Surfaces, false);
    // Lines cover part of a pixel at their edges, which becomes some of its samples. Surfaces do so
    // by themselves.
    gl.Enable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    gl.Enable(GL_SAMPLE_ALPHA_TO_ONE);
    drawItems(Part::Lines, false);
    drawMarks(0, opaqueMarks, false);
    gl.Disable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    gl.Disable(GL_SAMPLE_ALPHA_TO_ONE);

    if (translucent) {
        gl.DrawBuffers(3, kOnlySums);
        // The first adds up colors, and multiplies how much light each leaves through.
        gl.ClearColor(0, 0, 0, 1);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        const GLenum last[] = {GL_NONE, GL_NONE, GL_COLOR_ATTACHMENT2};
        gl.DrawBuffers(3, last);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.DrawBuffers(3, kOnlySums);
        gl.DepthMask(GL_FALSE);
        gl.Enable(GL_BLEND);
        gl.BlendEquation(GL_FUNC_ADD);
        gl.BlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        drawItems(Part::Surfaces, true);
        drawItems(Part::Lines, true);
        drawMarks(opaqueMarks, sorted.size() - opaqueMarks, true);
        gl.DepthMask(GL_TRUE);
    }
    gl.Disable(GL_DEPTH_TEST);

    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, manyBuffer_);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, oneBuffer_);
    for (int i = 0; i < (translucent ? 3 : 1); ++i) {
        GLenum to[3] = {GL_NONE, GL_NONE, GL_NONE};
        to[i] = kImages[i];
        gl.ReadBuffer(kImages[i]);
        gl.DrawBuffers(i + 1, to);
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
}

void SceneRenderer::drawImage(int x, int y) {
    gl.Viewport(x, y, scene_.width, scene_.height);
    gl.Enable(GL_BLEND);
    gl.BlendEquation(GL_FUNC_ADD);
    gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl.UseProgram(blendProgram_);
    gl.Uniform2i(blend_.origin, x, y);
    gl.Uniform1i(blend_.translucent, hasSums_);
    for (int i = 2; i >= 0; --i) {
        gl.ActiveTexture(GLenum(GL_TEXTURE0 + i));
        gl.BindTexture(GL_TEXTURE_2D, textures_[std::size_t(i)]);
    }
    gl.BindVertexArray(emptyVao_);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
}

} // namespace desmic
