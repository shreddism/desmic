#include "formula.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <utility>

#include "parser.h"

namespace desmic {
namespace {

// Part of a formula. Its origin is at the left end of its baseline.
struct Box : Formula {
    // Becomes `stops` in the end. If there are several for a position, the first counts.
    std::vector<std::pair<int, Stop>> places;

    void include(Box b, float dx, float dy) {
        for (auto& t : b.texts) t.x += dx, t.y += dy, texts.push_back(std::move(t));
        for (auto& l : b.lines) lines.push_back({l.x0 + dx, l.y0 + dy, l.x1 + dx, l.y1 + dy, l.width});
        for (auto& s : b.shapes) s.x += dx, s.y += dy, shapes.push_back(s);
        for (auto& [i, s] : b.places)
            places.push_back({i, {s.x + dx, s.top + dy, s.bottom + dy, s.reachable}});
        for (Fraction& f : b.fractions) {
            for (Stop* s : {&f.before, &f.after, &f.first, &f.last}) s->x += dx, s->top += dy, s->bottom += dy;
            fractions.push_back(f);
        }
        brackets.insert(brackets.end(), b.brackets.begin(), b.brackets.end());
        for (Script& s : b.scripts) {
            s.after.x += dx, s.after.top += dy, s.after.bottom += dy;
            scripts.push_back(s);
        }
        ascent = std::max(ascent, b.ascent - dy);
        descent = std::max(descent, b.descent + dy);
        width = std::max(width, dx + b.width);
    }
    void append(Box b) { include(std::move(b), width, 0); }
};

// One factor or more. If it's just something in parentheses, `bare` is the inside.
struct Piece {
    Box box;
    std::optional<Box> bare;
};

// Follows the grammar in parser.cpp, but makes something out of any text.
class Layout {
public:
    Layout(std::string_view text, float size, const MeasureText& measure)
        : text_(text), measure_(measure), smallest_(size * 0.58f), tokens_(tokenize(text, true)) {
        findRestrictions();
    }

    // A row and the spaces at its end
    Box run(float size) {
        Box all = row(size);
        all.append(space(size));
        return all;
    }

    static Box plain(std::string_view text, float size, const MeasureText& measure) {
        Box b;
        literal(b, text, 0, size, measure);
        return b;
    }

private:
    // ------------------------------------------------------------ tokens

    const Token& peek(std::size_t ahead = 0) const {
        return tokens_[std::min(at_ + ahead, tokens_.size() - 1)];
    }
    bool is(std::string_view s, std::size_t ahead = 0) const {
        return peek(ahead).type == Tok::Symbol && peek(ahead).text == s;
    }
    bool atEnd() const { return peek().type == Tok::End; }
    int begin() const { return int(peek().begin); }
    int previousEnd() const { return at_ == 0 ? 0 : int(tokens_[at_ - 1].end); }
    std::string_view raw(const Token& t) const { return text_.substr(t.begin, t.end - t.begin); }
    bool spaceBefore() const { return previousEnd() < begin(); }
    bool spaceAfter() const { return peek().end < peek(1).begin; }

    // Conditions at the end belong to the whole statement, not to the last fraction.
    void findRestrictions() {
        std::size_t end = tokens_.size() - 1;
        restrictions_ = end;
        for (bool last = true;; last = false) {
            int depth = 0;
            bool branches = false;
            std::size_t open = end;
            while (open > 0) {
                const std::string& t = tokens_[--open].text;
                if (t == ":" && depth <= 1) branches = true;
                if (t == "}") ++depth;
                if (t == "{" && --depth <= 0) break;
                if (depth == 0 && !last) return;
            }
            // The last one may still be missing its closing brace.
            const bool closed = depth == 0 && end > 0 && tokens_[end - 1].text == "}";
            if (tokens_[open].text != "{" || !(closed || (last && depth < 0)) || branches ||
                open == 0 || !endsOperand(tokens_[open - 1]))
                return;
            restrictions_ = end = open;
        }
    }

    struct Nested {
        int& depth;
        explicit Nested(int& d) : depth(d) {
            if (++depth > 150) fail("Too deeply nested");
        }
        ~Nested() { --depth; }
    };

    // ------------------------------------------------------------ building blocks

    float smaller(float size, float by) const { return std::max(size * by, std::min(size, smallest_)); }

    static Formula::Stop stop(float x, float size, bool reachable = true) {
        return {x, -0.76f * size, 0.22f * size, reachable};
    }

    // Something with the height of a line of text
    static Box line(float size, float width = 0) {
        Box b;
        b.width = width;
        b.ascent = 0.72f * size;
        b.descent = 0.2f * size;
        return b;
    }

