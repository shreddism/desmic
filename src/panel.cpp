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

#include "folders.h"
#include "parser.h"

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
    std::snprintf(buffer, sizeof buffer, "%.*g", digits, v + 0.0); // which makes -0 a 0
    return buffer;
}

std::string valueText(const Analysis& a, std::size_t i, int digits) {
    const double value = a.isList ? a.values[i] : a.isComplex ? a.values[0] : a.value;
    if (!a.isComplex) return std::isnan(value) ? "undefined" : shortNumber(value, digits);
    double re = value, im = a.imaginary[i];
    if (std::isnan(re) || std::isnan(im)) return "undefined";
    // e^(i pi) has a tiny imaginary part, as pi is rounded.
    if (std::fabs(im) < 1e-14 * std::fabs(re)) im = 0;
    if (std::fabs(re) < 1e-14 * std::fabs(im)) re = 0;
    if (im == 0) return shortNumber(re, digits);
    const std::string size = shortNumber(std::fabs(im), digits), unit = (size == "1" ? "" : size) + "i";
    if (re == 0) return (im < 0 ? "-" : "") + unit;
    return shortNumber(re, digits) + (im < 0 ? " - " : " + ") + unit;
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

bool beginMenu(const char* id, ImVec2 at, bool isLeft) {
    // ImGui only keeps menus in the window if they open at the mouse. Until it knows the size of a new
    // one, that's hidden.
    char name[20];
    std::snprintf(name, sizeof name, "##Popup_%08x", ImGui::GetID(id)); // as in BeginPopup
    if (ImGuiWindow* menu = ImGui::FindWindowByName(name)) {
        const ImVec2 size = ImGui::CalcWindowNextAutoFitSize(menu);
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        const ImVec2 margin = ImGui::GetStyle().DisplaySafeAreaPadding;
        if (isLeft) at.x -= size.x;
        at.x = std::max(vp->Pos.x + margin.x, std::min(at.x, vp->Pos.x + vp->Size.x - margin.x - size.x));
        at.y = std::max(vp->Pos.y + margin.y, std::min(at.y, vp->Pos.y + vp->Size.y - margin.y - size.y));
    }
    ImGui::SetNextWindowPos(at);
    return beginMenu(id);
}

ImVec2 belowItem() { return {ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4}; }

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
    const std::size_t end = endOf(rows_, index); // a folder goes with what's in it
    for (std::size_t i = index; i < end; ++i) plotter_.forget(rows_[i].id);
    rows_.erase(rows_.begin() + std::ptrdiff_t(index), rows_.begin() + std::ptrdiff_t(end));
    keepBlankLine();
    changed_ = true;
}

void App::keepBlankLine() {
    if (!endsBlank()) addRow(rows_.size());
}

void App::refreshFolders() {
    tidyFolders(rows_);
    const Row* folder = nullptr;
    for (Row& r : rows_) {
        if (r.input.isFolder) folder = &r;
        const bool inside = folder && r.inFolder;
        r.shown = r.visible && (!inside || folder->visible);
        r.listed = !inside || !folder->collapsed;
    }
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
    const auto& results = analyzer_.analyze(inputs(), settings_.degrees, preferences_.simplify, settings_.seed,
                                            settings_.complex, settings_.space);
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        Row& r = rows_[i];
        if (r.analysis.version == results[i].version) continue;
        const auto before = std::move(r.analysis.curve);
        r.analysis = results[i];
        // Curves that didn't change are kept as they are and needn't be replotted.
        if (before && r.analysis.curve && *before == *r.analysis.curve) r.analysis.curve = before;
    }
    labels_.clear();
    namedColors_.clear();
    for (const Row& r : rows_)
        if (r.analysis.kind == Kind::Color && !r.analysis.name.empty())
            namedColors_.emplace_back(r.analysis.name, r.analysis.colors);
}

Analysis App::alsoAnalyzed(const std::string& text) const {
    if (!changed_) return analyzer_.also(text);
    return analyzeAlso(inputs(), text, settings_.degrees, settings_.seed, settings_.complex, settings_.space);
}

