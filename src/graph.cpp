#include "app.h"

#include <SDL3/SDL_video.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <tuple>
#include <utility>

namespace desmic {
namespace {

constexpr double kDefaultWidth = 20; // world units across the default view
constexpr double kDefaultDecades = 8; // the same for logarithmic axes
constexpr float kGrabDistance = 12;  // pixels
constexpr float kFingerDistance = 24; // the same for a finger, which is less precise
constexpr float kRing = 6;           // width of the ring around points that can be dragged

// Grid spacing: major lines at 1, 2 or 5 times a power of ten, about 90 pixels apart.
struct Ticks {
    double major, minor;
    explicit Ticks(double unitsPerPixel) {
        const double target = 120 * unitsPerPixel;
        const double power = std::pow(10, std::floor(std::log10(target)));
        const double ratio = target / power;
        const int lead = ratio < 1.5 ? 1 : ratio < 3.5 ? 2 : ratio < 7.5 ? 5 : 10;
        major = lead * power;
        minor = major / (lead == 2 ? 4 : 5);
    }
    // With a chosen step: that one, or multiples or parts of it when zoomed out or in.
    Ticks(double unitsPerPixel, double step) {
        major = step;
        for (int i = 0; major < 40 * unitsPerPixel && i < 2000; ++i) major *= i % 3 == 1 ? 2.5 : 2;
        for (int i = 0; major > 500 * unitsPerPixel && i < 2000; ++i) major /= 2;
        minor = major / 4;
    }
};

// Like 3π/2, if the value is such a multiple.
std::optional<std::string> multipleOfPi(double value) {
    for (int q = 1; q <= 256; ++q) {
        const double p = std::round(value / std::numbers::pi * q);
        if (std::fabs(value / std::numbers::pi * q - p) > 1e-9 * std::max(1.0, std::fabs(p))) continue;
        if (std::fabs(p) >= 1e7) return std::nullopt;
        const std::string sign = p < 0 ? "-" : "", times = std::fabs(p) == 1 ? "" : formatNumber(std::fabs(p));
        return p == 0 ? "0" : sign + times + "π" + (q == 1 ? "" : "/" + std::to_string(q));
    }
    return std::nullopt;
}

std::string tickLabel(double value, double step) {
    char buffer[64];
    const double magnitude = std::fabs(value);
    if (magnitude >= 1e7 || (magnitude < 1e-4 && step < 1e-4)) {
        const int digits = int(std::floor(std::log10(magnitude) + 1e-9) -
                               std::floor(std::log10(step) + 1e-9));
        std::snprintf(buffer, sizeof buffer, "%.*e", std::clamp(digits, 0, 16), value);
    } else {
        const int decimals = std::max(0, -int(std::floor(std::log10(step) + 1e-9)));
        std::snprintf(buffer, sizeof buffer, "%.*f", std::min(decimals, 20), value);
    }
    return buffer;
}

// A power of ten just finer than a pixel: moving by it still looks smooth.
double pixelStep(double unitsPerPixel) { return std::pow(10, std::floor(std::log10(unitsPerPixel))); }

} // namespace

void outlinedText(ImDrawList* dl, ImVec2 p, ImU32 color, ImU32 outline, const std::string& text) {
    for (const auto& [dx, dy] : {std::pair(-1, 0), {1, 0}, {0, -1}, {0, 1}})
        dl->AddText({p.x + float(dx), p.y + float(dy)}, outline, text.c_str());
    dl->AddText(p, color, text.c_str());
}

double clampUnits(double units, double center) {
    return std::clamp(units, std::max(std::fabs(center) * 1e-14, 1e-290), 1e290);
}

// ---------------------------------------------------------------- view

ImVec2 App::toScreen(double x, double y) const {
    // What a logarithmic axis can't show is far away to the left or below.
    auto offset = [](double value, bool isLog, double center, double units) {
        if (isLog && !(value > 0)) return -1e6;
        return std::clamp((toAxis(value, isLog) - center) / units, -1e6, 1e6);
    };
    return {float(graphPos_.x + view_.width / 2 + offset(x, view_.logX, view_.cx, view_.unitsX)),
            float(graphPos_.y + view_.height / 2 - offset(y, view_.logY, view_.cy, view_.unitsY))};
}

std::pair<double, double> App::toWorld(ImVec2 p) const {
    return {fromAxis(view_.cx + (p.x - graphPos_.x - view_.width / 2) * view_.unitsX, view_.logX),
            fromAxis(view_.cy - (p.y - graphPos_.y - view_.height / 2) * view_.unitsY, view_.logY)};
}

void App::zoom(double factorX, double factorY, ImVec2 about) {
    const double dx = about.x - graphPos_.x - view_.width / 2;
    const double dy = -(about.y - graphPos_.y - view_.height / 2);
    const double nextX = clampUnits(view_.unitsX * factorX, view_.cx);
    const double nextY = clampUnits(view_.unitsY * factorY, view_.cy);
    view_.cx += dx * (view_.unitsX - nextX);
    view_.cy += dy * (view_.unitsY - nextY);
    view_.unitsX = nextX;
    view_.unitsY = nextY;
}

// Zooms by this many steps of the mouse wheel.
void App::scroll(float wheel) {
    const double factor = std::pow(0.88, wheel);
    // As in Desmos, zooming in close to the origin leaves the origin where it is. Zooming
    // out still pulls it toward the mouse, so going back and forth centers it there.
    const ImVec2 origin = toScreen(0, 0);
    const bool nearOrigin = std::fabs(scrollAt_.x - origin.x) < 50 &&
                            std::fabs(scrollAt_.y - origin.y) < 50;
    zoom(scrollAxis_ == Axis::Y ? 1 : factor, scrollAxis_ == Axis::X ? 1 : factor,
         wheel > 0 && nearOrigin ? origin : scrollAt_);
    limitView();
}

App::Pull App::pullFrom(double origin, double start, double before, double now) {
    const double away = start < origin ? -1 : 1;
    return {std::fabs(start - origin), away * (before - start), away * (now - start)};
}

double App::Pull::factor(double pixel) const {
    // Not too close to the origin, where a pixel would make a large difference, and not past it
    auto distance = [&](double moved) { return std::max(std::max(from, 30 * pixel) + moved, 10 * pixel); };
    return distance(before) / distance(now);
}

// Zooms with the mouse, as in Desmos: the origin stays where it is, and what was under the mouse at the
// beginning follows it. Along one axis, both separately, or both by the same factor. For one axis, it's the
// closest edge of the view that stays if the origin is out of view.
void App::stretch() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool single = drag_ == Drag::StretchX || drag_ == Drag::StretchY;
    auto fixed = [&](double center, double half, bool isLog) {
        // There's no 0 on a logarithmic axis, so it's the edge, where the other axis is drawn.
        return isLog ? center - half : single ? std::clamp(0.0, center - half, center + half) : 0;
    };
    const double fixedX = fixed(view_.cx, view_.width / 2 * view_.unitsX, view_.logX);
    const double fixedY = fixed(view_.cy, view_.height / 2 * view_.unitsY, view_.logY);
    // Places are in pixels from the middle of the view.
    const double middleX = graphPos_.x + view_.width / 2, middleY = graphPos_.y + view_.height / 2;
    const double nowX = io.MousePos.x - middleX, nowY = middleY - io.MousePos.y;
    const Pull x = pullFrom((fixedX - view_.cx) / view_.unitsX, dragStart_.x - middleX, nowX - io.MouseDelta.x, nowX);
    const Pull y = pullFrom((fixedY - view_.cy) / view_.unitsY, middleY - dragStart_.y, nowY + io.MouseDelta.y, nowY);
    auto zoom = [](double& center, double& units, double fixed, double factor) {
        const double next = clampUnits(units * factor, center);
        center = fixed + (center - fixed) * (next / units);
        units = next;
    };
    // Together, only moving along the diagonal makes a difference.
    const bool together = drag_ == Drag::Stretch;
    if (drag_ != Drag::StretchY) zoom(view_.cx, view_.unitsX, fixedX, (together ? x + y : x).factor());
    if (drag_ != Drag::StretchX) zoom(view_.cy, view_.unitsY, fixedY, (together ? x + y : y).factor());
}

