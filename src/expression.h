// Turns the text of the expression list into things that can be drawn.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "program.h"

namespace desmic {

// A line where something holds with equality: a graph, or the edge of an inequality.
struct Boundary {
    enum Type {
        YofX,     // y = function(x), undefined where it isn't drawn
        XofY,     // x = function(y), likewise
        Implicit, // function(x, y) = 0
    } type;
    Program function;
    std::optional<Program> domain{}; // Implicit only: drawn where this is >= 0
    bool strict = false;             // excluded from the region it bounds
    Waves waves{};                   // in YofX and XofY
    bool operator==(const Boundary&) const = default;
};

// (x(t), y(t)). Programs take the parameter as their x input.
struct Parametric {
    Program x, y;
    double from, to;
    double halfTurn; // in the unit for angles; repeating curves are drawn only once
    bool straight = false; // known to be a line
    bool operator==(const Parametric&) const = default;
};

// Straight lines between points, closed and filled if there are at least three.
struct Polygon {
    std::vector<std::pair<double, double>> points;
    bool isArrow = false; // from the first to the second
    bool operator==(const Polygon&) const = default;
};

// Shows an angle at a corner. It has the same size at any zoom.
struct AngleMark {
    double x, y;
    double from, sweep; // radians, counterclockwise from the direction of the x axis
    bool directed = false;
    bool operator==(const AngleMark&) const = default;
};

// In 3D. Programs with all of x, y and z take them in that order.
struct Surface {
    enum Type {
        Height,     // one coordinate = x(x, y, z), which doesn't use that one itself
        Parametric, // (x(u, v), y(u, v), z(u, v))
        Implicit,   // x(x, y, z) = 0
    } type;
    Program x, y{}, z{};
    int axis = 2;                    // Height: which coordinate, 0 for x
    std::optional<Program> domain{}; // Implicit only: drawn where this is >= 0
    double from[2]{}, to[2]{};       // Parametric, if it's not as far as the view goes:
    bool endless = false;            // v is z
    bool flat = false;               // Height or Implicit without a domain: known to be a plane
    bool operator==(const Surface&) const = default;
};

// (x(t), y(t), z(t)), with the parameter as the x input.
struct SpaceCurve {
    Program x, y, z;
    double from, to;
    bool operator==(const SpaceCurve&) const = default;
};

using SpacePoint = std::array<double, 3>;
struct Shape {
    enum Type { Sphere, Arrow, Polygon, Line, Ray, Angle } type;
    std::vector<SpacePoint> points; // center, both ends, or corners; for an angle, its corner is in the middle
    double size = 0; // radius, or the angle in radians, which begins at the first point
    bool operator==(const Shape&) const = default;
};

struct Space {
    std::vector<Surface> surfaces{};
    std::vector<Program> solids{}; // filled where these are >= 0; `surfaces` has their sides
    std::vector<SpaceCurve> curves{};
    std::vector<Shape> shapes{};
    bool operator==(const Space&) const = default;
};

// What one line of the list draws. With lists, that can be a whole family. In 3D, everything but
// `space` is in the plane where z is 0.
struct Curve {
    std::vector<Boundary> boundaries{};
    std::vector<Program> regions{}; // filled where these are >= 0
    std::vector<Parametric> parametric{};
    std::vector<Polygon> polygons{};
    std::vector<AngleMark> angles{};
    Space space{};
    bool operator==(const Curve&) const = default;

    // These are plotted as a single line, after all others.
    bool hasShapes() const { return !polygons.empty() || !angles.empty(); }
    std::size_t lines() const { return boundaries.size() + parametric.size() + hasShapes(); }
};

// One coordinate of a point, and what to change in order to move it.
struct Coordinate {
    double value = 0;
    // A plain number, at text[begin, end) of its line. Empty if it isn't one.
    std::size_t begin = 0, end = 0;
    std::string variable{}; // set if the coordinate is just a variable's name
    int column = -1, row = -1; // the cell with the number instead, in a table
    int sign = -1; // where the + or - in front of the number is, if that isn't part of it, as in 1 + 2i

