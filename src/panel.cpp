#include "app.h"

#include <imgui_internal.h> // to change text while it's being edited
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <type_traits>
#include <utility>

namespace desmic {
namespace {

constexpr ImVec4 kErrorColor{0.82f, 0.25f, 0.2f, 1};
constexpr int kNoField = 3; // opens a slider's settings without going to one of the three fields
constexpr float kPlaySpeeds[] = {0.1f, 0.25f, 0.5f, 0.75f, 1, 1.5f, 2, 3, 5, 10};

} // namespace

double automaticStep(const Slider& s) {
    return std::pow(10, std::floor(std::log10(s.max - s.min)) - 2);
}

std::string shortNumber(double v, int digits) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*g", digits, v);
    return buffer;
}

void tooltip(const char* text) {
    const InterfaceFont font;
    ImGui::SetItemTooltip("%s", text);
}

bool beginMenu(const char* id) {
    if (!ImGui::BeginPopup(id)) return false;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    return true;
}

double roundTo(double value, double step) {
    const double rounded = std::round(value / step) * step;
    if (!std::isfinite(rounded)) return value;
    return std::strtod(shortNumber(rounded, 15).c_str(), nullptr);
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
    keepBlankLine();
    changed_ = true;
}

void App::keepBlankLine() {
    if (rows_.empty() || !rows_.back().isBlank()) addRow(rows_.size());
}

void App::dropBlankLine() {
    if (writtenRows() == rows_.size()) return;
    // The next line gets the color that this one didn't use.
    const std::size_t count = preferences_.theme.colors.size();
    if (nextColor_ > 0 && rows_.back().style.swatch == int((nextColor_ - 1) % count)) --nextColor_;
    plotter_.remove(rows_.back().id);
    rows_.pop_back();
    changed_ = true;
}

std::vector<Input> App::inputs() const {
    std::vector<Input> lines;
    for (const Row& r : rows_) lines.push_back(r.input);
    return lines;
}