// Numbers end near 10^308, and so do logarithmic axes.
void App::limitView() {
    auto limit = [](bool isLog, double& center, double& units, double pixels) {
        if (!isLog) return;
        units = std::min(units, 600 / pixels);
        const double most = 300 - units * pixels / 2;
        center = std::clamp(center, -most, most);
    };
    limit(view_.logX, view_.cx, view_.unitsX, view_.width);
    limit(view_.logY, view_.cy, view_.unitsY, view_.height);
}

View App::defaultView() const {
    View v = view_;
    v.cx = v.logX ? 1 : 0;
    v.cy = v.logY ? 1 : 0;
    v.unitsX = (v.logX ? kDefaultDecades : kDefaultWidth) / v.width;
    v.unitsY = (v.logY ? kDefaultDecades : kDefaultWidth) / v.width;
    return v;
}

// After a move from there that isn't worth a step to undo, or a question about saving it.
void App::amendView(const View& before) {
    if (savedView_ && sameView(*savedView_, before)) savedView_ = view_;
    history_.amendView(view_);
}

void App::setLog(bool isX, bool isLog) {
    (isX ? settings_.x : settings_.y).isLog = isLog;
    convertAxis(isX, isLog);
    history_.amendView(view_); // settings aren't part of undo
}

// Keeps showing the same range, as far as the other kind of axis can.
void App::convertAxis(bool isX, bool isLog) {
    double &center = isX ? view_.cx : view_.cy, &units = isX ? view_.unitsX : view_.unitsY;
    const double pixels = isX ? view_.width : view_.height, half = units * pixels / 2;
    double low = center - half, high = center + half;
    if (isLog) {
        if (high <= 0) high = 10;
        if (low <= 0) low = high / 1000;
    }
    low = isLog ? std::log10(low) : std::pow(10, low);
    high = isLog ? std::log10(high) : std::pow(10, high);
    (isX ? view_.logX : view_.logY) = isLog;
    center = low + (high - low) / 2;
    units = clampUnits((high - low) / pixels, center);
    if (!std::isfinite(center) || !(high > low)) resetView();
}

void App::setView(const Document::View& v) {
    view_.cx = std::clamp(v.cx, -1e280, 1e280);
    view_.cy = std::clamp(v.cy, -1e280, 1e280);
    view_.unitsX = clampUnits(v.unitsX, view_.cx);
    view_.unitsY = clampUnits(v.unitsY, view_.cy);
}

void App::equalizeScales() {
    const double units = std::sqrt(view_.unitsX) * std::sqrt(view_.unitsY);
    view_.unitsX = view_.unitsY = std::max(clampUnits(units, view_.cx), clampUnits(units, view_.cy));
}

void App::drawGraph() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    graphPos_ = {vp->Pos.x + panelWidth_, vp->Pos.y};
    const ImVec2 size{std::max(1.f, vp->Size.x - panelWidth_), std::max(1.f, vp->Size.y)};
    view_.width = size.x;
    view_.height = size.y;
    if (std::exchange(reset_, false)) resetView();
    if (!savedView_) savedView_ = defaultView();
    // The size of the window can change what fits on a logarithmic axis.
    const View before = view_;
    limitView();
    if (!(view_ == before)) amendView(before);

    ImGui::SetNextWindowPos(graphPos_);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("Graph", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);

    // Input comes before drawing, so its effect shows up in this same frame.
    // What comes first gets the mouse, so the buttons do.
    drawButtons();
    ImGui::SetCursorScreenPos(graphPos_);
    ImGui::InvisibleButton("canvas", size);
    const bool hovered = ImGui::IsItemHovered();
    if (settings_.space) projectSpace(), handleSpaceMouse(hovered);
    else handleMouse(hovered);
    limitView();
    if (changed_) analyzeRows();

    // The graph itself goes underneath all windows.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(graphPos_, {graphPos_.x + size.x, graphPos_.y + size.y});
    const bool requested = requestCurves();
    if (settings_.space) projectSpace();
    else drawGrid(dl);
    if (requested) plotter_.waitForPlots(frameTime() / 3);
    collectCurves();
    if (settings_.space) {
        drawSpace(dl, hovered);
        dl->PopClipRect();
        ImGui::End();
        return;
    }
    updateIntersections();
    addCurves(dl);
    drawIntersections(dl, hovered);
    drawPoints(dl, hovered);
    dl->PopClipRect();
    ImGui::End();
}

// ---------------------------------------------------------------- mouse