    static void literal(Box& b, std::string_view s, int begin, float size, const MeasureText& measure) {
        for (std::size_t i = 0; i < s.size(); ++i)
            b.places.push_back({begin + int(i), stop(b.width + measure(s.substr(0, i), size), size,
                                                    (s[i] & 0xC0) != 0x80)});
        if (!s.empty()) b.texts.push_back({b.width, 0, size, std::string(s)});
        b.width += measure(s, size);
        b.places.push_back({begin + int(s.size()), stop(b.width, size)});
        b.ascent = std::max(b.ascent, 0.72f * size);
        b.descent = std::max(b.descent, 0.2f * size);
    }

    // Part of the text as it is, or as something shown in its place.
    Box word(std::string_view s, int begin, float size, std::string_view shown) const {
        Box b;
        if (shown.empty()) {
            literal(b, s, begin, size, measure_);
            return b;
        }
        const int end = begin + int(s.size());
        b = line(size, measure_(shown, size));
        b.texts.push_back({0, 0, size, std::string(shown)});
        b.places.push_back({begin, stop(0, size)});
        hide(b, begin + 1, end, b.width, size);
        b.places.push_back({end, stop(b.width, size)});
        return b;
    }

    Box token(float size, std::string_view shown = {}) {
        const Token& t = tokens_[at_++];
        return word(raw(t), int(t.begin), size, shown);
    }

    // Makes text positions from `from` up to `to` unreachable.
    static void hide(Box& b, int from, int to, float x, float size) {
        for (int i = from; i < to; ++i) b.places.push_back({i, stop(x, size, false)});
    }

    // The spaces in front of the next token.
    Box space(float size) const {
        Box b = line(size);
        for (int i = previousEnd(); i < begin(); ++i) {
            b.places.push_back({i, stop(b.width, size)});
            b.width += 0.24f * size;
        }
        b.places.push_back({begin(), stop(b.width, size)});
        return b;
    }

    static Box gap(float width) {
        Box b;
        b.width = width;
        return b;
    }

    // Where something is still missing. The next typed text goes there.
    Box empty(float size, int position) const {
        Box b;
        b.width = 0.5f * size;
        b.ascent = 0.6f * size;
        b.descent = 0.05f * size;
        b.shapes.push_back({' ', 0, -b.ascent, b.width, b.ascent + b.descent});
        b.places.push_back({position, stop(b.width / 2, size)});
        return b;
    }

    void bracket(Box& b, char type, int position, float ascent, float descent, float size) const {
        if (ascent <= 0.85f * size && descent <= 0.35f * size) {
            b.texts.push_back({b.width, 0, size, std::string(1, type), position});
            b.width += measure_(std::string_view(&type, 1), size);
        } else {
            const float width = (type == '|' ? 0.28f : type == '[' || type == ']' ? 0.32f : 0.4f) * size;
            b.shapes.push_back({type, b.width, -ascent, width, ascent + descent, position});
            b.width += width;
            b.ascent = std::max(b.ascent, ascent);
            b.descent = std::max(b.descent, descent);
        }
    }

    // ------------------------------------------------------------ grammar

    // Anything up to a closing bracket that has an opening one.
    Box row(float size, bool untilIntegralEnds = false) {
        Nested nested(depth_);
        Box all = line(size);
        const std::size_t firstToken = at_;
        while (!atEnd()) {
            const Token& t = peek();
            if (t.type == Tok::Symbol && closes(t.text)) break;
            if (untilIntegralEnds && endsIntegral()) break;
            if (is("/") && (at_ == firstToken || followsOperator())) { // without a top
                if (spaceBefore()) all.append(space(size));
                const int start = begin();
                all.append(divide(size, start, {empty(smaller(size, 0.88f), start), std::nullopt}));
                continue;
            }
            if (is("^") || is("_")) { // what it belongs to is missing
                if (spaceBefore()) all.append(space(size));
                Box base;
                if (followsOperator()) base = empty(size, begin());
                if (is("^")) raise(base, size);
                else lower(base, size, Formula::Script::Subscript);
                base.scripts.back().attached = false;
                all.append(std::move(base));
                continue;
            }
            if (!startsFactor(true)) {
                all.append(symbol(size));
                continue;
            }
            all.append(space(size));
            all.append(fractions(size));
        }
        return all;
    }

    bool closes(const std::string& s) const {
        if (s == "|" && insideBars_) return true;
        if (s == ",") return !open_.empty() && open_.back() == ','; // after the index of a root
        if (s != ")" && s != "]" && s != "}") return false;
        return std::find(open_.begin(), open_.end(), s[0]) != open_.end();
    }

