#include "app.h"

#include <imgui_internal.h> // to change text while it's being edited
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace desmic {
namespace {

constexpr ImVec4 kErrorColor{0.82f, 0.25f, 0.2f, 1};
constexpr double kPlaySeconds = 4; // time to go from one end of a slider to the other

double automaticStep(const Slider& s) {
    return std::pow(10, std::floor(std::log10(s.max - s.min)) - 2);
}

std::string shortNumber(double v, int digits = 4) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*g", digits, v);
    return buffer;
}

} // namespace

bool beginMenu(const char* id) {
    if (!ImGui::BeginPopup(id)) return false;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    return true;
}

double roundTo(double value, double step) {
    const double rounded = std::round(value / step) * step;
    if (!std::isfinite(rounded)) return value;
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.15g", rounded);
    return std::strtod(buffer, nullptr);
}

void App::addRow(std::size_t at, std::string text) {
    Row row;
    row.id = nextId_++;
    row.input.text = std::move(text);
    row.style.swatch = int(nextColor_++ % preferences_.theme.colors.size());
    rows_.insert(rows_.begin() + std::ptrdiff_t(at), std::move(row));
    changed_ = true;
}

void App::removeRow(std::size_t index) {
    plotter_.remove(rows_[index].id);
    rows_.erase(rows_.begin() + std::ptrdiff_t(index));
    if (rows_.empty()) addRow(0);
    changed_ = true;
}

void App::analyzeRows() {
    changed_ = false;
    std::vector<Input> lines;
    for (const Row& r : rows_) lines.push_back(r.input);
    auto results = analyze(lines, settings_.degrees);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        Row& r = rows_[i];
        // Curves that didn't change are kept as they are and needn't be replotted.
        if (r.analysis.curve && results[i].curve && *r.analysis.curve == *results[i].curve)
            results[i].curve = r.analysis.curve;
        r.analysis = std::move(results[i]);
    }
}

void App::frame() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseWheel != 0) usingMouse_ = true;
    if (io.InputQueueCharacters.Size > 0) usingMouse_ = false;
    updateFiles();
    handleUndoKeys();
    playSliders(std::min(ImGui::GetIO().DeltaTime, 0.05f));
    drawPanel();
    if (changed_) analyzeRows();
    drawGraph();
    drawFileWindows();
    recordHistory();
}

// ---------------------------------------------------------------- undo

void App::handleUndoKeys() {
    const ImGuiIO& io = ImGui::GetIO();
    // Other text fields have an undo of their own.
    if (fileWindowOpen() || ImGui::IsAnyMouseDown() || (io.WantTextInput && !rowFieldActive_)) return;
    const bool z = ImGui::IsKeyPressed(ImGuiKey_Z), y = ImGui::IsKeyPressed(ImGuiKey_Y);
    const bool shift = io.KeyMods == (ImGuiMod_Ctrl | ImGuiMod_Shift);
    if (io.KeyMods == ImGuiMod_Ctrl && z && history_.canUndo()) restore(history_.undo());
    else if (((io.KeyMods == ImGuiMod_Ctrl && y) || (shift && z)) && history_.canRedo())
        restore(history_.redo());
}

void App::drawUndoButton(bool redo) {
    const float size = ImGui::GetFrameHeight();
    const bool enabled = redo ? history_.canRedo() : history_.canUndo();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(redo ? "##redo" : "##undo", {size, size});
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(redo ? "Redo (Ctrl+Y)" : "Undo (Ctrl+Z)");

    // An arc over the top, with an arrowhead at its left end, or mirrored.
    const float side = redo ? -1.f : 1.f, radius = size * 0.2f;
    const ImVec2 center{pos.x + size / 2, pos.y + size / 2 + 1};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i <= 16; ++i) {
        const float angle = -3.0f + float(i) * 4.4f / 16;
        dl->PathLineTo({center.x + side * radius * std::cos(angle),
                        center.y + radius * std::sin(angle)});
    }
    dl->PathStroke(color, 1.8f);
    const ImVec2 tip{center.x - side * radius, center.y + 2.5f};
    const ImVec2 left{tip.x - 4, tip.y - 5}, right{tip.x + 4, tip.y - 5};
    dl->AddTriangleFilled(left, right, tip, color);

    if (pressed) restore(redo ? history_.redo() : history_.undo());
}