void App::frame() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseWheel != 0) usingMouse_ = true;
    if (io.InputQueueCharacters.Size > 0) usingMouse_ = false;
    if (std::exchange(switching_, false)) {
        if (!dialogOpen_) switchMode(), bringLine(); // the dialog is about the present graph
        brought_.reset();
    }
    updateFiles();
    handleUndoKeys();
    sliderInUse_ = -1;
    playSliders(std::min(ImGui::GetIO().DeltaTime, 0.05f));
    repeatActions();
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
    if (io.KeyMods == ImGuiMod_Ctrl && z && history_.canUndo()) undo(false);
    else if (((io.KeyMods == ImGuiMod_Ctrl && y) || (shift && z)) && history_.canRedo())
        undo(true);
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

    if (pressed) undo(redo);
}

void App::undo(bool redo) {
    restore(redo ? history_.redo() : history_.undo());
}

History::State App::currentState() const {
    History::State now;
    for (std::size_t i = 0; i < writtenRows(); ++i) now.rows.push_back({rows_[i].id, rows_[i]});
    now.view = view_;
    now.space = space_;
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
    space_ = state.space;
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
        const bool collapsed = row.collapsed;
        static_cast<RowData&>(row) = e.data;
        row.id = e.id;
        row.collapsed = collapsed; // only how the list looks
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
        plotter_.forget(rows_[i].id);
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
    refreshFolders();
    analyzeRows();
}

// Called at the end of every frame, so it catches changes from anywhere.
void App::recordHistory() {
    History::State now = currentState();
    if (std::exchange(newHistory_, false)) return history_.reset(std::move(now));

    // It isn't a step yet while it may still become a click.
    if (mayBecomeClick()) {
        now.view = history_.present().view;
        now.space = history_.present().space;
    }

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
    refreshFolders();
    if (focusNow >= 0 && focusNow < int(rows_.size()) && !rows_[std::size_t(focusNow)].listed) {
        rows_[std::size_t(folderOf(rows_, std::size_t(focusNow)))].collapsed = false;
        refreshFolders();
    }
    rowFieldActive_ = false;
    holding_ = false;
    ImGui::PushFont(nullptr, preferences_.expressionSize);
    for (int i = 0; i < int(rows_.size()); ++i) {
        if (!rows_[i].listed) continue;
        const bool before = std::exchange(rowFieldActive_, false);
        ImGui::PushID(rows_[i].id);
        const float indent = rows_[i].inFolder ? ImGui::GetFontSize() : 0;
        if (indent > 0) ImGui::Indent(indent);
        if (rows_[i].input.isFolder) drawFolder(i, focusNow == i, changes);
        else drawRow(i, focusNow == i, changes);
        if (indent > 0) ImGui::Unindent(indent);
        ImGui::PopID();
        if (rowFieldActive_) selected_ = rows_[i].id;
        rowFieldActive_ |= before;
    }
    ImGui::PopFont();
    scrollByTouch();
    ImGui::End();

    // Applied after the loop, so indices stay valid inside it.
    if (item != Item::None) addItem(item);
    else applyChanges(changes);
    keepBlankLine();
    refreshFolders();
}

void App::applyChanges(const RowChanges& changes) {
    if (changes.removeAt >= 0) {
        removeRow(std::size_t(changes.removeAt));
    } else if (changes.duplicate >= 0) {
        duplicateRow(std::size_t(changes.duplicate));
    } else if (changes.ungroup >= 0) {
        rows_.erase(rows_.begin() + changes.ungroup); // the rest is tidied up
        changed_ = true;
    } else if (changes.insertAt >= 0) {
        const Row& above = rows_[std::size_t(changes.insertAt) - 1];
        const bool inFolder = above.inFolder || above.input.isFolder;
        if (changes.insertText.empty()) focus_ = changes.insertAt;
        // Below the last line that's written, there's already one.
        if (!changes.insertText.empty() || inFolder || changes.insertAt != int(writtenRows())) {
            addRow(std::size_t(changes.insertAt), changes.insertText);
            rows_[std::size_t(changes.insertAt)].inFolder = inFolder;
        }
    } else if (changes.cleared >= 0 && changes.cleared + 1 == int(writtenRows()) &&
               !rows_[std::size_t(changes.cleared)].inFolder) {
        dropBlankLine(); // this one takes its place
    } else if (changes.moveFrom >= 0) {
        moveRow(rows_, std::size_t(changes.moveFrom), std::size_t(changes.moveTo), writtenRows());
        changed_ = true;
    }
}

