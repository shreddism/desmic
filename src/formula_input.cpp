// A text field that shows its text as a formula. ImGui does the editing, and what it would
// draw is hidden behind this.
#include "app.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

#include "formula.h"

namespace desmic {
namespace {

float measure(std::string_view text, float size) {
    return ImGui::GetFont()->CalcTextSizeA(size, 1e9f, 0, text.data(), text.data() + text.size()).x;
}

void drawShape(ImDrawList* dl, const Formula::Shape& s, ImVec2 origin, float size, ImU32 color) {
    const float x0 = origin.x + s.x, x1 = x0 + s.width, middle = (x0 + x1) / 2;
    const float y0 = origin.y + s.y + 1, y1 = y0 + s.height - 2, center = (y0 + y1) / 2;
    const float line = size * 0.09f;
    const bool opens = s.type == '(' || s.type == '[' || s.type == '{';
    const float outer = opens ? x0 + s.width * 0.2f : x1 - s.width * 0.2f;
    const float inner = opens ? x1 - s.width * 0.1f : x0 + s.width * 0.1f;
    switch (s.type) {
    case ' ':
        dl->AddRectFilled({x0, y0}, {x1, y1}, (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 40), 2);
        break;
    case '|': dl->AddLine({middle, y0}, {middle, y1}, color, line); break;
    case '(':
    case ')':
        dl->AddBezierQuadratic({inner, y0}, {outer + (outer - inner) * 0.5f, center}, {inner, y1},
                               color, line);
        break;
    case '[':
    case ']': {
        const ImVec2 points[] = {{inner, y0}, {outer, y0}, {outer, y1}, {inner, y1}};
        dl->AddPolyline(points, 4, color, 0, line);
        break;
    }
    case '{':
    case '}': {
        const float half = (y1 - y0) / 2, bend = std::min(half / 2, size * 0.35f);
        for (const float side : {-1.f, 1.f}) {
            const float end = side < 0 ? y0 : y1;
            dl->PathLineTo({inner, end});
            dl->PathBezierQuadraticCurveTo({middle, end}, {middle, end - side * bend});
            dl->PathLineTo({middle, center + side * bend});
            dl->PathBezierQuadraticCurveTo({middle, center}, {outer, center});
            dl->PathStroke(color, line);
        }
        break;
    }
    default: break;
    }
}

void drawFormula(ImDrawList* dl, const Formula& f, ImVec2 origin, float size, ImU32 color) {
    for (const Formula::Text& t : f.texts)
        dl->AddText(ImGui::GetFont(), t.size, {origin.x + t.x, origin.y + t.y - kBaseline * t.size},
                    color, t.text.data(), t.text.data() + t.text.size());
    for (const Formula::Line& l : f.lines)
        dl->AddLine({origin.x + l.x0, origin.y + l.y0}, {origin.x + l.x1, origin.y + l.y1}, color,
                    std::max(1.f, l.width));
    for (const Formula::Shape& s : f.shapes) drawShape(dl, s, origin, size, color);
}

struct Hook {
    ImGuiInputTextCallback callback;
    void* data;
    const Formula* formula;
    const std::string* text;
    int before; // where the caret was
};

// Skips positions that look the same as the one before.
int onEdit(ImGuiInputTextCallbackData* data) {
    const Hook& hook = *static_cast<Hook*>(data->UserData);
    data->UserData = hook.data;
    const int result = hook.callback ? hook.callback(data) : 0;
    const bool same = std::string_view(data->Buf, std::size_t(data->BufTextLen)) == *hook.text;
    const int now = data->CursorPos;
    if (!same || now == hook.before || hook.before < 0) return result;
    const int next = hook.formula->reachable(now, now > hook.before ? 1 : -1);
    if (next != now) {
        const bool selecting = data->SelectionStart != data->SelectionEnd;
        data->CursorPos = next;
        if (selecting) data->SelectionEnd = next;
        else data->SelectionStart = data->SelectionEnd = next;
    }
    return result;
}

bool isWord(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           c == '.' || (c & 0x80);
}

} // namespace

void App::formulaText(const std::string& text) {
    const float size = ImGui::GetFontSize();
    const Formula f = layoutFormula(text, size, measure);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    drawFormula(ImGui::GetWindowDrawList(), f, {at.x, at.y + std::max(f.ascent, kBaseline * size)},
                size, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::Dummy({f.width, std::max(size, f.ascent + f.descent)});
}

bool App::formulaInput(const char* label, std::string* text, ImGuiInputTextFlags flags,
                       ImGuiInputTextCallback callback, void* data) {
    formulaUsedKey_ = false;
    if (preferences_.plainInput) return ImGui::InputText(label, text, flags, callback, data);

    const float size = ImGui::GetFontSize(), width = ImGui::CalcItemWidth();
    const ImGuiID id = ImGui::GetID(label);
    // Laying out formulas is quick, but there can be many of them.
    auto formulaOf = [&]() -> const Formula& {
        if (formulas_.size() > 2000) formulas_.clear();
        CachedFormula& cached = formulas_[id];
        if (cached.text != *text || cached.size != size)
            cached = {*text, size, layoutFormula(*text, size, measure), cached.scroll, cached.caret};
        return cached.formula;
    };
    const Formula before = formulaOf();
    const float padding = ImGui::GetStyle().FramePadding.x;
    const float height = std::max(ImGui::GetFrameHeight(), before.ascent + before.descent + 10);
    const ImVec2 at = ImGui::GetCursorScreenPos();

    const bool wasActive = ImGui::GetActiveID() == id;
    Hook hook{callback, data, &before, text, wasActive ? formulas_[id].caret : -1};
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding, (height - size) / 2));
    for (ImGuiCol hidden : {ImGuiCol_Text, ImGuiCol_TextSelectedBg, ImGuiCol_InputTextCursor})
        ImGui::PushStyleColor(hidden, IM_COL32_BLACK_TRANS);
    const bool result =
        ImGui::InputText(label, text, flags | ImGuiInputTextFlags_CallbackAlways, onEdit, &hook);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();