void App::handleMouse(bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();

    const bool started = ImGui::IsItemActivated();
    const bool modified = io.KeyCtrl || io.KeyShift || io.KeyAlt;
    if (started && drag_ != Drag::Fingers) {
        dragStart_ = io.MousePos;
        drag_ = Drag::Pan;
        const Axis axis = modified ? axisNear(io.MousePos, io.MousePos, 25) : Axis::None;
        if (io.KeyCtrl) {
            if (axis != Axis::None) drag_ = Drag::AlongAxis, dragAxis_ = axis;
        } else if (modified) {
            drag_ = axis == Axis::X   ? Drag::StretchX
                    : axis == Axis::Y ? Drag::StretchY
                    : io.KeyShift     ? Drag::Stretch
                                      : Drag::StretchBoth;
        }
        if (const auto p = pointNear(io.MousePos, true); p && !modified) {
            drag_ = Drag::Point;
            dragPoint_ = *p;
            const Point& point = rows_[p->row].analysis.points[p->point];
            const ImVec2 at = toScreen(point.x.value, point.y.value);
            dragOffset_ = {at.x - io.MousePos.x, at.y - io.MousePos.y};
        }
    }
    // The first finger acts as the mouse. A second one turns that into a pinch, which
    // lasts until all of them are gone.
    if (drag_ == Drag::Fingers ? fingers_.empty() : !ImGui::IsItemActive()) drag_ = Drag::None;
    if (ImGui::IsItemActive()) clicking_ = started ? !modified : clicking_ && fingers_.size() < 2;
    if (ImGui::IsItemActive() && fingers_.size() >= 2 && drag_ != Drag::Fingers) {
        drag_ = Drag::Fingers;
        fingerAxis_ = axisNear(fingers_[0].at, fingers_[1].at, 40);
    } else if (drag_ == Drag::Fingers) {
        pinchWithFingers();
    }
    for (Finger& f : fingers_) f.before = f.at;
    // The rest pans or drags something.
    if (ImGui::IsItemDeactivated() && isClick()) {
        amendView(history_.present().view);
        clickGraph(io.MouseClickedPos[0]);
    }
    // Points take a moment to expand and shrink back. After waiting for input, the time
    // since the last frame can be long, but the movement should still show.
    const float growth = std::min(io.DeltaTime, 0.02f) / 0.08f;
    dragGrowth_ = std::clamp(dragGrowth_ + (drag_ == Drag::Point ? growth : -growth), 0.f, 1.f);

    // Movement from just before the button went down doesn't count.
    const bool moved = !started && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0);
    if (drag_ == Drag::Stretch || drag_ == Drag::StretchBoth || drag_ == Drag::StretchX ||
        drag_ == Drag::StretchY) {
        if (moved) stretch();
    } else if ((drag_ == Drag::Pan || drag_ == Drag::AlongAxis) && moved) {
        const Axis only = drag_ == Drag::AlongAxis ? dragAxis_ : Axis::None;
        if (only != Axis::Y) view_.cx -= io.MouseDelta.x * view_.unitsX;
        if (only != Axis::X) view_.cy += io.MouseDelta.y * view_.unitsY;
    } else if (drag_ == Drag::Point && moved) {
        const auto [x, y] =
            toWorld({io.MousePos.x + dragOffset_.x, io.MousePos.y + dragOffset_.y});
        movePoint(dragPoint_, x, y);
    }

    handleWheel(hovered);

    if (drag_ == Drag::StretchX) highlight_ = Axis::X;
    else if (drag_ == Drag::StretchY) highlight_ = Axis::Y;
    else if (drag_ == Drag::AlongAxis) highlight_ = dragAxis_;
    else if (drag_ == Drag::Fingers) highlight_ = fingerAxis_;
    else if (drag_ != Drag::None) highlight_ = Axis::None;

    const bool along = drag_ == Drag::AlongAxis;
    if (drag_ == Drag::StretchX || (along && dragAxis_ == Axis::X)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    } else if (drag_ == Drag::StretchY || along) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    } else if (drag_ == Drag::Stretch || drag_ == Drag::StretchBoth) { // pointing away from the origin
        const ImVec2 origin = toScreen(0, 0);
        const bool falls = (io.MousePos.x > origin.x) == (io.MousePos.y > origin.y);
        ImGui::SetMouseCursor(falls ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW);
    } else if (drag_ == Drag::Point ||
               (hovered && drag_ == Drag::None &&
                (pointNear(io.MousePos, true) || clickableAt(io.MousePos) >= 0))) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
}

void App::handleWheel(bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    highlight_ = Axis::None;
    if (!hovered || !io.KeyShift || io.KeyCtrl ||
        std::hypot(io.MousePos.x - scrollAt_.x, io.MousePos.y - scrollAt_.y) > 25)
        scrollAxis_ = Axis::None;
    if (!hovered) return;
    if (io.KeyCtrl) { // which is for dragging, so Ctrl+scroll is free for something else
        if (usingMouse_) highlight_ = axisNear(io.MousePos, io.MousePos, 25);
        return;
    }

    Axis axis = Axis::None; // both
    if (scrollAxis_ != Axis::None) axis = scrollAxis_;
    else if (io.KeyShift) {
        axis = axisNear(io.MousePos, io.MousePos, 25);
        if (axis == Axis::None) return;
    }

    // Some systems turn Shift+scroll into horizontal scrolling.
    const float wheel = io.MouseWheel != 0 || !io.KeyShift ? io.MouseWheel : io.MouseWheelH;
    if (wheel != 0) {
        scrollAxis_ = axis;
        scrollAt_ = io.MousePos;
        scroll(wheel);
        scrolled_ = wheel;
        scrolledView_ = view_;
    }
    // Shift also types capitals, so be sure it's meant.
    if (scrollAxis_ != Axis::None || (io.KeyShift && usingMouse_)) highlight_ = axis;
}

// ---------------------------------------------------------------- touch

void App::fingerDown(std::uint64_t id, ImVec2 at) {
    fingerUp(id);
    if (at.x > panelWidth_) fingers_.push_back({id, at, at});
}

void App::fingerMoved(std::uint64_t id, ImVec2 at) {
    for (Finger& f : fingers_)
        if (f.id == id) f.at = at;
}

void App::fingerUp(std::uint64_t id) {
    std::erase_if(fingers_, [&](const Finger& f) { return f.id == id; });
}

// Keeps the same spot of the graph under the fingers as they move.
void App::pinchWithFingers() {
    const bool x = fingerAxis_ != Axis::Y, y = fingerAxis_ != Axis::X;
    const auto [before, now, factor] = measurePinch(x, y);
    if (x) view_.cx -= (now.x - before.x) * view_.unitsX;
    if (y) view_.cy += (now.y - before.y) * view_.unitsY;
    zoom(x ? factor : 1, y ? factor : 1, now);
}

App::Pinch App::measurePinch(bool x, bool y) const {
    const float n = float(fingers_.size());
    ImVec2 before{0, 0}, now{0, 0};
    for (const Finger& f : fingers_) {
        before = {before.x + f.before.x / n, before.y + f.before.y / n};
        now = {now.x + f.at.x / n, now.y + f.at.y / n};
    }
    auto spread = [&](ImVec2 p, ImVec2 center) {
        return std::hypot(x ? p.x - center.x : 0, y ? p.y - center.y : 0) / n;
    };
    // Limited, because it can get close to zero when fingers on an axis pass each other.
    float spreadBefore = 0, spreadNow = 0;
    for (const Finger& f : fingers_) {
        spreadBefore += spread(f.before, before);
        spreadNow += spread(f.at, now);
    }
    return {before, now, std::max(spreadBefore, 10.f) / std::max(spreadNow, 10.f)};
}

// The axis that both positions are close to. One that's out of view counts as being at
// the edge, where its numbers are.
App::Axis App::axisNear(ImVec2 a, ImVec2 b, float distance) const {
    const ImVec2 origin = toScreen(0, 0);
    const float axisX = std::clamp(origin.x, graphPos_.x, graphPos_.x + float(view_.width));
    const float axisY = std::clamp(origin.y, graphPos_.y, graphPos_.y + float(view_.height));
    const bool onX = std::max(std::fabs(a.y - axisY), std::fabs(b.y - axisY)) < distance;
    const bool onY = std::max(std::fabs(a.x - axisX), std::fabs(b.x - axisX)) < distance;
    if (onX && onY) {
        // Two fingers show a direction. The mouse is a single point, so it's the closer axis.
        if (a.x == b.x && a.y == b.y)
            return std::fabs(a.y - axisY) < std::fabs(a.x - axisX) ? Axis::X : Axis::Y;
        return std::fabs(a.x - b.x) > std::fabs(a.y - b.y) ? Axis::X : Axis::Y;
    }
    return onX ? Axis::X : onY ? Axis::Y : Axis::None;
}

