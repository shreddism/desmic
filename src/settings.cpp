// The settings menu, and the theme that everything is drawn with.
#include "app.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace desmic {
namespace {

ImVec4 mix(const Color& a, const Color& b, float amount, float alpha = 1) {
    return {a[0] + (b[0] - a[0]) * amount, a[1] + (b[1] - a[1]) * amount,
            a[2] + (b[2] - a[2]) * amount, alpha};
}

bool isDark(const Color& c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2] < 0.5f; }

} // namespace

ImU32 toColor(const Color& c, float opacity) {
    return ImGui::ColorConvertFloat4ToU32({c[0], c[1], c[2], opacity});
}

Color App::blendColor(float amount) const {
    const Color &from = preferences_.theme.background, &to = preferences_.theme.text;
    Color c;
    for (std::size_t i = 0; i < 3; ++i) c[i] = from[i] + amount * (to[i] - from[i]);
    return c;
}

ImU32 App::blend(float amount, float alpha) const {
    return ImGui::ColorConvertFloat4ToU32(
        mix(preferences_.theme.background, preferences_.theme.text, amount, alpha));
}

const std::vector<Color>* App::namedColor(const std::string& name) const {
    for (const auto& [other, colors] : namedColors_)
        if (other == name && !colors.empty()) return &colors;
    return nullptr;
}

Color App::baseColor(const Style& s, std::size_t item) const {
    if (!s.colorName.empty())
        if (const auto* named = namedColor(s.colorName)) return (*named)[item % named->size()];
    const auto& colors = preferences_.theme.colors;
    return s.swatch >= 0 && s.swatch < int(colors.size()) ? colors[std::size_t(s.swatch)] : s.color;
}

ImU32 App::color(const Style& s) const { return toColor(baseColor(s), s.opacity); }

// Everything around the graph takes its colors from the background and the text.
void App::applyTheme() {
    const Theme& t = preferences_.theme;
    const bool dark = isDark(t.background);
    if (dark) ImGui::StyleColorsDark();
    else ImGui::StyleColorsLight();
    ImVec4* colors = ImGui::GetStyle().Colors;
    auto set = [&](ImGuiCol which, float amount, float alpha = 1) {
        colors[which] = mix(t.background, t.text, amount, alpha);
    };
    const ImVec4 accent = dark ? ImVec4(0.42f, 0.66f, 1, 1) : ImVec4(0.14f, 0.41f, 0.88f, 1);
    auto accented = [&](ImGuiCol which, float alpha) {
        colors[which] = accent;
        colors[which].w = alpha;
    };
    set(ImGuiCol_Text, 1);
    set(ImGuiCol_TextDisabled, 0.55f);
    set(ImGuiCol_InputTextCursor, 1);
    set(ImGuiCol_WindowBg, 0.035f);
    set(ImGuiCol_ChildBg, 0, 0);
    set(ImGuiCol_PopupBg, dark ? 0.06f : 0.01f);
    set(ImGuiCol_Border, 1, 0.17f);
    set(ImGuiCol_FrameBg, 0);
    set(ImGuiCol_FrameBgHovered, 0.05f);
    set(ImGuiCol_FrameBgActive, 0.09f);
    set(ImGuiCol_Button, 0.08f);
    set(ImGuiCol_ButtonHovered, 0.16f);
    set(ImGuiCol_ButtonActive, 0.25f);
    set(ImGuiCol_Separator, 1, 0.17f);
    set(ImGuiCol_ScrollbarBg, 0, 0);
    set(ImGuiCol_ScrollbarGrab, 0.25f);
    set(ImGuiCol_ScrollbarGrabHovered, 0.35f);
    set(ImGuiCol_ScrollbarGrabActive, 0.45f);
    set(ImGuiCol_TitleBg, 0.1f);
    set(ImGuiCol_TitleBgActive, 0.15f);
    accented(ImGuiCol_CheckMark, 1);
    accented(ImGuiCol_SliderGrab, 0.75f);
    accented(ImGuiCol_SliderGrabActive, 1);
    accented(ImGuiCol_TextSelectedBg, 0.35f);
    accented(ImGuiCol_Header, 0.25f);
    accented(ImGuiCol_HeaderHovered, 0.35f);
    accented(ImGuiCol_HeaderActive, 0.5f);
    accented(ImGuiCol_NavCursor, 1);
}