void App::restore(const History::State& state) {
    const bool typing = rowFieldActive_;
    bool added = false, removed = false;
    int focus = -1;
    std::vector<Row> rows;
    for (const History::Entry& e : state) {
        const auto old = std::find_if(rows_.begin(), rows_.end(),
                                      [&](const Row& r) { return r.id == e.id; });
        Row row;
        if (old != rows_.end()) row = *old;
        else added = true;
        if (old == rows_.end() || row.input.text != e.data.input.text) focus = int(rows.size());
        // Playing isn't part of the history.
        const Slider before = row.slider;
        static_cast<RowData&>(row) = e.data;
        row.id = e.id;
        row.slider.playing = before.playing;
        row.slider.position = before.position;
        row.slider.direction = before.direction;
        rows.push_back(std::move(row));
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (std::any_of(rows.begin(), rows.end(),
                        [&](const Row& r) { return r.id == rows_[i].id; }))
            continue;
        plotter_.remove(rows_[i].id);
        removed = true;
        if (focus < 0) focus = std::max(0, int(i) - 1);
    }
    rows_ = std::move(rows);
    if (added || removed || typing) focus_ = std::min(focus, int(rows_.size()) - 1);
    // An active field works on its own copy of the text.
    if (ImGuiInputTextState* text = ImGui::GetInputTextState(ImGui::GetActiveID()))
        text->ReloadUserBufAndMoveToEnd();
    drag_ = Drag::None;
    analyzeRows();
}

// Called at the end of every frame, so it catches changes from anywhere.
void App::recordHistory() {
    History::State now;
    for (const Row& r : rows_) now.push_back({r.id, r});
    if (std::exchange(newHistory_, false)) return history_.reset(std::move(now));

    // A drag is one step, and so is typing in one field without a longer pause.
    bool mouse = false;
    for (int button = 0; button < 3; ++button) {
        if (ImGui::IsMouseClicked(button)) ++gesture_;
        mouse |= ImGui::IsMouseDown(button) || ImGui::IsMouseReleased(button);
    }
    const ImGuiID field = ImGui::GetActiveID();
    if (!mouse && (field != lastField_ || ImGui::GetTime() - lastEdit_ > 1)) ++gesture_;
    lastField_ = field;
    if (history_.record(std::move(now), gesture_)) lastEdit_ = ImGui::GetTime();
}

// ---------------------------------------------------------------- rows

void App::drawPanel() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSizeConstraints({240, vp->Size.y},
                                        {std::max(240.f, vp->Size.x * 0.7f), vp->Size.y});
    ImGui::SetNextWindowSize({340, vp->Size.y}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Expressions", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse);
    panelWidth_ = ImGui::GetWindowWidth();

    drawFileMenu();
    RowChanges changes;
    const int focusNow = std::exchange(focus_, -1);
    rowFieldActive_ = false;
    holding_ = false;
    for (int i = 0; i < int(rows_.size()); ++i) {
        ImGui::PushID(rows_[i].id);
        drawRow(i, focusNow == i, changes);
        ImGui::PopID();
    }
    const float tableWidth = 90, spacing = ImGui::GetStyle().ItemSpacing.x;
    if (ImGui::Button("+ Add expression", {-tableWidth - spacing, 0}))
        changes.insertAt = int(rows_.size());
    ImGui::SameLine();
    const bool wantsTable = ImGui::Button("+ Table", {tableWidth, 0});
    scrollByTouch();
    ImGui::End();

    // Applied after the loop, so indices stay valid inside it.
    if (wantsTable) {
        if (rows_.back().input == Input{}) makeTable(rows_.back());
        else addTable(rows_.size());
    } else if (changes.removeAt >= 0) {
        removeRow(std::size_t(changes.removeAt));
    } else if (changes.insertAt >= 0) {
        if (changes.insertText.empty()) focus_ = changes.insertAt;
        addRow(std::size_t(changes.insertAt), changes.insertText);
    } else if (changes.moveFrom >= 0 && changes.moveFrom != changes.moveTo) {
        const auto from = rows_.begin() + changes.moveFrom, to = rows_.begin() + changes.moveTo;
        if (from < to) std::rotate(from, from + 1, to + 1);
        else std::rotate(to, from, from + 1);
        changed_ = true;
    }
}