void App::duplicateRow(std::size_t index) {
    static_assert(std::is_base_of_v<RowData, Row>);
    const RowData copy = rows_[index];
    addRow(index + 1);
    RowData& data = rows_[index + 1];
    data = copy;
    // What it defines needs a name of its own.
    Input& input = data.input;
    if (input.columns.empty()) {
        const std::string text = isNote(input.text) || input.text.empty()
                                     ? ""
                                     : renamed(input.text, unusedName(input.text[input.text.find_first_not_of(' ')]));
        if (!text.empty()) input.text = text;
    }
    for (std::size_t i = 0; i < input.columns.size(); ++i) {
        const std::string name = columnName(copy.input.columns[i].header);
        if (name.empty()) continue; // calculated from others
        input.columns[i].header = unusedName(name[0]);
        for (std::size_t k = i + 1; k < input.columns.size(); ++k) {
            // Formulas in this table go on using its own columns.
            std::string& header = input.columns[k].header;
            if (!columnName(header).empty()) continue;
            for (std::size_t at = 0; (at = header.find(copy.input.columns[i].header, at)) != header.npos;) {
                header.replace(at, copy.input.columns[i].header.size(), input.columns[i].header);
                at += input.columns[i].header.size();
            }
        }
    }
    focus_ = input.columns.empty() ? int(index) + 1 : -1;
}

App::Item App::drawAddMenu() {
    const float size = ImGui::GetFrameHeight();
    if (ImGui::Button("+", {size, size})) ImGui::OpenPopup("add");
    ImGui::SetItemTooltip("Add an expression, note, table or folder");
    Item item = Item::None;
    if (!beginMenu("add", belowItem())) return item;
    if (ImGui::MenuItem("Expression")) item = Item::Expression;
    if (ImGui::MenuItem("Note", "\"")) item = Item::Note;
    if (ImGui::MenuItem("Table")) item = Item::Table;
    if (ImGui::MenuItem("Folder")) item = Item::Folder;
    ImGui::EndPopup();
    return item;
}