// Next to its button, which is the last item.
void App::drawSettings() {
    const ImVec2 button = ImGui::GetItemRectMin();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
    const bool open = beginMenu("settings", {button.x - 6, button.y}, true);
    if (!open) {
        ImGui::PopStyleVar();
        editedRange_ = -1;
        return;
    }
    GraphSettings& s = settings_;
    const float half = 170;
    ImGui::Checkbox("Grid lines", &s.showGrid);
    ImGui::SameLine(half);
    ImGui::BeginDisabled(!s.showGrid);
    ImGui::Checkbox("Minor grid lines", &s.showMinorGrid);
    ImGui::EndDisabled();
    ImGui::Checkbox("Axis numbers", &s.showNumbers);
    ImGui::SameLine(half);
    if (s.space) {
        ImGui::Checkbox("Box", &s.showBox);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Perspective");
        ImGui::SameLine(half);
        ImGui::SetNextItemWidth(150);
        ImGui::SliderInt("##perspective", &s.perspective, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("How much larger to show what's closer.\n"
                              "At 0%%, parallel lines stay parallel.");
        ImGui::SeparatorText("Axes");
        for (int axis = 0; axis < 3; ++axis) drawSpaceAxisSettings(axis);
    } else {
        ImGui::BeginDisabled(!s.showGrid || s.x.isLog || s.y.isLog);
        ImGui::Checkbox("Polar grid", &s.polarGrid);
        ImGui::EndDisabled();
        if (s.x.isLog || s.y.isLog)
            ImGui::SetItemTooltip("Not available with logarithmic axes");

        drawAxisSettings(true);
        drawAxisSettings(false);
    }

    ImGui::SeparatorText("Angles");
    ImGui::BeginDisabled(s.complex);
    int degrees = s.usesDegrees();
    bool edited = ImGui::RadioButton("Radians", &degrees, 0);
    ImGui::SameLine(half);
    edited |= ImGui::RadioButton("Degrees", &degrees, 1);
    if (edited) {
        s.degrees = degrees != 0;
        changed_ = true;
    }
    ImGui::EndDisabled();
    if (ImGui::Checkbox("Complex mode", &s.complex)) changed_ = true;
    ImGui::SetItemTooltip("Makes i the imaginary unit and draws complex numbers as points.\n"
                          "sqrt(-1) is i then, and angles are in radians.");

    ImGui::SeparatorText("Appearance");
    if (ImGui::Button("Theme...")) ImGui::OpenPopup("theme");
    drawTheme();
    ImGui::SameLine(half);
    bool formulas = !preferences_.plainInput;
    if (ImGui::Checkbox("Formatted math", &formulas)) preferences_.plainInput = !formulas;
    ImGui::SetItemTooltip("Show fractions, powers and symbols the way they're written by hand");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Expression size");
    ImGui::SameLine(half);
    ImGui::SetNextItemWidth(150);
    ImGui::SliderFloat("##size", &preferences_.expressionSize, kMinExpressionSize,
                       kMaxExpressionSize, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
    ImGui::Separator();
    if (ImGui::Button("Advanced...")) ImGui::OpenPopup("advanced");
    drawAdvanced();
    ImGui::SameLine(half);
    if (ImGui::Button(s.space ? "2D mode" : "3D mode")) {
        switching_ = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemTooltip(s.space ? "Go to your 2D graph. This one stays as it is."
                                  : "Go to your 3D graph, with surfaces, curves and points in space.\n"
                                    "This one stays as it is.");
    ImGui::EndPopup();
    ImGui::PopStyleVar();
}

void App::drawAxisSettings(bool isX) {
    GraphSettings::Axis& axis = isX ? settings_.x : settings_.y;
    ImGui::PushID(isX);
    ImGui::SeparatorText(isX ? "X axis" : "Y axis");
    ImGui::Checkbox("Show", &axis.show);
    ImGui::SameLine(170);
    bool isLog = axis.isLog;
    if (ImGui::Checkbox("Logarithmic", &isLog)) setLog(isX, isLog);

    const double center = isX ? view_.cx : view_.cy;
    const double half = (isX ? view_.width * view_.unitsX : view_.height * view_.unitsY) / 2;
    const double shown[2] = {fromAxis(center - half, axis.isLog), fromAxis(center + half, axis.isLog)};
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("From");
    ImGui::SameLine(62);
    drawRangeFields(isX ? 0 : 2, shown, [&](double from, double to) {
        const double low = toAxis(from, axis.isLog), high = toAxis(to, axis.isLog);
        const double units = (high - low) / (isX ? view_.width : view_.height);
        const double middle = low + (high - low) / 2;
        // Incomplete or impossible input leaves the view alone.
        if (low < high && std::isfinite(units) && units == clampUnits(units, middle)) {
            (isX ? view_.cx : view_.cy) = middle;
            (isX ? view_.unitsX : view_.unitsY) = units;
        }
    });
    const float fieldWidth = 90;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Step");
    ImGui::SameLine(62);
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::BeginDisabled(axis.isLog);
    ImGui::InputTextWithHint("##step", "automatic", &axis.step);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Between grid lines, such as 5 or pi/2");
    ImGui::SameLine();
    ImGui::TextUnformatted("Label");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::InputText("##label", &axis.label);
    ImGui::PopID();
}

// Two fields for a range, which call `apply` when one is edited. The other keeps its value.
void App::drawRangeFields(int firstField, const double (&shown)[2],
                          const std::function<void(double, double)>& apply) {
    int edited = -1;
    for (int i = 0; i < 2; ++i) {
        const int id = firstField + i;
        // Follow the view, except in the field being typed in.
        if (editedRange_ != id) {
            rangeText_[id] = shortNumber(shown[i], 6);
            // The parser reads "e" as a constant, so scientific notation won't do.
            if (rangeText_[id].find('e') != std::string::npos)
                rangeText_[id] = formatNumber(std::strtod(rangeText_[id].c_str(), nullptr));
        }
        ImGui::PushID(i);
        if (i) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("to");
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(90);
        ImGui::InputText("##range", &rangeText_[id], ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsItemActive()) editedRange_ = id;
        else if (editedRange_ == id) editedRange_ = -1;
        if (ImGui::IsItemEdited()) edited = i;
        ImGui::PopID();
    }
    if (edited < 0) return;
    const double typed = parseConstant(rangeText_[firstField + edited]).value_or(NAN);
    apply(edited == 0 ? typed : shown[0], edited == 1 ? typed : shown[1]);
}

void App::drawTheme() {
    if (!beginMenu("theme", belowItem())) return;
    Theme& t = preferences_.theme;
    const Theme before = t;
    if (ImGui::Button("Light")) t = kLightTheme;
    ImGui::SameLine();
    if (ImGui::Button("Dark")) t = kDarkTheme;
    ImGui::Separator();
    const ImGuiColorEditFlags flags = ImGuiColorEditFlags_DisplayHex;
    ImGui::PushItemWidth(130);
    ImGui::ColorEdit3("Background", t.background.data(), flags);
    ImGui::ColorEdit3("Grid", t.grid.data(), flags);
    ImGui::ColorEdit3("Text and axes", t.text.data(), flags);
    ImGui::Separator();
    for (std::size_t i = 0; i < t.colors.size(); ++i)
        ImGui::ColorEdit3(("Graph color " + std::to_string(i + 1)).c_str(), t.colors[i].data(), flags);
    ImGui::PopItemWidth();
    if (!(t == before)) applyTheme();
    ImGui::EndPopup();
}

void App::drawAdvanced() {
    if (!beginMenu("advanced", belowItem())) return;
    if (ImGui::Checkbox("Expression simplification", &preferences_.simplify)) changed_ = true;
    ImGui::SetItemTooltip("Use formulas and other shortcuts for integrals, sums and powers.\n"
                          "Turn this off to compare with calculating them step by step,\n"
                          "which can be much slower.");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Plot detail");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150);
    ImGui::SliderInt("##detail", &preferences_.plotDetail, 1, kMaxDetail, "%dx",
                     ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("How closely to look at dense patterns, such as sin(3000x) or\n"
                          "cos(3(x^2+y^2))=0. Increase it if parts of them are missing or\n"
                          "look wrong. Plotting takes longer then, up to 16 times at 4x.");
    ImGui::Checkbox("Plot caching", &preferences_.rememberPlots);
    ImGui::SetItemTooltip("Show plots again without calculating them, as for undo and redo, and\n"
                          "calculate those that may come next while there's nothing else to do.\n"
                          "This makes sliders smoother. It can use up to 256 MB of memory.");
    if (settings_.space) {
        bool& onBox = preferences_.numbersOnBox;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("3D numbers");
        ImGui::SameLine();
        if (ImGui::RadioButton("On axes", !onBox)) onBox = false;
        ImGui::SetItemTooltip("In the middle of the graph. Hold Shift at an axis to zoom\n"
                              "only that one, or Ctrl to drag along it.");
        ImGui::SameLine();
        if (ImGui::RadioButton("On box", onBox)) onBox = true;
        ImGui::SetItemTooltip("At the edges of the box. Hold Shift at an edge with numbers to\n"
                              "zoom only that axis, or Ctrl to drag along it. Without the box,\n"
                              "they're on the axes.");
    }
    ImGui::EndPopup();
}

} // namespace desmic