Row* App::sliderNamed(const std::string& name) {
    if (name.empty()) return nullptr;
    for (Row& r : rows_)
        if (r.analysis.slider && r.analysis.name == name) return &r;
    return nullptr;
}

std::optional<App::PointRef> App::pointNear(ImVec2 p, bool movableOnly) {
    const bool touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    const float reach = touch ? kFingerDistance : kGrabDistance;
    std::optional<PointRef> best;
    float bestDistance = reach;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || r.analysis.kind != Kind::Points) continue;
        for (std::size_t k = 0; k < r.analysis.points.size(); ++k) {
            const Point& point = r.analysis.points[k];
            if (movableOnly && dragsAlong(r, point) == std::array{false, false}) continue;
            const ImVec2 at = onScreen(point);
            // Big points can be grabbed anywhere inside.
            const float distance = std::hypot(at.x - p.x, at.y - p.y) -
                                   std::max(0.f, r.columnStyle(point.column).pointSize / 2 + kRing - reach);
            // On a tie, prefer what's drawn on top.
            if (distance <= bestDistance && !(settings_.space && isHidden(point))) {
                bestDistance = distance;
                best = PointRef{i, k};
            }
        }
    }
    return best;
}

std::optional<App::CurvePlace> App::curveNear(ImVec2 at) const {
    const bool touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    const auto [x, y] = toWorld(at);
    std::optional<CurvePlace> best;
    double bestDistance = touch ? kFingerDistance : kGrabDistance;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || !r.analysis.curve) continue;
        const auto geometry = plotter_.result(r.id);
        auto place = trace(*r.analysis.curve, geometry.get(), view_, x, y, bestDistance,
                           !r.analysis.parameter.empty() && r.analysis.parameter != "θ");
        if (!place) continue;
        const ImVec2 p = toScreen(place->x, place->y);
        bestDistance = std::hypot(p.x - at.x, p.y - at.y);
        best = CurvePlace{i, std::move(*place)};
    }
    return best;
}

