// A text field that shows its text as a formula. ImGui does the editing, and what it would
// draw is hidden behind this.
#include "app.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>

#include "formula_edit.h"
#include "parser.h"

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

void drawFormula(ImDrawList* dl, const Formula& f, ImVec2 origin, float size, ImU32 color,
                 const Ghosts& ghosts = {}) {
    const ImU32 faint = (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, (color >> IM_COL32_A_SHIFT) * 3 / 10);
    auto colorOf = [&](int bracket) {
        return std::find(ghosts.begin(), ghosts.end(), bracket) != ghosts.end() ? faint : color;
    };
    for (const Formula::Text& t : f.texts)
        dl->AddText(ImGui::GetFont(), t.size, {origin.x + t.x, origin.y + t.y - kBaseline * t.size},
                    colorOf(t.bracket), t.text.data(), t.text.data() + t.text.size());
    for (const Formula::Line& l : f.lines)
        dl->AddLine({origin.x + l.x0, origin.y + l.y0}, {origin.x + l.x1, origin.y + l.y1}, color,
                    std::max(1.f, l.width));
    for (const Formula::Shape& s : f.shapes) drawShape(dl, s, origin, size, colorOf(s.bracket));
}

struct Hook {
    ImGuiInputTextCallback callback;
    void* data;
    const Formula* formula;
    const std::string* text;
    bool wasActive;
    Caret caret;         // where it was, and then where it is
    int from, to;        // what was selected
    Ghosts ghosts;
    std::string typed{}; // kept from ImGui, to be handled here
    bool openedScript = false; // with Up or Down
};

void replaceText(ImGuiInputTextCallbackData* data, const std::string& text) {
    if (std::string_view(data->Buf, std::size_t(data->BufTextLen)) == text) return;
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, text.data(), text.data() + text.size());
}

// Works out what ImGui changed, and does the same with regard to scripts. Returns false if
// it isn't something that was typed.
bool repeatChange(const Hook& hook, std::string_view changed, int cursor, std::string& text,
                  Caret& caret, Ghosts& ghosts) {
    int from = hook.from, to = hook.to;
    const int growth = int(changed.size()) - int(text.size());
    if (from == to) {
        if (growth < 0) from = cursor, to = cursor - growth;
        else from = to = caret.position;
    }
    const int added = growth + to - from;
    if (from < 0 || to > int(text.size()) || added < 0) return false;
    const std::string inserted(changed.substr(std::size_t(from), std::size_t(added)));
    std::string same = text;
    same.replace(std::size_t(from), std::size_t(to - from), inserted);
    if (same != changed) return false;
    if (from < to) eraseRange(text, caret, ghosts, from, to);
    insertText(text, caret, ghosts, inserted);
    return true;
}

