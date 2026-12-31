// The graph in 3D: looking around in it, its axes and grid, points, and what the mouse is on.
#include "app.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace desmic {
namespace {

constexpr double kHalf = kSpacePixels / 2; // from the center of the cube to its sides
constexpr float kReach = float(kHalf) + 0.05f;

using Position = std::array<double, 3>; // in the cube, as in a Mesh

bool isInside(const Position& p) {
    return std::all_of(p.begin(), p.end(), [](double v) { return std::fabs(v) <= kReach; });
}

std::array<float, 4> withOpacity(const Color& c, float opacity) { return {c[0], c[1], c[2], opacity}; }

} // namespace

// ---------------------------------------------------------------- view

const View& App::shownView() const { return settings_.space ? space_.view : view_; }

void App::projectSpace() {
    projection_ = Projection(space_, settings_.perspective, graphPos_.x, graphPos_.y, view_.width, view_.height);
}

void App::zoomSpace(double factor) {
    View& v = space_.view;
    v.unitsX = clampUnits(v.unitsX * factor, v.cx);
    v.unitsY = clampUnits(v.unitsY * factor, v.cy);
    v.unitsZ = clampUnits(v.unitsZ * factor, v.cz);
}

// Only one axis, which keeps its value at that place on the screen.
void App::zoomSpaceAxis(double factor, Axis axis, ImVec2 about) {
    const auto edge = numberedEdge(int(axis) - 1);
    const double place = edge ? (std::clamp(edge->along(about), 0.0, 1.0) - 0.5) * 2 * kHalf : 0;
    View& v = space_.view;
    double& center = axis == Axis::X ? v.cx : axis == Axis::Y ? v.cy : v.cz;
    double& units = axis == Axis::X ? v.unitsX : axis == Axis::Y ? v.unitsY : v.unitsZ;
    const double next = clampUnits(units * factor, center);
    center = std::clamp(center + place * (units - next), -1e280, 1e280);
    units = next;
}

// Zooms by this many steps of the mouse wheel.
void App::scrollSpace(float wheel) {
    const double factor = std::pow(0.88, wheel);
    if (scrollAxis_ == Axis::None) zoomSpace(factor);
    else zoomSpaceAxis(factor, scrollAxis_, scrollAt_);
}

// Moves what's in the cube by that many pixels on the screen.
void App::panSpace(double dx, double dy) {
    View& v = space_.view;
    auto part = [&](std::size_t i) {
        return (dx * projection_.right()[i] - dy * projection_.up()[i]) / projection_.scale();
    };
    v.cx = std::clamp(v.cx - part(0) * v.unitsX, -1e280, 1e280);
    v.cy = std::clamp(v.cy - part(1) * v.unitsY, -1e280, 1e280);
    v.cz = std::clamp(v.cz - part(2) * v.unitsZ, -1e280, 1e280);
}

// With perspective, equal distances on the screen aren't equal on the edge.
double App::NumberedEdge::along(ImVec2 p) const {
    const double dx = high.x - low.x, dy = high.y - low.y;
    const double shown = ((p.x - low.x) * dx + (p.y - low.y) * dy) / (dx * dx + dy * dy);
    const double inside = std::clamp(shown, 0.0, 1.0);
    const double sum = (1 - inside) * highDistance + inside * lowDistance;
    return inside * lowDistance / sum + (shown - inside) * lowDistance * highDistance / (sum * sum);
}

// Moves what's in the cube along one axis, so that it follows the mouse at the edge with the numbers.
void App::panSpaceAxis(Axis axis, ImVec2 from, ImVec2 to) {
    const auto edge = numberedEdge(int(axis) - 1);
    if (!edge) return;
    View& v = space_.view;
    double& center = axis == Axis::X ? v.cx : axis == Axis::Y ? v.cy : v.cz;
    const double units = axis == Axis::X ? v.unitsX : axis == Axis::Y ? v.unitsY : v.unitsZ;
    center = std::clamp(center - (edge->along(to) - edge->along(from)) * 2 * kHalf * units, -1e280, 1e280);
}

void App::equalizeSpace() {
    View& v = space_.view;
    v.unitsX = v.unitsY = v.unitsZ =
        std::cbrt(v.unitsX) * std::cbrt(v.unitsY) * std::cbrt(v.unitsZ);
}

