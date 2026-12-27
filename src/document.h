// Everything that's saved: the expressions with their settings, and the view.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "expression.h"
#include "style.h"

namespace desmic {

struct Slider {
    double min = -10, max = 10;
    double step = 0;                         // 0 picks one to suit the range
    std::string text[3] = {"-10", "10", ""}; // min, max and step as typed
    bool custom = false;                     // bounds were chosen by the user
    bool playing = false;
    double position = 0; // unrounded value while playing
    int direction = 1;

    // Takes over the typed bounds. If they don't make sense, changes nothing and
    // returns what's wrong with them.
    const char* applyText();
};

struct RowData {
    Input input;
    Style style;
    Slider slider{};
    bool visible = true;
};

struct Document {
    struct View {
        double cx = 0, cy = 0, unitsX = 0, unitsY = 0;
    };
    std::vector<RowData> rows;
    std::optional<View> view; // empty means the default view
    bool showGrid = true, showMinorGrid = true, showNumbers = true;
    std::string file; // only in the automatically saved session: the file it came from
};

std::string writeDocument(const Document& document);
// Skips anything it doesn't recognize. Returns nothing, and says why in `error`, if
// the text isn't a desmic document at all.
std::optional<Document> readDocument(std::string_view text, std::string& error);

} // namespace desmic