void App::analyzeRows() {
    changed_ = false;
    auto results = analyze(inputs(), settings_.degrees, preferences_.simplify);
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
    sliderInUse_ = -1;
    playSliders(std::min(ImGui::GetIO().DeltaTime, 0.05f));
    drawPanel();
    if (changed_) analyzeRows();
    drawGraph();
    drawFileWindows();
    recordHistory();
    prepareAhead();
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

History::State App::currentState() const {
    History::State now;
    for (std::size_t i = 0; i < writtenRows(); ++i) now.rows.push_back({rows_[i].id, rows_[i]});
    now.view = view_;
    return now;
}

// A view from the history, for the window and kinds of axes that there are now.
View App::inCurrentAxes(const View& view) {
    const View before = view_;
    view_ = view;
    view_.width = before.width;
    view_.height = before.height;
    // Whether an axis is logarithmic is a setting, and those aren't part of undo.
    if (view_.logX != before.logX) convertAxis(true, before.logX);
    if (view_.logY != before.logY) convertAxis(false, before.logY);
    return std::exchange(view_, before);
}

void App::restoreView(const View& view) {
    view_ = inCurrentAxes(view);
    history_.amendView(view_);
}

void App::restore(const History::State& state) {
    drag_ = Drag::None;
    // If only the view changes, typing can go on where it was.
    const bool sameList = sameRows(state.rows, currentState().rows);
    restoreView(state.view);
    if (sameList) return;
    const bool typing = rowFieldActive_;
    bool added = false, removed = false;
    int focus = -1;
    std::vector<Row> rows;
    for (const History::Entry& e : state.rows) {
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
    const std::size_t written = writtenRows();
    int blank = -1; // id for the blank line at the end
    for (std::size_t i = 0; i < written; ++i) {
        if (std::any_of(rows.begin(), rows.end(),
                        [&](const Row& r) { return r.id == rows_[i].id; }))
            continue;
        plotter_.remove(rows_[i].id);
        removed = true;
        // Without its text, the last line is the blank one again, and the caret stays there.
        if (i + 1 == written) blank = int(i);
        if (focus < 0) focus = i + 1 == written ? int(rows.size()) : std::max(0, int(i) - 1);
    }
    if (blank >= 0) {
        Row line;
        line.id = rows_[std::size_t(blank)].id;
        line.style.swatch = std::max(0, rows_[std::size_t(blank)].style.swatch);
        rows.push_back(std::move(line));
        dropBlankLine();
    } else if (written < rows_.size()) {
        const bool taken = std::any_of(rows.begin(), rows.end(),
                                       [&](const Row& r) { return r.id == rows_.back().id; });
        if (!taken) rows.push_back(std::move(rows_.back()));
    }
    rows_ = std::move(rows);
    keepBlankLine();
    if (added || removed || typing) focus_ = std::min(focus, int(rows_.size()) - 1);
    // An active field works on its own copy of the text.
    if (ImGuiInputTextState* text = ImGui::GetInputTextState(ImGui::GetActiveID()))
        text->ReloadUserBufAndMoveToEnd();
    analyzeRows();
}

// Called at the end of every frame, so it catches changes from anywhere.
void App::recordHistory() {
    History::State now = currentState();
    if (std::exchange(newHistory_, false)) return history_.reset(std::move(now));

    // It isn't a step yet while it may still become a click.
    if (drag_ == Drag::Pan && isClick()) now.view = history_.present().view;

    // A drag or pinch is one step, and so is typing in one field or scrolling without a
    // longer pause.
    bool held = !fingers_.empty(), mouse = held_;
    for (int button = 0; button < 3; ++button) {
        if (ImGui::IsMouseClicked(button)) ++gesture_;
        held |= ImGui::IsMouseDown(button);
        mouse |= ImGui::IsMouseReleased(button);
    }
    mouse |= held;
    const ImGuiID field = ImGui::GetActiveID();
    if (!mouse && (field != lastField_ || ImGui::GetTime() - lastEdit_ > 1)) ++gesture_;
    lastField_ = field;
    if (history_.record(std::move(now), gesture_)) lastEdit_ = ImGui::GetTime();
    if (std::exchange(held_, held) && !held) ++gesture_; // what follows is something else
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

    const Item item = drawAddMenu();
    ImGui::SameLine();
    drawFileMenu();
    RowChanges changes;
    const int focusNow = std::exchange(focus_, -1);
    rowFieldActive_ = false;
    holding_ = false;
    ImGui::PushFont(nullptr, preferences_.expressionSize);
    for (int i = 0; i < int(rows_.size()); ++i) {
        const bool before = std::exchange(rowFieldActive_, false);
        ImGui::PushID(rows_[i].id);
        drawRow(i, focusNow == i, changes);
        ImGui::PopID();
        if (rowFieldActive_) selected_ = rows_[i].id;
        rowFieldActive_ |= before;
    }
    ImGui::PopFont();
    scrollByTouch();
    ImGui::End();

    // Applied after the loop, so indices stay valid inside it.
    if (item != Item::None) {
        addItem(item);
    } else if (changes.removeAt >= 0) {
        removeRow(std::size_t(changes.removeAt));
    } else if (changes.insertAt >= 0) {
        if (changes.insertText.empty()) focus_ = changes.insertAt;
        // Below the last line that's written, there's already one.
        if (!changes.insertText.empty() || changes.insertAt != int(writtenRows()))
            addRow(std::size_t(changes.insertAt), changes.insertText);
    } else if (changes.cleared >= 0 && changes.cleared + 1 == int(writtenRows())) {
        dropBlankLine(); // this one takes its place
    } else if (changes.moveFrom >= 0 && changes.moveFrom != changes.moveTo) {
        const auto from = rows_.begin() + changes.moveFrom, to = rows_.begin() + changes.moveTo;
        if (from < to) std::rotate(from, from + 1, to + 1);
        else std::rotate(to, from, from + 1);
        changed_ = true;
    }
    keepBlankLine();
}

App::Item App::drawAddMenu() {
    const float size = ImGui::GetFrameHeight();
    if (ImGui::Button("+", {size, size})) ImGui::OpenPopup("add");
    ImGui::SetItemTooltip("Add an expression, note or table");
    ImGui::SetNextWindowPos({ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4});
    Item item = Item::None;
    if (!beginMenu("add")) return item;
    if (ImGui::MenuItem("Expression")) item = Item::Expression;
    if (ImGui::MenuItem("Note", "\"")) item = Item::Note;
    if (ImGui::MenuItem("Table")) item = Item::Table;
    ImGui::EndPopup();
    return item;
}

// Below the selected row, or in a blank line that's already there.
void App::addItem(Item item) {
    std::size_t at = rows_.size() - 1;
    for (std::size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].id == selected_) at = rows_[i].isBlank() ? i : i + 1;
    if (!rows_[at].isBlank()) addRow(at);
    if (item == Item::Table) return makeTable(rows_[at]);
    if (item == Item::Note) rows_[at].input.text = "\"";
    focus_ = int(at);
    changed_ = true;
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
    if (r.isBlank()) {
        ImGui::Dummy({height, height});
    } else {
        if (ImGui::Button("x", {height, height})) changes.removeAt = i;
        tooltip("Delete");
    }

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
        if (r.input.text.empty()) changes.cleared = i;
    }
    if (enter) changes.insertAt = i + 1;
    if (takeFocus) ImGui::SetScrollHereY();
    if (ImGui::IsItemFocused() && !enter && !formulaUsedKey_) {
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && i > 0) focus_ = i - 1;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && i + 1 < int(rows_.size())) focus_ = i + 1;
        if (wasEmpty && ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && rows_.size() > 1) {
            // The blank line at the end stays, unless there's another one above it.
            if (i + 1 < int(rows_.size()) || rows_[i - 1].isBlank()) changes.removeAt = i;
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

    if (i + 1 == int(rows_.size())) { // the blank line, which stays at the end
        ImGui::Dummy({height, height});
        return acceptDroppedRow(i, changes);
    }
    if (ImGui::InvisibleButton("handle", {height, height}) && drawable) r.visible = !r.visible;
    const bool hovered = ImGui::IsItemHovered();
    if (drawable) {
        ImGui::OpenPopupOnItemClick("style", ImGuiPopupFlags_MouseButtonRight);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseSource != ImGuiMouseSource_TouchScreen) {
            tooltip(r.visible ? "Click to hide\nRight-click for color and style\nDrag to reorder"
                              : "Click to show\nRight-click for color and style\nDrag to reorder");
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
        changes.moveTo = std::min(i, int(rows_.size()) - 2); // above the blank line
    }
    ImGui::EndDragDropTarget();
}