    // Whether there's no operand before the next token.
    bool followsOperator() const {
        return at_ == 0 || (tokens_[at_ - 1].type == Tok::Symbol && !endsOperand(tokens_[at_ - 1]));
    }

    // Operators and anything else that isn't part of a product, with some room around it.
    Box symbol(float size) {
        const std::string text = peek().text;
        const bool relation = isRelation(peek()) || text == "~" || text == "->" || text == "for" || text == "with";
        const bool sign = (text == "+" || text == "-") && followsOperator();
        const float around = relation ? 0.28f : (text == "+" || text == "-") && !sign ? 0.2f
                             : text == "*" ? 0.1f : text == "cross" ? 0.15f : 0;
        const float after = text == "," || text == ":" ? 0.22f : around;
        Box b = space(size);
        if (!spaceBefore()) b.append(gap(around * size));
        const bool room = !spaceAfter();
        b.append(token(size, shown(text)));
        if (room) b.append(gap(after * size));
        return b;
    }

    static std::string_view shown(std::string_view s) {
        static constexpr std::pair<std::string_view, std::string_view> kSymbols[] = {
            {"*", "·"}, {"cross", "×"}, {"-", "−"}, {"<=", "≤"}, {">=", "≥"}, {"...", "…"}, {"'", "′"},
            {"pi", "π"}, {"tau", "τ"}, {"theta", "θ"}, {"rho", "ρ"}, {"phi", "φ"}, {"infty", "∞"}};
        for (const auto& [text, symbol] : kSymbols)
            if (s == text) return symbol;
        return {};
    }

    bool endsIntegral() const {
        return integral_ && peek().type == Tok::Name && peek().text == "d" && peek(1).type == Tok::Name;
    }

    bool startsFactor(bool first) const {
        switch (peek().type) {
        case Tok::Number:
        case Tok::Function: return true;
        case Tok::Name: return !endsIntegral();
        case Tok::Symbol:
            if (is("{") && at_ >= restrictions_ && !first) return false;
            return is("(") || is("{") || is("[") || (is("|") && !insideBars_);
        case Tok::End: return false;
        }
        return false;
    }

    // A product, and everything it's divided by.
    Box fractions(float size) {
        const int start = begin();
        const std::size_t firstToken = at_;
        // Whether it is a fraction, and thus smaller, shows only at its end. Remembering
        // that keeps nested ones from being laid out over and over.
        const auto known = divided_.find(firstToken);
        const bool guess = known == divided_.end() || known->second;
        Piece top = product(guess ? smaller(size, 0.88f) : size);
        const bool divided = divided_[firstToken] = is("/");
        if (!divided) {
            if (!guess) return std::move(top.box);
            at_ = firstToken;
            return product(size).box;
        }
        return divide(size, start, std::move(top));
    }

    // Continues at the first slash.
    Box divide(float size, int start, Piece top) {
        for (bool first = true; is("/"); first = false) {
            const int end = first ? std::max(start, previousEnd()) : previousEnd();
            const bool bare = top.bare.has_value();
            Box above = std::move(bare ? *top.bare : top.box);
            top = {fraction(size, start, end, std::move(above), bare), std::nullopt};
        }
        return std::move(top.box);
    }

    Piece denominator(float size) {
        const int position = previousEnd();
        Piece p;
        while (is("-") || is("+")) p.box.append(symbol(size));
        const bool sign = !p.box.texts.empty();
        if (!startsFactor(false)) {
            p.box.append(empty(size, sign ? previousEnd() : position));
            return p;
        }
        p.box.append(space(size));
        Piece rest = product(size);
        p.box.append(std::move(rest.box));
        if (!sign) p.bare = std::move(rest.bare);
        return p;
    }

