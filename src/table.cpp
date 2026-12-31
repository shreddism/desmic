// Tables of values, whose columns are lists that other expressions can use.
#include "app.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace desmic {
namespace {

constexpr float kMinColumnWidth = 3.4f; // relative to the size of the text
constexpr std::size_t kMaxColumns = 50, kMaxLines = 10000;

std::size_t usedLines(const Input& input) {
    std::size_t lines = 0;
    for (const Column& c : input.columns)
        for (std::size_t i = lines; i < c.cells.size(); ++i)
            if (!c.cells[i].empty()) lines = i + 1;
    return lines;
}

} // namespace

// The first name like y_1 that's still free.
std::string App::unusedName(char letter) const {
    for (int i = 1;; ++i) {
        const std::string name = std::string(1, letter) + "_" + std::to_string(i);
        const bool used = std::any_of(rows_.begin(), rows_.end(), [&](const Row& r) {
            const auto& columns = r.input.columns;
            return r.analysis.name == name || definedName(r.input.text) == name ||
                   std::any_of(columns.begin(), columns.end(),
                               [&](const Column& c) { return columnName(c.header) == name; });
        });
        if (!used) return name;
    }
}

void App::makeTable(Row& r) {
    r.input = Input{};
    r.input.columns.push_back({unusedName('x')});
    r.input.columns.push_back({unusedName('y')});
    cellFocus_ = {r.id, 0, 0};
    changed_ = true;
}

void App::addColumn(Row& r) {
    if (r.input.columns.size() >= kMaxColumns) return;
    r.input.columns.push_back({unusedName('y')});
    if (r.input.columns.size() > 2)
        r.moreStyles.emplace_back().swatch =
            int(nextColor_++ % preferences_.theme.colors.size());
    cellFocus_ = {r.id, int(r.input.columns.size()) - 1, 0};
    changed_ = true;
}

// Rows and columns copied from a spreadsheet come with tabs and line breaks.
void App::pasteCells(Row& r, int column, int line, const std::string& text) {
    int c = column;
    std::size_t l = std::size_t(line);
    std::string cell;
    auto finish = [&] {
        while (int(r.input.columns.size()) <= c && r.input.columns.size() < kMaxColumns) addColumn(r);
        if (c < int(r.input.columns.size()) && l < kMaxLines && !isComputed(r.input.columns[c])) {
            auto& cells = r.input.columns[c].cells;
            if (cells.size() <= l) cells.resize(l + 1);
            cells[l] = std::move(cell);
        }
        cell.clear();
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch == '\r') continue;
        if (ch == '\t') {
            finish();
            ++c;
        } else if (ch == '\n') {
            finish();
            c = column;
            ++l;
            if (i + 1 == text.size()) break;
        } else {
            cell += ch;
        }
    }
    if (!cell.empty()) finish();
    cellFocus_ = {r.id, column, line};
    changed_ = true;
}