// Below the selected row, or in a blank line that's already there.
void App::addItem(Item item) {
    std::size_t at = rows_.size() - 1;
    bool inFolder = false;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id != selected_) continue;
        const int folder = folderOf(rows_, i);
        // Folders can't be in others, so a new one goes below.
        if (item == Item::Folder && folder >= 0) at = endOf(rows_, std::size_t(folder));
        else if (item == Item::Folder && rows_[i].input.isFolder) at = endOf(rows_, i);
        else at = rows_[i].isBlank() ? i : i + 1;
        inFolder = item != Item::Folder && (folder >= 0 || rows_[i].input.isFolder);
    }
    if (!rows_[at].isBlank() || rows_[at].inFolder != inFolder) addRow(at);
    rows_[at].inFolder = inFolder;
    rows_[at].input.isFolder = item == Item::Folder;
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
        int &pending, &position;
        int id;
    } caret{caretToEnd_, caretAt_, r.id};
    const bool enter = formulaInput(
        "##text", &r.input.text,
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways |
            ImGuiInputTextFlags_NoUndoRedo,
        [](ImGuiInputTextCallbackData* data) {
            auto& c = *static_cast<Caret*>(data->UserData);
            if (c.pending == c.id) {
                data->CursorPos = c.position < 0 ? data->BufTextLen : std::min(c.position, data->BufTextLen);
                data->ClearSelection();
                c.pending = c.position = -1;
            }
            return 0;
        },
        &caret);
    if (ImGui::IsItemActive()) {
        rowFieldActive_ = true;
        typed_ = {r.id, ImGui::GetItemID()};
    }
    if (ImGui::IsItemEdited()) {
        changed_ = true;
        r.slider.playing = r.repeating = false;
        if (r.input.text.empty()) changes.cleared = i;
    }
    if (enter) changes.insertAt = i + 1;
    if (takeFocus) ImGui::SetScrollHereY();
    if (ImGui::IsItemFocused() && !enter && !formulaUsedKey_) {
        moveFocus(i);
        if (wasEmpty && ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && rows_.size() > 1) {
            // The blank line at the end stays, unless there's another one above it.
            const bool isLast = i + 1 == int(rows_.size());
            if (!isLast || (rows_[i - 1].isBlank() && !rows_[i - 1].inFolder)) changes.removeAt = i;
            focus_ = std::max(0, i - 1);
            while (focus_ > 0 && !rows_[std::size_t(focus_)].listed) --focus_;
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
    openMenuOnItem("style", !drawable ? "Right-click to duplicate\nDrag to reorder"
                            : r.visible ? "Click to hide\nRight-click for color and style\nDrag to reorder"
                                        : "Click to show\nRight-click for color and style\nDrag to reorder");
    dragRow(i, isTable ? "Table" : r.input.text.empty() ? "(empty)" : r.input.text.c_str(), changes);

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
    if (drawable) return drawStyleMenu(r, r.style, &changes);
    const InterfaceFont font;
    if (!beginMenu("style")) return;
    if (ImGui::MenuItem("Duplicate")) changes.duplicate = i;
    ImGui::EndPopup();
}

// Right-clicking the last item opens it, and so does holding a finger there.
void App::openMenuOnItem(const char* id, const char* tip) {
    ImGui::OpenPopupOnItemClick(id, ImGuiPopupFlags_MouseButtonRight);
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseSource != ImGuiMouseSource_TouchScreen) {
        tooltip(tip);
    } else if (ImGui::IsItemActive() && !ImGui::IsMouseDragging(0)) {
        holding_ = true; // also gives the menu the extra frame it needs to appear
        if (io.MouseDownDuration[0] > 0.5f) {
            ImGui::ClearActiveID(); // so that letting go doesn't count as a click
            ImGui::OpenPopup(id);
        }
    }
}

// Makes the last item what the row is dragged by.
void App::dragRow(int i, const char* text, RowChanges& changes) {
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("row", &i, sizeof i);
        ImGui::TextUnformatted(text);
        ImGui::EndDragDropSource();
    }
    acceptDroppedRow(i, changes);
}

void App::moveFocus(int i) {
    const int count = int(rows_.size());
    int to = i;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
        do --to; while (to >= 0 && !rows_[std::size_t(to)].listed);
    else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
        do ++to; while (to < count && !rows_[std::size_t(to)].listed);
    if (to != i && to >= 0 && to < count) focus_ = to;
}

// ---------------------------------------------------------------- folders