    bool isLiteral() const { return end > begin || column >= 0; }
};

// What a point such as glider(circle(A, 2), 0.1) moves along. (geometry.cpp)
struct Glide {
    Coordinate at; // the number that says where it is
    // Straight lines between these, where `at` can go from `least` to `most` on the last one
    std::vector<std::pair<double, double>> corners{};
    double least = 0, most = 1;
    // Or else, as center + u cos(s) + v sin(s) for s from 0 to `sweep`
    std::array<std::pair<double, double>, 3> round{};
    double sweep = 0;
    // The number for the place closest to (x, y), where a unit of y is `aspect` times as long on the
    // screen as one of x. `length` is in those of x.
    double closest(double x, double y, double aspect) const;
    double length(double aspect) const;
};

struct Point {
    Coordinate x, y;
    int column = 0; // of the table that y is from
    Coordinate z{}; // if it has one:
    bool isSpatial = false;
    std::shared_ptr<const Glide> glide{}; // if it's one, and not in 3D
};

enum class Kind {
    Empty,
    Error,
    Definition, // a function that isn't itself drawn, e.g. f(a, b) = ...
    Variable,   // a = ...
    Value,      // an expression without x or y
    Curve,
    Points,     // a list of them, the definition of one, e.g. A = (1, 2), or a table
    Color,      // C = rgb(255, 0, 0), or a list of colors
    Summary,    // several numbers with names, such as the results of a test
    Action,     // a -> a + 1
    Folder,
    Regression, // y_1 ~ m x_1 + b; may have a curve
    Note,       // starts with a quotation mark
};

struct Analysis {
    Kind kind = Kind::Empty;
    std::string error;                  // a table can have one and still show the rest
    std::string missing;                // with Error: the undefined variable that caused it
    bool needsComplex = false;          // with Error: may work in complex mode
    bool needsSpace = false;            // the same for 3D mode
    std::shared_ptr<const Curve> curve; // set for Kind::Curve
    std::vector<Point> points;
    double value = 0;           // Variable and Value
    bool isList = false;        // then they're in `values` instead
    std::vector<double> values;
    bool isAngle = false;       // Curve: shows angles, whose values are there as well
    bool isComplex = false;     // Points: the numbers are in `values`, and as points
    std::vector<double> imaginary; // the other part of these values
    bool slider = false;        // Variable set to a plain number
    std::string name;           // of a Variable, or of a point, color or action that has one
    std::vector<std::array<float, 3>> colors;
    std::vector<std::pair<std::string, double>> summary;
    std::vector<std::pair<std::string, std::string>> updates; // Action: names, and what they become
    bool hasBins = false;       // a histogram, which Input has settings for
    bool isRandom = false;      // has something that depends on the seed
    std::string parameter;      // "t", "θ" etc. if the line uses Input::bounds, even with an Error
    std::string parameter2;     // the same for Input::bounds2, for surfaces
    bool isSurface = false;     // the parameters are those of one
    bool canExtend = false;     // to 3D, see Input::extended
    std::vector<std::pair<std::string, double>> fitted; // Regression
    double rSquared = 0;
    std::vector<std::vector<double>> columns; // the values in a table
    bool hasDerivative = false; // that writeDerivatives can replace
    std::uint64_t version = 0;  // from an Analyzer: another one for each result
};

struct Column {
    std::string header; // a name for the list of values, or an expression to fill in
    std::vector<std::string> cells{};
    bool operator==(const Column&) const = default;
};

enum class BarHeight { Count, Relative, Density };

struct Input {
    std::string text;
    std::string bounds[2]{};       // range of the parameter; empty means defaultBound()
    std::vector<Column> columns{}; // makes it a table, which has no text
    // For histograms. Bins are centered at multiples of their width, or begin there.
    bool binsLeft = false;
    BarHeight barHeight = BarHeight::Count;
    bool isFolder = false; // the text is its title
    std::array<std::string, 2> bounds2{}; // for a surface's second parameter
    bool extended = false;    // in 3D: for every z, rather than where z is 0
    bool operator==(const Input&) const = default;
};

// Lines can refer to each other's definitions in any order. `simplify` uses faster ways to
// calculate the same thing, such as formulas for integrals. Another `seed` gives other random numbers.
// With `complex`, i is the imaginary unit, and `degrees` doesn't matter. With `space`, it's a graph in
// 3D, where z is a coordinate too.
std::vector<Analysis> analyze(std::span<const Input> lines, bool degrees = false,
                              bool simplify = true, std::uint64_t seed = 0, bool complex = false,
                              bool space = false);
// Of one more line, which the others don't know about.
Analysis analyzeAlso(std::span<const Input> lines, const std::string& text, bool degrees = false,
                     std::uint64_t seed = 0, bool complex = false, bool space = false);
std::vector<Analysis> analyze(const std::vector<std::string>& lines);

// The same for a list that changes a little at a time. Only what's new, and what depends on that, is
// calculated: each line depends on the names in it, and on those in their definitions.
class Analyzer {
public:
    Analyzer();
    ~Analyzer();
    Analyzer(const Analyzer&) = delete;
    // Results that are the same as before keep their `version`.
    const std::vector<Analysis>& analyze(std::span<const Input> lines, bool degrees = false,
                                         bool simplify = true, std::uint64_t seed = 0, bool complex = false,
                                         bool space = false);
    // Of one more line, after those that were analyzed last.
    Analysis also(const std::string& text) const;

private:
    friend std::vector<Analysis> analyze(std::span<const Input>, bool, bool, std::uint64_t, bool, bool);
    struct Memory;
    std::unique_ptr<Memory> memory_;
};

// A copy of a line in which formulas take the place of derivatives: 2x instead of f'(x). Other
// definitions keep their names. If the line itself is one, the copy gets a name of its own.
struct Written {
    std::string text;
    std::string error; // why there's none, if it's empty
};
Written writeDerivatives(std::span<const Input> lines, std::size_t index, bool degrees = false,
                         bool complex = false, bool space = false);

// Lower (0) or upper (1) bound used when none is given.
const char* defaultBound(const std::string& parameter, int which, bool degrees = false,
                         bool surface = false);

// Whether a table's column gets its values from its header instead of its cells.
bool isComputed(const Column& column);
// The name that a table's column defines, if it's that kind of column.
std::string columnName(const std::string& header);

// The name of the variable or function that a line defines, if it does.
std::string definedName(const std::string& line);
// The same line, but defining something with another name. Empty if it doesn't define anything.
std::string renamed(const std::string& line, const std::string& name);

// The value of a constant expression such as "2.5" or "-pi/2".
std::optional<double> parseConstant(const std::string& text);

// Shortest decimal text (never scientific notation) that the parser reads back.
std::string formatNumber(double value);

} // namespace desmic
