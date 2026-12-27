// Lays out the text of an expression the way it's written by hand: fractions, powers,
// roots and so on. Every position in the text gets a place, so it can be edited there.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace desmic {

struct Formula {
    // Positions are in pixels, from the left end of the baseline, with y down.
    struct Text {
        float x, y; // of its baseline
        float size;
        std::string text;
    };
    struct Line {
        float x0, y0, x1, y1, width;
    };
    // Something that stretches: ( ) [ ] { } |, or a space to mark an empty place.
    struct Shape {
        char type;
        float x, y, width, height;
    };
    struct Stop {
        float x = 0, top = 0, bottom = 0;
        bool reachable = false; // otherwise another one is in the same place
    };
    // Where Up and Down go in the text.
    struct Fraction {
        int topBegin, topEnd, bottomBegin, bottomEnd;
    };

    float width = 0, ascent = 0, descent = 0;
    std::vector<Text> texts;
    std::vector<Line> lines;
    std::vector<Shape> shapes;
    std::vector<Stop> stops; // for each position in the text, in bytes, including the end
    std::vector<Fraction> fractions; // outer ones come after the ones inside them

    int nearestStop(float x, float y) const;
    // The nearest one in a part of the text.
    int nearestStop(float x, int begin, int end) const;
    // Moves on if `position` isn't reachable. `direction` is 1 or -1.
    int reachable(int position, int direction) const;
};

// Gives the width of some text at some size.
using MeasureText = std::function<float(std::string_view text, float size)>;

Formula layoutFormula(std::string_view text, float size, const MeasureText& measure);

// How far the baseline is below the top of text of size 1.
inline constexpr float kBaseline = 0.79f;

} // namespace desmic