// ---------------------------------------------------------------- mouse and touch

void App::handleSpaceMouse(bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool started = ImGui::IsItemActivated();
    const bool looks = started || (hovered && drag_ == Drag::None);
    // Scrolling moves the other axes, and points. What it began with stays, even if one of those is
    // closer to the mouse by now.
    if (!hovered || !io.KeyShift || io.KeyCtrl ||
        std::hypot(io.MousePos.x - scrollAt_.x, io.MousePos.y - scrollAt_.y) > 25)
        scrollStays_ = false;
    const bool stays = scrollStays_ && scrollAxis_ != Axis::None;
    const auto point = looks && !stays ? pointNear(io.MousePos, true) : std::nullopt;
    // With Shift, the edge that the mouse is close to
    const Axis axis = scrollStays_                                      ? scrollAxis_
                      : looks && io.KeyShift && !io.KeyCtrl && !point ? spaceAxisNear(io.MousePos)
                                                                      : Axis::None;
    if (started && drag_ != Drag::Fingers) {
        dragStart_ = io.MousePos;
        drag_ = axis != Axis::None ? Drag::AlongAxis : io.KeyShift ? Drag::Pan : Drag::Rotate;
        dragAxis_ = axis;
        if (const auto& p = point) {
            drag_ = Drag::Point;
            dragPoint_ = *p;
            const ImVec2 at = onScreen(rows_[p->row].analysis.points[p->point]);
            dragOffset_ = {at.x - io.MousePos.x, at.y - io.MousePos.y};
        }
    }
    if (drag_ == Drag::Fingers ? fingers_.empty() : !ImGui::IsItemActive()) drag_ = Drag::None;
    if (ImGui::IsItemActive()) clicking_ = started ? !io.KeyShift : clicking_ && fingers_.size() < 2;
    if (ImGui::IsItemActive() && fingers_.size() >= 2 && drag_ != Drag::Fingers) drag_ = Drag::Fingers;
    else if (drag_ == Drag::Fingers) pinchSpace();
    for (Finger& f : fingers_) f.before = f.at;
    if (ImGui::IsItemDeactivated() && isClick()) {
        history_.amendView(space_);
        clickGraph(io.MouseClickedPos[0]);
    }
    const float growth = std::min(io.DeltaTime, 0.02f) / 0.08f;
    dragGrowth_ = std::clamp(dragGrowth_ + (drag_ == Drag::Point ? growth : -growth), 0.f, 1.f);

    const bool moved = !started && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0);
    if (moved && drag_ == Drag::Rotate) space_.rotate(io.MouseDelta.x, io.MouseDelta.y);
    if (moved && drag_ == Drag::Pan) panSpace(io.MouseDelta.x, io.MouseDelta.y);
    if (moved && drag_ == Drag::AlongAxis)
        panSpaceAxis(dragAxis_, {io.MousePos.x - io.MouseDelta.x, io.MousePos.y - io.MouseDelta.y}, io.MousePos);
    if (moved && drag_ == Drag::Point)
        dragSpacePoint({io.MousePos.x + dragOffset_.x, io.MousePos.y + dragOffset_.y}, io.KeyShift);

    // Some systems turn Shift+scroll into horizontal scrolling.
    const float wheel = io.MouseWheel != 0 || !io.KeyShift ? io.MouseWheel : io.MouseWheelH;
    if (hovered && !io.KeyCtrl && wheel != 0) {
        scrollAxis_ = drag_ == Drag::AlongAxis ? dragAxis_ : axis;
        scrollAt_ = io.MousePos;
        scrollStays_ = io.KeyShift;
        scrollSpace(wheel);
        scrolled_ = wheel;
        scrolledView_ = space_.view;
    }
    // Shift also types capitals, so be sure it's meant.
    highlight_ = drag_ == Drag::AlongAxis ? dragAxis_ : drag_ == Drag::None && usingMouse_ ? axis : Axis::None;
    if (const auto edge = drag_ == Drag::AlongAxis ? numberedEdge(int(dragAxis_) - 1) : std::nullopt) {
        const float x = std::fabs(edge->high.x - edge->low.x), y = std::fabs(edge->high.y - edge->low.y);
        const bool falls = (edge->high.x > edge->low.x) == (edge->high.y > edge->low.y); // to the right
        ImGui::SetMouseCursor(x > 2.4f * y ? ImGuiMouseCursor_ResizeEW
                              : y > 2.4f * x ? ImGuiMouseCursor_ResizeNS
                              : falls        ? ImGuiMouseCursor_ResizeNWSE
                                             : ImGuiMouseCursor_ResizeNESW);
    } else if (drag_ == Drag::Point || (hovered && drag_ == Drag::None && highlight_ == Axis::None &&
                                        (point || clickableAt(io.MousePos) >= 0))) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
}