// Moving a finger up or down scrolls, if it isn't on something else that can be dragged.
void App::scrollByTouch() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool touching = io.MouseSource == ImGuiMouseSource_TouchScreen && io.MouseDown[0];
    if (!touching || ImGui::GetScrollMaxY() <= 0) {
        touchScroll_ = false;
        return;
    }
    if (!touchScroll_) {
        const ImGuiID active = ImGui::GetActiveID();
        const bool background = active != 0 && active == ImGui::GetCurrentWindow()->MoveId;
        const float dx = io.MousePos.x - io.MouseClickedPos[0].x;
        const float dy = io.MousePos.y - io.MouseClickedPos[0].y;
        if (!(rowFieldActive_ || background) || io.MouseClickedPos[0].x > panelWidth_ ||
            std::fabs(dy) < 8 || std::fabs(dy) < std::fabs(dx))
            return;
        touchScroll_ = true;
        ImGui::ClearActiveID(); // instead of selecting text
    }
    ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseDelta.y);
}

void App::drawRow(int i, bool takeFocus, RowChanges& changes) {
    Row& r = rows_[i];
    const float height = ImGui::GetFrameHeight();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const bool isTable = !r.input.columns.empty();

    drawRowHandle(i, changes);
    ImGui::SameLine();
    if (isTable) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Table");
        ImGui::SameLine(ImGui::GetContentRegionMax().x - height);
    } else {
        drawRowField(i, takeFocus, changes);
        ImGui::SameLine();
    }
    if (ImGui::Button("x", {height, height})) changes.removeAt = i;
    ImGui::SetItemTooltip("Delete");

    if (isTable) drawTable(i, takeFocus);
    ImGui::Indent(height + spacing);
    drawRowDetails(i, changes);
    ImGui::Unindent(height + spacing);
    ImGui::Spacing();
}

void App::drawRowField(int i, bool takeFocus, RowChanges& changes) {
    Row& r = rows_[i];
    const float height = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-(height + ImGui::GetStyle().ItemSpacing.x));
    if (takeFocus) ImGui::SetKeyboardFocusHere();
    const bool wasEmpty = r.input.text.empty();
    // Focusing from code selects everything, so the next key would replace it.
    // Put the caret at the end instead.
    if (takeFocus) caretToEnd_ = r.id;
    struct Caret {
        int& pending;
        int id;
    } caret{caretToEnd_, r.id};
    const bool enter = formulaInput(
        "##text", &r.input.text,
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways |
            ImGuiInputTextFlags_NoUndoRedo,
        [](ImGuiInputTextCallbackData* data) {
            auto& c = *static_cast<Caret*>(data->UserData);
            if (c.pending == c.id) {
                data->CursorPos = data->BufTextLen;
                data->ClearSelection();
                c.pending = -1;
            }
            return 0;
        },
        &caret);
    rowFieldActive_ |= ImGui::IsItemActive();
    if (ImGui::IsItemEdited()) {
        changed_ = true;
        r.slider.playing = false;
    }
    if (enter) changes.insertAt = i + 1;
    if (takeFocus) ImGui::SetScrollHereY();
    if (ImGui::IsItemFocused() && !enter && !formulaUsedKey_) {
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && i > 0) focus_ = i - 1;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && i + 1 < int(rows_.size())) focus_ = i + 1;
        if (wasEmpty && ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && rows_.size() > 1) {
            changes.removeAt = i;
            focus_ = std::max(0, i - 1);
        }
    }
    acceptDroppedRow(i, changes);
    if (enter && r.input.text == "table") {
        makeTable(r);
        changes.insertAt = -1;
    }
}

