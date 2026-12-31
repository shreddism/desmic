// The menu of everything that can be typed.
#include "app.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

#include "formula_edit.h"
#include "parser.h"

namespace desmic {
namespace {

bool contains(std::string_view text, std::string_view part) {
    return std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) ==
                      std::tolower(static_cast<unsigned char>(b));
           }) != text.end();
}

// Names that begin with what's searched for come first, and descriptions last.
int rank(const CatalogEntry& e, std::string_view search) {
    if (search.empty()) return 0;
    const std::string_view name = e.name;
    if (contains(name.substr(0, search.size()), search)) return 0;
    if (contains(name, search)) return 1;
    return contains(e.category, search) || contains(e.description, search) ? 2 : -1;
}

} // namespace

void App::drawFunctionMenu() {
    if (ImGui::Button("f(x)")) ImGui::OpenPopup("functions");
    ImGui::SetItemTooltip("All functions");
    const ImVec2 below{ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4};
    const float height = std::min(520.f, ImGui::GetMainViewport()->Size.y - below.y - 10);
    ImGui::SetNextWindowPos(below);
    ImGui::SetNextWindowSize({460, height});
    if (!beginMenu("functions")) return;
    if (ImGui::IsWindowAppearing()) {
        search_.clear();
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputTextWithHint("##search", "Search", &search_,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    const CatalogEntry* chosen = nullptr;
    ImGui::BeginChild("list");
    bool any = false;
    const char* category = "";
    for (int r = 0; r <= (search_.empty() ? 0 : 2); ++r) {
        for (const CatalogEntry& e : catalog()) {
            if (rank(e, search_) != r) continue;
            if (enter && !any) chosen = &e;
            any = true;
            if (search_.empty() && std::string_view(category) != e.category)
                ImGui::SeparatorText(category = e.category);
            ImGui::PushID(&e);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float column = 125, width = ImGui::GetContentRegionAvail().x - column;
            // As high as the description
            const float size = ImGui::CalcTextSize(e.description, nullptr, false, width).y;
            if (ImGui::Selectable("##entry", false, 0, {0, size})) chosen = &e;
            ImGui::SetItemTooltip("%s", e.example);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddText({at.x + 4, at.y}, blend(1), e.name);
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + column, at.y}, blend(0.65f),
                        e.description, nullptr, width);
            ImGui::PopID();
        }
    }
    if (!any) ImGui::TextDisabled("Nothing found");
    ImGui::EndChild();
    if (chosen) {
        typeFromMenu(*chosen);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Where the caret was last, or else in the blank line.
void App::typeFromMenu(const CatalogEntry& entry) {
    std::size_t at = rows_.size() - 1;
    for (std::size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].id == typed_.row && rows_[i].input.columns.empty() &&
            !rows_[i].input.isFolder && !isNote(rows_[i].input.text))
            at = i;
    Row& r = rows_[at];
    std::string& text = r.input.text;
    CachedFormula& cached = formulas_[r.id == typed_.row ? typed_.field : 0];
    const bool known = r.id == typed_.row && !preferences_.plainInput && cached.text == text;
    Caret caret = known ? cached.caret : outermost(structureOf(text), int(text.size()));
    Ghosts ghosts = known ? cached.ghosts : Ghosts{};
    const std::string typed = entry.typed;
    if (typed.find_first_of(")]}") != typed.npos) {
        insertText(text, caret, ghosts, typed); // complete as it is
    } else {
        // As if on the keyboard, so brackets come in pairs and roots open.
        for (const char c : typed) typeCharacter(text, caret, ghosts, std::string_view(&c, 1));
    }
    if (known) {
        cached.text = text;
        cached.size = 0; // lays it out again, but keeps these
        cached.caret = caret;
        cached.ghosts = std::move(ghosts);
    }
    r.slider.playing = r.repeating = false;
    selected_ = r.id;
    focus_ = int(at);
    caretAt_ = caret.position;
    changed_ = true;
}

} // namespace desmic