// Two fingers move and zoom.
void App::pinchSpace() {
    const float n = float(fingers_.size());
    ImVec2 before{0, 0}, now{0, 0};
    for (const Finger& f : fingers_) {
        before = {before.x + f.before.x / n, before.y + f.before.y / n};
        now = {now.x + f.at.x / n, now.y + f.at.y / n};
    }
    float spreadBefore = 0, spreadNow = 0;
    for (const Finger& f : fingers_) {
        spreadBefore += std::hypot(f.before.x - before.x, f.before.y - before.y) / n;
        spreadNow += std::hypot(f.at.x - now.x, f.at.y - now.y) / n;
    }
    panSpace(now.x - before.x, now.y - before.y);
    zoomSpace(std::max(spreadBefore, 10.f) / std::max(spreadNow, 10.f));
}

// Its height stays the same, unless that's all that can change, or `upward`.
void App::dragSpacePoint(ImVec2 to, bool upward) {
    if (dragPoint_.row >= int(rows_.size()) || dragPoint_.point >= rows_[dragPoint_.row].analysis.points.size()) return;
    const Point& point = rows_[dragPoint_.row].analysis.points[dragPoint_.point];
    const bool movesUp = point.isSpatial && isMovable(point.z);
    Position p = inCube(point);
    if (movesUp && (upward || !(isMovable(point.x) || isMovable(point.y)))) {
        // With perspective, a pixel isn't the same everywhere, so this gets closer step by step.
        for (int i = 0; i < 4; ++i) {
            const auto at = projection_.toScreen(p), above = projection_.toScreen({p[0], p[1], p[2] + 1});
            const double dx = above.x - at.x, dy = above.y - at.y, square = dx * dx + dy * dy;
            if (square < 1e-4) return; // seen from above
            p[2] = std::clamp(p[2] + ((to.x - at.x) * dx + (to.y - at.y) * dy) / square, -kHalf, kHalf);
        }
        return movePoint(dragPoint_, {NAN, NAN, desmic::toWorld(space_.view, p)[2]});
    }
    const Projection::Ray ray = projection_.ray(to.x, to.y);
    // Seen from the side, a plane at its height is only a line. Then it's the one facing the viewer.
    Position normal{0, 0, 1};
    if (std::fabs(ray.direction[2]) < 0.08) normal = projection_.toViewer();
    double distance = 0, along = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        distance += (p[i] - ray.origin[i]) * normal[i];
        along += ray.direction[i] * normal[i];
    }
    for (std::size_t i = 0; i < 2; ++i)
        p[i] = std::clamp(ray.origin[i] + ray.direction[i] * distance / along, -kHalf, kHalf);
    const Position world = desmic::toWorld(space_.view, p);
    movePoint(dragPoint_, {world[0], world[1], NAN});
}

// ---------------------------------------------------------------- places

std::array<double, 3> App::inCube(const Point& p) const {
    return toPixels(space_.view, {p.x.value, p.y.value, p.isSpatial ? p.z.value : 0});
}

// Far away if it can't be seen.
ImVec2 App::onScreen(const Point& p) const {
    if (!settings_.space) return toScreen(p.x.value, p.y.value);
    const Position at = inCube(p);
    if (!isInside(at)) return {-1e6f, -1e6f};
    const auto shown = projection_.toScreen(at);
    return shown.visible ? ImVec2(float(shown.x), float(shown.y)) : ImVec2(-1e6f, -1e6f);
}

