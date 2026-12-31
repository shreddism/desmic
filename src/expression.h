// Turns the text of the expression list into things that can be drawn.
#pragma once
#include <cstddef>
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

// What one line of the list draws. With lists, that can be a whole family.
struct Curve {
    std::vector<Boundary> boundaries{};
    std::vector<Program> regions{}; // filled where these are >= 0
    std::vector<Parametric> parametric{};
    bool operator==(const Curve&) const = default;
};

// One coordinate of a point, and what to change in order to move it.
struct Coordinate {
    double value = 0;
    // A plain number, at text[begin, end) of its line. Empty if it isn't one.
    std::size_t begin = 0, end = 0;
    std::string variable{}; // set if the coordinate is just a variable's name
    int column = -1, row = -1; // the cell with the number instead, in a table

    bool isLiteral() const { return end > begin || column >= 0; }
};

struct Point {
    Coordinate x, y;
    int column = 0; // of the table that y is from
};

enum class Kind {
    Empty,
    Error,
    Definition, // a function that isn't itself drawn, e.g. f(a, b) = ...
    Variable,   // a = ...
    Value,      // an expression without x or y
    Curve,
    Points,     // a list of them, the definition of one, e.g. A = (1, 2), or a table
    Regression, // y_1 ~ m x_1 + b; may have a curve
    Note,       // starts with a quotation mark
};

struct Analysis {
    Kind kind = Kind::Empty;
    std::string error;                  // a table can have one and still show the rest
    std::string missing;                // with Error: the undefined variable that caused it
    std::shared_ptr<const Curve> curve; // set for Kind::Curve
    std::vector<Point> points;
    double value = 0;           // Variable and Value
    bool isList = false;        // then they're in `values` instead
    std::vector<double> values;
    bool slider = false;        // Variable set to a plain number
    std::string name;           // of a Variable, or of a point that has one
    std::string parameter;      // "t", "θ" etc. if the line uses Input::bounds, even with an Error
    std::vector<std::pair<std::string, double>> fitted; // Regression
    double rSquared = 0;
    std::vector<std::vector<double>> columns; // the values in a table
    bool hasDerivative = false; // that writeDerivatives can replace
};

struct Column {
    std::string header; // a name for the list of values, or an expression to fill in
    std::vector<std::string> cells{};
    bool operator==(const Column&) const = default;
};

struct Input {
    std::string text;
    std::string bounds[2]{};       // range of the parameter; empty means defaultBound()
    std::vector<Column> columns{}; // makes it a table, which has no text
    bool operator==(const Input&) const = default;
};

// Lines can refer to each other's definitions in any order. `simplify` uses faster ways to
// calculate the same thing, such as formulas for integrals.
std::vector<Analysis> analyze(std::span<const Input> lines, bool degrees = false,
                              bool simplify = true);
std::vector<Analysis> analyze(const std::vector<std::string>& lines);

// A copy of a line in which formulas take the place of derivatives: 2x instead of f'(x). Other
// definitions keep their names. If the line itself is one, the copy gets a name of its own.
struct Written {
    std::string text;
    std::string error; // why there's none, if it's empty
};
Written writeDerivatives(std::span<const Input> lines, std::size_t index, bool degrees = false);

// Lower (0) or upper (1) bound used when none is given.
const char* defaultBound(const std::string& parameter, int which, bool degrees = false);

// Whether a table's column gets its values from its header instead of its cells.
bool isComputed(const Column& column);
// The name that a table's column defines, if it's that kind of column.
std::string columnName(const std::string& header);

// The value of a constant expression such as "2.5" or "-pi/2".
std::optional<double> parseConstant(const std::string& text);

// Shortest decimal text (never scientific notation) that the parser reads back.
std::string formatNumber(double value);

} // namespace desmic