    const Formula& f = formulaOf();
    CachedFormula& cached = formulas_[id];
    ImGuiInputTextState* state =
        ImGui::GetActiveID() == id ? ImGui::GetInputTextState(id) : nullptr;
    const float inside = width - 2 * padding;
    const float middle = at.y + height / 2 + (f.ascent - f.descent) / 2;
    ImVec2 origin{at.x + padding - cached.scroll, middle};

    const ImGuiIO& io = ImGui::GetIO();
    if (state && state->TextLen == int(text->size())) {
        const int length = state->TextLen;
        // Clicks belong where the formula shows the text.
        const int under = f.nearestStop(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
        if (ImGui::IsMouseClicked(0) && ImGui::IsItemHovered()) {
            const int clicks = ImGui::GetMouseClickedCount(0);
            formulaDrag_ = clicks == 1;
            if (clicks == 1) {
                state->SetSelection(io.KeyShift && wasActive ? cached.caret : under, under);
            } else if (clicks == 2) {
                int from = under, to = under;
                while (from > 0 && isWord((*text)[from - 1])) --from;
                while (to < length && isWord((*text)[to])) ++to;
                state->SetSelection(from, to);
            } else {
                state->SelectAll();
            }
            state->CursorAnimReset();
        } else if (formulaDrag_ && io.MouseDown[0]) {
            state->SetSelection(state->GetSelectionStart(), under);
        } else if (!io.MouseDown[0]) {
            formulaDrag_ = false;
        }
        // Up and Down switch between the parts of a fraction.
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const int caret = state->GetCursorPos();
        for (const Formula::Fraction& part : f.fractions) {
            if (!up && !down) break;
            const int begin = up ? part.bottomBegin : part.topBegin;
            const int end = up ? part.bottomEnd : part.topEnd;
            if (caret < begin || caret > end) continue;
            const int next = f.nearestStop(f.stops[std::size_t(caret)].x, up ? part.topBegin : part.bottomBegin,
                                           up ? part.topEnd : part.bottomEnd);
            state->SetSelection(next, next);
            state->CursorAnimReset();
            formulaUsedKey_ = true;
            break;
        }
        cached.caret = std::clamp(state->GetCursorPos(), 0, length);
        // Keep the caret in view.
        const float x = f.stops[std::size_t(cached.caret)].x;
        cached.scroll = std::clamp(cached.scroll, x - inside + 2, std::max(x - 2, 0.f));
        cached.scroll = std::clamp(cached.scroll, 0.f, std::max(0.f, f.width - inside + 2));
        origin.x = at.x + padding - cached.scroll;
    } else if (!state) {
        cached.scroll = 0;
        origin.x = at.x + padding;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect({at.x + 2, at.y}, {at.x + width - 2, at.y + height}, true);
    if (state && state->HasSelection()) {
        const int a = std::clamp(std::min(state->GetSelectionStart(), state->GetSelectionEnd()), 0, int(text->size()));
        const int b = std::clamp(std::max(state->GetSelectionStart(), state->GetSelectionEnd()), 0, int(text->size()));
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        for (int i = a; i < b; ++i) {
            const Formula::Stop &from = f.stops[std::size_t(i)], &to = f.stops[std::size_t(i) + 1];
            // Not where the text jumps to another line, such as below a fraction.
            if (to.x <= from.x || std::fabs(to.bottom - from.bottom) > size * 0.3f) continue;
            dl->AddRectFilled({origin.x + from.x, origin.y + std::min(from.top, to.top)},
                              {origin.x + to.x, origin.y + std::max(from.bottom, to.bottom)}, color);
        }
    }
    drawFormula(dl, f, origin, size, ImGui::GetColorU32(ImGuiCol_Text));
    if (state) {
        // The same blinking as in ImGui's own fields
        const bool visible = !io.ConfigInputTextCursorBlink || state->CursorAnim <= 0 ||
                             std::fmod(state->CursorAnim, 1.2f) <= 0.8f;
        const Formula::Stop& s = f.stops[std::size_t(std::min(cached.caret, int(text->size())))];
        if (visible)
            dl->AddLine({origin.x + s.x, origin.y + s.top}, {origin.x + s.x, origin.y + s.bottom},
                        ImGui::GetColorU32(ImGuiCol_InputTextCursor), 1);
    }
    dl->PopClipRect();
    return result;
}

} // namespace desmic