std::optional<App::SpacePlace> App::spaceCurveNear(ImVec2 at) const {
    const bool touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    std::optional<SpacePlace> best;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || !r.analysis.curve) continue;
        const auto g = plotter_.result(r.id);
        const View& v = space_.view;
        // While it's still for another view, it's drawn in the right place, but not worth finding.
        if (!g || !g->space || g->unitsX != v.unitsX || g->unitsY != v.unitsY || g->unitsZ != v.unitsZ ||
            g->originX != v.cx || g->originY != v.cy || g->originZ != v.cz)
            continue;
        const auto found = trace(g->mesh, projection_, at.x, at.y, touch ? 24 : 8);
        if (found && (!best || found->depth < best->trace.depth)) best = SpacePlace{i, *found};
    }
    return best;
}

bool App::isHidden(const Point& p) const {
    const Position at = inCube(p);
    const auto shown = projection_.toScreen(at);
    const auto front = spaceCurveNear({float(shown.x), float(shown.y)});
    return front && front->trace.depth < shown.depth - 20 &&
           rows_[std::size_t(front->row)].style.opacity > 0.9f;
}

std::string App::coordinates(const Point& p) const {
    if (!settings_.space) return coordinates(p.x.value, p.y.value);
    const View& v = space_.view;
    const double scale = projection_.scale();
    return "(" + exactNumber(p.x.value, v.unitsX / scale) + ", " + exactNumber(p.y.value, v.unitsY / scale) +
           ", " + exactNumber(p.isSpatial ? p.z.value : 0, v.unitsZ / scale) + ")";
}

// ---------------------------------------------------------------- drawing

void App::drawSpace(ImDrawList* dl, bool hovered) {
    const ImVec2 corner{graphPos_.x + float(view_.width), graphPos_.y + float(view_.height)};
    dl->AddRectFilled(graphPos_, corner, blend(0));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool looks = hovered && drag_ == Drag::None;
    const auto near = drag_ == Drag::Point ? std::optional(dragPoint_)
                      : looks              ? pointNear(mouse, false)
                                           : std::nullopt;
    const auto place = looks && !near && highlight_ == Axis::None ? spaceCurveNear(mouse) : std::nullopt;
    marks_.clear();
    addSpaceGrid();
    addSpacePoints(near);
    if (place) {
        const Position& p = place->trace.at;
        const float x = float(p[0]), y = float(p[1]), z = float(p[2]);
        marks_.push_back({x, y, z, x, y, z, withOpacity(blendColor(0), 1), 6, SceneRenderer::Mark::Ball, kReach});
        marks_.push_back({x, y, z, x, y, z, withOpacity(baseColor(rows_[place->row].style), 1), 4.5f,
                          SceneRenderer::Mark::Ball, kReach});
    }
    dl->AddCallback(
        [](const ImDrawList*, const ImDrawCmd* cmd) {
            static_cast<App*>(cmd->UserCallbackData)->renderCurves();
        },
        this);
    dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    drawSpaceNumbers(dl);

    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || r.analysis.kind != Kind::Points) continue;
        for (std::size_t k = 0; k < r.analysis.points.size(); ++k) {
            const Style& s = r.columnStyle(r.analysis.points[k].column);
            const bool highlighted = near && near->row == i && near->point == k;
            if (!s.label || (highlighted && s.labelText.empty())) continue;
            const ImVec2 p = onScreen(r.analysis.points[k]);
            if (p.x < graphPos_.x) continue;
            const std::string text = !s.labelText.empty() ? labelText(s.labelText)
                                     : r.analysis.isComplex ? valueText(r.analysis, k, 6)
                                                            : coordinates(r.analysis.points[k]);
            outlinedText(dl, {p.x + s.pointSize / 2 + 6, p.y - s.pointSize / 2 - ImGui::GetFontSize()},
                         toColor(baseColor(s, k), s.opacity), blend(0), text);
        }
    }
    if (near && near->row < int(rows_.size()) && near->point < rows_[near->row].analysis.points.size()) {
        const Row& r = rows_[near->row];
        const Point& p = r.analysis.points[near->point];
        const Style& s = r.columnStyle(p.column);
        const ImVec2 at = onScreen(p);
        if (at.x >= graphPos_.x)
            drawReadout(dl, at, r.analysis.isComplex ? valueText(r.analysis, near->point, 6) : coordinates(p),
                        s.label && !s.labelText.empty());
    } else if (place) {
        const auto at = projection_.toScreen(place->trace.at);
        drawReadout(dl, {float(at.x), float(at.y)},
                    describe(*rows_[place->row].analysis.curve, space_.view, place->trace.at, 1 / projection_.scale()),
                    false);
    }
}

