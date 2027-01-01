// Lays out the text of an expression the way it's written by hand: fractions, powers,
// roots and so on. Every position in the text gets a place, so it can be edited there.
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace desmic {

// A place for the caret. Scripts without braces, as in x^2, and fractions end at the same place
// in the text as what's around them. `outside` counts how many of those the caret has left, from
// the inside out. Fractions also start at the same place, and it's negative in front of them.
struct Caret {
    int position = 0;
    int outside = 0;
    int typedBrace = -1; // the start of a script for which the user typed the { as well
};

struct Formula {
    // Positions are in pixels, from the left end of the baseline, with y down.
    struct Text {
        float x, y; // of its baseline
        float size;
        std::string text;
        int bracket = -1; // where it is in the text, if it's a bracket
    };
    struct Line {
        float x0, y0, x1, y1, width;
    };
    // Something that stretches: ( ) [ ] { } |, or a space to mark an empty place.
    struct Shape {
        char type;
        float x, y, width, height;
        int bracket = -1;
    };
    struct Stop {
        float x = 0, top = 0, bottom = 0;
        bool reachable = false; // otherwise another one is in the same place
    };
    // Where Up and Down go in the text.
    struct Fraction {
        int topBegin, topEnd, bottomBegin, bottomEnd;
        bool topHidden = false, bottomHidden = false; // whether it has parentheses that don't show
        bool derivative = false;                      // d/dx
        int start = 0, end = 0; // of all of it, with its parentheses
        Stop before, after;     // just outside
        Stop first, last;       // at the start of the top and the end of the bottom
    };
    // A pair of ( ), [ ], { } or | |, but not the ones that belong to scripts
    struct Bracket {
        char type;       // the opening one
        int open, close; // if there's no closing one, `close` is where its inside ends
        bool closed = true;
        bool hidden = false; // around a part of a fraction
    };
    // What's raised by ^ or lowered by _, and the parts of a radical, which work much the same.
    // Their braces are ( and ), or ( and , for the index.
    struct Script {
        enum Kind { Power, Subscript, LogBase, LowerLimit, UpperLimit, Index, Radicand } kind{};
        int mark = 0;           // position of the ^ or _, the radical, or the comma after its index
        int begin = 0, end = 0; // of what's inside, without its braces
        int close = 0;          // after everything
        bool braces = false, closed = true;
        bool attached = true; // or else there's nothing that it could belong to
        Stop after; // just outside; not reachable if another script follows

        bool inRadical() const { return kind == Index || kind == Radicand; }
    };

    float width = 0, ascent = 0, descent = 0;
    std::vector<Text> texts;
    std::vector<Line> lines;
    std::vector<Shape> shapes;
    std::vector<Stop> stops; // for each position in the text, in bytes, including the end
    std::vector<Fraction> fractions; // outer ones come after the ones inside them
    std::vector<Script> scripts;     // likewise
    std::vector<Bracket> brackets;   // likewise

    Caret nearestStop(float x, float y) const;
    const Stop& stopAt(Caret caret) const;
    // Scripts without braces, but not empty ones, that the caret can leave there, from the inside out
    std::vector<const Script*> endingAt(int position) const;
    // Fractions that start or end there, from the inside out
    std::vector<const Fraction*> fractionsFrom(int position) const;
    std::vector<const Fraction*> fractionsTo(int position) const;
    // The nearest one in a part of the text.
    int nearestStop(float x, int begin, int end) const;
    // Moves on if `position` isn't reachable. `direction` is 1 or -1.
    int reachable(int position, int direction) const;
};

// The two of a pair are at the same position.
inline constexpr std::string_view kOpening = "([{|", kClosing = ")]}|";
const char& closingOf(char opening);

// Gives the width of some text at some size.
using MeasureText = std::function<float(std::string_view text, float size)>;

Formula layoutFormula(std::string_view text, float size, const MeasureText& measure);

// How far the baseline is below the top of text of size 1.
inline constexpr float kBaseline = 0.79f;

} // namespace desmic
