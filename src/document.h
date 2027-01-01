// Everything that's saved: the expressions with their settings, and the view.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camera.h"
#include "expression.h"
#include "style.h"

namespace desmic {

// What a slider does at its maximum while it plays. Endless ones go on beyond it.
enum class Playback { BackAndForth, Repeat, Once, Endless };
constexpr double kLongestInterval = 3.6e6;
constexpr float kMinPlaySpeed = 0.01f, kMaxPlaySpeed = 100;

struct Slider {
    double min = -10, max = 10;
    double step = 0;                         // 0 picks one to suit the range
    std::string text[3] = {"-10", "10", ""}; // min, max and step as typed
    bool custom = false;                     // bounds were chosen by the user
    Playback playback = Playback::BackAndForth;
    float speed = 1; // times the normal one
    bool playing = false;
    double position = 0; // unrounded value while playing
    int direction = 1;

    // Takes over the typed bounds. If they don't make sense, changes nothing and
    // returns what's wrong with them.
    const char* applyText();

    // Starts from `value`, or from the minimum if that's where it would only stop again.
    void play(double value, bool atEnd);
    // Moves `position` by that much time.
    void advance(double seconds);
    // Whether it may be beyond the maximum. Only playing gets it there.
    bool passesMax() const { return playing && playback == Playback::Endless; }
};

struct RowData {
    Input input;
    Style style;
    std::vector<Style> moreStyles{}; // for a table's columns after the second
    Slider slider{};
    bool visible = true;   // with everything in it, if it's a folder
    bool inFolder = false; // the one above (folders.h)
    bool collapsed = false; // a folder that doesn't list what's in it
    std::string onClick{}; // action for when its points or curve are clicked
    double interval = 0;   // milliseconds between repetitions of an action, or 0 for every frame

    const Style& columnStyle(int column) const {
        const std::size_t i = std::size_t(column) - 2;
        return column >= 2 && i < moreStyles.size() ? moreStyles[i] : style;
    }
    Style& columnStyle(int column) {
        return const_cast<Style&>(std::as_const(*this).columnStyle(column));
    }
};

struct GraphSettings {
    struct Axis {
        bool show = true;
        bool isLog = false;
        std::string label{};
        std::string step{}; // between grid lines, as typed; empty picks one
        bool operator==(const Axis&) const = default;
    };
    bool showGrid = true, showMinorGrid = true, polarGrid = false, showNumbers = true;
    bool degrees = false; // rather than radians
    bool complex = false; // i is the imaginary unit, and angles are in radians
    std::uint32_t seed = 0; // of the random numbers
    bool space = false;   // in 3D
    bool showBox = true;  // there, where the grid is the plane with z = 0
    int perspective = kUsualPerspective; // percent; 0 shows parallel lines as parallel
    Axis x{}, y{}, z{};
    bool usesDegrees() const { return degrees && !complex; }
    bool operator==(const GraphSettings&) const = default;
};

// How the names of files end. A graph in 3D is another kind of file.
constexpr const char* extensionFor(bool space) { return space ? ".desmic3d" : ".desmic"; }
inline bool isFileFor(bool space, std::string_view path) { return path.ends_with(extensionFor(space)); }

struct Document {
    struct View {
        double cx = 0, cy = 0, unitsX = 0, unitsY = 0;
    };
    std::vector<RowData> rows;
    std::optional<View> view; // empty means the default view; in units of the axes
    GraphSettings settings{};
    std::optional<SpaceView> spaceView{}; // the same in 3D, which has only this one
    std::string file; // only in the automatically saved session: the file it came from
    bool isFileView = false; // there, if the view wasn't changed since
};

std::string writeDocument(const Document& document);
// Skips anything it doesn't recognize. Returns nothing, and says why in `error`, if
// the text isn't a desmic document at all.
std::optional<Document> readDocument(std::string_view text, std::string& error);

constexpr float kMinExpressionSize = 14, kMaxExpressionSize = 36;

// These belong to the app rather than to a graph.
struct Preferences {
    Theme theme = kLightTheme;
    bool plainInput = false; // show expressions as they're typed
    float expressionSize = 22; // of the text in the expression list, in pixels
    bool simplify = true; // calculate with formulas for integrals and other shortcuts
    int plotDetail = 1; // up to kMaxDetail
    bool rememberPlots = true; // and prepare those that may come next
    bool numbersOnBox = false; // in 3D, on the edges of the box rather than on the axes
    bool space = false; // the last session ended in 3D mode
    bool operator==(const Preferences&) const = default;
};
std::string writePreferences(const Preferences& preferences);
Preferences readPreferences(std::string_view text);

} // namespace desmic