    // Continues at the slash. `start` and `end` are where the top is in the text, which
    // includes its parentheses if they aren't shown.
    Box fraction(float size, int start, int end, Box above, bool bareTop,
                 bool isDerivative = false) {
        const float small = smaller(size, 0.88f), axis = 0.27f * size, margin = 0.1f * size;
        const float topWidth = above.width, side = 0.1f * size;
        if (bareTop) above.places.push_back({end, stop(topWidth, small, false)});
        above.append(space(small));
        const int slash = begin();
        ++at_;
        Piece piece = isDerivative ? differential(small) : denominator(small);
        const bool bareBottom = piece.bare.has_value();
        Box below = std::move(bareBottom ? *piece.bare : piece.box);
        const int last = previousEnd();
        Formula::Stop first = stop(start == end ? topWidth / 2 : 0, small, !bareTop), final = stop(below.width, small, !bareBottom);
        const int bottomBegin = bareBottom ? below.places.front().first : slash + 1;

        const float width = std::max(above.width, below.width) + 2 * side;
        const float topX = (width - above.width) / 2, bottomX = (width - below.width) / 2;
        const float topY = -axis - margin - above.descent, bottomY = -axis + margin + below.ascent;
        first.x += topX, first.top += topY, first.bottom += topY;
        final.x += bottomX, final.top += bottomY, final.bottom += bottomY;
        Box b;
        hide(above, slash, slash + 1, above.width, small);
        b.include(std::move(above), topX, topY);
        if (bareBottom) {
            Box hidden; // the opening parenthesis and what's before it
            hide(hidden, slash + 1, bottomBegin, 0, small);
            b.include(std::move(hidden), bottomX, bottomY);
        }
        b.include(std::move(below), bottomX, bottomY);
        b.lines.push_back({side * 0.4f, -axis, width - side * 0.4f, -axis, 0.075f * size});
        b.width = width + 0.06f * size;
        b.places.push_back({last, stop(b.width, size)});
        b.fractions.push_back({start + bareTop, end - bareTop, bottomBegin, last - bareBottom, bareTop,
                               bareBottom, isDerivative, start, last, stop(0, size),
                               stop(b.width, size), first, final});
        return b;
    }

    Piece product(float size, bool allowFunctions = true) {
        Piece result = power(size);
        while (startsFactor(false) && (allowFunctions || peek().type != Tok::Function) &&
               !(tokens_[at_ - 1].type == Tok::Number && peek().type == Tok::Number)) {
            result.bare.reset();
            result.box.append(space(size));
            result.box.append(power(size).box);
        }
        return result;
    }

    Piece power(float size) {
        Nested nested(depth_);
        Piece result = primary(size);
        for (;;) {
            const bool member = is(".") && (peek(1).type == Tok::Function || peek(1).text == "x" ||
                                            peek(1).text == "y" || peek(1).text == "p");
            if (is("!") || is("'") || is("°")) {
                result.box.append(space(size));
                result.box.append(token(size, shown(peek().text)));
            } else if (member) {
                result.box.append(space(size));
                result.box.append(token(size));
                result.box.append(space(size));
                result.box.append(token(size));
                if (is("(")) result.box.append(group(size).box);
            } else {
                break;
            }
            result.bare.reset();
        }
        if (is("^")) {
            raise(result.box, size);
            result.bare.reset();
        }
        return result;
    }

    // What follows ^ or _, which is the next token. Braces are only needed in the text.
    // Describes it in `script_`, except for the kind and what comes after.
    Box script(float size, bool sub) {
        const int mark = begin(), position = int(peek().end);
        ++at_;
        Box b;
        if (is("{") && at_ < restrictions_) {
            const std::size_t from = at_;
            Box inner = enclosed('}', [&] {
                ++at_;
                return run(size);
            });
            const int opened = int(tokens_[from].end), last = begin();
            hide(b, position, opened, 0, size);
            if (at_ == from + 1) {
                inner = empty(size, opened);
                hide(inner, opened + 1, last + 1, inner.width / 2, size);
            }
            b.append(std::move(inner));
            const bool closed = is("}");
            if (closed) ++at_;
            script_ = {{}, mark, opened, last, closed ? previousEnd() : last, true, closed, true, {}};
            return b;
        }
        while (is("-") || is("+")) b.append(symbol(size));
        if (startsFactor(false)) {
            b.append(space(size));
            b.append(sub ? primary(size).box : power(size).box);
        } else {
            b.append(empty(size, previousEnd()));
        }
        script_ = {{}, mark, position, previousEnd(), previousEnd(), false, true, true, {}};
        return b;
    }

    // Adds the description of a script that's now part of `b`. `after` is where the caret goes
    // after it, unless another script follows: then there's nothing in between.
    void finish(Box& b, Formula::Script s, Formula::Script::Kind kind, Formula::Stop after,
                bool followed = false) {
        s.kind = kind;
        after.reachable = !followed;
        s.after = after;
        if (s.braces && s.closed) b.places.push_back({s.close, after});
        b.scripts.push_back(s);
    }

    void raise(Box& base, float size) {
        // Above the subscript, if there is one
        const bool stacked = lowered_.close == begin() && at_ > 0;
        const float x = lowered_.x;
        base.append(space(size)); // before the ^
        const float small = smaller(size, 0.7f);
        const float tall = base.ascent;
        Box b = script(small, false);
        const float up = std::max({(stacked ? 0.42f : 0.36f) * size, tall - 0.36f * small, b.descent + 0.22f * size});
        base.include(std::move(b), (stacked ? x : base.width) + 0.03f * size, -up);
        base.width += 0.05f * size;
        finish(base, script_, Formula::Script::Power, stop(base.width, size));
    }

