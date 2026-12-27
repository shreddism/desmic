#include "app.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <tuple>
#include <utility>

namespace desmic {
namespace {

constexpr double kDefaultWidth = 20; // world units across the default view
constexpr float kGrabDistance = 12;  // pixels
constexpr float kFingerDistance = 24; // the same for a finger, which is less precise
constexpr float kRing = 6;           // width of the ring around points that can be dragged

// Keeps the scale where doubles can still tell neighboring pixels apart.
double clampUnits(double units, double center) {
    return std::clamp(units, std::max(std::fabs(center) * 1e-14, 1e-290), 1e290);
}

// Grid spacing: major lines at 1, 2 or 5 times a power of ten, about 90 pixels apart.
struct Ticks {
    double major, minor;
    explicit Ticks(double unitsPerPixel) {
        const double target = 90 * unitsPerPixel;
        const double power = std::pow(10, std::floor(std::log10(target)));
        const double ratio = target / power;
        const int lead = ratio < 1.5 ? 1 : ratio < 3.5 ? 2 : ratio < 7.5 ? 5 : 10;
        major = lead * power;
        minor = major / (lead == 2 ? 4 : 5);
    }
};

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

// Text with a white outline, readable on top of lines.
void outlinedText(ImDrawList* dl, ImVec2 p, ImU32 color, const std::string& text) {
    for (const auto& [dx, dy] : {std::pair(-1, 0), {1, 0}, {0, -1}, {0, 1}})
        dl->AddText({p.x + float(dx), p.y + float(dy)}, IM_COL32_WHITE, text.c_str());
    dl->AddText(p, color, text.c_str());
}

} // namespace

// ---------------------------------------------------------------- view

ImVec2 App::toScreen(double x, double y) const {
    return {float(graphPos_.x + view_.width / 2 + (x - view_.cx) / view_.unitsX),
            float(graphPos_.y + view_.height / 2 - (y - view_.cy) / view_.unitsY)};
}

std::pair<double, double> App::toWorld(ImVec2 p) const {
    return {view_.cx + (p.x - graphPos_.x - view_.width / 2) * view_.unitsX,
            view_.cy - (p.y - graphPos_.y - view_.height / 2) * view_.unitsY};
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

void App::resetView() {
    view_.cx = view_.cy = 0;
    view_.unitsX = view_.unitsY = kDefaultWidth / view_.width;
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
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("canvas", size);
    const bool hovered = ImGui::IsItemHovered();
    handleMouse(hovered);
    drawButtons();
    if (changed_) analyzeRows();

    // The graph itself goes underneath all windows.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(graphPos_, {graphPos_.x + size.x, graphPos_.y + size.y});
    drawGrid(dl);
    updateCurves();
    dl->AddCallback(
        [](const ImDrawList*, const ImDrawCmd* cmd) {
            static_cast<App*>(cmd->UserCallbackData)->renderCurves();
        },
        this);
    dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    drawPoints(dl, hovered);
    dl->PopClipRect();
    ImGui::End();
}

// ---------------------------------------------------------------- mouse

void App::handleMouse(bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();

    if (ImGui::IsItemActivated() && drag_ != Drag::Fingers) {
        dragStart_ = io.MousePos;
        drag_ = io.KeyShift ? Drag::Stretch : Drag::Pan;
        if (const auto p = pointNear(io.MousePos, true); p && !io.KeyShift) {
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
    if (ImGui::IsItemActive() && fingers_.size() >= 2 && drag_ != Drag::Fingers) {
        drag_ = Drag::Fingers;
        fingerAxis_ = axisNear(fingers_[0].at, fingers_[1].at, 40);
    } else if (drag_ == Drag::Fingers) {
        pinchWithFingers();
    }
    for (Finger& f : fingers_) f.before = f.at;
    // Points take a moment to expand and shrink back. After waiting for input, the time
    // since the last frame can be long, but the movement should still show.
    const float growth = std::min(io.DeltaTime, 0.02f) / 0.08f;
    dragGrowth_ = std::clamp(dragGrowth_ + (drag_ == Drag::Point ? growth : -growth), 0.f, 1.f);

    const bool moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    if (drag_ == Drag::Stretch) {
        // Settle on one axis once the direction is clear.
        const float dx = std::fabs(io.MousePos.x - dragStart_.x);
        const float dy = std::fabs(io.MousePos.y - dragStart_.y);
        if (std::max(dx, dy) >= 4) drag_ = dx > dy ? Drag::StretchX : Drag::StretchY;
    } else if (drag_ == Drag::StretchX) {
        zoom(std::exp(-io.MouseDelta.x / 200.0), 1, dragStart_);
    } else if (drag_ == Drag::StretchY) {
        zoom(1, std::exp(io.MouseDelta.y / 200.0), dragStart_);
    } else if (drag_ == Drag::Pan) {
        view_.cx -= io.MouseDelta.x * view_.unitsX;
        view_.cy += io.MouseDelta.y * view_.unitsY;
    } else if (drag_ == Drag::Point && moved) {
        const auto [x, y] =
            toWorld({io.MousePos.x + dragOffset_.x, io.MousePos.y + dragOffset_.y});
        movePoint(dragPoint_, x, y);
    }

    handleWheel(hovered);

    if (drag_ == Drag::StretchX) highlight_ = Axis::X;
    else if (drag_ == Drag::StretchY) highlight_ = Axis::Y;
    else if (drag_ == Drag::Fingers) highlight_ = fingerAxis_;
    else if (drag_ != Drag::None) highlight_ = Axis::None;

    if (drag_ == Drag::StretchX) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    } else if (drag_ == Drag::StretchY) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    } else if (drag_ == Drag::Point ||
               (hovered && drag_ == Drag::None && pointNear(io.MousePos, true))) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
}

void App::handleWheel(bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    highlight_ = Axis::None;
    if (!hovered || !(io.KeyShift || io.KeyCtrl) ||
        std::hypot(io.MousePos.x - scrollAt_.x, io.MousePos.y - scrollAt_.y) > 25)
        scrollAxis_ = Axis::None;
    if (!hovered) return;

    Axis axis = Axis::None; // both
    if (io.KeyCtrl) axis = Axis::Y;
    else if (scrollAxis_ != Axis::None) axis = scrollAxis_;
    else if (io.KeyShift) axis = axisNear(io.MousePos, io.MousePos, 25) == Axis::Y ? Axis::Y : Axis::X;

    // Some systems turn Shift+scroll into horizontal scrolling.
    const float wheel = io.MouseWheel != 0 || !io.KeyShift ? io.MouseWheel : io.MouseWheelH;
    if (wheel != 0) {
        const double factor = std::pow(0.88, wheel);
        zoom(axis == Axis::Y ? 1 : factor, axis == Axis::X ? 1 : factor, io.MousePos);
        scrollAxis_ = axis;
        scrollAt_ = io.MousePos;
    }
    // Shift also types capitals, and Ctrl is part of shortcuts, so be sure it's meant.
    if (scrollAxis_ != Axis::None || (io.KeyShift && !io.KeyCtrl && usingMouse_)) highlight_ = axis;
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
    const float n = float(fingers_.size());
    ImVec2 before{0, 0}, now{0, 0};
    for (const Finger& f : fingers_) {
        before = {before.x + f.before.x / n, before.y + f.before.y / n};
        now = {now.x + f.at.x / n, now.y + f.at.y / n};
    }
    const bool x = fingerAxis_ != Axis::Y, y = fingerAxis_ != Axis::X;
    auto spread = [&](ImVec2 p, ImVec2 center) {
        return std::hypot(x ? p.x - center.x : 0, y ? p.y - center.y : 0) / n;
    };
    // Limited, because it can get close to zero when fingers on an axis pass each other.
    float spreadBefore = 0, spreadNow = 0;
    for (const Finger& f : fingers_) {
        spreadBefore += spread(f.before, before);
        spreadNow += spread(f.at, now);
    }
    const double factor = std::max(spreadBefore, 10.f) / std::max(spreadNow, 10.f);
    if (x) view_.cx -= (now.x - before.x) * view_.unitsX;
    if (y) view_.cy += (now.y - before.y) * view_.unitsY;
    zoom(x ? factor : 1, y ? factor : 1, now);
}

// The axis that both positions are close to. One that's out of view counts as being at
// the edge, where its numbers are.
App::Axis App::axisNear(ImVec2 a, ImVec2 b, float distance) const {
    const ImVec2 origin = toScreen(0, 0);
    const float axisX = std::clamp(origin.x, graphPos_.x, graphPos_.x + float(view_.width));
    const float axisY = std::clamp(origin.y, graphPos_.y, graphPos_.y + float(view_.height));
    const bool onX = std::max(std::fabs(a.y - axisY), std::fabs(b.y - axisY)) < distance;
    const bool onY = std::max(std::fabs(a.x - axisX), std::fabs(b.x - axisX)) < distance;
    if (onX && onY) return std::fabs(a.x - b.x) > std::fabs(a.y - b.y) ? Axis::X : Axis::Y;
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
        if (!r.visible || r.analysis.kind != Kind::Points) continue;
        for (std::size_t k = 0; k < r.analysis.points.size(); ++k) {
            const Point& point = r.analysis.points[k];
            if (movableOnly && !isMovable(point.x) && !isMovable(point.y)) continue;
            const ImVec2 at = toScreen(point.x.value, point.y.value);
            // Big points can be grabbed anywhere inside.
            const float distance = std::hypot(at.x - p.x, at.y - p.y) -
                                   std::max(0.f, r.style.pointSize / 2 + kRing - reach);
            // On a tie, prefer what's drawn on top.
            if (distance <= bestDistance) {
                bestDistance = distance;
                best = PointRef{i, k};
            }
        }
    }
    return best;
}

void App::movePoint(PointRef ref, double x, double y) {
    if (ref.row >= int(rows_.size()) || ref.point >= rows_[ref.row].analysis.points.size()) return;
    Row& r = rows_[ref.row];
    const Point point = r.analysis.points[ref.point];
    // y comes later in the text, so changing it first keeps x's position valid.
    for (const auto& [c, value, units] :
         {std::tuple(point.y, y, view_.unitsY), std::tuple(point.x, x, view_.unitsX)}) {
        if (c.isLiteral()) {
            r.input.text.replace(c.begin, c.end - c.begin, formatNumber(roundTo(value, pixelStep(units))));
            changed_ = true;
        } else if (Row* s = sliderNamed(c.variable)) {
            s->slider.playing = false;
            setSlider(*s, value, pixelStep(units));
        }
    }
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
    if (button("+", "Zoom in\nShift+scroll: x axis only\nCtrl+scroll: y axis only"))
        zoom(0.5, 0.5, center);
    if (button("-", "Zoom out")) zoom(2, 2, center);
    if (button("Reset", "Back to the default view")) resetView();
    if (button("Settings", "Grid and axis ranges")) ImGui::OpenPopup("settings");
    drawSettings();
    if (std::fabs(view_.unitsX / view_.unitsY - 1) > 1e-9 &&
        button("1:1", "Make both axes the same scale"))
        equalizeScales();
}

void App::drawSettings() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
    const bool open = beginMenu("settings");
    ImGui::PopStyleVar();
    if (!open) {
        editedRange_ = -1;
        return;
    }
    ImGui::Checkbox("Grid lines", &showGrid_);
    ImGui::BeginDisabled(!showGrid_);
    ImGui::Checkbox("Minor grid lines", &showMinorGrid_);
    ImGui::EndDisabled();
    ImGui::Checkbox("Axis numbers", &showNumbers_);
    ImGui::Separator();