void App::drawRowDetails(int i, RowChanges& changes) {
    Row& r = rows_[i];
    const Analysis& a = r.analysis;
    if (!a.error.empty()) {
        const InterfaceFont font;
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
    if (a.hasDerivative) drawDerivativeButton(i, changes);
}

void App::drawDerivativeButton(int i, RowChanges& changes) {
    const InterfaceFont font;
    const bool pressed = ImGui::Button("Write out derivative");
    ImGui::SetItemTooltip("Add a copy with the derivative's formula");
    if (!pressed) return;
    Written copy = writeDerivatives(inputs(), std::size_t(i), settings_.degrees);
    if (copy.text.empty()) {
        message_ = copy.error;
        return;
    }
    changes.insertAt = i + 1;
    changes.insertText = std::move(copy.text);
}

void App::drawValues(const Analysis& a) {
    auto text = [](double v) { return std::isnan(v) ? "undefined" : shortNumber(v, 10); };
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
    const std::string between = "≤ " + name + " ≤";
    const float space = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(between.c_str()).x -
                        2 * ImGui::GetStyle().ItemSpacing.x;
    const float width = std::min(80 * ImGui::GetFontSize() / kInterfaceSize, space / 2);
    for (int i = 0; i < 2; ++i) {
        ImGui::PushID(i);
        if (i) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(between.c_str());
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(width);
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
        s.advance(seconds);
        const std::string before = r.input.text;
        setSlider(r, s.position, automaticStep(s));
        if (r.input.text != before) history_.amend(r.id, before, r.input.text);
    }
}

double App::sliderValue(const Row& r, double value, double freeStep) const {
    const Slider& s = r.slider;
    if (s.step > 0) {
        // Steps count from the lower bound.
        value = roundTo(s.min + roundTo(value - s.min, s.step), 1e-12 * s.step);
    } else {
        value = roundTo(value, freeStep);
    }
    if (s.custom) value = s.passesMax() ? std::max(value, s.min) : std::clamp(value, s.min, s.max);
    return value;
}

std::string App::sliderText(const Row& r, double value, double freeStep) const {
    return r.analysis.name + " = " + formatNumber(sliderValue(r, value, freeStep));
}

void App::setSlider(Row& r, double value, double freeStep) {
    std::string text = sliderText(r, value, freeStep);
    if (text == r.input.text) return;
    r.input.text = std::move(text);
    changed_ = true;
}

void App::drawSlider(Row& r) {
    Slider& s = r.slider;
    double value = r.analysis.value;
    if (!s.custom) {
        // Until bounds are chosen, they grow to fit what's typed. Not to follow an endless
        // slider, which would get faster and faster.
        if (value < s.min) s.text[0] = formatNumber(s.min = value);
        if (value > s.max && s.playback != Playback::Endless)
            s.text[1] = formatNumber(s.max = value);
    }
    const float height = ImGui::GetFrameHeight();
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;

    // Play / pause
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("play", {height * 0.7f, height})) {
        // A step may end before the maximum.
        if (s.playing) s.playing = false;
        else s.play(value, value >= sliderValue(r, s.max, automaticStep(s)));
    }
    int focusField = ImGui::IsItemClicked(ImGuiMouseButton_Right) ? kNoField : -1;
    tooltip(s.playing ? "Pause\nRight-click for mode and speed"
                      : "Play\nRight-click for mode and speed");
    const ImU32 color =
        ImGui::IsItemHovered() ? ImGui::GetColorU32(ImGuiCol_CheckMark) : blend(0.6f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x = pos.x + 3, y = pos.y + height / 2;
    const float unit = ImGui::GetFontSize() / kInterfaceSize;
    if (s.playing) {
        dl->AddRectFilled({x, y - 6 * unit}, {x + 4 * unit, y + 6 * unit}, color);
        dl->AddRectFilled({x + 7 * unit, y - 6 * unit}, {x + 11 * unit, y + 6 * unit}, color);
    } else {
        dl->AddTriangleFilled({x, y - 7 * unit}, {x, y + 7 * unit}, {x + 12 * unit, y}, color);
    }

    // The bounds are buttons on either side; both open the slider's settings.
    const std::string low = shortNumber(s.min, 4), high = shortNumber(s.max, 4);
    auto boundButton = [&](const std::string& name, int field) {
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, ImGui::GetStyle().FramePadding.y));
        ImGui::SameLine(0, spacing);
        if (ImGui::Button(name.c_str())) focusField = field;
        tooltip("Change bounds, step, mode and speed");
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    };
    boundButton(low + "###min", 0);
    ImGui::SameLine(0, spacing);
    const float right = ImGui::CalcTextSize(high.c_str()).x + 6 + spacing;
    ImGui::SetNextItemWidth(std::max(30.f, ImGui::GetContentRegionAvail().x - right));
    if (ImGui::SliderScalar("##slider", ImGuiDataType_Double, &value, &s.min, &s.max, "",
                            ImGuiSliderFlags_NoInput)) {
        s.playing = false;
        setSlider(r, value, automaticStep(s));
    }
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) sliderInUse_ = r.id;
    boundButton(high + "###max", 1);

    if (focusField >= 0) ImGui::OpenPopup("bounds");
    drawSliderSettings(r, focusField);
}