// The dot at the left: shows the color, toggles visibility, opens the style menu
// and is the handle for reordering.
void App::drawRowHandle(int i, RowChanges& changes) {
    Row& r = rows_[i];
    const float height = ImGui::GetFrameHeight();
    const bool isTable = !r.input.columns.empty();
    const bool drawable = r.analysis.curve || r.analysis.kind == Kind::Points;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 center{pos.x + height / 2, pos.y + height / 2};
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (ImGui::InvisibleButton("handle", {height, height}) && drawable) r.visible = !r.visible;
    const bool hovered = ImGui::IsItemHovered();
    if (drawable) {
        ImGui::OpenPopupOnItemClick("style", ImGuiPopupFlags_MouseButtonRight);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseSource != ImGuiMouseSource_TouchScreen) {
            ImGui::SetItemTooltip("Click to %s\nRight-click for color and style\nDrag to reorder",
                                  r.visible ? "hide" : "show");
        } else if (ImGui::IsItemActive() && !ImGui::IsMouseDragging(0)) {
            // Holding a finger stands in for right-clicking.
            holding_ = true; // also gives the menu the extra frame it needs to appear
            if (io.MouseDownDuration[0] > 0.5f) {
                ImGui::ClearActiveID(); // so that letting go doesn't count as a click
                ImGui::OpenPopup("style");
            }
        }
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("row", &i, sizeof i);
        ImGui::TextUnformatted(isTable ? "Table" : r.input.text.empty() ? "(empty)" : r.input.text.c_str());
        ImGui::EndDragDropSource();
    }
    acceptDroppedRow(i, changes);

    if (drawable) {
        const float radius = height * 0.32f;
        Style solid = r.style;
        solid.opacity = 1;
        if (r.visible) dl->AddCircleFilled(center, radius, color(r.style));
        dl->AddCircle(center, radius + (hovered ? 1.5f : 0), color(solid), 0, 1.5f);
    } else {
        const ImU32 grip = blend(hovered ? 0.6f : 0.25f);
        for (int dot = 0; dot < 6; ++dot)
            dl->AddCircleFilled({center.x + (dot % 2 ? 3.f : -3.f),
                                 center.y + float(dot / 2 - 1) * 6}, 1.5f, grip);
    }
    drawStyleMenu(r, r.style);
}

void App::acceptDroppedRow(int i, RowChanges& changes) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("row")) {
        changes.moveFrom = *static_cast<const int*>(p->Data);
        changes.moveTo = i;
    }
    ImGui::EndDragDropTarget();
}

void App::drawRowDetails(int i, RowChanges& changes) {
    Row& r = rows_[i];
    const Analysis& a = r.analysis;
    if (!a.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", a.error.c_str());
        ImGui::PopStyleColor();
        if (!a.missing.empty() && ImGui::Button(("Add slider for " + a.missing).c_str())) {
            changes.insertAt = i + 1;
            changes.insertText = a.missing + " = 1";
        }
        // Points usually have capital names.
        if (!a.missing.empty() && a.missing[0] >= 'A' && a.missing[0] <= 'Z') {
            ImGui::SameLine();
            if (ImGui::Button(("Add point " + a.missing).c_str())) {
                changes.insertAt = i + 1;
                changes.insertText = a.missing + " = (1, 1)";
            }
        }
    } else if (a.kind == Kind::Value || (a.kind == Kind::Variable && !a.slider)) {
        drawValues(a);
    } else if (a.kind == Kind::Regression) {
        for (const auto& [name, value] : a.fitted)
            formulaText(name + " = " + shortNumber(value, 10));
        if (std::isfinite(a.rSquared)) ImGui::TextDisabled("R² = %.6g", a.rSquared);
    } else if (a.slider) {
        drawSlider(r);
    } else if (a.kind == Kind::Points && a.points.size() == 1 && r.input.columns.empty()) {
        const Coordinate &x = a.points[0].x, &y = a.points[0].y;
        if (!std::isfinite(x.value) || !std::isfinite(y.value)) ImGui::TextDisabled("undefined");
        else if (!x.isLiteral() || !y.isLiteral())
            ImGui::TextDisabled("= (%.10g, %.10g)", x.value, y.value);
    }
    if (!a.parameter.empty()) drawParameterRange(r);
}