    const double halfW = view_.width / 2 * view_.unitsX, halfH = view_.height / 2 * view_.unitsY;
    const double shown[4] = {view_.cx - halfW, view_.cx + halfW, view_.cy - halfH, view_.cy + halfH};
    int editing = -1, edited = -1;
    for (int i = 0; i < 4; ++i) {
        // Follow the view, except in the field being typed in.
        if (editedRange_ != i) {
            char buffer[40];
            std::snprintf(buffer, sizeof buffer, "%.6g", shown[i]);
            rangeText_[i] = buffer;
            // The parser reads "e" as a constant, so scientific notation won't do.
            if (rangeText_[i].find('e') != std::string::npos) rangeText_[i] = formatNumber(shown[i]);
        }
        ImGui::PushID(i);
        if (i % 2 == 0) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(i == 0 ? "x from" : "y from");
            ImGui::SameLine(60);
        } else {
            ImGui::SameLine();
            ImGui::TextUnformatted("to");
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(90);
        ImGui::InputText("##range", &rangeText_[i], ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemActive()) editing = i;
        if (ImGui::IsItemEdited()) edited = i;
        ImGui::PopID();
    }
    editedRange_ = editing;
    if (edited >= 0) {
        const bool isX = edited < 2;
        const auto typed = parseConstant(rangeText_[edited]);
        const double other = shown[edited ^ 1];
        const double low = edited % 2 ? other : typed.value_or(NAN);
        const double high = edited % 2 ? typed.value_or(NAN) : other;
        const double units = (high - low) / (isX ? view_.width : view_.height);
        const double center = low + (high - low) / 2;
        // Incomplete or impossible input leaves the view alone.
        if (low < high && units == clampUnits(units, center)) {
            (isX ? view_.cx : view_.cy) = center;
            (isX ? view_.unitsX : view_.unitsY) = units;
        }
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- curves

void App::updateCurves() {
    // Plots extend past the view, so a small pan can reuse the last one. This also
    // keeps dashes from sliding along curves while panning.
    auto covers = [&](const View& v) {
        const double margin = kOverscan * 0.6;
        return v.unitsX == view_.unitsX && v.unitsY == view_.unitsY && v.width == view_.width &&
               v.height == view_.height &&
               std::fabs(v.cx - view_.cx) < margin * v.width * v.unitsX &&
               std::fabs(v.cy - view_.cy) < margin * v.height * v.unitsY;
    };
    items_.clear();
    for (Row& r : rows_) {
        if (!r.visible || !r.analysis.curve) {
            if (r.plotted) plotter_.remove(r.id);
            r.plotted = nullptr;
            continue;
        }
        if (r.plotted != r.analysis.curve || !covers(r.plottedView)) {
            plotter_.request(r.id, r.analysis.curve, view_);
            r.plotted = r.analysis.curve;
            r.plottedView = view_;
        }
        const Style& s = r.style;
        if (auto g = plotter_.result(r.id))
            items_.push_back({r.id, std::move(g), {s.color[0], s.color[1], s.color[2], s.opacity},
                              s.lineWidth, s.line, s.fillOpacity});
    }
}

void App::renderCurves() {
    const ImGuiIO& io = ImGui::GetIO();
    const float s = io.DisplayFramebufferScale.x;
    renderer_.draw(items_, view_, int(std::lround(graphPos_.x * s)),
                   int(std::lround(graphPos_.y * s)), int(std::lround(view_.width * s)),
                   int(std::lround(view_.height * s)),
                   int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y)), s);
}