void App::drawFolder(int i, bool takeFocus, RowChanges& changes) {
    Row& r = rows_[i];
    const float height = ImGui::GetFrameHeight(), unit = ImGui::GetFontSize() / kInterfaceSize;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 center{pos.x + height / 2, pos.y + height / 2};
    if (ImGui::InvisibleButton("handle", {height, height})) r.visible = !r.visible;
    const ImU32 color = blend(ImGui::IsItemHovered() ? 0.75f : 0.5f);
    openMenuOnItem("folder", r.visible ? "Click to hide everything in it\nRight-click for more\nDrag to reorder"
                                       : "Click to show it again\nRight-click for more\nDrag to reorder");
    dragRow(i, r.input.text.empty() ? "Folder" : r.input.text.c_str(), changes);
    const float x0 = center.x - 9 * unit, x1 = center.x + 9 * unit;
    const float y0 = center.y - 4.5f * unit, y1 = center.y + 7 * unit;
    const ImVec2 tab{x0, y0 - 3 * unit}, tabEnd{x0 + 8 * unit, y0 + 2 * unit};
    if (r.visible) {
        dl->AddRectFilled(tab, tabEnd, color, 1.5f * unit);
        dl->AddRectFilled({x0, y0}, {x1, y1}, color, 1.5f * unit);
    } else {
        const ImVec2 outline[] = {{x0, y1}, tab, {tabEnd.x, tab.y}, {tabEnd.x, y0}, {x1, y0}, {x1, y1}};
        dl->AddPolyline(outline, 6, color, ImDrawFlags_Closed, 1.5f);
    }
    {
        const InterfaceFont font;
        if (beginMenu("folder")) {
            if (ImGui::MenuItem("Ungroup")) changes.ungroup = i;
            if (ImGui::MenuItem("Delete with everything in it")) changes.removeAt = i;
            ImGui::EndPopup();
        }
    }

    ImGui::SameLine();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("collapse", {height * 0.7f, height})) {
        r.collapsed = !r.collapsed;
        ImGui::ClearActiveID();
    }
    const ImU32 arrow = blend(ImGui::IsItemHovered() ? 0.9f : 0.6f);
    tooltip(r.collapsed ? "Expand" : "Collapse");
    const float x = at.x + height * 0.35f, y = at.y + height / 2, a = 5 * unit;
    if (r.collapsed) dl->AddTriangleFilled({x - a * 0.7f, y - a}, {x - a * 0.7f, y + a}, {x + a * 0.8f, y}, arrow);
    else dl->AddTriangleFilled({x - a, y - a * 0.7f}, {x + a, y - a * 0.7f}, {x, y + a * 0.8f}, arrow);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(-(height + ImGui::GetStyle().ItemSpacing.x));
    if (takeFocus) {
        ImGui::SetKeyboardFocusHere();
        caretToEnd_ = r.id;
        ImGui::SetScrollHereY();
    }
    struct Caret {
        int& pending;
        int id;
    } caret{caretToEnd_, r.id};
    const bool enter = ImGui::InputTextWithHint(
        "##title", "Folder", &r.input.text,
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
    if (ImGui::IsItemEdited()) changed_ = true;
    if (ImGui::IsItemFocused() && !enter) moveFocus(i);
    if (enter) changes.insertAt = i + 1;
    acceptDroppedRow(i, changes);
    ImGui::SameLine();
    if (ImGui::Button("x", {height, height})) changes.removeAt = i;
    tooltip("Delete with everything in it");
    ImGui::Spacing();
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
        const InterfaceFont font;
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColor);
        ImGui::TextWrapped("%s", a.error.c_str());
        ImGui::PopStyleColor();
        if (a.needsComplex) {
            if (ImGui::Button("Turn on complex mode")) settings_.complex = changed_ = true;
            tooltip("Makes i the imaginary unit. It's also in the settings.");
        }
        if (a.needsSpace) {
            if (ImGui::Button("Graph in 3D mode")) switching_ = true, brought_ = r;
            tooltip("Adds this line to your 3D graph. The way back is in the settings.");
        }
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
    } else if (a.kind == Kind::Value || (a.kind == Kind::Variable && !a.slider) || a.isAngle) {
        drawValues(a);
    } else if (a.isComplex) {
        // Like 1 + 2i, which there's nothing to add to
        if (a.isList || !a.points[0].x.isLiteral() || !a.points[0].y.isLiteral()) drawValues(a);
    } else if (a.kind == Kind::Regression) {
        for (const auto& [name, value] : a.fitted)
            formulaText(name + " = " + shortNumber(value, 10));
        if (std::isfinite(a.rSquared)) ImGui::TextDisabled("R² = %.6g", a.rSquared);
    } else if (a.slider) {
        drawSlider(r);
    } else if (a.kind == Kind::Points && a.points.size() == 1 && r.input.columns.empty()) {
        const Coordinate &x = a.points[0].x, &y = a.points[0].y;
        const Coordinate& z = a.points[0].z;
        const bool isSpatial = a.points[0].isSpatial;
        if (!std::isfinite(x.value) || !std::isfinite(y.value) || !std::isfinite(z.value))
            ImGui::TextDisabled("undefined");
        else if (isSpatial && (!x.isLiteral() || !y.isLiteral() || !z.isLiteral()))
            ImGui::TextDisabled("= (%s, %s, %s)", shortNumber(x.value, 10).c_str(), shortNumber(y.value, 10).c_str(),
                                shortNumber(z.value, 10).c_str());
        else if (!isSpatial && (!x.isLiteral() || !y.isLiteral()))
            ImGui::TextDisabled("= (%s, %s)", shortNumber(x.value, 10).c_str(), shortNumber(y.value, 10).c_str());
    }
    if (a.kind == Kind::Color) {
        const float size = ImGui::GetFontSize();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const std::size_t fit = std::size_t(std::max(1.f, ImGui::GetContentRegionAvail().x / (size * 1.3f)));
        for (std::size_t k = 0; k < std::min(a.colors.size(), fit); ++k) {
            const float x = at.x + float(k) * size * 1.3f;
            dl->AddRectFilled({x, at.y}, {x + size, at.y + size}, toColor(a.colors[k], 1), 3);
            dl->AddRect({x, at.y}, {x + size, at.y + size}, blend(0.25f), 3);
        }
        ImGui::Dummy({size, size});
    }
    for (const auto& [name, value] : a.summary)
        ImGui::TextDisabled("%s = %s", name.c_str(), std::isnan(value) ? "undefined" : shortNumber(value, 10).c_str());
    if (a.kind == Kind::Action) drawAction(r);
    if (a.hasBins) drawBinSettings(r);
    if (a.isRandom) {
        const InterfaceFont font;
        if (ImGui::Button("New random numbers")) {
            settings_.seed = std::max(1u, std::uint32_t(settings_.seed * 0x9E3779B1u + 1));
            changed_ = true;
        }
    }
    if (!a.parameter.empty()) drawParameterRange(r);
    if (!r.analysis.parameter2.empty()) drawParameterRange(r, true);
    if (a.hasDerivative) drawDerivativeButton(i, changes);
}