    void lower(Box& base, float size, Formula::Script::Kind kind) {
        base.append(space(size));
        const float small = smaller(size, 0.7f);
        Box b = script(small, true);
        lowered_ = {script_.close, base.width};
        base.include(std::move(b), base.width + 0.02f * size, 0.2f * size);
        base.width += 0.05f * size;
        finish(base, script_, kind, stop(base.width, size), is("^") && !spaceBefore());
    }

    // Inside brackets, bars and integrals start over.
    template <class F> Box enclosed(char closing, F parse) {
        const bool bars = std::exchange(insideBars_, closing == '|');
        const bool integral = std::exchange(integral_, closing == '|' && integral_);
        open_.push_back(closing);
        Box result = parse();
        open_.pop_back();
        insideBars_ = bars;
        integral_ = integral;
        return result;
    }

    // From an opening bracket to its closing one, which can be missing.
    Piece group(float size) {
        const Token open = peek();
        const char opening = open.text[0];
        const char closing = closingOf(opening);
        const std::size_t firstToken = at_;
        bool list = false;
        Box inner = enclosed(closing, [&] {
            ++at_;
            return run(size);
        });
        int depth = 0;
        for (std::size_t i = firstToken + 1; i < at_; ++i) {
            const Token& t = tokens_[i];
            depth += nesting(t);
            list |= depth == 0 && t.type == Tok::Symbol && (t.text == "," || t.text == "with");
        }
        const bool closed = is(std::string_view(&closing, 1));
        Piece result;
        Box& b = result.box;
        b.places.push_back({int(open.begin), stop(0, size)});
        bracket(b, opening, int(open.begin), inner.ascent, inner.descent, size);
        Box content = inner;
        b.append(std::move(inner));
        b.brackets.push_back({opening, int(open.begin), begin(), closed});
        if (closed) {
            content.brackets = b.brackets;
            content.brackets.back().hidden = true;
            bracket(b, closing, begin(), content.ascent, content.descent, size);
            ++at_;
            b.places.push_back({previousEnd(), stop(b.width, size)});
            if (opening == '(' && !list && at_ > firstToken + 2) result.bare = std::move(content);
        }
        return result;
    }

    Piece primary(float size) {
        Nested nested(depth_);
        const Token t = peek();
        if (t.type == Tok::Symbol) return group(size);
        if (t.type == Tok::Number) return {token(size), std::nullopt};
        if (t.type == Tok::Name) {
            if (t.text == "d")
                if (auto b = derivative(size)) return {std::move(*b), std::nullopt};
            return {name(size), std::nullopt};
        }
        if (t.text == "sum" || t.text == "prod" || t.text == "int") return {loop(size), std::nullopt};
        if ((t.text == "sqrt" || t.text == "cbrt") && !is("^", 1)) return {root(size), std::nullopt};
        if (t.text == "root" && hasIndex()) return {root(size), std::nullopt};
        Box b = token(size);
        if (t.text == "log" && is("_")) lower(b, size, Formula::Script::LogBase);
        if (is("^")) raise(b, size);
        if (is("(")) {
            b.append(space(size));
            b.append(group(size).box);
        } else {
            if (!spaceBefore() && startsFactor(false)) b.append(gap(0.15f * size));
            while (is("-")) b.append(symbol(size));
        }
        return {std::move(b), std::nullopt};
    }

    // A name, with its subscript if it has one.
    Box name(float size) {
        const Token t = peek();
        const std::string_view all = raw(t);
        const std::size_t underscore = all.find('_');
        const std::string_view base = all.substr(0, underscore);
        const int start = int(t.begin);
        Box b = word(base, start, size, shown(base));
        ++at_;
        if (underscore == all.npos) {
            if (is("_")) lower(b, size, Formula::Script::Subscript); // it isn't finished yet
            return b;
        }
        std::string_view below = all.substr(underscore + 1);
        int position = start + int(underscore) + 1;
        const bool braces = below.starts_with('{');
        if (braces) below = below.substr(1, below.size() - 2);
        const float small = smaller(size, 0.7f);
        Box subscript;
        if (braces) hide(subscript, position, position + 1, 0, small), ++position;
        literal(subscript, below, position, small, measure_);
        lowered_ = {int(t.end), b.width};
        b.include(std::move(subscript), b.width + 0.02f * size, 0.2f * size);
        b.width += 0.04f * size;
        const int end = position + int(below.size());
        finish(b, {{}, start + int(underscore), position, end, int(t.end), braces, true, true, {}},
               Formula::Script::Subscript, stop(b.width, size), is("^") && !spaceBefore());
        return b;
    }