// ---------------------------------------------------------------- grid

void App::drawGrid(ImDrawList* dl) const {
    const float left = graphPos_.x, top = graphPos_.y;
    const float right = left + float(view_.width), bottom = top + float(view_.height);
    dl->AddRectFilled({left, top}, {right, bottom}, IM_COL32_WHITE);

    const Ticks xTicks(view_.unitsX), yTicks(view_.unitsY);
    const double halfW = view_.width / 2 * view_.unitsX, halfH = view_.height / 2 * view_.unitsY;
    const ImVec2 origin = toScreen(0, 0);

    auto lines = [&](bool vertical, bool major) {
        const Ticks& ticks = vertical ? xTicks : yTicks;
        const double step = major ? ticks.major : ticks.minor;
        const double center = vertical ? view_.cx : view_.cy, half = vertical ? halfW : halfH;
        const ImU32 color = major ? IM_COL32(190, 190, 190, 255) : IM_COL32(232, 232, 232, 255);
        const double last = std::floor((center + half) / step);
        for (double k = std::ceil((center - half) / step); k <= last; ++k) {
            const ImVec2 p = toScreen(k * step, k * step);
            if (vertical) dl->AddLine({p.x, top}, {p.x, bottom}, color);
            else dl->AddLine({left, p.y}, {right, p.y}, color);
        }
    };
    if (showGrid_) {
        for (bool major : {false, true}) {
            if (!major && !showMinorGrid_) continue;
            lines(true, major);
            lines(false, major);
        }
    }
    const ImU32 dark = IM_COL32(40, 40, 40, 255), blue = IM_COL32(35, 105, 225, 255);
    const bool blueX = highlight_ == Axis::X, blueY = highlight_ == Axis::Y;
    if (origin.x >= left && origin.x <= right)
        dl->AddLine({origin.x, top}, {origin.x, bottom}, blueY ? blue : dark,
                    blueY ? 3.f : 1.5f);
    if (origin.y >= top && origin.y <= bottom)
        dl->AddLine({left, origin.y}, {right, origin.y}, blueX ? blue : dark,
                    blueX ? 3.f : 1.5f);
    if (!showNumbers_) return;

    // Labels follow the axes, or stick to the edge when an axis is out of view.
    auto label = [&](ImVec2 p, const std::string& text, bool faded, bool highlighted) {
        outlinedText(dl, p, highlighted ? blue : faded ? IM_COL32(130, 130, 130, 255) : dark, text);
    };
    const float lineHeight = ImGui::GetFontSize();
    const double lastX = std::floor((view_.cx + halfW) / xTicks.major);
    for (double k = std::ceil((view_.cx - halfW) / xTicks.major); k <= lastX; ++k) {
        if (k == 0) continue;
        const std::string text = tickLabel(k * xTicks.major, xTicks.major);
        const float width = ImGui::CalcTextSize(text.c_str()).x;
        const float x = toScreen(k * xTicks.major, 0).x - width / 2;
        if (x < left || x + width > right) continue;
        const float y = std::clamp(origin.y + 3, top + 3, bottom - lineHeight - 3);
        label({x, y}, text, y != origin.y + 3, blueX);
    }
    const double lastY = std::floor((view_.cy + halfH) / yTicks.major);
    for (double k = std::ceil((view_.cy - halfH) / yTicks.major); k <= lastY; ++k) {
        if (k == 0) continue;
        const std::string text = tickLabel(k * yTicks.major, yTicks.major);
        const float width = ImGui::CalcTextSize(text.c_str()).x;
        const float wanted = origin.x - width - 5;
        const float x = std::clamp(wanted, left + 4, std::max(left + 4, right - width - 5));
        label({x, toScreen(0, k * yTicks.major).y - lineHeight / 2}, text, x != wanted, blueY);
    }
    if (origin.x > left && origin.x < right && origin.y > top && origin.y < bottom)
        label({origin.x - ImGui::CalcTextSize("0").x - 5, origin.y + 3}, "0", false, false);
}