// Corrects what ImGui did to the text and the caret, which it takes for plain text.
int onEdit(ImGuiInputTextCallbackData* data) {
    Hook& hook = *static_cast<Hook*>(data->UserData);
    data->UserData = hook.data;
    const int result = hook.callback ? hook.callback(data) : 0;
    const std::string_view changed(data->Buf, std::size_t(data->BufTextLen));
    const Caret before = hook.caret;
    Caret& caret = hook.caret;
    if (!hook.wasActive) {
        caret = outermost(structureOf(changed), data->CursorPos);
        if (changed != *hook.text) hook.ghosts.clear();
        return result;
    }

    const bool hadSelection = hook.from != hook.to;
    const bool control = ImGui::GetIO().KeyCtrl, shift = ImGui::GetIO().KeyShift;
    const int erase = control || hadSelection                      ? 0
                      : ImGui::IsKeyPressed(ImGuiKey_Backspace)      ? -1
                      : !shift && ImGui::IsKeyPressed(ImGuiKey_Delete) ? 1
                                                                       : 0;
    std::string text = *hook.text;
    bool handled = false;
    if (!hook.typed.empty()) {
        const char* c = hook.typed.data();
        if (hadSelection) {
            if (wrapRange(text, caret, hook.ghosts, hook.from, hook.to, {c, 1}) ||
                (*c == '/' && divideRange(text, caret, hook.ghosts, hook.from, hook.to)))
                ++c;
            else eraseRange(text, caret, hook.ghosts, hook.from, hook.to);
        }
        for (const char* end = hook.typed.data() + hook.typed.size(); c < end;) {
            const char* next = c + 1;
            while (next < end && (*next & 0xC0) == 0x80) ++next;
            typeCharacter(text, caret, hook.ghosts, std::string_view(c, std::size_t(next - c)));
            c = next;
        }
        handled = true;
    } else if (erase != 0 && eraseSpecial(text, caret, hook.ghosts, erase)) {
        handled = true;
    } else if (const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
               !control && !shift && !hadSelection && (up || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) &&
               changed == text && openScript(text, caret, hook.ghosts, up)) {
        handled = hook.openedScript = true;
    } else if (changed != text) {
        handled = repeatChange(hook, changed, data->CursorPos, text, caret, hook.ghosts);
        if (!handled) {
            caret = outermost(structureOf(changed), data->CursorPos);
            hook.ghosts.clear();
        }
    }
    if (handled) {
        replaceText(data, text);
        data->CursorPos = data->SelectionStart = data->SelectionEnd = caret.position;
        return result;
    }
    if (changed != *hook.text) return result;

    // The caret may have moved. Skip positions that look the same as the one before.
    const bool selecting = data->SelectionStart != data->SelectionEnd;
    const bool arrow = !control && !shift && !hadSelection && !selecting;
    const bool leftKey = ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
    const bool rightKey = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
    int now = data->CursorPos;
    if (arrow && leftKey != rightKey) {
        caret = moveSideways(*hook.formula, before, rightKey ? 1 : -1);
    } else if (now != before.position) {
        now = hook.formula->reachable(now, now > before.position ? 1 : -1);
        caret = rightKey || ImGui::IsKeyPressed(ImGuiKey_Home) ? inFront(*hook.formula, now)
                                                               : outermost(*hook.formula, now);
    } else {
        if (ImGui::IsKeyPressed(ImGuiKey_End)) caret = outermost(*hook.formula, now);
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) caret = inFront(*hook.formula, now);
        return result;
    }
    if (data->CursorPos == caret.position) return result;
    data->CursorPos = caret.position;
    if (selecting) data->SelectionEnd = caret.position;
    else data->SelectionStart = data->SelectionEnd = caret.position;
    return result;
}