    // Whether what's next is root(3, x) rather than an unfinished one: if there's a comma where
    // row() will find it.
    bool hasIndex() const {
        if (!is("(", 1)) return false;
        std::string open;
        bool bars = false;
        for (std::size_t i = at_ + 2; i < tokens_.size(); ++i) {
            if (tokens_[i].type != Tok::Symbol) continue;
            const std::string& t = tokens_[i].text;
            const int nested = nesting(tokens_[i]);
            if (nested > 0) {
                open += closingOf(t[0]);
            } else if (nested < 0) {
                if (open.empty() || open.back() != t[0]) return false;
                open.pop_back();
            } else if (open.empty()) {
                if (t == "|") bars = !bars;
                if (t == ",") return !bars;
            }
        }
        return false;
    }

    // sqrt(x), sqrt x, or root(3, x)
    Box root(float size) {
        const Token t = peek();
        const int start = int(t.begin), nameEnd = int(t.end);
        const bool hasIndex = t.text == "root";
        const float small = smaller(size, 0.55f);
        ++at_;
        Box inner, index;
        Formula::Script radicand{Formula::Script::Radicand, start, nameEnd, 0, 0, false, true, true, {}};
        if (is("(")) {
            radicand.braces = true;
            inner = enclosed(')', [&] {
                ++at_;
                if (hasIndex) {
                    const int begin = previousEnd();
                    if (is(",")) {
                        index = empty(small, begin);
                        hide(index, begin + 1, this->begin() + 1, index.width / 2, small);
                    } else {
                        open_.push_back(',');
                        index = run(small);
                        open_.pop_back();
                    }
                    radicand.mark = this->begin();
                    if (is(",")) ++at_;
                    index.scripts.push_back({Formula::Script::Index, start, begin, radicand.mark,
                                             previousEnd(), true, true, true, {}});
                }
                const std::size_t from = at_;
                radicand.begin = previousEnd();
                Box all = run(size);
                if (at_ == from) {
                    all = empty(size, radicand.begin);
                    hide(all, radicand.begin + 1, begin() + 1, all.width / 2, size);
                }
                return all;
            });
            radicand.end = radicand.close = begin();
            radicand.closed = is(")");
            if (radicand.closed) radicand.close = int(peek().end), ++at_;
        } else {
            while (is("-")) inner.append(symbol(size));
            inner.append(space(size));
            if (startsFactor(false)) inner.append(product(size, false).box);
            else inner.append(empty(size, previousEnd()));
            radicand.end = radicand.close = previousEnd();
        }
        const float ascent = std::max(inner.ascent, 0.72f * size) + 0.14f * size;
        const float descent = inner.descent, line = 0.075f * size;
        Box b;
        b.places.push_back({start, stop(0, size)});
        if (t.text == "cbrt") {
            index.texts.push_back({0, 0, small, "3"});
            index.width = measure_("3", small);
        }
        const float x = std::max(0.f, index.width - 0.09f * size);
        // At its usual height, unless the radical is taller or it would touch the hook.
        const float up = std::max({0.42f * size, ascent - 0.75f * size, index.descent + 0.3f * size});
        b.include(std::move(index), 0, -up);
        const float left = x + 0.5f * size;
        hide(b, start + 1, nameEnd, 0, size);
        if (hasIndex) hide(b, nameEnd, nameEnd + 1, 0, size);
        else if (radicand.braces) hide(b, nameEnd, radicand.begin, left, size);
        b.lines.push_back({x + 0.02f * size, -0.22f * size, x + 0.13f * size, -0.3f * size, line});
        b.lines.push_back({x + 0.13f * size, -0.3f * size, x + 0.27f * size, descent - 0.04f * size, line * 1.3f});
        b.lines.push_back({x + 0.27f * size, descent - 0.04f * size, x + 0.44f * size, -ascent, line});
        const float right = left + inner.width + 0.06f * size;
        b.lines.push_back({x + 0.44f * size, -ascent, right, -ascent, line});
        b.include(std::move(inner), left, 0);
        b.ascent = std::max(b.ascent, ascent + 0.05f * size);
        b.width = right + 0.05f * size;
        finish(b, radicand, Formula::Script::Radicand, stop(b.width, size));
        return b;
    }