std::vector<App::Tick> App::spaceTicks(int axis) const {
    const View& v = space_.view;
    const double center = axis == 0 ? v.cx : axis == 1 ? v.cy : v.cz;
    const double units = axis == 0 ? v.unitsX : axis == 1 ? v.unitsY : v.unitsZ;
    // Lines are closer together than in the plane, as most are seen at an angle.
    auto all = evenTicks(center - kHalf * units, center + kHalf * units, 0.7 * units / projection_.scale(),
                         spaceAxis(axis).step);
    for (Tick& t : all) {
        if (t.major && t.label.empty()) t.label = "0";
        t.at = (t.at - center) / units;
    }
    return all;
}

const GraphSettings::Axis& App::spaceAxis(int axis) const {
    return axis == 0 ? settings_.x : axis == 1 ? settings_.y : settings_.z;
}

void App::addSpaceGrid() {
    auto line = [&](const Position& a, const Position& b, const Color& color, float radius) {
        marks_.push_back({float(a[0]), float(a[1]), float(a[2]), float(b[0]), float(b[1]), float(b[2]),
                          withOpacity(color, 1), radius, SceneRenderer::Mark::Line, kReach});
    };
    const Position origin = toPixels(space_.view, {0, 0, 0});
    if (settings_.showGrid && std::fabs(origin[2]) <= kHalf) {
        const Color &strong = preferences_.theme.grid, back = blendColor(0);
        Color faint;
        for (std::size_t i = 0; i < 3; ++i) faint[i] = back[i] + 0.45f * (strong[i] - back[i]);
        for (const bool major : {false, true}) {
            if (!major && !settings_.showMinorGrid) continue;
            // Those that are axes are drawn below.
            for (const Tick& t : spaceTicks(0))
                if (t.major == major && !(settings_.y.show && std::fabs(t.at - origin[0]) < 0.01))
                    line({t.at, -kHalf, origin[2]}, {t.at, kHalf, origin[2]}, major ? strong : faint, 0.6f);
            for (const Tick& t : spaceTicks(1))
                if (t.major == major && !(settings_.x.show && std::fabs(t.at - origin[1]) < 0.01))
                    line({-kHalf, t.at, origin[2]}, {kHalf, t.at, origin[2]}, major ? strong : faint, 0.6f);
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        const std::size_t a = std::size_t(axis), b = (a + 1) % 3, c = (a + 2) % 3;
        if (settings_.showBox)
            for (const auto& [i, j] : {std::pair(-1, -1), {-1, 1}, {1, -1}, {1, 1}}) {
                Position from{}, to{};
                from[a] = -kHalf, to[a] = kHalf;
                from[b] = to[b] = i * kHalf;
                from[c] = to[c] = j * kHalf;
                line(from, to, blendColor(0.3f), 0.6f);
            }
        if (!spaceAxis(axis).show || std::fabs(origin[b]) > kHalf || std::fabs(origin[c]) > kHalf) continue;
        Position from = origin, to = origin;
        from[a] = -kHalf, to[a] = kHalf;
        line(from, to, blendColor(0.95f), 1);
    }
    if (const auto edge = highlight_ != Axis::None ? numberedEdge(int(highlight_) - 1) : std::nullopt) {
        Position from = edge->middle, to = edge->middle;
        from[std::size_t(highlight_) - 1] = -kHalf, to[std::size_t(highlight_) - 1] = kHalf;
        const ImVec4 blue = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        line(from, to, {blue.x, blue.y, blue.z}, 1.8f);
    }
}

void App::addSpacePoints(const std::optional<PointRef>& marked) {
    using Mark = SceneRenderer::Mark;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || r.analysis.kind != Kind::Points) continue;
        const auto& points = r.analysis.points;
        for (std::size_t k = 0; k < points.size(); ++k) {
            const Position p = inCube(points[k]);
            if (!std::isfinite(p[0] + p[1] + p[2])) continue;
            const Style& s = r.columnStyle(points[k].column);
            const float x = float(p[0]), y = float(p[1]), z = float(p[2]);
            if (s.connect && k + 1 < points.size() && points[k + 1].column == points[k].column) {
                const Position q = inCube(points[k + 1]);
                if (std::isfinite(q[0] + q[1] + q[2]))
                    marks_.push_back({x, y, z, float(q[0]), float(q[1]), float(q[2]),
                                      withOpacity(baseColor(s), s.opacity), s.lineWidth / 2, Mark::Line, kReach});
            }
            const bool dragged = dragPoint_.row == i && dragPoint_.point == k;
            const bool highlighted = marked && marked->row == i && marked->point == k;
            const float radius = s.pointSize / 2 + 3 * std::max(dragged ? dragGrowth_ : 0, highlighted ? 0.5f : 0);
            const float kind = s.point == PointStyle::Filled ? Mark::Ball
                               : s.point == PointStyle::Open ? Mark::Ring
                                                             : Mark::Cross;
            marks_.push_back({x, y, z, x, y, z, withOpacity(baseColor(s, k), s.opacity), radius, kind, kReach});
        }
    }
}