std::optional<Intersection> App::intersectionNear(ImVec2 at) const {
    if (!intersections_) return std::nullopt;
    const bool touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    std::optional<Intersection> best;
    float bestDistance = touch ? kFingerDistance : kGrabDistance;
    for (const Intersection& i : *intersections_) {
        const ImVec2 p = toScreen(i.x, i.y);
        if (const float distance = std::hypot(p.x - at.x, p.y - at.y); distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    return best;
}

int App::clickableAt(ImVec2 at) {
    auto clickable = [&](int i) { return i >= 0 && !rows_[std::size_t(i)].onClick.empty(); };
    if (std::none_of(rows_.begin(), rows_.end(), [](const Row& r) { return !r.onClick.empty(); })) return -1;
    if (const auto point = pointNear(at, false)) return clickable(point->row) ? point->row : -1;
    if (settings_.space) {
        const auto place = spaceCurveNear(at);
        return place && clickable(place->row) ? place->row : -1;
    }
    if (const auto place = curveNear(at); place && clickable(place->row)) return place->row;
    const auto [x, y] = toWorld(at);
    for (int i = int(rows_.size()) - 1; i >= 0; --i) { // what's on top first
        const Row& r = rows_[std::size_t(i)];
        if (clickable(i) && r.shown && r.analysis.curve && fills(*r.analysis.curve, x, y)) return i;
    }
    return -1;
}

const std::string& App::labelText(const std::string& label) const {
    if (label.find("${") == std::string::npos) return label;
    const auto [found, isNew] = labels_.try_emplace(label);
    std::string& text = found->second;
    if (!isNew) return text;
    for (std::size_t at = 0; at < label.size();) {
        const std::size_t start = label.find("${", at), end = label.find('}', start);
        text += label.substr(at, start - at);
        if (start == label.npos) break;
        if (end == label.npos) {
            text += label.substr(start);
            break;
        }
        const std::string name = label.substr(start + 2, end - start - 2);
        const auto row = std::find_if(rows_.begin(), rows_.end(), [&](const Row& r) {
            const Analysis& a = r.analysis;
            return (a.kind == Kind::Variable || a.isComplex || a.isAngle) && a.name == name;
        });
        const Analysis a = row != rows_.end() ? row->analysis
                                              : alsoAnalyzed(name);
        const bool isNumber =
            (a.kind == Kind::Value || a.kind == Kind::Variable || a.isComplex || a.isAngle) && !a.isList;
        text += !isNumber ? "?" : valueText(a, 0, 6);
        at = end + 1;
    }
    return text;
}

// It's a click if the mouse stayed about where it was.
bool App::isClick() const {
    const ImGuiIO& io = ImGui::GetIO();
    return clicking_ &&
           io.MouseDragMaxDistanceSqr[0] < io.MouseDragThreshold * io.MouseDragThreshold;
}

bool App::mayBecomeClick() const {
    return (drag_ == Drag::Pan || drag_ == Drag::Rotate) && isClick();
}

// As in Desmos: clicking a curve selects it, and clicking an intersection keeps its
// coordinates visible, or hides them again.
void App::clickGraph(ImVec2 at) {
    if (const int i = clickableAt(at); i >= 0) {
        const Analysis action = alsoAnalyzed(rows_[std::size_t(i)].onClick);
        if (action.kind == Kind::Action) run(action, false);
        else message_ = "What should happen on a click doesn't work.\n" +
                        (action.error.empty() ? "Write an action like a -> a + 1" : action.error);
        return;
    }
    if (pointNear(at, false)) return;
    if (settings_.space) {
        const auto place = spaceCurveNear(at);
        selected_ = place ? rows_[place->row].id : -1;
        return;
    }
    if (const auto i = intersectionNear(at)) {
        if (!std::erase_if(labeled_, [&](const Intersection& l) { return l.x == i->x && l.y == i->y; }))
            labeled_.push_back(*i);
        return;
    }
    const auto place = curveNear(at);
    selected_ = place ? rows_[place->row].id : -1;
}

std::array<bool, 2> App::dragsAlong(const Row& r, const Point& p) const {
    if (settings_.space) return {false, false};
    const Style& s = r.columnStyle(p.column);
    if (p.glide) { // it follows the mouse along its path
        const bool drags = s.drag != PointDrag::None && isMovable(p.glide->at);
        return {drags, drags};
    }
    return {s.dragsAlongX() && isMovable(p.x), s.dragsAlongY() && isMovable(p.y)};
}

void App::movePoint(PointRef ref, double x, double y) {
    if (ref.row >= int(rows_.size()) || ref.point >= rows_[ref.row].analysis.points.size()) return;
    Row& r = rows_[ref.row];
    const Point point = r.analysis.points[ref.point];
    const auto [alongX, alongY] = dragsAlong(r, point);
    // `units` is how much the value changes within a pixel.
    auto change = [&](const Coordinate& c, double value, double units) {
        if (!std::isfinite(value)) return;
        if (c.column >= 0) {
            r.input.columns[c.column].cells[c.row] = formatNumber(roundTo(value, pixelStep(units)));
            changed_ = true;
        } else if (c.isLiteral()) {
            const double rounded = roundTo(value, pixelStep(units));
            if (c.sign >= 0) r.input.text[std::size_t(c.sign)] = rounded < 0 ? '-' : '+';
            r.input.text.replace(c.begin, c.end - c.begin,
                                 formatNumber(c.sign >= 0 ? std::fabs(rounded) : rounded));
            changed_ = true;
        } else if (Row* s = sliderNamed(c.variable)) {
            s->slider.playing = false;
            setSlider(*s, value, pixelStep(units));
        }
    };
    if (point.glide) {
        const double unitsX = view_.unitsAt(true, x), aspect = unitsX / view_.unitsAt(false, y);
        if (alongX) change(point.glide->at, point.glide->closest(x, y, aspect), unitsX / point.glide->length(aspect));
        return;
    }
    // What's later in the text changes first, which keeps the position of the other one valid.
    if (alongY) change(point.y, y, view_.unitsAt(false, y));
    if (alongX) change(point.x, x, view_.unitsAt(true, x));
}

// ---------------------------------------------------------------- buttons

void App::drawButtons() {
    const float height = ImGui::GetFrameHeight() * 1.2f, width = 76;
    const float x = graphPos_.x + float(view_.width) - width - 10;
    float y = graphPos_.y + 10;
    const ImVec2 center{graphPos_.x + float(view_.width) / 2,
                        graphPos_.y + float(view_.height) / 2};
    auto button = [&](const char* name, const char* tip) {
        ImGui::SetCursorScreenPos({x, y});
        y += height + 5;
        const bool pressed = ImGui::Button(name, {width, height});
        ImGui::SetItemTooltip("%s", tip);
        return pressed;
    };
    if (settings_.space) {
        const View& v = space_.view;
        if (button("+", "Zoom in")) zoomSpace(0.5);
        if (button("-", "Zoom out")) zoomSpace(2);
        if (button("Reset", "Back to the default view\nDrag to rotate, Shift+drag to move")) space_ = {};
        if (button("Settings", "Grid and axis ranges")) ImGui::OpenPopup("settings");
        drawSettings();
        const auto [least, most] = std::minmax({v.unitsX, v.unitsY, v.unitsZ});
        if (settings_.space && most / least > 1 + 1e-9 && button("1:1", "Make all axes the same scale"))
            equalizeSpace();
        return;
    }
    if (button("+", "Zoom in\nShift+scroll close to an axis: only that one"))
        zoom(0.5, 0.5, center);
    if (button("-", "Zoom out")) zoom(2, 2, center);
    if (button("Reset", "Back to the default view")) resetView();
    if (button("Settings", "Grid and axis ranges")) ImGui::OpenPopup("settings");
    drawSettings();
    if (view_.logX == view_.logY && std::fabs(view_.unitsX / view_.unitsY - 1) > 1e-9 &&
        button("1:1", "Make both axes the same scale"))
        equalizeScales();
}

// ---------------------------------------------------------------- curves

std::chrono::duration<double> App::frameTime() const {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    const double rate = mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60;
    return std::chrono::duration<double>(1 / rate);
}

bool App::requestCurves() {
    plotter_.remember(preferences_.rememberPlots);
    plotter_.setPace(frameTime() / 3); // as long as the wait below
    int selected = -1;
    bool requested = false;
    for (Row& r : rows_) {
        if (!r.shown || !r.analysis.curve) {
            if (r.plotted) plotter_.remove(r.id);
            r.plotted = nullptr;
            continue;
        }
        const int detail = preferences_.plotDetail;
        // Plots extend past the view, so a small pan can reuse the last one. This also
        // keeps dashes from sliding along curves while panning.
        if (r.plotted != r.analysis.curve || r.plottedDetail != detail ||
            !covers(r.plottedView, shownView())) {
            r.plottedView = plotter_.request(r.id, r.analysis.curve, shownView(), detail);
            r.plotted = r.analysis.curve;
            r.plottedDetail = detail;
            requested = true;
        }
        if (r.id == selected_) selected = r.id;
    }
    plotter_.intersect(settings_.space ? -1 : selected);
    return requested;
}

void App::collectCurves() {
    items_.clear();
    for (const Row& r : rows_) {
        const Style& s = r.style;
        const Color c = baseColor(s);
        // One from before an axis became logarithmic, or for the other mode, would end up somewhere else.
        const View& v = shownView();
        if (auto g = plotter_.result(r.id); g && g->logX == v.logX && g->logY == v.logY && g->space == v.space)
            items_.push_back({r.id, std::move(g), {c[0], c[1], c[2], s.opacity},
                              s.lineWidth, s.line, s.fillOpacity});
    }
}

void App::prepareAhead() {
    if (!preferences_.rememberPlots) prepared_ = {};
    else if (!prepareSlider()) prepareSteps();
}

PlottedLines App::plottedLines() const {
    PlottedLines lines{{}, {}, settings_.degrees, preferences_.simplify,
                       preferences_.plotDetail, settings_.seed, settings_.complex, settings_.space};
    for (const Row& r : rows_) {
        lines.inputs.push_back(r.input);
        lines.visible.push_back(r.shown);
        lines.ids.push_back(r.id);
    }
    return lines;
}

// All positions of the slider that's being used or played, closest first. Returns whether
// there is one.
bool App::prepareSlider() {
    const Row* slider = nullptr;
    int playing = 0;
    for (const Row& r : rows_) {
        if (!r.analysis.slider) continue;
        playing += r.slider.playing;
        if (r.id == sliderInUse_ || (r.slider.playing && !slider)) slider = &r;
    }
    // Others that move by themselves would make for too many combinations.
    if (!slider || playing > slider->slider.playing) return false;

    const Slider& s = slider->slider;
    // There's no end to the positions beyond the maximum.
    if (s.passesMax() && slider->analysis.value > s.max) return true;
    const int index = int(slider - rows_.data());
    PlottedLines lines = plottedLines();
    lines.inputs[std::size_t(index)].text.clear();
    Prepared& p = prepared_;
    if (p.slider != slider->id || !(*p.lines == lines) || !covers(p.view, shownView()) ||
        p.bounds.min != s.min || p.bounds.max != s.max || p.bounds.step != s.step ||
        p.bounds.passesMax() != s.passesMax()) {
        p = {slider->id, 0, std::make_shared<const PlottedLines>(std::move(lines)), s, shownView(), {}};
        const double step = s.step > 0 ? s.step : automaticStep(s);
        const double count = std::ceil((s.max - s.min) / step);
        // With more, most of them can't be reached with the mouse.
        for (double i = 0; count <= 1000 && i <= count; ++i) {
            std::string text = sliderText(*slider, std::min(s.min + i * step, s.max), step);
            if (p.texts.empty() || p.texts.back() != text) p.texts.push_back(std::move(text));
        }
        std::vector<Upcoming> upcoming;
        for (const std::string& text : p.texts) upcoming.push_back({p.lines, shownView(), index, text});
        plotter_.prepare(std::move(upcoming));
    }
    const double along = (slider->analysis.value - s.min) / (s.max - s.min);
    plotter_.prepareAround(std::size_t(std::clamp(along, 0.0, 1.0) * double(p.texts.size())));
    return true;
}

// What's next if scrolling goes on, and steps in the history. Most of those next to this one are
// remembered, but not if the window had another size then, for example.
void App::prepareSteps() {
    if (held_) return;
    Prepared& p = prepared_;
    PlottedLines settings{{}, {}, settings_.degrees, preferences_.simplify,
                          preferences_.plotDetail, settings_.seed, settings_.complex, settings_.space};
    if (p.slider < 0 && p.lines && p.revision == history_.revision() && *p.lines == settings &&
        p.view == shownView())
        return;
    p = {-1, history_.revision(), std::make_shared<const PlottedLines>(settings), {}, shownView(), {}};
    std::vector<Upcoming> upcoming;
    // Touchpads scroll by any amount, so there's no telling where that leads.
    if (scrolledView_ == shownView() && scrolled_ != 0 && scrolled_ == std::round(scrolled_)) {
        const auto lines = std::make_shared<const PlottedLines>(plottedLines());
        const View now = view_, spaceNow = space_.view;
        for (int i = 0; i < 3; ++i) {
            if (settings_.space) scrollSpace(scrolled_);
            else scroll(scrolled_);
            upcoming.push_back({lines, shownView()});
        }
        view_ = now;
        space_.view = spaceNow;
    }
    for (const int steps : {-1, 1, -2, 2}) {
        const History::State* state = history_.nearby(steps);
        if (!state) continue;
        PlottedLines lines = settings;
        bool folderShown = true;
        for (const History::Entry& e : state->rows) {
            if (e.data.input.isFolder) folderShown = e.data.visible;
            lines.inputs.push_back(e.data.input);
            lines.visible.push_back(e.data.visible && (folderShown || !e.data.inFolder));
            lines.ids.push_back(e.id);
        }
        upcoming.push_back({std::make_shared<const PlottedLines>(std::move(lines)),
                            settings_.space ? state->space.view : inCurrentAxes(state->view)});
    }
    plotter_.prepare(std::move(upcoming));
}

void App::updateIntersections() {
    auto found = plotter_.intersections();
    if (found == intersections_) return;
    // Labels stay with their intersections when those move, as while dragging a slider.
    std::vector<Intersection> labeled;
    for (const Intersection& l : found ? labeled_ : labeled) {
        const ImVec2 before = toScreen(l.x, l.y);
        const Intersection* closest = nullptr;
        float best = 60;
        for (const Intersection& i : *found) {
            const ImVec2 p = toScreen(i.x, i.y);
            if (const float d = std::hypot(p.x - before.x, p.y - before.y); d < best) best = d, closest = &i;
        }
        if (closest && std::none_of(labeled.begin(), labeled.end(), [&](const Intersection& i) {
                return i.x == closest->x && i.y == closest->y;
            }))
            labeled.push_back(*closest);
    }
    labeled_ = std::move(labeled);
    intersections_ = std::move(found);
}

void App::addCurves(ImDrawList* dl) {
    dl->AddCallback(
        [](const ImDrawList*, const ImDrawCmd* cmd) {
            static_cast<App*>(cmd->UserCallbackData)->renderCurves();
        },
        this);
    dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

void App::renderCurves() {
    const ImGuiIO& io = ImGui::GetIO();
    const float s = io.DisplayFramebufferScale.x;
    const int x = int(std::lround(graphPos_.x * s)), y = int(std::lround(graphPos_.y * s)),
              width = int(std::lround(view_.width * s)), height = int(std::lround(view_.height * s)),
              all = int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y));
    // The other one has nothing to draw, and frees what it had.
    renderer_.draw(settings_.space ? std::vector<CurveRenderer::Item>{} : items_, view_, x, y, width, height, all,
                   s, frameTime());
    if (settings_.space)
        scene_.draw(items_, marks_, space_.view, projection_, x, y, width, height, all, s, frameTime());
    else scene_.clear();
}

// ---------------------------------------------------------------- grid

std::vector<App::Tick> App::evenTicks(double low, double high, double unitsPerPixel, const std::string& typed) {
    std::vector<Tick> result;
    const auto step = parseConstant(typed);
    const bool chosen = step && *step > 0;
    const Ticks t = chosen ? Ticks(unitsPerPixel, *step) : Ticks(unitsPerPixel);
    const bool pi = chosen && (typed.find('p') != typed.npos || typed.find("π") != typed.npos ||
                               typed.find("tau") != typed.npos);
    const double every = std::round(t.major / t.minor), last = std::floor(high / t.minor);
    for (double k = std::ceil(low / t.minor); k <= last; ++k) {
        const double value = k * t.minor;
        const bool major = std::fmod(k, every) == 0;
        std::string label;
        if (major && k != 0) {
            if (pi) label = multipleOfPi(value).value_or("");
            // Steps like 0.25 need more digits than their size says.
            if (label.empty()) label = chosen ? shortNumber(value, 10) : tickLabel(value, t.major);
        }
        result.push_back({value, major, std::move(label)});
    }
    return result;
}

std::vector<App::Tick> App::ticks(bool isX) const {
    const double center = isX ? view_.cx : view_.cy, units = isX ? view_.unitsX : view_.unitsY;
    const double half = (isX ? view_.width : view_.height) / 2 * units;
    const double low = center - half, high = center + half;
    if (!(isX ? view_.logX : view_.logY)) return evenTicks(low, high, units, (isX ? settings_.x : settings_.y).step);

    std::vector<Tick> result;
    const double decade = 1 / units; // in pixels
    auto text = [](double value) { return shortNumber(value, value >= 1e-4 && value < 1e6 ? 12 : 6); };
    if (decade > 1200) {
        // Less than a decade fits, so evenly spaced numbers work better.
        const double from = std::pow(10, low), to = std::pow(10, high);
        const Ticks t((to - from) / (2 * half / units));
        const double every = std::round(t.major / t.minor), last = std::floor(to / t.minor);
        for (double k = std::ceil(from / t.minor); k <= last; ++k) {
            const bool major = std::fmod(k, every) == 0;
            result.push_back({std::log10(k * t.minor), major,
                              major ? tickLabel(k * t.minor, t.major) : ""});
        }
        return result;
    }
    double group = 1; // decades between labels
    while (group * decade < 50) group *= group == 2 ? 2.5 : 2;
    for (double d = std::floor(low); d <= high; ++d) {
        const bool major = std::fmod(d, group) == 0;
        if (major || decade > 12) {
            std::string label;
            if (major) label = text(std::pow(10, d));
            result.push_back({d, major, std::move(label)});
        }
        for (int m = 2; m <= 9 && decade > 60; ++m) {
            const bool labeled = decade > 220 && (m == 2 || m == 5);
            result.push_back({d + std::log10(m), false, labeled ? text(m * std::pow(10, d)) : ""});
        }
    }
    std::erase_if(result, [&](const Tick& t) { return t.at < low || t.at > high; });
    return result;
}

// Circles around the origin, and lines through it.
void App::drawPolarGrid(ImDrawList* dl) const {
    const double left = graphPos_.x, top = graphPos_.y;
    const double ox = left + view_.width / 2 - view_.cx / view_.unitsX;
    const double oy = top + view_.height / 2 + view_.cy / view_.unitsY;
    // Which distances (in world units) and directions are in view
    double farthest = 0, from = 0, to = 2 * std::numbers::pi;
    const double nearestX = std::clamp(ox, left, left + view_.width) - ox;
    const double nearestY = std::clamp(oy, top, top + view_.height) - oy;
    const double closest = std::hypot(nearestX * view_.unitsX, nearestY * view_.unitsY);
    const bool inside = closest == 0;
    const double toCenter = std::atan2(view_.cy, view_.cx);
    if (!inside) from = to = toCenter;
    for (int i = 0; i < 4; ++i) {
        const double x = (left + (i % 2) * view_.width - ox) * view_.unitsX;
        const double y = -(top + double(i / 2) * view_.height - oy) * view_.unitsY;
        farthest = std::max(farthest, std::hypot(x, y));
        const double angle = toCenter + std::remainder(std::atan2(y, x) - toCenter, 2 * std::numbers::pi);
        if (!inside) from = std::min(from, angle), to = std::max(to, angle);
    }
    auto at = [&](double radius, double angle) {
        return ImVec2(float(ox + radius * std::cos(angle) / view_.unitsX),
                      float(oy - radius * std::sin(angle) / view_.unitsY));
    };
    const ImU32 strong = toColor(preferences_.theme.grid, 1);
    const ImU32 faint = toColor(preferences_.theme.grid, 0.4f);

    const Ticks t(std::max(view_.unitsX, view_.unitsY));
    const double every = std::round(t.major / t.minor);
    for (double k = std::max(1.0, std::ceil(closest / t.minor)); k * t.minor <= farthest; ++k) {
        const bool major = std::fmod(k, every) == 0;
        if (!major && !settings_.showMinorGrid) continue;
        const double pixels = k * t.minor / std::min(view_.unitsX, view_.unitsY) * (to - from);
        const int points = int(std::clamp(pixels / 8, 24.0, 400.0));
        for (int i = 0; i <= points; ++i) dl->PathLineTo(at(k * t.minor, from + (to - from) * i / points));
        dl->PathStroke(major ? strong : faint, 1);
    }
    const int slices = settings_.showMinorGrid ? 24 : 12;
    for (int i = 0; i < slices; ++i) {
        const double angle = 2 * std::numbers::pi * i / slices;
        if (!inside && (angle - from) - 2 * std::numbers::pi * std::floor((angle - from) / (2 * std::numbers::pi)) > to - from)
            continue;
        dl->AddLine(at(closest * 0.99, angle), at(farthest * 1.01, angle),
                    slices == 24 && i % 2 ? faint : strong);
    }
}

void App::drawGrid(ImDrawList* dl) const {
    const float left = graphPos_.x, top = graphPos_.y;
    const float right = left + float(view_.width), bottom = top + float(view_.height);
    dl->AddRectFilled({left, top}, {right, bottom}, blend(0));

    const std::vector<Tick> xTicks = ticks(true), yTicks = ticks(false);
    const ImVec2 origin = toScreen(0, 0); // past the edge if an axis is logarithmic
    auto screenX = [&](double at) {
        return float(graphPos_.x + view_.width / 2 + (at - view_.cx) / view_.unitsX);
    };
    auto screenY = [&](double at) {
        return float(graphPos_.y + view_.height / 2 - (at - view_.cy) / view_.unitsY);
    };
    const bool isLog = view_.logX || view_.logY;
    if (settings_.showGrid && settings_.polarGrid && !isLog) {
        drawPolarGrid(dl);
    } else if (settings_.showGrid) {
        for (bool major : {false, true}) {
            if (!major && !settings_.showMinorGrid) continue;
            const ImU32 color = toColor(preferences_.theme.grid, major ? 1 : 0.35f);
            for (const Tick& t : xTicks)
                if (t.major == major) dl->AddLine({screenX(t.at), top}, {screenX(t.at), bottom}, color);
            for (const Tick& t : yTicks)
                if (t.major == major) dl->AddLine({left, screenY(t.at)}, {right, screenY(t.at)}, color);
        }
    }

    const ImU32 dark = blend(0.95f), blue = ImGui::GetColorU32(ImGuiCol_CheckMark);
    const bool blueX = highlight_ == Axis::X, blueY = highlight_ == Axis::Y;
    if (settings_.y.show && origin.x >= left && origin.x <= right)
        dl->AddLine({origin.x, top}, {origin.x, bottom}, blueY ? blue : dark, blueY ? 3.f : 1.5f);
    if (settings_.x.show && origin.y >= top && origin.y <= bottom)
        dl->AddLine({left, origin.y}, {right, origin.y}, blueX ? blue : dark, blueX ? 3.f : 1.5f);

    // Labels follow the axes, or stick to the edge when an axis is out of view.
    auto label = [&](ImVec2 p, const std::string& text, bool faded, bool highlighted) {
        outlinedText(dl, p, highlighted ? blue : faded ? blend(0.6f) : dark, blend(0), text);
    };
    const float lineHeight = ImGui::GetFontSize();
    const float axisY = std::clamp(origin.y + 3, top + 3, bottom - lineHeight - 3);
    if (settings_.showNumbers && settings_.x.show) {
        // Ones that would overlap are left out, starting with the less important ones.
        std::vector<std::pair<float, float>> taken;
        for (bool major : {true, false})
            for (const Tick& t : xTicks) {
                if (t.label.empty() || t.major != major) continue;
                const float width = ImGui::CalcTextSize(t.label.c_str()).x;
                const float x = screenX(t.at) - width / 2;
                if (x < left || x + width > right) continue;
                if (std::any_of(taken.begin(), taken.end(), [&](const auto& other) {
                        return x < other.second + 6 && other.first < x + width + 6;
                    }))
                    continue;
                taken.emplace_back(x, x + width);
                label({x, axisY}, t.label, axisY != origin.y + 3, blueX);
            }
    }
    if (settings_.showNumbers && settings_.y.show) {
        std::vector<float> taken;
        for (bool major : {true, false})
            for (const Tick& t : yTicks) {
                if (t.label.empty() || t.major != major) continue;
                const float y = screenY(t.at) - lineHeight / 2;
                if (std::any_of(taken.begin(), taken.end(),
                                [&](float other) { return std::fabs(other - y) < lineHeight; }))
                    continue;
                taken.push_back(y);
                const float width = ImGui::CalcTextSize(t.label.c_str()).x;
                const float wanted = origin.x - width - 5;
                const float x = std::clamp(wanted, left + 4, std::max(left + 4, right - width - 5));
                label({x, y}, t.label, x != wanted, blueY);
            }
    }
    if (settings_.showNumbers && (settings_.x.show || settings_.y.show) && origin.x > left &&
        origin.x < right && origin.y > top && origin.y < bottom)
        label({origin.x - ImGui::CalcTextSize("0").x - 5, origin.y + 3}, "0", false, false);

    if (const std::string& name = settings_.x.label; !name.empty())
        label({right - ImGui::CalcTextSize(name.c_str()).x - 10,
               std::clamp(origin.y - lineHeight - 6, top + 6, bottom - 2 * lineHeight - 10)},
              name, false, blueX);
    if (const std::string& name = settings_.y.label; !name.empty()) {
        const float width = ImGui::CalcTextSize(name.c_str()).x;
        // Out of the way of the buttons, and of numbers at the edge.
        label({std::clamp(origin.x + 8, left + 60, std::max(left + 60, right - width - 100)), top + 8},
              name, false, blueY);
    }
}

// ---------------------------------------------------------------- points and tracing

std::string App::coordinates(double x, double y, double error) const {
    auto text = [&](bool isX, double value) {
        const double units = view_.unitsAt(isX, value);
        return error > 0 ? exactNumber(value, units, error * units) : exactNumber(value, units);
    };
    return "(" + text(true, x) + ", " + text(false, y) + ")";
}

void App::connectPoints(ImDrawList* dl, const Row& r) const {
    const auto& points = r.analysis.points;
    std::vector<ImVec2> line;
    for (std::size_t i = 0; i <= points.size(); ++i) {
        const bool ends = i == points.size() || (i > 0 && points[i].column != points[i - 1].column);
        const bool shown = i < points.size() && std::isfinite(points[i].x.value) &&
                           std::isfinite(points[i].y.value);
        if ((ends || !shown) && !line.empty()) {
            const Style& s = r.columnStyle(points[i - 1].column);
            if (s.connect) dl->AddPolyline(line.data(), int(line.size()), color(s), 0, s.lineWidth);
            line.clear();
        }
        if (shown) line.push_back(toScreen(points[i].x.value, points[i].y.value));
    }
}

void App::drawIntersections(ImDrawList* dl, bool hovered) const {
    if (!intersections_) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto near = hovered && drag_ == Drag::None && !const_cast<App*>(this)->pointNear(mouse, false)
                          ? intersectionNear(mouse)
                          : std::nullopt;
    auto same = [](const Intersection& a, const Intersection& b) { return a.x == b.x && a.y == b.y; };
    auto readout = [&](const Intersection& i) {
        drawReadout(dl, toScreen(i.x, i.y), coordinates(i.x, i.y, 1e-6), false);
    };
    auto dot = [&](const Intersection& i, bool strong) {
        const ImVec2 p = toScreen(i.x, i.y);
        dl->AddCircleFilled(p, strong ? 6.5f : 5.5f, blend(0));
        dl->AddCircleFilled(p, strong ? 5.f : 4.f, blend(strong ? 0.75f : 0.5f));
    };
    for (const Intersection& i : *intersections_) dot(i, false);
    for (const Intersection& i : labeled_) {
        const ImVec2 p = toScreen(i.x, i.y);
        const bool inView = p.x >= graphPos_.x && p.x <= graphPos_.x + float(view_.width) &&
                            p.y >= graphPos_.y && p.y <= graphPos_.y + float(view_.height);
        if (!inView || (near && same(i, *near))) continue;
        dot(i, true);
        readout(i);
    }
    if (near) dot(*near, true), readout(*near); // on top
}

void App::drawPoints(ImDrawList* dl, bool hovered) const {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // What the readout describes: a point if one is close, otherwise a curve. Intersections
    // have their own.
    const Style* readout = nullptr;
    ImVec2 readoutAt;
    std::string readoutText;
    bool onCurve = false;
    if (hovered && drag_ == Drag::None && !intersectionNear(mouse)) {
        if (const auto place = curveNear(mouse)) {
            readout = &rows_[place->row].style;
            readoutAt = toScreen(place->trace.x, place->trace.y);
            readoutText = place->trace.text;
            onCurve = true;
        }
    }

    const auto near = drag_ == Drag::Point ? std::optional(dragPoint_)
                      : hovered && drag_ == Drag::None
                          ? const_cast<App*>(this)->pointNear(mouse, false)
                          : std::nullopt;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.shown || r.analysis.kind != Kind::Points) continue;
        connectPoints(dl, r);
        for (std::size_t k = 0; k < r.analysis.points.size(); ++k) {
            const double x = r.analysis.points[k].x.value, y = r.analysis.points[k].y.value;
            if (!std::isfinite(x) || !std::isfinite(y)) continue;
            if ((view_.logX && x <= 0) || (view_.logY && y <= 0)) continue;
            const ImVec2 p = toScreen(x, y);
            const Style& s = r.columnStyle(r.analysis.points[k].column);
            const Color base = baseColor(s, k);
            const ImU32 color = toColor(base, s.opacity);
            const float stroke = std::max(1.5f, s.pointSize / 5);
            const bool highlighted = near && near->row == i && near->point == k;
            const bool movable = dragsAlong(r, r.analysis.points[k]) != std::array{false, false};
            const bool dragged = dragPoint_.row == i && dragPoint_.point == k;
            const float growth = dragged ? dragGrowth_ : 0;
            const float radius = s.pointSize / 2 + 3 * growth;
            if (movable || highlighted) {
                const float opacity = s.opacity * (highlighted ? 0.4f : 0.25f);
                dl->AddCircleFilled(p, radius + kRing, toColor(base, opacity));
            }
            if (highlighted) {
                readout = &s;
                readoutAt = p;
                readoutText = r.analysis.isComplex ? valueText(r.analysis, k, 6) : coordinates(x, y);
                onCurve = false;
            }
            if (s.point == PointStyle::Filled) {
                dl->AddCircleFilled(p, radius, color);
            } else if (s.point == PointStyle::Open) {
                dl->AddCircleFilled(p, radius, blend(0));
                dl->AddCircle(p, radius, color, 0, stroke); // strokes inward
            } else {
                const float d = radius * 0.8f;
                dl->AddLine({p.x - d, p.y - d}, {p.x + d, p.y + d}, color, stroke);
                dl->AddLine({p.x - d, p.y + d}, {p.x + d, p.y - d}, color, stroke);
            }
            if (s.label && !(highlighted && s.labelText.empty())) {
                const std::string text = !s.labelText.empty() ? labelText(s.labelText)
                                         : r.analysis.isComplex ? valueText(r.analysis, k, 6)
                                                                : coordinates(x, y);
                outlinedText(dl, {p.x + radius + kRing, p.y - radius - ImGui::GetFontSize()}, color, blend(0), text);
            }
        }
    }
    if (!readout) return;

    if (onCurve) {
        dl->AddCircleFilled(readoutAt, 5.5f, blend(0));
        dl->AddCircleFilled(readoutAt, 4, color(*readout));
    }
    // Labels sit above and to the right of a point, so its readout goes below.
    const bool below = !onCurve && readout->label && !readout->labelText.empty();
    drawReadout(dl, readoutAt, readoutText, below);
}

// A box with the coordinates, next to that position.
void App::drawReadout(ImDrawList* dl, ImVec2 p, const std::string& text, bool below) const {
    const ImVec2 extent = ImGui::CalcTextSize(text.c_str());
    ImVec2 at{p.x + 16, below ? p.y + 16 : p.y - extent.y - 16};
    if (at.x + extent.x + 8 > graphPos_.x + float(view_.width)) at.x = p.x - extent.x - 14;
    if (at.y < graphPos_.y + 6) at.y = p.y + 14;
    const ImVec2 boxMin{at.x - 6, at.y - 4}, boxMax{at.x + extent.x + 6, at.y + extent.y + 4};
    dl->AddRectFilled(boxMin, boxMax, blend(0, 0.92f), 4);
    dl->AddRect(boxMin, boxMax, blend(0.25f), 4);
    dl->AddText(at, blend(1), text.c_str());
}

} // namespace desmic