    // Sums and products have their limits below and above, integrals at the side.
    Box loop(float size) {
        const Token t = peek();
        const bool integral = t.text == "int";
        const std::string_view symbol = integral ? "∫" : t.text == "sum" ? "∑" : "∏";
        const float big = size * (integral ? 1.75f : 1.45f), small = smaller(size, 0.66f);
        const float width = measure_(symbol, big), ascent = 0.27f * size + 0.42f * big;
        const float descent = 0.42f * big - 0.27f * size;
        ++at_;
        Box below, above;
        Formula::Script limitBelow, limitAbove;
        const bool hasBelow = is("_");
        if (hasBelow) {
            below = script(small, true);
            limitBelow = script_;
        }
        const bool hasAbove = is("^");
        if (hasAbove) {
            above = script(small, false);
            limitAbove = script_;
        }
        Box b;
        b.ascent = ascent;
        b.descent = descent;
        const float full = integral ? width : std::max({width, below.width, above.width});
        const float x = (full - width) / 2;
        b.texts.push_back({x, (integral ? 0.2f : 0.03f) * big, big, std::string(symbol)});
        b.width = full;
        b.places.push_back({int(t.begin), stop(0, size)});
        hide(b, int(t.begin) + 1, int(t.end), full, size);
        b.places.push_back({int(t.end), stop(full, size)});
        if (hasBelow) {
            const float bx = integral ? width * 0.8f + 0.03f * size : (full - below.width) / 2;
            const float by = integral ? descent + 0.1f * size
                                      : descent + 0.02f * size + below.ascent;
            const float end = bx + below.width;
            b.include(std::move(below), bx, by);
            finish(b, limitBelow, Formula::Script::LowerLimit,
                   {end, by - 0.76f * small, by + 0.22f * small}, hasAbove);
        }
        if (hasAbove) {
            const float ax = integral ? width + 0.16f * size : (full - above.width) / 2;
            const float ay = integral ? -ascent + 0.42f * size : -ascent - 0.02f * size - above.descent;
            b.include(std::move(above), ax, ay);
        }
        b.width += 0.12f * size;
        if (hasAbove) finish(b, limitAbove, Formula::Script::UpperLimit, stop(b.width, size));

        if (integral) {
            const bool saved = std::exchange(integral_, true);
            b.append(row(size, true));
            const bool ends = endsIntegral();
            integral_ = saved;
            if (ends) {
                b.append(space(size));
                if (!spaceBefore()) b.append(gap(0.15f * size));
                b.append(token(size));
                b.append(space(size));
                b.append(name(size));
            }
        } else {
            b.append(term(size));
        }
        return b;
    }

    // Factors with * and / between them
    Box term(float size) {
        Box b;
        for (;;) {
            while (is("-") || is("+")) b.append(symbol(size));
            if (!startsFactor(false)) return b;
            b.append(space(size));
            b.append(fractions(size));
            if (!is("*") && !is("cross")) return b;
            b.append(symbol(size));
        }
    }

    // d/dx or d^2/dx^2, and what it applies to
    std::optional<Box> derivative(float size) {
        std::size_t i = 1;
        auto order = [&] {
            if (!is("^", i)) return;
            const bool braces = is("{", i + 1);
            i += braces ? 4 : 2;
        };
        order();
        if (!is("/", i) || peek(i + 1).text != "d" || peek(i + 2).type != Tok::Name ||
            isConstantName(peek(i + 2).text))
            return std::nullopt;
        const int start = begin();
        const float small = smaller(size, 0.88f);
        Box above = name(small);
        if (is("^")) raise(above, small);
        const int end = previousEnd();
        Box b = fraction(size, start, end, std::move(above), false, true);
        b.append(term(size));
        return b;
    }

    Piece differential(float size) { // dx or dx^2
        Piece p;
        for (int i = 0; i < 2; ++i) {
            p.box.append(space(size));
            p.box.append(name(size));
        }
        if (is("^")) raise(p.box, size);
        return p;
    }