// These edges are on the outline of the cube, so nothing is in front of them. There's none if it would
// be too short for numbers, or if the axis isn't shown.
std::optional<App::NumberedEdge> App::numberedEdge(int axis) const {
    if (!spaceAxis(axis).show) return std::nullopt;
    const double viewer = projection_.distance();
    // Whether the side of the cube at that end of the axis faces the viewer
    auto isFacing = [&](std::size_t axis, int end) {
        return projection_.toViewer()[axis] * end * viewer > (settings_.perspective ? kHalf : 0);
    };
    const std::size_t a = std::size_t(axis), b = (a + 1) % 3, c = (a + 2) % 3;
    std::optional<Position> edge; // the lower one, or the one on the left for z
    double best = 0;
    for (const auto& [i, j] : {std::pair(-1, -1), {-1, 1}, {1, -1}, {1, 1}}) {
        if (isFacing(b, i) == isFacing(c, j)) continue;
        Position at{};
        at[b] = i * kHalf, at[c] = j * kHalf;
        const auto shown = projection_.toScreen(at);
        const double score = axis == 2 ? -shown.x : shown.y - 0.2 * shown.x;
        if (!edge || score > best) edge = at, best = score;
    }
    bool isAxis = false;
    if (!settings_.showBox) {
        Position origin = toPixels(space_.view, {0, 0, 0});
        origin[a] = 0;
        if (std::fabs(origin[b]) <= kHalf && std::fabs(origin[c]) <= kHalf) {
            isAxis = !edge || origin != *edge;
            edge = origin;
        }
    }
    if (!edge) return std::nullopt;

    Position from = *edge, to = *edge;
    from[a] = -kHalf, to[a] = kHalf;
    const auto p = projection_.toScreen(from), q = projection_.toScreen(to);
    const double length = std::hypot(q.x - p.x, q.y - p.y);
    if (length < 60) return std::nullopt;
    const auto middle = projection_.toScreen({0, 0, 0});
    double nx = -(q.y - p.y) / length, ny = (q.x - p.x) / length; // away from the cube
    if (isAxis ? axis == 2 ? nx > 0 : ny < 0
               : nx * ((p.x + q.x) / 2 - middle.x) + ny * ((p.y + q.y) / 2 - middle.y) < 0)
        nx = -nx, ny = -ny;
    const auto distance = [&](double depth) { return settings_.perspective ? viewer + depth : 1; };
    return NumberedEdge{*edge, {float(p.x), float(p.y)}, {float(q.x), float(q.y)}, distance(p.depth),
                        distance(q.depth), {float(nx), float(ny)}, isAxis};
}

// The axis whose edge is the closest, if it or its numbers are close enough.
App::Axis App::spaceAxisNear(ImVec2 p) const {
    Axis closest = Axis::None;
    float best = 25;
    for (int axis = 0; axis < 3; ++axis) {
        const auto edge = numberedEdge(axis);
        if (!edge) continue;
        const ImVec2 at{p.x - edge->low.x, p.y - edge->low.y};
        const ImVec2 along{edge->high.x - edge->low.x, edge->high.y - edge->low.y};
        const float length = std::hypot(along.x, along.y);
        const float place = (at.x * along.x + at.y * along.y) / length;
        const float beyond = std::max({-place, place - length, 0.f});
        const float out = at.x * edge->out.x + at.y * edge->out.y;
        const float distance = std::hypot(beyond, out > 0 ? out / 2 : out); // the numbers take some space
        if (distance < best) best = distance, closest = Axis(axis + 1);
    }
    return closest;
}