bool isWord(char c) {
    return isDigit(c) || isAlpha(c) || c == '_' || c == '.' || (c & 0x80);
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

    ImGuiIO& io = ImGui::GetIO();
    const float size = ImGui::GetFontSize(), width = ImGui::CalcItemWidth();
    const ImGuiID id = ImGui::GetID(label);
    // Laying out formulas is quick, but there can be many of them.
    auto formulaOf = [&]() -> const Formula& {
        if (formulas_.size() > 2000) formulas_.clear();
        CachedFormula& cached = formulas_[id];
        if (cached.text != *text || cached.size != size)
            cached = {*text, size, layoutFormula(*text, size, measure), cached.scroll, cached.caret, cached.ghosts};
        return cached.formula;
    };
    if (formulas_[id].text != *text) formulas_[id].ghosts.clear(); // changed from elsewhere
    const Formula before = formulaOf();
    const float padding = ImGui::GetStyle().FramePadding.x;
    const float height = std::max(ImGui::GetFrameHeight(), before.ascent + before.descent + 10);
    const ImVec2 at = ImGui::GetCursorScreenPos();

    const bool wasActive = ImGui::GetActiveID() == id;
    Hook hook{callback, data, &before, text, wasActive, formulas_[id].caret, 0, 0, formulas_[id].ghosts};
    ImGuiInputTextState* previous = wasActive ? ImGui::GetInputTextState(id) : nullptr;
    const bool reloading = previous && previous->WantReloadUserBuf; // after undo
    if (reloading) {
        hook.caret = outermost(before, int(text->size()));
        hook.ghosts.clear();
    }
    if (previous && !(io.KeyCtrl && !io.KeyAlt)) {
        for (const ImWchar c : io.InputQueueCharacters) {
            char utf8[5];
            if (c < 32 || c == 127) continue;
            ImTextCharToUtf8(utf8, c);
            hook.typed += utf8;
        }
        io.InputQueueCharacters.resize(0);
    }
    if (previous && !reloading && previous->HasSelection()) {
        // Copy, cut and replace whole scripts, as the braces of one don't show.
        const int start = previous->GetSelectionStart(), end = previous->GetSelectionEnd();
        std::tie(hook.from, hook.to) = wholeScripts(before, std::min(start, end), std::max(start, end));
        const bool uses = io.KeyCtrl || ImGui::IsKeyPressed(ImGuiKey_Backspace) ||
                          ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Insert);
        if (uses && (hook.from != std::min(start, end) || hook.to != std::max(start, end)))
            previous->SetSelection(start < end ? hook.from : hook.to, start < end ? hook.to : hook.from);
    }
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

    if (state) cached.caret = hook.caret;
    cached.ghosts = std::move(hook.ghosts);
    if (state && state->TextLen == int(text->size())) {
        const int length = state->TextLen;
        // Clicks belong where the formula shows the text.
        const Caret clicked = f.nearestStop(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
        const int under = clicked.position;
        if (ImGui::IsMouseClicked(0) && ImGui::IsItemHovered()) {
            const int clicks = ImGui::GetMouseClickedCount(0);
            formulaDrag_ = clicks == 1;
            if (clicks == 1) {
                state->SetSelection(io.KeyShift && wasActive ? cached.caret.position : under, under);
                cached.caret = clicked;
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
            cached.caret = clicked;
        } else if (!io.MouseDown[0]) {
            formulaDrag_ = false;
        }
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
        const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        if (state->GetCursorPos() != cached.caret.position)
            cached.caret = outermost(f, std::clamp(state->GetCursorPos(), 0, length));
        if (hook.openedScript) {
            formulaUsedKey_ = true;
        } else if (up || down) {
            if (const std::optional<Caret> next = moveVertically(f, cached.caret, up)) {
                cached.caret = *next;
                state->SetSelection(next->position, next->position);
                formulaUsedKey_ = true;
            }
        }
        if (cached.caret.position != hook.caret.position || cached.caret.outside != hook.caret.outside)
            state->CursorAnimReset();
        // Keep the caret in view.
        const float x = f.stopAt(cached.caret).x;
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
        const int start = std::clamp(state->GetSelectionStart(), 0, int(text->size()));
        const int end = std::clamp(state->GetSelectionEnd(), 0, int(text->size()));
        const auto [a, b] = wholeScripts(f, std::min(start, end), std::max(start, end));
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        for (int i = a; i < b; ++i) {
            const Formula::Stop &from = f.stopAt(outermost(f, i)), &to = f.stopAt(inFront(f, i + 1));
            // Not where the text jumps to another line, such as below a fraction.
            if (to.x <= from.x || std::fabs(to.bottom - from.bottom) > size * 0.3f) continue;
            dl->AddRectFilled({origin.x + from.x, origin.y + std::min(from.top, to.top)},
                              {origin.x + to.x, origin.y + std::max(from.bottom, to.bottom)}, color);
        }
    }
    drawFormula(dl, f, origin, size, ImGui::GetColorU32(ImGuiCol_Text), cached.ghosts);
    if (state) {
        // The same blinking as in ImGui's own fields
        const bool visible = !io.ConfigInputTextCursorBlink || state->CursorAnim <= 0 ||
                             std::fmod(state->CursorAnim, 1.2f) <= 0.8f;
        const Formula::Stop& s = f.stopAt(cached.caret);
        if (visible)
            dl->AddLine({origin.x + s.x, origin.y + s.top}, {origin.x + s.x, origin.y + s.bottom},
                        ImGui::GetColorU32(ImGuiCol_InputTextCursor), 1);
    }
    dl->PopClipRect();
    return result;
}

} // namespace desmic