void App::drawAction(Row& r) {
    const InterfaceFont font;
    if (ImGui::Button("Run")) run(r.analysis, false);
    ImGui::SameLine();
    if (ImGui::Button(r.repeating ? "Stop" : "Repeat")) {
        r.repeating = !r.repeating;
        r.nextRun = ImGui::GetTime();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("every");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    double typed = r.interval;
    if (ImGui::InputDouble("ms", &typed, 0, 0, "%g", ImGuiInputTextFlags_AutoSelectAll) && typed >= 0)
        r.interval = std::min(typed, kLongestInterval);
    ImGui::SetItemTooltip("0 repeats it in every frame");
}

void App::drawBinSettings(Row& r) {
    const InterfaceFont font;
    changed_ |= ImGui::Checkbox("Left-aligned bins", &r.input.binsLeft);
    int height = int(r.input.barHeight);
    ImGui::SetNextItemWidth(170);
    if (ImGui::Combo("##height", &height, "Count\0Relative frequency\0Density\0")) {
        r.input.barHeight = BarHeight(height);
        changed_ = true;
    }
}

void App::run(const Analysis& action, bool repeats) {
    for (const auto& [name, value] : action.updates) {
        for (Row& r : rows_) {
            if (r.input.isFolder || !r.input.columns.empty() || definedName(r.input.text) != name) continue;
            std::string text = value;
            // A slider's bounds hold if they were chosen.
            if (r.analysis.slider && r.slider.custom) {
                const double v = std::strtod(value.c_str(), nullptr);
                if (value[0] != '(' && value[0] != '[' && value != "0/0")
                    text = formatNumber(std::clamp(v, r.slider.min, r.slider.max));
            }
            text = name + " = " + text;
            if (text == r.input.text) break;
            if (repeats) history_.amend(r.id, r.input.text, text);
            r.input.text = std::move(text);
            r.slider.playing = false;
            changed_ = true;
            break;
        }
    }
    // An active field works on its own copy of the text.
    if (ImGuiInputTextState* text = ImGui::GetInputTextState(ImGui::GetActiveID()); text && rowFieldActive_)
        text->ReloadUserBufAndMoveToEnd();
}

void App::repeatActions() {
    const double now = ImGui::GetTime();
    for (Row& r : rows_) {
        if (!r.repeating || now < r.nextRun) continue;
        if (changed_) analyzeRows(); // the ones before may have changed what this one does
        if (r.analysis.kind != Kind::Action) {
            r.repeating = false;
            continue;
        }
        r.nextRun = std::max(r.nextRun + r.interval / 1000, now);
        run(Analysis(r.analysis), true);
    }
}

double App::nextActionIn() const {
    double soonest = -1;
    for (const Row& r : rows_) {
        if (!r.repeating) continue;
        const double wait = std::max(0.0, r.nextRun - ImGui::GetTime());
        soonest = soonest < 0 ? wait : std::min(soonest, wait);
    }
    return soonest;
}

void App::drawDerivativeButton(int i, RowChanges& changes) {
    const InterfaceFont font;
    const bool pressed = ImGui::Button("Write out derivative");
    ImGui::SetItemTooltip("Add a copy with the derivative's formula");
    if (!pressed) return;
    Written copy = writeDerivatives(inputs(), std::size_t(i), settings_.degrees, settings_.complex, settings_.space);
    if (copy.text.empty()) {
        message_ = copy.error;
        return;
    }
    changes.insertAt = i + 1;
    changes.insertText = std::move(copy.text);
}

void App::drawValues(const Analysis& a) {
    auto text = [&](std::size_t i, int digits = 10) { return valueText(a, i, digits); };
    if (!a.isList) {
        const std::string value = text(0);
        ImGui::TextDisabled(value == "undefined" ? "%s" : "= %s", value.c_str());
        return;
    }
    // As many as fit on a line. All of them, or at least many, are in the tooltip.
    const std::string tail = ", … (" + std::to_string(a.values.size()) + ")";
    const float width = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(tail.c_str()).x;
    std::string line = "= [";
    for (std::size_t i = 0; i < a.values.size(); ++i) {
        const std::string next = (i ? ", " : "") + text(i, a.isComplex ? 4 : 10);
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
        all += (i ? ", " : "") + text(i);
    if (a.values.size() > 100) all += ", …";
    ImGui::PushTextWrapPos(400);
    ImGui::TextUnformatted(all.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// Two fields around the name: [0] ≤ t ≤ [1]
void App::drawParameterRange(Row& r, bool second) {
    // Editing may replace the analysis.
    const std::string name = second ? r.analysis.parameter2 : r.analysis.parameter;
    std::string* bounds = second ? r.input.bounds2.data() : r.input.bounds;
    ImGui::PushID(second);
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
        ImGui::InputTextWithHint("##range", defaultBound(name, i, settings_.usesDegrees(), r.analysis.isSurface), &bounds[i],
                                 ImGuiInputTextFlags_AutoSelectAll |
                                     ImGuiInputTextFlags_NoUndoRedo);
        rowFieldActive_ |= ImGui::IsItemActive();
        if (ImGui::IsItemEdited()) changed_ = true;
        ImGui::PopID();
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------- sliders

bool App::animating() const {
    if (holding_) return true;
    if (dragGrowth_ != (drag_ == Drag::Point ? 1.f : 0.f)) return true;
    return std::any_of(rows_.begin(), rows_.end(), [](const Row& r) {
        return r.slider.playing || (r.repeating && r.interval <= 0);
    });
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

// Only for points with coordinates that can change.
void App::drawDragSettings(const Row& r, Style& s) const {
    if (settings_.space) return;
    bool canX = false, canY = false;
    for (const Point& p : r.analysis.points) {
        if (&r.columnStyle(p.column) != &s) continue; // from another column of a table
        canX = canX || isMovable(p.glide ? p.glide->at : p.x), canY = canY || (!p.glide && isMovable(p.y));
        if (canX && canY) break;
    }
    if (!canX && !canY) return;
    bool x = s.dragsAlongX(), y = s.dragsAlongY(), any = (canX && x) || (canY && y);
    if (ImGui::Checkbox("Draggable", &any)) x = y = any;
    if (any && canX && canY) {
        ImGui::SameLine();
        ImGui::Checkbox("X", &x);
        ImGui::SetItemTooltip("It can be dragged to the sides");
        ImGui::SameLine();
        ImGui::Checkbox("Y", &y);
        ImGui::SetItemTooltip("It can be dragged up and down");
    }
    s.drag = x && y ? PointDrag::Both : x ? PointDrag::X : y ? PointDrag::Y : PointDrag::None;
}

void App::drawStyleMenu(Row& r, Style& s, RowChanges* changes) {
    const InterfaceFont font;
    if (!beginMenu("style")) return;
    for (std::size_t i = 0; i < preferences_.theme.colors.size(); ++i) {
        ImGui::PushID(int(i));
        if (i) ImGui::SameLine();
        const Color& c = preferences_.theme.colors[i];
        if (ImGui::ColorButton("##color", {c[0], c[1], c[2], 1}, ImGuiColorEditFlags_NoTooltip,
                               {26, 26}))
            s.swatch = int(i), s.colorName.clear();
        ImGui::PopID();
    }
    for (std::size_t i = 0; i < namedColors_.size(); ++i) {
        const auto& [name, colors] = namedColors_[i];
        if (colors.empty()) continue;
        ImGui::PushID(100 + int(i));
        if (i % 6) ImGui::SameLine();
        if (ImGui::ColorButton("##named", {colors[0][0], colors[0][1], colors[0][2], 1},
                               ImGuiColorEditFlags_NoTooltip, {26, 26}))
            s.colorName = name;
        if (s.colorName == name)
            ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), blend(1), 3.f, 2.f);
        ImGui::SetItemTooltip("%s", name.c_str());
        ImGui::PopID();
    }
    const float width = 6 * 26 + 5 * ImGui::GetStyle().ItemSpacing.x;
    Color custom = baseColor(s);
    if (ImGui::ColorEdit3("Custom color", custom.data(), ImGuiColorEditFlags_NoInputs)) {
        s.color = custom;
        s.swatch = -1;
        s.colorName.clear();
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
            ImGui::SetItemTooltip("${a} shows the value of a");
        }
        ImGui::Checkbox("Connect with lines", &s.connect);
        if (s.connect) slider("Width", s.lineWidth, 1, 12, "%.1f px");
        drawDragSettings(r, s);
    } else {
        const Curve* curve = r.analysis.curve.get();
        if (r.analysis.canExtend) {
            if (ImGui::Checkbox("Extend to 3D", &r.input.extended)) changed_ = true;
            ImGui::SetItemTooltip("Draw it for every z, instead of only where z is 0");
        }
        if (curve && (!curve->regions.empty() || curve->hasShapes() || !curve->space.solids.empty()))
            percentage("Fill", s.fillOpacity, 0);
        slider("Width", s.lineWidth, 1, 12, "%.1f px");
        choice(s.line, {"Solid", "Dashed", "Dotted"});
    }
    if (changes) {
        ImGui::Separator();
        ImGui::SetNextItemWidth(width);
        ImGui::InputTextWithHint("On click", "a -> a + 1", &r.onClick);
        ImGui::SetItemTooltip("An action for clicking this in the graph");
        if (!r.onClick.empty()) {
            if (clickAction_.text != r.onClick || ImGui::IsWindowAppearing()) {
                const Analysis a = alsoAnalyzed(r.onClick);
                clickAction_ = {r.onClick, a.kind == Kind::Action ? ""
                                           : a.error.empty()      ? "Write an action like a -> a + 1"
                                                                  : a.error};
            }
            if (!clickAction_.error.empty()) {
                ImGui::PushTextWrapPos(width + 80);
                ImGui::TextColored(kErrorColor, "%s", clickAction_.error.c_str());
                ImGui::PopTextWrapPos();
            }
        }
        if (ImGui::MenuItem("Duplicate")) changes->duplicate = int(&r - rows_.data());
    }
    ImGui::EndPopup();
}

} // namespace desmic