    std::string_view text_;
    const MeasureText& measure_;
    float smallest_;
    std::vector<Token> tokens_;
    std::size_t at_ = 0, restrictions_ = 0;
    std::map<std::size_t, bool> divided_; // whether a / follows the product at a token
    std::vector<char> open_; // closing brackets that are expected
    bool insideBars_ = false, integral_ = false;
    Formula::Script script_; // the last one
    struct {
        int close = -1;
        float x = 0;
    } lowered_; // the last subscript: where it ends in the text, and starts in its box
    int depth_ = 0;
};

} // namespace

const char& closingOf(char opening) { return kClosing[kOpening.find(opening)]; }

Formula layoutFormula(std::string_view text, float size, const MeasureText& measure) {
    Box b;
    try {
        b = isNote(text) ? Layout::plain(text, size, measure) : Layout(text, size, measure).run(size);
    } catch (const Failure&) { // much too long or too deeply nested
        b = Layout::plain(text, size, measure);
    }
    Formula f = std::move(static_cast<Formula&>(b));
    f.stops.resize(text.size() + 1);
    std::vector<char> known(text.size() + 1);
    for (const auto& [i, s] : b.places)
        if (i >= 0 && i <= int(text.size()) && !std::exchange(known[std::size_t(i)], true))
            f.stops[std::size_t(i)] = s;
    for (std::size_t i = 1; i < known.size(); ++i)
        if (!known[i]) f.stops[i] = f.stops[i - 1], f.stops[i].reachable = false;
    // Where a fraction starts or ends, these are inside of it. The innermost one counts.
    for (auto part = f.fractions.rbegin(); part != f.fractions.rend(); ++part) {
        if (f.endingAt(part->start).empty()) f.stops[std::size_t(part->start)] = part->first;
        if (part->bottomHidden) f.stops[std::size_t(part->end)] = part->last;
    }
    // There's always a way to get to the ends.
    f.stops.front().reachable = f.stops.back().reachable = true;
    return f;
}

Caret Formula::nearestStop(float x, float y) const {
    Caret best;
    float least = 1e30f;
    auto consider = [&](const Stop& s, Caret caret) {
        if (!s.reachable) return;
        const float away = std::max({0.f, s.top - y, y - s.bottom});
        // Among those at the right height, prefer the ones that match it best.
        const float distance = std::fabs(s.x - x) + 3 * away +
                               0.05f * std::fabs((s.top + s.bottom) / 2 - y);
        if (distance < least) least = distance, best = caret;
    };
    for (int i = 0; i < int(stops.size()); ++i) {
        consider(stops[std::size_t(i)], {i});
        int level = 0;
        for (const Script* s : endingAt(i)) consider(s->after, {i, ++level});
        for (const Fraction* f : fractionsTo(i)) consider(f->after, {i, ++level});
        level = 0;
        for (const Fraction* f : fractionsFrom(i)) consider(f->before, {i, --level});
    }
    return best;
}

const Formula::Stop& Formula::stopAt(Caret caret) const {
    if (caret.outside > 0) {
        const std::vector<const Script*> ending = endingAt(caret.position);
        const std::size_t n = std::size_t(caret.outside) - 1;
        if (n < ending.size()) return ending[n]->after;
        const std::vector<const Fraction*> parts = fractionsTo(caret.position);
        if (n - ending.size() < parts.size()) return parts[n - ending.size()]->after;
    } else if (caret.outside < 0) {
        const std::vector<const Fraction*> parts = fractionsFrom(caret.position);
        if (std::size_t(-caret.outside) <= parts.size()) return parts[std::size_t(-caret.outside) - 1]->before;
    }
    return stops[std::size_t(std::clamp(caret.position, 0, int(stops.size()) - 1))];
}

std::vector<const Formula::Script*> Formula::endingAt(int position) const {
    std::vector<const Script*> result;
    for (const Script& s : scripts)
        if (!s.braces && s.begin < s.end && s.end == position && s.after.reachable) result.push_back(&s);
    return result;
}

std::vector<const Formula::Fraction*> Formula::fractionsFrom(int position) const {
    std::vector<const Fraction*> result;
    // What ends there comes before them, as in int_0^x1/2 dx.
    if (!endingAt(position).empty()) return result;
    for (const Fraction& f : fractions)
        if (f.start == position) result.push_back(&f);
    return result;
}

std::vector<const Formula::Fraction*> Formula::fractionsTo(int position) const {
    std::vector<const Fraction*> result;
    for (const Fraction& f : fractions)
        if (f.end == position) result.push_back(&f);
    return result;
}

int Formula::nearestStop(float x, int begin, int end) const {
    int best = begin;
    float least = 1e30f;
    for (int i = std::max(begin, 0); i <= std::min(end, int(stops.size()) - 1); ++i) {
        const Stop& s = stops[std::size_t(i)];
        if (s.reachable && std::fabs(s.x - x) < least) least = std::fabs(s.x - x), best = i;
    }
    return best;
}

int Formula::reachable(int position, int direction) const {
    int i = std::clamp(position, 0, int(stops.size()) - 1);
    // Beside a fraction there's a place even if the one inside, next to a hidden (, doesn't count.
    auto skips = [&] {
        return !stops[std::size_t(i)].reachable && fractionsFrom(i).empty() && fractionsTo(i).empty();
    };
    while (i > 0 && i + 1 < int(stops.size()) && skips()) i += direction;
    return i;
}

} // namespace desmic