// Numbers are next to the edges of the cube. Without those, they're next to the axes.
void App::drawSpaceNumbers(ImDrawList* dl) const {
    const auto middle = projection_.toScreen({0, 0, 0});
    const float height = ImGui::GetFontSize();
    const ImU32 dark = blend(0.95f), blue = ImGui::GetColorU32(ImGuiCol_CheckMark);
    for (int axis = 0; axis < 3; ++axis) {
        const std::size_t a = std::size_t(axis), b = (a + 1) % 3, c = (a + 2) % 3;
        if (!spaceAxis(axis).show) continue;
        const std::string& typed = spaceAxis(axis).label;
        const std::string name = !typed.empty() ? typed : axis == 0 ? "x" : axis == 1 ? "y" : "z";
        Position end = toPixels(space_.view, {0, 0, 0});
        if (std::fabs(end[b]) <= kHalf && std::fabs(end[c]) <= kHalf) {
            end[a] = kHalf + 26;
            const auto at = projection_.toScreen(end);
            const ImVec2 size = ImGui::CalcTextSize(name.c_str());
            // Not when looking along it
            if (std::hypot(at.x - middle.x, at.y - middle.y) > 40)
                outlinedText(dl, {float(at.x) - size.x / 2, float(at.y) - size.y / 2}, dark, blend(0), name);
        }
        const auto edge = settings_.showNumbers ? numberedEdge(axis) : std::nullopt;
        if (!edge) continue;
        const auto [nx, ny] = edge->out;
        const bool highlighted = int(highlight_) == axis + 1;
        std::vector<std::pair<ImVec2, ImVec2>> taken;
        for (const Tick& t : spaceTicks(axis)) {
            if (!t.major || (edge->isAxis && t.label == "0")) continue;
            Position on = edge->middle;
            on[a] = t.at;
            const auto at = projection_.toScreen(on);
            const ImVec2 size = ImGui::CalcTextSize(t.label.c_str());
            const float x = float(at.x + nx * (8 + size.x / 2)) - size.x / 2;
            const float y = float(at.y + ny * (4 + height / 2)) - height / 2;
            const ImVec2 low{x - 3, y}, high{x + size.x + 3, y + height};
            if (std::any_of(taken.begin(), taken.end(), [&](const auto& other) {
                    return low.x < other.second.x && other.first.x < high.x && low.y < other.second.y &&
                           other.first.y < high.y;
                }))
                continue;
            taken.emplace_back(low, high);
            dl->AddLine({float(at.x), float(at.y)}, {float(at.x + nx * 5), float(at.y + ny * 5)}, blend(0.5f));
            outlinedText(dl, {x, y}, highlighted ? blue : blend(0.75f), blend(0), t.label);
        }
    }
}

// ---------------------------------------------------------------- settings

void App::drawSpaceAxisSettings(int which) {
    GraphSettings::Axis& axis = which == 0 ? settings_.x : which == 1 ? settings_.y : settings_.z;
    View& v = space_.view;
    double& center = which == 0 ? v.cx : which == 1 ? v.cy : v.cz;
    double& units = which == 0 ? v.unitsX : which == 1 ? v.unitsY : v.unitsZ;
    ImGui::PushID(which);
    const char* const names[] = {"X", "Y", "Z"};
    ImGui::Checkbox(names[which], &axis.show);
    ImGui::SetItemTooltip("Show this axis");
    const float start = 62, fieldWidth = 90;
    const double shown[2] = {center - kHalf * units, center + kHalf * units};
    ImGui::SameLine(start);
    drawRangeFields(2 * which, shown, [&](double low, double high) {
        const double next = (high - low) / kSpacePixels, middle = low + (high - low) / 2;
        if (low < high && std::isfinite(next) && next == clampUnits(next, middle)) center = middle, units = next;
    });
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Step");
    ImGui::SameLine(start);
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::InputTextWithHint("##step", "automatic", &axis.step);
    ImGui::SetItemTooltip("Between grid lines, such as 5 or pi/2");
    ImGui::SameLine();
    ImGui::TextUnformatted("Label");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::InputTextWithHint("##label", which == 0 ? "x" : which == 1 ? "y" : "z", &axis.label);
    ImGui::PopID();
}

} // namespace desmic