// ---------------------------------------------------------------- points and tracing

// Shows as many digits as are meaningful when a pixel stands for `units`.
static std::string readoutNumber(double v, double units) {
    if (std::fabs(v) < units / 100) return std::string("0");
    char buffer[400];
    if (std::fabs(v) >= 1e9 || (v != 0 && std::fabs(v) < 1e-5)) {
        std::snprintf(buffer, sizeof buffer, "%.6g", v);
        return std::string(buffer);
    }
    const int decimals = std::clamp(int(std::ceil(-std::log10(std::max(units, 1e-16)))) + 1, 0, 16);
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, v);
    std::string s = buffer;
    if (s.find('.') != s.npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

std::string App::coordinates(double x, double y) const {
    return "(" + readoutNumber(x, view_.unitsX) + ", " + readoutNumber(y, view_.unitsY) + ")";
}

void App::drawPoints(ImDrawList* dl, bool hovered) const {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // What the readout describes: a point if one is close, otherwise a curve.
    const Style* readout = nullptr;
    double readoutX = 0, readoutY = 0;
    bool onCurve = false;
    std::string parameter; // shown in front of the coordinates

    if (hovered && drag_ == Drag::None) {
        const auto [mx, my] = toWorld(mouse);
        double best = kGrabDistance;
        for (const Row& r : rows_) {
            if (!r.visible) continue;
            auto consider = [&](double x, double y) {
                const double distance =
                    std::hypot((x - mx) / view_.unitsX, (y - my) / view_.unitsY);
                if (!(distance < best)) return false;
                best = distance;
                readout = &r.style;
                readoutX = x;
                readoutY = y;
                onCurve = true;
                parameter.clear();
                return true;
            };
            if (!r.analysis.curve) continue;
            // Follow the mouse exactly along functions. Elsewhere, and where they're
            // steep, use the closest spot on the drawn line.
            bool found = false;
            for (const Boundary& b : r.analysis.curve->boundaries) {
                if (b.type == Boundary::YofX) found |= consider(mx, b.function(mx, mx));
                if (b.type == Boundary::XofY) found |= consider(b.function(my, my), my);
            }
            if (found) continue;
            if (const auto geometry = plotter_.result(r.id))
                if (const auto p = nearestOnLine(*geometry, mx, my, kGrabDistance))
                    if (consider(p->x, p->y) && !geometry->parameters.empty() &&
                        r.analysis.parameter != "θ")
                        parameter = readoutNumber(p->t, p->tUnits);
        }
    }

    const auto near = drag_ == Drag::Point ? std::optional(dragPoint_)
                      : hovered && drag_ == Drag::None
                          ? const_cast<App*>(this)->pointNear(mouse, false)
                          : std::nullopt;
    for (int i = 0; i < int(rows_.size()); ++i) {
        const Row& r = rows_[i];
        if (!r.visible || r.analysis.kind != Kind::Points) continue;
        const Style& s = r.style;
        const ImU32 color = toImColor(s);
        const float stroke = std::max(1.5f, s.pointSize / 5);
        for (std::size_t k = 0; k < r.analysis.points.size(); ++k) {
            const double x = r.analysis.points[k].x.value, y = r.analysis.points[k].y.value;
            if (!std::isfinite(x) || !std::isfinite(y)) continue;
            const ImVec2 p = toScreen(x, y);
            const bool highlighted = near && near->row == i && near->point == k;
            const bool movable = isMovable(r.analysis.points[k].x) || isMovable(r.analysis.points[k].y);
            const bool dragged = dragPoint_.row == i && dragPoint_.point == k;
            const float growth = dragged ? dragGrowth_ : 0;
            const float radius = s.pointSize / 2 + 3 * growth;
            if (movable || highlighted) {
                Style ring = s;
                ring.opacity *= highlighted ? 0.4f : 0.25f;
                dl->AddCircleFilled(p, radius + kRing, toImColor(ring));
            }
            if (highlighted) {
                readout = &s;
                readoutX = x;
                readoutY = y;
                onCurve = false;
                parameter.clear();
            }
            if (s.point == PointStyle::Filled) {
                dl->AddCircleFilled(p, radius, color);
            } else if (s.point == PointStyle::Open) {
                dl->AddCircleFilled(p, radius, IM_COL32_WHITE);
                dl->AddCircle(p, radius, color, 0, stroke); // strokes inward
            } else {
                const float d = radius * 0.8f;
                dl->AddLine({p.x - d, p.y - d}, {p.x + d, p.y + d}, color, stroke);
                dl->AddLine({p.x - d, p.y + d}, {p.x + d, p.y - d}, color, stroke);
            }
            if (s.label && !(highlighted && s.labelText.empty())) {
                const std::string text = s.labelText.empty() ? coordinates(x, y) : s.labelText;
                outlinedText(dl, {p.x + radius + kRing, p.y - radius - ImGui::GetFontSize()}, color, text);
            }
        }
    }
    if (!readout) return;

    const ImVec2 p = toScreen(readoutX, readoutY);
    if (onCurve) {
        dl->AddCircleFilled(p, 5.5f, IM_COL32_WHITE);
        dl->AddCircleFilled(p, 4, toImColor(*readout));
    }
    // Labels sit above and to the right of a point, so its readout goes below.
    const bool below = !onCurve && readout->label && !readout->labelText.empty();
    std::string text = coordinates(readoutX, readoutY);
    if (!parameter.empty()) text = "(" + parameter + ", " + text + ")";
    const ImVec2 extent = ImGui::CalcTextSize(text.c_str());
    ImVec2 at{p.x + 16, below ? p.y + 16 : p.y - extent.y - 16};
    if (at.x + extent.x + 8 > graphPos_.x + float(view_.width)) at.x = p.x - extent.x - 14;
    if (at.y < graphPos_.y + 6) at.y = p.y + 14;
    const ImVec2 boxMin{at.x - 6, at.y - 4}, boxMax{at.x + extent.x + 6, at.y + extent.y + 4};
    dl->AddRectFilled(boxMin, boxMax, IM_COL32(255, 255, 255, 235), 4);
    dl->AddRect(boxMin, boxMax, IM_COL32(200, 200, 200, 255), 4);
    dl->AddText(at, IM_COL32(30, 30, 30, 255), text.c_str());
}

} // namespace desmic