void App::drawTable(int index, bool takeFocus) {
    Row& r = rows_[index];
    if (takeFocus) cellFocus_ = {r.id, 0, int(usedLines(r.input))};
    const float height = ImGui::GetFrameHeight();
    const int columns = int(r.input.columns.size());
    const int lines = int(std::min(usedLines(r.input) + 1, kMaxLines));

    // Columns share the width. If they don't fit, the table scrolls sideways.
    const float buttonWidth = height;
    const float available = ImGui::GetContentRegionAvail().x - buttonWidth - 4;
    const float width = std::max(std::floor(kMinColumnWidth * ImGui::GetFontSize()),
                                 std::floor(available / float(columns)));
    const bool scrolls = width * float(columns) > available + 1;
    const float shownLines = float(std::min(lines, 14));
    // Formulas in the header can make it taller, which is known once it's drawn.
    float& headerHeight = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("header"), height);
    const ImVec2 size{0, height * shownLines + headerHeight + 2 +
                             (scrolls ? ImGui::GetStyle().ScrollbarSize : 0)};
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    if (ImGui::BeginChild("table", size, ImGuiChildFlags_None,
                          scrolls ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_None)) {
        const float top = ImGui::GetCursorPosY();
        const float inner = lines > 14 && !scrolls ? ImGui::GetStyle().ScrollbarSize : 0;
        const float cellWidth = width - inner / float(columns);
        int remove = -1;
        for (int c = 0; c < columns; ++c) {
            ImGui::PushID(c);
            if (c) ImGui::SameLine();
            ImGui::SetNextItemWidth(cellWidth);
            drawHeader(r, c);
            if (columns > 2) {
                const InterfaceFont font;
                if (ImGui::BeginPopupContextItem("column")) {
                    if (ImGui::MenuItem("Delete column")) remove = c;
                    ImGui::EndPopup();
                }
            }
            ImGui::PopID();
        }
        ImGui::SameLine();
        if (ImGui::Button("+", {buttonWidth, height})) addColumn(r);
        tooltip("Add a column");
        headerHeight = ImGui::GetCursorPosY() - top;

        ImGuiListClipper clipper;
        clipper.Begin(lines, height);
        if (cellFocus_.row == r.id && cellFocus_.line < lines)
            clipper.IncludeItemByIndex(cellFocus_.line);
        while (clipper.Step())
            for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; ++line)
                for (int c = 0; c < columns; ++c) {
                    if (c) ImGui::SameLine();
                    ImGui::PushID(line * int(kMaxColumns) + c);
                    ImGui::SetNextItemWidth(cellWidth);
                    drawCell(r, c, line);
                    ImGui::PopID();
                }
        if (remove >= 0) {
            r.input.columns.erase(r.input.columns.begin() + remove);
            // Each remaining y column keeps its look.
            if (remove < 2) r.style = r.moreStyles[0];
            r.moreStyles.erase(r.moreStyles.begin() + std::max(0, remove - 2));
            changed_ = true;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void App::drawHeader(Row& r, int c) {
    Column& column = r.input.columns[c];
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight(), width = ImGui::CalcItemWidth();
    if (c >= 1) {
        // The dot shows the column's color and opens its style menu.
        if (ImGui::InvisibleButton("dot", {height * 0.7f, height})) ImGui::OpenPopup("style");
        tooltip("Color and style");
        const ImVec2 center{at.x + height * 0.38f, at.y + height / 2};
        Style& style = r.columnStyle(c);
        ImGui::GetWindowDrawList()->AddCircleFilled(center, height * 0.2f, color(style));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 6));
        drawStyleMenu(r, style);
        ImGui::PopStyleVar();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(width - height * 0.7f);
    } else {
        ImGui::SetNextItemWidth(width);
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, blend(0.07f));
    formulaInput("##header", &column.header, ImGuiInputTextFlags_NoUndoRedo);
    ImGui::PopStyleColor();
    rowFieldActive_ |= ImGui::IsItemActive();
    if (ImGui::IsItemEdited()) changed_ = true;
}

void App::drawCell(Row& r, int c, int line) {
    Column& column = r.input.columns[c];
    const std::size_t l = std::size_t(line);
    if (isComputed(column)) {
        std::string text;
        if (c < int(r.analysis.columns.size()) && l < r.analysis.columns[c].size()) {
            const double v = r.analysis.columns[c][l];
            text = std::isnan(v) ? "" : shortNumber(v, 6);
        }
        ImGui::BeginDisabled();
        ImGui::InputText("##cell", &text, ImGuiInputTextFlags_ReadOnly);
        ImGui::EndDisabled();
        return;
    }
    const bool focus = cellFocus_.row == r.id && cellFocus_.column == c && cellFocus_.line == line;
    if (focus) {
        ImGui::SetKeyboardFocusHere();
        ImGui::SetScrollHereY();
        cellFocus_ = {};
    }
    const ImGuiID id = ImGui::GetID("##cell");
    if (ImGui::GetActiveID() == id && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) {
        const char* text = ImGui::GetClipboardText();
        if (text && std::string(text).find_first_of("\t\n") != std::string::npos) {
            ImGui::ClearActiveID(); // or the field would paste it as well
            return pasteCells(r, c, line, text);
        }
    }
    std::string text = l < column.cells.size() ? column.cells[l] : "";
    const bool enter = ImGui::InputText("##cell", &text,
                                        ImGuiInputTextFlags_NoUndoRedo |
                                            ImGuiInputTextFlags_EnterReturnsTrue |
                                            ImGuiInputTextFlags_AutoSelectAll);
    rowFieldActive_ |= ImGui::IsItemActive();
    if (ImGui::IsItemEdited()) {
        if (column.cells.size() <= l) column.cells.resize(l + 1);
        column.cells[l] = text;
        // Trailing empty cells aren't stored, so clearing one undoes filling it.
        while (!column.cells.empty() && column.cells.back().empty()) column.cells.pop_back();
        changed_ = true;
    }
    const int last = int(usedLines(r.input));
    const bool focused = ImGui::IsItemFocused();
    if (enter || (focused && ImGui::IsKeyPressed(ImGuiKey_DownArrow) && line < last))
        cellFocus_ = {r.id, c, std::min(line + 1, last)};
    else if (focused && ImGui::IsKeyPressed(ImGuiKey_UpArrow) && line > 0)
        cellFocus_ = {r.id, c, line - 1};
}

} // namespace desmic