void App::drawValues(const Analysis& a) {
    auto text = [](double v) {
        char buffer[40];
        std::snprintf(buffer, sizeof buffer, "%.10g", v);
        return std::string(std::isnan(v) ? "undefined" : buffer);
    };
    if (!a.isList) {
        ImGui::TextDisabled(std::isnan(a.value) ? "%s" : "= %s", text(a.value).c_str());
        return;
    }
    // As many as fit on a line. All of them, or at least many, are in the tooltip.
    const std::string tail = ", … (" + std::to_string(a.values.size()) + ")";
    const float width = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(tail.c_str()).x;
    std::string line = "= [";
    for (std::size_t i = 0; i < a.values.size(); ++i) {
        const std::string next = (i ? ", " : "") + text(a.values[i]);
        if (i > 0 && ImGui::CalcTextSize((line + next).c_str()).x > width) {
            line += tail;
            break;
        }
        line += next;
    }
    ImGui::TextDisabled("%s]", line.c_str());
    if (!ImGui::BeginItemTooltip()) return;
    std::string all;
    for (std::size_t i = 0; i < std::min<std::size_t>(a.values.size(), 100); ++i)
        all += (i ? ", " : "") + text(a.values[i]);
    if (a.values.size() > 100) all += ", …";
    ImGui::PushTextWrapPos(400);
    ImGui::TextUnformatted(all.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// Two fields around the name: [0] ≤ t ≤ [1]
void App::drawParameterRange(Row& r) {
    const std::string name = r.analysis.parameter; // editing may replace the analysis
    for (int i = 0; i < 2; ++i) {
        ImGui::PushID(i);
        if (i) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("≤ %s ≤", name.c_str());
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(80);
        ImGui::InputTextWithHint("##range", defaultBound(name, i, settings_.degrees), &r.input.bounds[i],
                                 ImGuiInputTextFlags_AutoSelectAll |
                                     ImGuiInputTextFlags_NoUndoRedo);
        rowFieldActive_ |= ImGui::IsItemActive();
        if (ImGui::IsItemEdited()) changed_ = true;
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------- sliders

bool App::animating() const {
    if (holding_) return true;
    if (dragGrowth_ != (drag_ == Drag::Point ? 1.f : 0.f)) return true;
    return std::any_of(rows_.begin(), rows_.end(), [](const Row& r) { return r.slider.playing; });
}

void App::playSliders(double seconds) {
    for (Row& r : rows_) {
        Slider& s = r.slider;
        if (!s.playing) continue;
        if (!r.analysis.slider) {
            s.playing = false;
            continue;
        }
        s.position += s.direction * (s.max - s.min) / kPlaySeconds * seconds;
        if (s.position >= s.max) s.direction = -1;
        if (s.position <= s.min) s.direction = 1;
        s.position = std::clamp(s.position, s.min, s.max);
        const std::string before = r.input.text;
        setSlider(r, s.position, automaticStep(s));
        if (r.input.text != before) history_.amend(r.id, before, r.input.text);
    }
}

void App::setSlider(Row& r, double value, double freeStep) {
    const Slider& s = r.slider;
    if (s.step > 0) {
        // Steps count from the lower bound.
        value = roundTo(s.min + roundTo(value - s.min, s.step), 1e-12 * s.step);
    } else {
        value = roundTo(value, freeStep);
    }
    if (s.custom) value = std::clamp(value, s.min, s.max);
    std::string text = r.analysis.name + " = " + formatNumber(value);
    if (text == r.input.text) return;
    r.input.text = std::move(text);
    changed_ = true;
}

void App::drawSlider(Row& r) {
    Slider& s = r.slider;
    double value = r.analysis.value;
    if (!s.custom) {
        // Until bounds are chosen, they grow to fit what's typed.
        if (value < s.min) s.text[0] = formatNumber(s.min = value);
        if (value > s.max) s.text[1] = formatNumber(s.max = value);
    }
    const float height = ImGui::GetFrameHeight();
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;

    // Play / pause
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("play", {height * 0.7f, height})) {
        s.playing = !s.playing;
        s.position = std::clamp(value, s.min, s.max);
    }
    ImGui::SetItemTooltip(s.playing ? "Pause" : "Play");
    const ImU32 color =
        ImGui::IsItemHovered() ? ImGui::GetColorU32(ImGuiCol_CheckMark) : blend(0.6f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x = pos.x + 3, y = pos.y + height / 2;
    if (s.playing) {
        dl->AddRectFilled({x, y - 6}, {x + 4, y + 6}, color);
        dl->AddRectFilled({x + 7, y - 6}, {x + 11, y + 6}, color);
    } else {
        dl->AddTriangleFilled({x, y - 7}, {x, y + 7}, {x + 12, y}, color);
    }

    // The bounds are buttons on either side; both open the slider's settings.
    int focusField = -1;
    const std::string low = shortNumber(s.min), high = shortNumber(s.max);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, ImGui::GetStyle().FramePadding.y));
    ImGui::SameLine(0, spacing);
    if (ImGui::Button((low + "###min").c_str())) focusField = 0;
    ImGui::SetItemTooltip("Change bounds and step");
    ImGui::SameLine(0, spacing);
    ImGui::PopStyleVar(2);
    const float right = ImGui::CalcTextSize(high.c_str()).x + 6 + spacing;
    ImGui::SetNextItemWidth(std::max(30.f, ImGui::GetContentRegionAvail().x - right));
    if (ImGui::SliderScalar("##slider", ImGuiDataType_Double, &value, &s.min, &s.max, "",
                            ImGuiSliderFlags_NoInput)) {
        s.playing = false;
        setSlider(r, value, automaticStep(s));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, ImGui::GetStyle().FramePadding.y));
    ImGui::SameLine(0, spacing);
    if (ImGui::Button((high + "###max").c_str())) focusField = 1;
    ImGui::SetItemTooltip("Change bounds and step");
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    if (focusField >= 0) ImGui::OpenPopup("bounds");
    drawSliderSettings(r, focusField);
}

void App::drawSliderSettings(Row& r, int focusField) {
    if (!beginMenu("bounds")) return;
    Slider& s = r.slider;
    static constexpr const char* kNames[] = {"Min", "Max", "Step"};
    bool edited = false;
    for (int i = 0; i < 3; ++i) {
        if (focusField == i) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(130);
        if (ImGui::InputTextWithHint(kNames[i], i == 2 ? "automatic" : "", &s.text[i],
                                     ImGuiInputTextFlags_AutoSelectAll |
                                         ImGuiInputTextFlags_EnterReturnsTrue))
            ImGui::CloseCurrentPopup();
        edited |= ImGui::IsItemEdited();
    }
    // Trying the text on a copy shows what's wrong without touching the slider.
    Slider typed = s;
    const char* error = typed.applyText();
    if (error) ImGui::TextColored(kErrorColor, "%s", error);
    else if (edited) s = typed;
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- style menu

void App::drawStyleMenu(const Row& r, Style& s) {
    if (!beginMenu("style")) return;
    for (std::size_t i = 0; i < preferences_.theme.colors.size(); ++i) {
        ImGui::PushID(int(i));
        if (i) ImGui::SameLine();
        const Color& c = preferences_.theme.colors[i];
        if (ImGui::ColorButton("##color", {c[0], c[1], c[2], 1}, ImGuiColorEditFlags_NoTooltip,
                               {26, 26}))
            s.swatch = int(i);
        ImGui::PopID();
    }
    const float width = 6 * 26 + 5 * ImGui::GetStyle().ItemSpacing.x;
    Color custom = baseColor(s);
    if (ImGui::ColorEdit3("Custom color", custom.data(), ImGuiColorEditFlags_NoInputs)) {
        s.color = custom;
        s.swatch = -1;
    }

    float percent = s.opacity * 100;
    ImGui::SetNextItemWidth(width);
    if (ImGui::SliderFloat("Opacity", &percent, 10, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
        s.opacity = percent / 100;
    ImGui::Separator();

    auto choice = [](const char* name, auto& current, auto value) {
        if (ImGui::RadioButton(name, current == value)) current = value;
    };
    ImGui::SetNextItemWidth(width);
    if (r.analysis.kind == Kind::Points) {
        ImGui::SliderFloat("Size", &s.pointSize, 4, 30, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
        choice("Filled", s.point, PointStyle::Filled);
        ImGui::SameLine();
        choice("Open", s.point, PointStyle::Open);
        ImGui::SameLine();
        choice("Cross", s.point, PointStyle::Cross);
        ImGui::Checkbox("Label", &s.label);
        if (s.label) {
            ImGui::SetNextItemWidth(width);
            ImGui::InputTextWithHint("##label", "coordinates", &s.labelText);
        }
        ImGui::Checkbox("Connect with lines", &s.connect);
        if (s.connect) {
            ImGui::SetNextItemWidth(width);
            ImGui::SliderFloat("Width", &s.lineWidth, 1, 12, "%.1f px", ImGuiSliderFlags_AlwaysClamp);
        }
    } else {
        if (r.analysis.curve && !r.analysis.curve->regions.empty()) {
            float fill = s.fillOpacity * 100;
            if (ImGui::SliderFloat("Fill", &fill, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
                s.fillOpacity = fill / 100;
            ImGui::SetNextItemWidth(width);
        }
        ImGui::SliderFloat("Width", &s.lineWidth, 1, 12, "%.1f px", ImGuiSliderFlags_AlwaysClamp);
        choice("Solid", s.line, LineStyle::Solid);
        ImGui::SameLine();
        choice("Dashed", s.line, LineStyle::Dashed);
        ImGui::SameLine();
        choice("Dotted", s.line, LineStyle::Dotted);
    }
    ImGui::EndPopup();
}

} // namespace desmic