void App::drawSliderSettings(Row& r, int focusField) {
    const InterfaceFont font;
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

    ImGui::Separator();
    static constexpr const char* kModes[] = {"Back and forth", "Repeat", "Once", "Endless"};
    static constexpr const char* kModeTips[] = {
        "Turn around at either end", "Start over from the minimum", "Stop at the maximum",
        "Go on beyond the maximum"};
    for (int i = 0; i < 4; ++i) {
        if (i % 2) ImGui::SameLine(155);
        if (ImGui::RadioButton(kModes[i], s.playback == Playback(i))) s.playback = Playback(i);
        ImGui::SetItemTooltip("%s", kModeTips[i]);
    }
    // One from a file may lie between these; it's kept until the slider is moved.
    const auto nearest = std::min_element(
        std::begin(kPlaySpeeds), std::end(kPlaySpeeds),
        [&](float a, float b) { return std::fabs(a - s.speed) < std::fabs(b - s.speed); });
    int speed = int(nearest - std::begin(kPlaySpeeds));
    ImGui::SetNextItemWidth(130);
    if (ImGui::SliderInt("Speed", &speed, 0, int(std::size(kPlaySpeeds)) - 1,
                         (shortNumber(s.speed, 4) + "x").c_str(), ImGuiSliderFlags_NoInput))
        s.speed = kPlaySpeeds[speed];
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- style menu

void App::drawStyleMenu(const Row& r, Style& s) {
    const InterfaceFont font;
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

    auto slider = [&](const char* name, float& value, float min, float max, const char* format) {
        ImGui::SetNextItemWidth(width);
        return ImGui::SliderFloat(name, &value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    };
    auto percentage = [&](const char* name, float& value, float min) {
        float percent = value * 100;
        if (slider(name, percent, min, 100, "%.0f%%")) value = percent / 100;
    };
    auto choice = [](auto& current, std::initializer_list<const char*> names) {
        for (int i = 0; const char* name : names) {
            if (i) ImGui::SameLine();
            const auto value = std::decay_t<decltype(current)>(i++);
            if (ImGui::RadioButton(name, current == value)) current = value;
        }
    };
    percentage("Opacity", s.opacity, 10);
    ImGui::Separator();

    if (r.analysis.kind == Kind::Points) {
        slider("Size", s.pointSize, 4, 30, "%.0f px");
        choice(s.point, {"Filled", "Open", "Cross"});
        ImGui::Checkbox("Label", &s.label);
        if (s.label) {
            ImGui::SetNextItemWidth(width);
            ImGui::InputTextWithHint("##label", "coordinates", &s.labelText);
        }
        ImGui::Checkbox("Connect with lines", &s.connect);
        if (s.connect) slider("Width", s.lineWidth, 1, 12, "%.1f px");
    } else {
        if (r.analysis.curve && !r.analysis.curve->regions.empty())
            percentage("Fill", s.fillOpacity, 0);
        slider("Width", s.lineWidth, 1, 12, "%.1f px");
        choice(s.line, {"Solid", "Dashed", "Dotted"});
    }
    ImGui::EndPopup();
}

} // namespace desmic
