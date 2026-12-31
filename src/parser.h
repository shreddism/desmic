// Turns text into a syntax tree.
#pragma once
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "program.h"

namespace desmic {

struct Failure {
    std::string message;
    std::string missing{};  // the undefined variable that caused it
    bool wrongType = false; // a point where a number is needed, or the reverse
    bool needsComplex = false; // would work in complex mode
    bool needsSpace = false;   // would work in 3D mode
};
[[noreturn]] void fail(std::string message);
[[noreturn]] void failType(std::string message);
[[noreturn]] void failWithoutSpace(std::string message);
// Fails unless a function got as many arguments as it takes.
void checkCount(const std::string& function, std::size_t given, std::size_t wanted);

// ---------------------------------------------------------------- tokens

// A Function is a built-in one; the names of others depend on what's defined.
enum class Tok { Number, Name, Function, Symbol, End };

struct Token {
    Tok type;
    std::string text;
    double number = 0;
    std::size_t begin = 0, end = 0; // position in the line
};

// Ends with an End token. If `tolerant`, unknown characters and unfinished subscripts
// become symbols instead of errors.
std::vector<Token> tokenize(std::string_view line, bool tolerant = false);
bool isRelation(const Token& t);
bool isConstantName(std::string_view s); // e, pi, ...
int nesting(const Token& t);             // 1 for ( [ {, -1 for ) ] }, otherwise 0
bool endsOperand(const Token& t);        // whether something that has a value can end with it
bool isDigit(char c);
bool isAlpha(char c);
std::vector<std::string> functionNames(); // all that are built in
bool isNote(std::string_view line); // starts with a quotation mark

// ---------------------------------------------------------------- syntax tree

struct Node;
using NodePtr = std::unique_ptr<Node>;

struct Node {
    enum Type {
        Number,
        Name,
        Operation,
        Call,          // of a defined function, or its derivative if `count` > 0
        Tuple,         // a point, with two or three coordinates
        Member,        // P.x, P.y or P.z; `name` is the coordinate
        Comparison,    // kids related by `relations`, e.g. 0 < x <= 1
        Piecewise,     // condition, value, condition, value, ..., and maybe a final value
        List,          // items, with an Ellipsis standing for the numbers in a range
        Ellipsis,      //
        Comprehension, // kids[0] for each names[i] in kids[i + 1]
        Index,         // kids[0][kids[1]]
        ListFunction,  // `name` applied to the kids
        Loop,          // `op` from kids[0] to kids[1] over kids[2], with the variable `name`
        Derivative,    // of kids[0] with respect to `name`, `count` times
        With,          // kids[0] where each names[i] is kids[i + 1]
        Assign,        // an action that sets `name` to kids[0]
    } type;
    double number = 0;
    std::string name{};
    Op op = Op::Const;
    std::vector<NodePtr> kids{};
    std::vector<std::string> relations{};
    std::vector<std::string> names{};
    int count = 0; // of derivatives. For a ListFunction, a number that tells it apart from others.
    std::size_t begin = 0, end = 0; // where a literal number or a derivative is in the line
};

NodePtr makeNumber(double v);
NodePtr makeNode(Node::Type type, std::string name = {});
inline bool isDerivative(const Node& n) {
    return n.type == Node::Derivative || (n.type == Node::Call && n.count > 0);
}

// Whether d/dx or d^2/dx^2 is next.
bool startsDerivative(std::span<const Token> tokens);

// `functions` are the names of functions that are defined; `params` hide them.
// A whole side of an equation: one expression, or a comma-separated list.
std::vector<NodePtr> parseList(std::span<const Token> tokens, const std::set<std::string>& functions,
                               const std::vector<std::string>& params = {});
// The inside of a restriction: comparisons, of which any one is enough.
std::vector<NodePtr> parseConditions(std::span<const Token> tokens,
                                     const std::set<std::string>& functions);

} // namespace desmic
