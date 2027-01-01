#include "formula_edit.h"

#include <algorithm>
#include <climits>
#include <initializer_list>
#include <tuple>

#include "parser.h"

namespace desmic {
namespace {

using Script = Formula::Script;
using Bracket = Formula::Bracket;
using Fraction = Formula::Fraction;

bool isLow(const Script& s) {
    return s.kind == Script::Subscript || s.kind == Script::LogBase || s.kind == Script::LowerLimit;
}

bool isLimit(const Script& s) {
    return s.kind == Script::LowerLimit || s.kind == Script::UpperLimit;
}

// The other one of a subscript and a superscript in the same place
const Script* partner(const Formula& f, const Script& s) {
    if (s.inRadical()) return nullptr;
    for (const Script& t : f.scripts)
        if (!t.inRadical() && isLow(s) != isLow(t) && (isLow(s) ? t.mark == s.close : s.mark == t.close)) return &t;
    return nullptr;
}

struct Radical {
    const Script *index = nullptr, *radicand = nullptr;
    int start() const { return index ? index->mark : radicand->mark; }
};

// The radical that `s` is part of
Radical radicalOf(const Formula& f, const Script& s) {
    Radical r;
    (s.kind == Script::Index ? r.index : r.radicand) = &s;
    for (const Script& t : f.scripts) {
        if (t.kind == Script::Radicand && s.kind == Script::Index && t.begin == s.close) r.radicand = &t;
        if (t.kind == Script::Index && s.kind == Script::Radicand && t.close == s.begin) r.index = &t;
    }
    return r;
}

// Its 3 isn't in the text.
bool isCubeRoot(std::string_view text, const Radical& r) {
    return !r.index && text.substr(std::size_t(r.start())).starts_with("cbrt");
}

// How many scripts that end at the end of `s` are inside it.
int endingInside(const Formula& f, const Script& s) {
    const std::vector<const Script*> ending = f.endingAt(s.end);
    return int(std::find(ending.begin(), ending.end(), &s) - ending.begin());
}

Caret atEnd(const Formula& f, const Script& s) {
    return s.braces ? outermost(f, s.end) : Caret{s.end, endingInside(f, s)};
}

// The closing braces of other scripts right before the end of `s`
int bracesBefore(const Formula& f, const Script& s) {
    int end = s.end;
    for (bool found = true; found;) {
        found = false;
        for (const Script& t : f.scripts)
            if (t.braces && t.closed && t.close == end && t.begin >= s.begin) {
                end = t.end;
                found = true;
                break;
            }
    }
    return s.end - end;
}

Caret after(const Formula& f, const Script& s) {
    // Nothing goes between a subscript and a superscript.
    if (const Script* next = isLow(s) ? partner(f, s) : nullptr) return after(f, *next);
    return s.braces ? Caret{s.close} : Caret{s.end, endingInside(f, s) + 1};
}

bool isIn(const Formula& f, const Script& s, Caret caret) {
    if (caret.position < s.begin || caret.position > s.end) return false;
    return s.braces || caret.position < s.end || caret.outside <= endingInside(f, s);
}

const Script* innermost(const Formula& f, Caret caret) {
    const Script* best = nullptr;
    for (const Script& s : f.scripts)
        if (isIn(f, s, caret) && (!best || s.end - s.begin < best->end - best->begin)) best = &s;
    return best;
}

// The script that the caret is right after.
const Script* scriptBefore(const Formula& f, Caret caret) {
    if (caret.outside > 0) {
        const std::vector<const Script*> ending = f.endingAt(caret.position);
        return caret.outside <= int(ending.size()) ? ending[std::size_t(caret.outside) - 1] : nullptr;
    }
    for (const Script& s : f.scripts)
        if (s.braces && s.closed && s.close == caret.position) return &s;
    return nullptr;
}

const Script* scriptAfter(const Formula& f, Caret caret) {
    if (caret.outside < 0) return nullptr;
    for (const Script& s : f.scripts)
        if (s.mark == caret.position && s.closed) return &s;
    return nullptr;
}

// ---------------------------------------------------------------- fractions

// How many of the things that end there are scripts. Fractions come after those.
int scriptsTo(const Formula& f, int position) { return int(f.endingAt(position).size()); }

// The fraction that the caret is right after, or right in front of
const Fraction* fractionBefore(const Formula& f, Caret caret) {
    const int n = caret.outside - scriptsTo(f, caret.position) - 1;
    const std::vector<const Fraction*> parts = f.fractionsTo(caret.position);
    return caret.outside > 0 && n >= 0 && n < int(parts.size()) ? parts[std::size_t(n)] : nullptr;
}
const Fraction* fractionAfter(const Formula& f, Caret caret) {
    const std::vector<const Fraction*> parts = f.fractionsFrom(caret.position);
    const int n = -caret.outside - 1;
    return n >= 0 && n < int(parts.size()) ? parts[std::size_t(n)] : nullptr;
}

int indexIn(const std::vector<const Fraction*>& parts, const Fraction& part) {
    return int(std::find(parts.begin(), parts.end(), &part) - parts.begin());
}
Caret after(const Formula& f, const Fraction& part) {
    return {part.end, scriptsTo(f, part.end) + indexIn(f.fractionsTo(part.end), part) + 1};
}
Caret before(const Formula& f, const Fraction& part) {
    return {part.start, -indexIn(f.fractionsFrom(part.start), part) - 1};
}
Caret atTopStart(const Formula& f, const Fraction& part) {
    return part.topHidden ? inFront(f, part.topBegin) : Caret{part.start, before(f, part).outside + 1};
}
Caret atTopEnd(const Formula& f, const Fraction& part) { return outermost(f, part.topEnd); }
Caret atBottomEnd(const Formula& f, const Fraction& part) {
    return part.bottomHidden ? outermost(f, part.bottomEnd) : Caret{part.end, after(f, part).outside - 1};
}

bool isInTop(const Formula& f, const Fraction& part, Caret caret) {
    if (caret.position < part.start || caret.position > part.topEnd + part.topHidden) return false;
    return caret.position > part.start || caret.outside > before(f, part).outside;
}
bool isInBottom(const Formula& f, const Fraction& part, Caret caret) {
    if (caret.position < part.bottomBegin || caret.position > part.end) return false;
    return caret.position < part.end || caret.outside < after(f, part).outside;
}

// ---------------------------------------------------------------- text

std::string_view part(std::string_view text, int begin, int end) {
    return text.substr(std::size_t(begin), std::size_t(end - begin));
}

bool isOneOf(std::string_view c, std::string_view characters) {
    return c.size() == 1 && characters.find(c) != characters.npos;
}

bool isAlphanumeric(std::string_view c) {
    return c.size() == 1 && (isDigit(c[0]) || isAlpha(c[0]));
}

// Still inside of the fractions that end there
Caret afterScripts(const Formula& f, int position) { return {position, scriptsTo(f, position)}; }

int openBrackets(std::string_view s) {
    int depth = 0;
    for (const char c : s) {
        if (c == '(' || c == '[' || c == '{') ++depth;
        if (c == ')' || c == ']' || c == '}') --depth;
    }
    return depth;
}

// Whether an operand is still missing at the end, as in "2+".
bool isUnfinished(std::string_view s) {
    try {
        const std::vector<Token> tokens = tokenize(s, true);
        if (tokens.size() < 2) return true;
        const Token& last = tokens[tokens.size() - 2];
        if (last.type == Tok::Function) return true;
        return last.type == Tok::Symbol &&
               (isRelation(last) || isOneOf(last.text, "+-*/^_,:~") || last.text == "...");
    } catch (const Failure&) { // much too long
        return false;
    }
}

// Whether there's the name of a function at the end, other than a sum or integral
bool endsWithFunction(std::string_view s) {
    try {
        const std::vector<Token> tokens = tokenize(s, true);
        if (tokens.size() < 2) return false;
        const Token& last = tokens[tokens.size() - 2];
        return last.type == Tok::Function && last.end == s.size() && last.text != "sum" &&
               last.text != "prod" && last.text != "int";
    } catch (const Failure&) { // much too long
        return false;
    }
}

bool endsWithName(std::string_view s) {
    try {
        const std::vector<Token> tokens = tokenize(s, true);
        return tokens.size() > 1 && tokens[tokens.size() - 2].type == Tok::Name;
    } catch (const Failure&) { // much too long
        return false;
    }
}

bool hasOpenBar(std::string_view before, std::string_view inside) {
    return std::count(before.begin(), before.end(), '|') % 2 &&
           std::count(inside.begin(), inside.end(), '|') % 2 == 0;
}

// Whether a ) typed there would have no ( to belong to.
bool parenthesesMatch(std::string_view text) {
    return std::count(text.begin(), text.end(), '(') <= std::count(text.begin(), text.end(), ')');
}

// What can follow a fraction, or come before one, without a * in between
constexpr std::string_view kBehind = "+-*/=<>~,:)]}{ ", kInFront = "+-*/=<>~,:([{| ";

enum class Next { Stay, Leave, LeaveOne };

// Whether a character typed at the end of a script still belongs to it. LeaveOne is for those
// that could also belong to the script around it, as the + in e^(x^2+1).
Next whereNext(std::string_view text, const Script& s, Caret caret, std::string_view c) {
    const std::string_view inside = part(text, s.begin, s.end), before = part(text, 0, s.mark);
    if (openBrackets(inside) > 0) return Next::Stay;
    // As in Desmos, a radical keeps everything except for what closes something around it.
    if (s.kind == Script::Index) return isOneOf(c, ",)") ? Next::Leave : Next::Stay;
    if (s.kind == Script::Radicand) {
        const bool leaves = c == ")" || (isOneOf(c, "]},") && openBrackets(before) > 0) ||
                            (c == "|" && hasOpenBar(before, inside));
        return leaves ? Next::Leave : Next::Stay;
    }
    if (c == "}") return Next::Leave;
    // Whoever types the { of a script will also type the }.
    if (s.braces && caret.typedBrace == s.begin) return Next::Stay;
    if (isOneOf(c, ")],")) return Next::Leave;
    if (isUnfinished(inside)) return Next::Stay;
    // In x^2_1, it can't be for the 2, and in int^b_a, it's the other limit.
    if (c == "_" && (s.kind == Script::Power || s.kind == Script::UpperLimit)) {
        const bool otherLimit = s.kind == Script::UpperLimit && (before.ends_with("int") || before.ends_with("sum") || before.ends_with("prod"));
        return otherLimit || !endsWithName(inside) ? Next::Leave : Next::Stay;
    }
    const Next forOperator = isOneOf(c, "+- ") || c == "−" ? Next::LeaveOne : Next::Leave;
    const bool compares = isOneOf(c, "=<>~:") || c == "≤" || c == "≥";
    switch (s.kind) {
    case Script::Subscript: return isAlphanumeric(c) ? Next::Stay : forOperator;
    case Script::LowerLimit: return c == "^" && s.after.reachable ? Next::Leave : Next::Stay;
    case Script::UpperLimit: return c == " " ? Next::LeaveOne : Next::Stay;
    case Script::LogBase:
        if (isOneOf(c, "(^")) return Next::Leave;
        break;
    case Script::Power:
        if (c == "|") return hasOpenBar(before, inside) ? Next::Leave : Next::Stay;
        break;
    case Script::Index:
    case Script::Radicand: break;
    }
    return forOperator == Next::LeaveOne || compares || c == "{" ? forOperator : Next::Stay;
}

void addBraces(std::string& text, const Script& s) {
    text.insert(std::size_t(s.end), s.inRadical() ? ")" : "}");
    text.insert(std::size_t(s.begin), s.inRadical() ? "(" : "{");
}

bool startsWithOneOf(std::string_view s, std::initializer_list<std::string_view> starts) {
    return std::any_of(starts.begin(), starts.end(), [&](std::string_view c) { return s.starts_with(c); });
}

// Keeps `inserted` out of the fraction that the caret is next to.
void prepareNextTo(std::string& text, Caret& caret, const Formula& f, std::string_view inserted) {
    const Fraction *left = fractionBefore(f, caret), *right = fractionAfter(f, caret);
    Fraction part = left ? *left : *right;
    auto wrap = [&](int from, int to) {
        text.insert(std::size_t(to), ")");
        text.insert(std::size_t(from), "(");
    };
    // It may itself be at the top of another one, as in 1/2/3, and what's added has to stay there.
    for (const Fraction& around : f.fractions) {
        if (around.topHidden || around.topEnd < part.end || around.start > part.start) continue;
        if (left ? around.topEnd != part.end : around.start != part.start) continue;
        wrap(around.start, around.topEnd);
        ++caret.position;
        for (int* i : {&part.start, &part.end, &part.bottomBegin}) ++*i;
        break;
    }
    if (right) {
        // Without anything to multiply, it stays in front.
        if (!inserted.empty() && kInFront.find(inserted.back()) != kInFront.npos) return;
        if (inserted.ends_with("−") || inserted.ends_with("≤") || inserted.ends_with("≥")) return;
        text.insert(std::size_t(caret.position), "*");
        caret.outside = 0;
        return;
    }
    caret.outside = 0;
    if (part.derivative) return;
    if (startsWithOneOf(inserted, {"^", "!", "'", "°"})) {
        wrap(part.start, part.end);
        caret.position += 2;
        return;
    }
    if (!inserted.empty() && kBehind.find(inserted[0]) == kBehind.npos &&
        !startsWithOneOf(inserted, {"−", "≤", "≥"}))
        text.insert(std::size_t(caret.position++), "*");
    // A sum at the bottom would take in what follows, even with the *.
    std::string changed = text;
    changed.insert(std::size_t(caret.position), inserted);
    const Formula g = structureOf(changed);
    if (!part.bottomHidden && std::none_of(g.fractions.begin(), g.fractions.end(), [&](const Fraction& p) {
            return p.start == part.start && p.end == part.end;
        })) {
        wrap(part.bottomBegin, part.end);
        caret.position += 2;
    }
}

// Makes sure that what's inserted at the caret ends up inside or outside of the scripts and
// fractions there according to where the caret is.
void prepareToInsert(std::string& text, Caret& caret, const Formula& f, std::string_view inserted) {
    if (fractionBefore(f, caret) || fractionAfter(f, caret)) return prepareNextTo(text, caret, f, inserted);
    const std::string_view c = inserted.substr(0, 1);
    if (caret.outside > 0) {
        if (const Script* left = scriptBefore(f, caret); left && !isOneOf(c, "+-=<>*/,)]}")) {
            addBraces(text, *left);
            caret.position += 2;
        }
        caret.outside = 0;
        return;
    }
    const Script* s = innermost(f, caret);
    if (!s || s->braces || s->kind == Script::Subscript) return;
    if (openBrackets(part(text, s->begin, caret.position)) > 0) return;
    addBraces(text, *s);
    ++caret.position;
}

void insert(std::string& text, Caret& caret, std::string_view s) {
    text.insert(std::size_t(caret.position), s);
    caret.position += int(s.size());
}

// ---------------------------------------------------------------- brackets

bool isBracket(char c) { return kOpening.find(c) != kOpening.npos || kClosing.find(c) != kClosing.npos; }
const char& openingOf(char c) {
    const std::size_t i = kOpening.find(c);
    return kOpening[i != kOpening.npos ? i : kClosing.find(c)];
}

bool contains(const Ghosts& ghosts, int position) {
    return std::find(ghosts.begin(), ghosts.end(), position) != ghosts.end();
}

void insertAt(std::string& text, Ghosts& ghosts, int position, std::string_view s) {
    text.insert(std::size_t(position), s);
    for (int& g : ghosts)
        if (g >= position) g += int(s.size());
}

void eraseAt(std::string& text, Ghosts& ghosts, int position, int count) {
    text.erase(std::size_t(position), std::size_t(count));
    std::erase_if(ghosts, [&](int g) { return g >= position && g < position + count; });
    for (int& g : ghosts)
        if (g >= position) g -= count;
}

// Moves the ghosts along after a change in one place.
void follow(std::string_view before, std::string_view after, Ghosts& ghosts) {
    if (ghosts.empty()) return;
    const std::size_t most = std::min(before.size(), after.size());
    std::size_t start = 0, end = 0;
    while (start < most && before[start] == after[start]) ++start;
    while (end < most - start && before[before.size() - 1 - end] == after[after.size() - 1 - end]) ++end;
    const int tail = int(before.size() - end);
    std::erase_if(ghosts, [&](int g) { return g >= int(start) && g < tail; });
    for (int& g : ghosts)
        if (g >= tail) g += int(after.size()) - int(before.size());
}

// After something was typed: a ghost can't move past that anymore, so it stays.
void settle(std::string_view text, Ghosts& ghosts, int position) {
    if (ghosts.empty()) return;
    const Formula f = structureOf(text);
    std::erase_if(ghosts, [&](int g) {
        return std::none_of(f.brackets.begin(), f.brackets.end(), [&](const Bracket& b) {
            return b.closed && ((b.open == g && g < position) || (b.close == g && g >= position));
        });
    });
}

// What follows something directly, like ^{2}_{1}, becomes one subscript and then one superscript, as
// there can only be one of each. Exchanges two of them, or joins two of the same kind, until that's so.
void joinScripts(std::string& text, Caret& caret, Ghosts& ghosts) {
    if (std::count_if(text.begin(), text.end(), [](char c) { return c == '^' || c == '_'; }) < 2) return;
    for (int round = 0; round < 100; ++round) {
        const Formula f = structureOf(text);
        const Script *first = nullptr, *second = nullptr;
        for (const Script& t : f.scripts) {
            if (t.inRadical() || !t.closed) continue;
            const Script* s = nullptr; // the outermost one that ends there
            for (const Script& other : f.scripts)
                if (!other.inRadical() && other.closed && other.close == t.mark && (!s || other.mark < s->mark)) s = &other;
            if (!s || (text[std::size_t(s->mark)] == '_' && text[std::size_t(t.mark)] == '^')) continue;
            first = s, second = &t;
            break;
        }
        if (!first) return;
        const Script s = *first, t = *second;
        const char mark = text[std::size_t(s.mark)], other = text[std::size_t(t.mark)];
        const std::string a(part(text, s.begin, s.end)), b(part(text, t.begin, t.end));
        const int inA = caret.position - s.begin, inB = caret.position - t.begin;
        const bool isInA = isIn(f, s, caret), isInB = !isInA && isIn(f, t, caret);
        std::string both;
        int startOfA, startOfB;
        if (mark != other) {
            both = std::string(1, other) + "{" + b + "}" + mark + "{";
            startOfA = s.mark + int(both.size()), startOfB = s.mark + 2;
            both += a + "}";
        } else {
            // Without braces around it, the end of a takes in what follows.
            const Formula inner = structureOf(a);
            const int endOfA = int(a.size());
            const bool keepsOut = !b.empty() && !inner.endingAt(endOfA).empty();
            const bool times = !a.empty() && !b.empty() && !keepsOut && kBehind.find(b[0]) == kBehind.npos &&
                               kInFront.find(a.back()) == kInFront.npos &&
                               (!inner.fractionsTo(endOfA).empty() || !structureOf(b).fractionsFrom(0).empty());
            if (keepsOut) {
                for (const Script* in : inner.endingAt(endOfA)) {
                    if (in != inner.endingAt(endOfA).back()) continue;
                    const std::string before = text;
                    Script whole = *in;
                    whole.begin += s.begin, whole.end += s.begin;
                    addBraces(text, whole);
                    follow(before, text, ghosts);
                    for (const int at : {whole.end + 1, whole.begin})
                        if (caret.position > at || (caret.position == at && !isInA)) ++caret.position;
                }
                continue;
            }
            both = std::string(1, mark) + "{" + a + (times ? "*" : "");
            startOfA = s.mark + 2, startOfB = s.mark + int(both.size());
            both += b + "}";
        }
        const int end = s.mark + int(both.size()), growth = end - t.close;
        const std::string before = text;
        text.replace(std::size_t(s.mark), std::size_t(t.close - s.mark), both);
        follow(before, text, ghosts);
        if (isInA) caret = {startOfA + inA, caret.outside};
        else if (isInB && !(b.empty() && mark == other)) caret = {startOfB + inB, caret.outside};
        else if (isInB) caret = outermost(structureOf(text), startOfA + int(a.size()));
        else if (caret.position == s.close && mark == other) caret = outermost(structureOf(text), startOfA + int(a.size()));
        else if (caret.position >= s.close && caret.position <= t.close) caret = {end};
        else if (caret.position > t.close) caret.position += growth;
    }
}

// The smallest thing that the caret is in, such as brackets, a script or everything
struct Block {
    int begin, end;
    const Bracket* brackets = nullptr;
};

// Only what goes to the right of the caret should stay within a part of a fraction: at the end
// of 1/x, the caret could be after either.
Block blockAround(const Formula& f, Caret caret, bool toRight) {
    const int position = caret.position;
    Block block{0, int(f.stops.size()) - 1};
    auto consider = [&](int begin, int end, const Bracket* brackets) {
        if (end - begin <= block.end - block.begin) block = {begin, end, brackets};
    };
    for (const Script& s : f.scripts)
        if (isIn(f, s, caret)) consider(s.begin, s.end, nullptr);
    if (toRight) {
        for (const Fraction& part : f.fractions) {
            if (part.derivative) continue;
            if (part.topBegin <= position && position <= part.topEnd && isInTop(f, part, caret))
                consider(part.topBegin, part.topEnd, nullptr);
            if (position <= part.bottomEnd && isInBottom(f, part, caret))
                consider(part.bottomBegin, part.bottomEnd, nullptr);
        }
    }
    for (const Bracket& b : f.brackets)
        if (b.open < position && position <= b.close) consider(b.open + 1, b.close, &b);
    return block;
}

// ---------------------------------------------------------------- parts of fractions

// The part of a fraction that the caret is directly in, rather than in brackets or a script there
struct Part {
    const Fraction* fraction;
    bool top;
    int from, to;  // with its parentheses, if it has some that don't show
    bool enclosed; // whether the caret is in those, so that anything typed stays
};

std::optional<Part> partAround(const Formula& f, Caret caret) {
    const int position = caret.position;
    std::optional<Part> best;
    for (const Fraction& p : f.fractions) {
        if (p.derivative) continue;
        for (const bool top : {true, false}) {
            if (!(top ? isInTop(f, p, caret) : isInBottom(f, p, caret))) continue;
            const int from = top ? p.start : p.bottomBegin - p.bottomHidden;
            const int to = top ? p.topEnd + p.topHidden : p.end;
            if (position < from || (best && to - from >= best->to - best->from)) continue;
            const bool enclosed = (top ? p.topHidden : p.bottomHidden) && position > from && position < to;
            best = Part{&p, top, from, to, enclosed};
        }
    }
    if (!best) return best;
    for (const Script& s : f.scripts)
        if (isIn(f, s, caret) && s.begin >= best->from && s.end <= best->to) return std::nullopt;
    for (const Bracket& b : f.brackets) {
        const bool own = best->enclosed && b.open == best->from;
        if (!own && b.open >= best->from && b.open < position && position <= b.close && b.close <= best->to)
            return std::nullopt;
    }
    return best;
}

bool isArithmetic(std::string_view c) { return isOneOf(c, "+-*/") || c == "−"; }

// As in Desmos, + - * / stay in the part of a fraction where they're typed. In the text, that
// takes parentheses.
void encloseFor(std::string& text, Caret& caret, Ghosts& ghosts, const Part& part, std::string_view c) {
    if (part.enclosed) return;
    const bool sign = isOneOf(c, "+-") || c == "−";
    if (sign && !part.top && caret.position == part.from) return; // 1/-2
    insertAt(text, ghosts, part.to, ")");
    insertAt(text, ghosts, part.from, "(");
    ++caret.position;
}

// After a / was typed: if there's nothing to its left, the top is what to type next. If `separate`,
// what's to its right isn't part of the new fraction.
void beginBottom(std::string& text, Caret& caret, Ghosts& ghosts, bool separate) {
    const int position = caret.position;
    const Formula f = structureOf(text);
    const auto made = std::find_if(f.fractions.begin(), f.fractions.end(), [&](const Fraction& p) {
        return p.topEnd + p.topHidden < position && position <= p.bottomBegin;
    });
    if (made == f.fractions.end()) return;
    // A sign or condition there is only in the bottom until there's a number.
    std::string filled = text;
    filled.insert(std::size_t(position), "1");
    const Formula g = structureOf(filled);
    if (separate && made->end > position && std::none_of(g.fractions.begin(), g.fractions.end(), [&](const Fraction& p) {
            return p.start == made->start && p.end == position + 1;
        }))
        insertAt(text, ghosts, position, "*");
    if (separate) caret = {position};
    if (made->topBegin == made->topEnd && !made->topHidden) caret = {position - 1};
}

// Whether the caret leaves a fraction from the end of its bottom for that character. Without
// parentheses there, that happens by itself. As those don't show, they shouldn't make a difference.
bool leavesBottom(std::string_view text, const Formula& f, const Ghosts& ghosts, const Part& part,
                  Caret caret, std::string_view c) {
    const Fraction& p = *part.fraction;
    if (part.top || caret.position != p.bottomEnd) return false;
    // The parentheses may also be those of a fraction around it that ends there too.
    if (std::none_of(f.fractions.begin(), f.fractions.end(), [&](const Fraction& q) {
            return q.bottomHidden && q.bottomEnd == p.bottomEnd && !contains(ghosts, q.bottomEnd);
        }))
        return false;
    if (isOneOf(c, ")]}|")) { // if there's something around it to close
        return std::any_of(f.brackets.begin(), f.brackets.end(), [&](const Bracket& b) {
            return b.closed && !b.hidden && closingOf(b.type) == c[0] && b.open < p.start && b.close >= p.end;
        }) || std::any_of(f.scripts.begin(), f.scripts.end(), [&](const Script& s) {
            return s.braces && s.begin <= p.start && s.end >= p.end && c == (s.inRadical() ? ")" : "}");
        });
    }
    if (c == ",") return true;
    return (isOneOf(c, "=<>~:{") || c == "≤" || c == "≥") && !isUnfinished(::desmic::part(text, p.bottomBegin, p.bottomEnd));
}

// Returns false if it should be inserted like anything else.
bool typeBracket(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view c) {
    if (c.size() != 1 || !isBracket(c[0]) || isNote(text)) return false;
    const char type = openingOf(c[0]), closing = closingOf(type);
    const bool opens = c[0] == type, closes = c[0] == closing;
    const int position = caret.position;
    Formula f = structureOf(text);

    // It may go with one that's there already.
    const Bracket* around = blockAround(f, caret, false).brackets;
    if (around && around->type == type) {
        const auto [_, open, close, closed, hidden] = *around;
        if (!closed) {
            if (closes) return false;
        } else if (closes && contains(ghosts, close)) {
            eraseAt(text, ghosts, close, 1);
            insertAt(text, ghosts, position, c);
            caret = {position + 1};
            return true;
        } else if (closes && position == close) {
            caret = {position + 1};
            return true;
        } else if (opens && contains(ghosts, open)) {
            eraseAt(text, ghosts, open, 1);
            insertAt(text, ghosts, position - 1, c);
            caret = {position, std::min(caret.outside, 0)};
            return true;
        }
    }
    for (const Bracket& b : f.brackets) {
        const bool after = closes && b.close == position - 1 && contains(ghosts, b.close);
        const bool before = opens && b.open == position && contains(ghosts, b.open);
        if (b.type != type || !b.closed || !(after || before)) continue;
        std::erase(ghosts, after ? b.close : b.open);
        if (before) caret = inFront(f, position + 1);
        return true;
    }
    if (type == '|' && around && around->type == '|') return false; // more would be ambiguous

    std::string changed = text;
    Caret at = caret;
    prepareToInsert(changed, at, f, c);
    f = structureOf(changed);
    const Block block = blockAround(f, at, opens);
    if (type == '|' && part(changed, at.position, block.end).find('|') != changed.npos) return false;
    follow(text, changed, ghosts);
    settle(changed, ghosts, at.position);
    text = std::move(changed);
    if (opens) {
        insertAt(text, ghosts, block.end, {&closing, 1});
        insertAt(text, ghosts, at.position, c);
        ghosts.push_back(block.end + 1);
        caret = {at.position + 1, std::min(at.outside, 0)};
    } else {
        insertAt(text, ghosts, at.position, c);
        insertAt(text, ghosts, block.begin, {&type, 1});
        ghosts.push_back(block.begin);
        caret = {at.position + 2};
    }
    return true;
}

// Once the name of a radical is complete, opens it and goes inside. cbrt becomes root(3, ...),
// so that the 3 can be edited.
void completeRadical(std::string& text, Caret& caret) {
    std::vector<Token> tokens;
    try {
        tokens = tokenize(text, true);
    } catch (const Failure&) { // much too long
        return;
    }
    const auto name = std::find_if(tokens.begin(), tokens.end(), [&](const Token& t) {
        return t.type == Tok::Function && int(t.end) == caret.position &&
               (t.text == "sqrt" || t.text == "cbrt" || t.text == "root");
    });
    if (name == tokens.end()) return;
    const bool parenthesis = name + 1 != tokens.end() && (name + 1)->begin == name->end &&
                             (name + 1)->text == "(";
    if (parenthesis && name->text == "root") return;
    std::size_t begin = name->begin;
    if (name->text == "root" && name - tokens.begin() >= 3) { // nthroot, as it's called in Desmos
        auto is = [&](int back, const char* letter) {
            const Token& t = *(name - back);
            return t.text == letter && t.end == (name - back + 1)->begin;
        };
        if (is(1, "h") && is(2, "t") && is(3, "n")) begin = (name - 3)->begin;
    }
    const std::string opening = name->text == "sqrt" ? "sqrt(" : name->text == "cbrt" ? "root(3," : "root(,";
    std::string changed = text;
    changed.replace(begin, name->end + parenthesis - begin, parenthesis ? opening : opening + ")");
    const int inside = int(begin) + (name->text == "root" ? 5 : int(opening.size()));
    const Formula f = structureOf(changed);
    // Not in a note, for example
    if (std::none_of(f.scripts.begin(), f.scripts.end(),
                     [&](const Script& s) { return s.inRadical() && s.begin == inside; }))
        return;
    text = std::move(changed);
    caret = {inside};
}

bool addIndex(std::string& text, Caret& caret) {
    const Formula f = structureOf(text);
    const Script* s = innermost(f, caret);
    const bool inside = s && s->kind == Script::Radicand && caret.position == s->begin;
    if (!inside) s = scriptAfter(f, caret);
    if (!s || s->kind != Script::Radicand || !s->closed) return false;
    const Radical r = radicalOf(f, *s);
    const bool cube = isCubeRoot(text, r);
    if (r.index || (!inside && !cube)) return false;
    // The 3 is already visible, but otherwise Up has better things to do.
    if (!cube && moveVertically(f, caret, true)) return false;
    const int start = r.start(), begin = s->begin;
    if (!s->braces) text.insert(std::size_t(s->end), ")");
    text.replace(std::size_t(start), std::size_t(begin - start), cube ? "root(3," : "root(,");
    caret = {start + (cube ? 6 : 5)};
    return true;
}

// Up and Down at an integral, sum or product, or from one of its limits to where the other one could be
bool addLimit(std::string& text, Caret& caret, bool up) {
    if (isNote(text) || caret.outside < 0) return false;
    const Formula f = structureOf(text);
    const Script* s = innermost(f, caret);
    auto insertNextTo = [&](const Script& limit) {
        if (!limit.closed || partner(f, limit)) return false;
        const int at = up ? limit.close : limit.mark;
        text.insert(std::size_t(at), up ? "^{}" : "_{}");
        caret = {at + 2};
        return true;
    };
    if (s && isLimit(*s) && isLow(*s) == up) {
        // Within it, there may be somewhere else to go first, such as the other part of a fraction.
        const std::optional<Caret> next = moveVertically(f, caret, up);
        return !(next && isIn(f, *s, *next)) && insertNextTo(*s);
    }
    if (const Script* left = scriptBefore(f, caret); left && isLimit(*left)) return isLow(*left) == up && insertNextTo(*left);
    std::vector<Token> tokens;
    try {
        tokens = tokenize(text, true);
    } catch (const Failure&) { // much too long
        return false;
    }
    for (const Token& t : tokens) {
        if (t.type != Tok::Function || (t.text != "int" && t.text != "sum" && t.text != "prod")) continue;
        if (int(t.begin) != caret.position && int(t.end) != caret.position) continue;
        const Script *low = nullptr, *high = nullptr;
        for (const Script& limit : f.scripts)
            if (isLimit(limit) && limit.mark == int(t.end)) (isLow(limit) ? low : high) = &limit;
        if (low && !high) high = partner(f, *low);
        if (const Script* there = up ? high : low) {
            caret = {there->begin};
            return true;
        }
        if (low || high) return insertNextTo(low ? *low : *high);
        text.insert(t.end, up ? "^{}" : "_{}");
        caret = {int(t.end) + 2};
        return true;
    }
    return false;
}

// Backspace and Delete at the edges of a radical's parts
bool eraseAtRadical(std::string& text, Caret& caret, const Formula& f, int direction) {
    const Script* s = direction < 0 ? scriptBefore(f, caret) : scriptAfter(f, caret);
    if (!s) {
        s = innermost(f, caret);
        if (!s || caret.position != (direction < 0 ? s->begin : s->end)) return false;
    }
    if (!s->inRadical()) return false;
    const Radical r = radicalOf(f, *s);
    if (!r.radicand || !r.radicand->closed) return false;
    const Script *index = r.index, &radicand = *r.radicand;
    const int start = r.start(), position = caret.position;
    const bool cube = isCubeRoot(text, r), noIndex = index && index->begin == index->end;
    const auto from = std::size_t(start);

    if (radicand.begin == radicand.end && !cube && (!index || noIndex)) { // nothing in it
        text.erase(from, std::size_t(radicand.close - start));
        caret = afterScripts(structureOf(text), start);
        return true;
    }
    const bool atIndex = index && position == (direction < 0 ? index->begin : index->end);
    const bool atStart = position == radicand.begin && direction < 0;
    if (noIndex && (atIndex || atStart)) {
        text.replace(from, std::size_t(radicand.begin - start), "sqrt(");
        caret = {start + 5};
    } else if (atIndex) {
        caret = direction < 0 ? afterScripts(f, start) : Caret{radicand.begin};
    } else if (atStart && index) {
        caret = atEnd(f, *index);
    } else if (atStart && cube) {
        return addIndex(text, caret);
    } else if (direction > 0 && position == start) {
        caret = {index ? index->begin : radicand.begin};
    } else if (direction < 0 && !atStart) {
        caret = atEnd(f, radicand);
    } else if (index || cube) {
        caret = after(f, radicand);
    } else { // what's inside joins what's around it
        const std::string inside(part(text, radicand.begin, radicand.end));
        text.replace(from, std::size_t(radicand.close - start), inside);
        caret = afterScripts(structureOf(text), start + position - radicand.begin);
    }
    return true;
}

} // namespace

Formula structureOf(std::string_view text) {
    return layoutFormula(text, 1, [](std::string_view s, float) { return float(s.size()); });
}

Caret outermost(const Formula& f, int position) {
    return {position, int(f.endingAt(position).size() + f.fractionsTo(position).size())};
}

Caret inFront(const Formula& f, int position) {
    return {position, -int(f.fractionsFrom(position).size())};
}

namespace {

// ^ and _, or anything that isn't special
void typePlain(std::string& text, Caret& caret, std::string_view c) {
    const Formula f = structureOf(text);
    if (c == "^" || c == "_") {
        // There can only be one of each, so go there if it exists.
        const auto same = [&](const Script* s) { return s && text[std::size_t(s->mark)] == c[0]; };
        if (const Script* s = scriptBefore(f, caret); same(s)) {
            caret = atEnd(f, *s);
            return;
        }
        if (const Script* s = scriptAfter(f, caret); same(s)) {
            caret = {s->begin};
            return;
        }
        prepareToInsert(text, caret, f, c);
        std::string changed = text;
        const int begin = caret.position + 2;
        changed.insert(std::size_t(caret.position), std::string(c) + "{}");
        const Formula g = structureOf(changed);
        if (std::any_of(g.scripts.begin(), g.scripts.end(),
                        [&](const Script& s) { return s.begin == begin && s.end == begin; })) {
            text = std::move(changed);
            caret.position = begin;
        } else { // nothing that it could belong to
            insert(text, caret, c);
        }
        return;
    }

    prepareToInsert(text, caret, f, c);
    insert(text, caret, c);
    if (isAlphanumeric(c) || c == "√") completeRadical(text, caret);
}

// After a change, the * between the caret and a fraction may have nothing to multiply anymore.
// It can go, because the caret stays in front of the fraction, and so does what's typed next.
void tidyInFront(std::string& text, Caret& caret, Ghosts& ghosts, bool typing) {
    if (text.find('*') == text.npos) return;
    // The same goes for one after the limits of a sum or integral.
    const Formula limits = structureOf(text);
    for (const Script& s : limits.scripts) {
        if (!isLimit(s) || !s.closed || text.compare(std::size_t(s.close), 1, "*") != 0 ||
            limits.fractionsFrom(s.close + 1).empty())
            continue;
        eraseAt(text, ghosts, s.close, 1);
        if (caret.position == s.close) caret = inFront(structureOf(text), s.close);
        else if (caret.position > s.close) --caret.position;
        return;
    }
    const int position = caret.position;
    if (caret.outside != 0 || text.compare(std::size_t(position), 1, "*") != 0) return;
    const Formula f = structureOf(text);
    const std::vector<const Fraction*> parts = f.fractionsFrom(position + 1);
    if (parts.empty()) return;
    const std::string_view left = part(text, 0, position);
    if (left.ends_with('/')) return; // it keeps them apart
    if (endsWithFunction(left)) {
        // sin 1/2 would be (sin 1)/2. The caret stays before the (, as it could become sinh.
        if (!typing) return;
        const int end = parts.back()->end;
        insertAt(text, ghosts, end, ")");
        eraseAt(text, ghosts, position, 1);
        insertAt(text, ghosts, position, "(");
        ghosts.push_back(position);
        ghosts.push_back(end);
        return;
    }
    const bool opened = std::any_of(f.brackets.begin(), f.brackets.end(),
                                    [&](const Bracket& b) { return b.open == position - 1; });
    const bool derivative = std::any_of(f.fractions.begin(), f.fractions.end(), [&](const Fraction& p) {
        return p.derivative && p.end == position;
    });
    if (!opened && !derivative && !isUnfinished(left)) return;
    std::string changed = text;
    changed.erase(std::size_t(position), 1);
    const Caret there = inFront(structureOf(changed), position);
    if (there.outside == 0) return;
    eraseAt(text, ghosts, position, 1);
    caret = there;
}

// Words such as dx and for don't multiply a fraction in front of them, but that only shows
// once they're complete.
void tidyBehind(std::string& text, const Caret& caret) {
    int star = caret.position - 1;
    while (star >= 0 && isAlpha(text[std::size_t(star)])) --star;
    if (star < 0 || caret.position - star < 3 || text[std::size_t(star)] != '*') return;
    auto endsThere = [&](const Formula& f) { return !f.fractionsTo(star).empty(); };
    if (!endsThere(structureOf(text))) return;
    std::string changed = text;
    changed[std::size_t(star)] = ' ';
    if (endsThere(structureOf(changed))) text = std::move(changed);
}

void typeAnything(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view c) {
    const Formula f = structureOf(text);
    // Whether there's something else around the caret that a bracket closes
    const bool closesGhost = std::any_of(f.brackets.begin(), f.brackets.end(), [&](const Bracket& b) {
        return isOneOf(c, {&closingOf(b.type), 1}) && b.closed && b.open < caret.position &&
               caret.position <= b.close && contains(ghosts, b.close);
    });
    for (bool left = false;;) {
        const Script* s = innermost(f, caret);
        if (const auto around = partAround(f, caret)) {
            if (isArithmetic(c)) break;
            if (leavesBottom(text, f, ghosts, *around, caret, c)) {
                caret = after(f, *around->fraction);
                continue;
            }
        }
        if (!s || s->end != caret.position || !s->closed) break;
        const Next next = whereNext(text, *s, caret, c);
        if (next == Next::Stay || (next == Next::LeaveOne && left)) break;
        const bool typedBrace = s->braces && caret.typedBrace == s->begin;
        caret = after(f, *s);
        left = true;
        // It closes the script, unless there's something else to close.
        if (c == "}" && s->braces && !closesGhost &&
            (typedBrace || std::count(text.begin(), text.end(), '{') <=
                               std::count(text.begin(), text.end(), '}')))
            return;
        if (s->inRadical() && ((c == "," && s->kind == Script::Index) ||
                               (c == ")" && !closesGhost && parenthesesMatch(text))))
            return;
    }

    // root(3,x) can be typed out as well.
    if (const Script* s = innermost(f, caret); c == "(" && s && s->kind == Script::Index &&
                                               s->begin == s->end && caret.typedBrace != s->begin) {
        caret.typedBrace = s->begin;
        return;
    }
    if (const Script* s = innermost(f, caret);
        c == "{" && s && !s->inRadical() && s->begin == s->end && s->closed) {
        if (!s->braces) {
            const std::string before = text;
            addBraces(text, *s);
            follow(before, text, ghosts);
            caret = {s->begin + 1, 0, s->begin + 1};
            return;
        }
        if (caret.typedBrace != s->begin) {
            caret.typedBrace = s->begin; // it has them already
            return;
        }
    }
    // Fractions keep their distance by themselves.
    if (const Fraction* left = fractionBefore(f, caret); c == " " && left && !left->derivative) return;
    // The ( of a function is there already.
    if (c == "(" && text.compare(std::size_t(caret.position), 1, "(") == 0 &&
        endsWithFunction(part(text, 0, caret.position))) {
        caret = inFront(f, caret.position + 1);
        return;
    }
    if (typeBracket(text, caret, ghosts, c)) return tidyInFront(text, caret, ghosts, true);

    const auto around = isArithmetic(c) ? partAround(f, caret) : std::nullopt;
    const bool inFrontOfOne = fractionAfter(f, caret);
    if (around && !fractionBefore(f, caret) && !inFrontOfOne) encloseFor(text, caret, ghosts, *around, c);
    const std::string before = text;
    typePlain(text, caret, c);
    if (text == before) return;
    follow(before, text, ghosts);
    if (c == "/") beginBottom(text, caret, ghosts, around || inFrontOfOne);
    settle(text, ghosts, caret.position);
    tidyBehind(text, caret);
    tidyInFront(text, caret, ghosts, true);
}

} // namespace

void typeCharacter(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view c) {
    const std::string before = text;
    const Caret caretBefore = caret;
    const Ghosts ghostsBefore = ghosts;
    typeAnything(text, caret, ghosts, c);
    if (text == before || isNote(text)) return;
    joinScripts(text, caret, ghosts);
    if (c != "^" && c != "_") return;
    const Formula f = structureOf(text);
    if (const Script* s = innermost(f, caret); s && !s->attached) text = before, caret = caretBefore, ghosts = ghostsBefore;
}

bool wrapRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to,
               std::string_view c) {
    if (c.size() != 1 || !isBracket(c[0]) || isNote(text)) return false;
    std::tie(from, to) = wholeScripts(structureOf(text), from, to);
    if (from == to) return false;
    std::string open(1, openingOf(c[0])), close(1, closingOf(open[0]));
    // Bars can't be directly inside of others.
    if (c == "|" && part(text, from, to).find('|') != text.npos) open = "|(", close = ")|";
    insertAt(text, ghosts, to, close);
    insertAt(text, ghosts, from, open);
    const int length = int(open.size());
    caret = c[0] == open[0] ? Caret{from + length} : Caret{to + 2 * length};
    joinScripts(text, caret, ghosts);
    return true;
}

bool divideRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to) {
    if (isNote(text)) return false;
    Formula f = structureOf(text);
    // All of what it only partly includes
    for (std::pair<int, int> before; before != std::pair(from, to);) {
        before = {from, to};
        std::tie(from, to) = wholeScripts(f, from, to);
        auto extend = [&](int start, int end) { from = std::min(from, start), to = std::max(to, end); };
        for (const Fraction& p : f.fractions) {
            if (to <= p.start || from >= p.end || (from <= p.start && to >= p.end)) continue;
            const bool inTop = from >= p.start && to <= p.topEnd + p.topHidden;
            const bool inBottom = from >= p.bottomBegin - p.bottomHidden && to <= p.end;
            if (p.derivative || !(inTop || inBottom)) extend(p.start, p.end);
        }
        for (const Script& s : f.scripts) {
            if (s.braces || to <= s.mark || from >= s.end || (from >= s.begin && to <= s.end)) continue;
            extend(s.mark, s.end);
        }
        for (const Script& s : f.scripts) // a name without its subscript is another one
            if (s.kind == Script::Subscript && s.mark == to && from < to) extend(from, s.close);
    }
    while (from < to && text[std::size_t(from)] == ' ') ++from;
    while (from < to && text[std::size_t(to) - 1] == ' ') --to;
    if (from >= to) return false;

    // What it's directly in has to keep the new fraction inside.
    const Script* script = nullptr;
    for (const Script& s : f.scripts)
        if (from >= s.begin && to <= s.end && (!script || s.end - s.begin < script->end - script->begin)) script = &s;
    std::optional<Part> around;
    for (const Fraction& p : f.fractions) {
        for (const bool top : {true, false}) {
            const bool hidden = top ? p.topHidden : p.bottomHidden;
            const int start = top ? p.start : p.bottomBegin - hidden, end = top ? p.topEnd + hidden : p.end;
            if (p.derivative || from < start || to > end || (around && end - start >= around->to - around->from)) continue;
            around = Part{&p, top, start, end, hidden && from > start && to < end};
        }
    }
    const bool scriptInside = script && around && script->begin >= around->from && script->end <= around->to;
    const bool bracketInside = around && std::any_of(f.brackets.begin(), f.brackets.end(), [&](const Bracket& b) {
        return b.open >= around->from && b.open < from && to <= b.close && b.close <= around->to;
    });
    if (script && !script->braces && (!around || scriptInside)) {
        const std::string before = text;
        addBraces(text, *script);
        follow(before, text, ghosts);
        ++from, ++to;
    } else if (around && !scriptInside && !bracketInside) {
        Caret at{from};
        encloseFor(text, at, ghosts, *around, "/");
        to += at.position - from, from = at.position;
    }

    // What's next to it mustn't become part of it, nor take only its bottom.
    f = structureOf(text);
    std::string_view left = part(text, 0, from);
    while (left.ends_with(' ')) left.remove_suffix(1);
    const bool grouped = endsWithFunction(left) ||
                         startsWithOneOf(std::string_view(text).substr(std::size_t(to)), {"^", "!", "'", "°"}) ||
                         std::any_of(f.scripts.begin(), f.scripts.end(), [&](const Script& s) {
                             return isLimit(s) && s.close == int(left.size());
                         });
    struct Way {
        const char* before;
        bool parentheses;
    };
    const std::vector<Way> ways = grouped ? std::vector<Way>{{"(", false}, {"(", true}}
                                          : std::vector<Way>{{"", false}, {"", true}, {"*", false}, {"*", true}};
    for (const auto& [before, parentheses] : ways) {
        std::string changed = text;
        Ghosts moved = ghosts;
        insertAt(changed, moved, to, std::string(parentheses ? ")" : "") + "/" + (grouped ? ")" : ""));
        insertAt(changed, moved, from, std::string(before) + (parentheses ? "(" : ""));
        const int start = from + int(std::string_view(before).size()), slash = start + to - from + 2 * parentheses;
        const Formula g = structureOf(changed);
        if (std::none_of(g.fractions.begin(), g.fractions.end(), [&](const Fraction& p) {
                return p.start == start && p.topEnd + p.topHidden == slash;
            }))
            continue;
        text = std::move(changed);
        ghosts = std::move(moved);
        caret = {slash + 1};
        beginBottom(text, caret, ghosts, true);
        settle(text, ghosts, caret.position);
        joinScripts(text, caret, ghosts);
        return true;
    }
    return false;
}

void insertText(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view inserted) {
    if (inserted.empty()) return;
    const std::string before = text;
    prepareToInsert(text, caret, structureOf(text), inserted);
    const int start = caret.position;
    insert(text, caret, inserted);
    const Formula f = structureOf(text);
    if (caret.outside < 0) {
        caret = inFront(f, caret.position);
    } else {
        caret = afterScripts(f, caret.position);
        for (const Fraction* part : f.fractionsTo(caret.position)) caret.outside += part->start >= start;
    }
    follow(before, text, ghosts);
    settle(text, ghosts, caret.position);
    if (!isNote(text)) joinScripts(text, caret, ghosts);
}

namespace {

bool eraseAtScript(std::string& text, Caret& caret, const Formula& f, int direction) {
    if (eraseAtRadical(text, caret, f, direction)) return true;
    auto remove = [&](const Script& s, bool contents) {
        const int mark = s.mark, position = caret.position;
        const std::string inside(contents ? "" : part(text, s.begin, s.end));
        const int offset = contents ? 0 : std::clamp(position - s.begin, 0, int(inside.size()));
        text.replace(std::size_t(mark), std::size_t(s.close - mark), inside);
        caret = afterScripts(structureOf(text), mark + offset);
        return true;
    };
    // Next to a script, go into it.
    if (const Script* s = direction < 0 ? scriptBefore(f, caret) : scriptAfter(f, caret)) {
        if (s->begin == s->end) return remove(*s, true);
        caret = direction < 0 ? atEnd(f, *s) : Caret{s->begin};
        return true;
    }
    // At its edge, what's inside joins what's around it.
    const Script* s = innermost(f, caret);
    if (!s || !s->closed || caret.position != (direction < 0 ? s->begin : s->end)) return false;
    if (!isLimit(*s) || s->begin == s->end) return remove(*s, false);
    caret = direction < 0 ? Caret{s->mark} : after(f, *s); // a limit makes no sense elsewhere
    return true;
}

// Next to a bracket
bool eraseBracket(std::string& text, Caret& caret, Ghosts& ghosts, const Formula& f, int direction) {
    const int position = caret.position, erased = direction < 0 ? position - 1 : position;
    const auto found = std::find_if(f.brackets.begin(), f.brackets.end(), [&](const Bracket& b) {
        return b.closed && (b.open == erased || b.close == erased);
    });
    if (found == f.brackets.end()) return false;
    const Bracket b = *found;
    const bool opening = b.open == erased, inside = opening == (direction < 0);

    if (b.hidden && opening && direction < 0) { // the bottom of a fraction joins the top
        for (const Formula::Fraction& part : f.fractions) {
            if (!part.bottomHidden || part.bottomBegin != b.open + 1) continue;
            const int slash = int(text.rfind('/', std::size_t(b.open)));
            eraseAt(text, ghosts, b.close, 1);
            eraseAt(text, ghosts, slash, b.open + 1 - slash);
            caret = afterScripts(structureOf(text), slash);
            return true;
        }
    }
    if (b.hidden || contains(ghosts, erased)) { // nothing to erase
        for (const Fraction& part : f.fractions) {
            if (b.hidden && direction > 0 && part.topEnd == b.close) { // on to the bottom
                caret = inFront(f, part.bottomBegin);
                return true;
            }
            if (b.hidden && direction < 0 && part.bottomEnd == b.close) {
                caret = atBottomEnd(f, part);
                return true;
            }
        }
        caret = moveSideways(f, caret, direction);
        return true;
    }
    if (contains(ghosts, opening ? b.close : b.open) || (inside && b.close == b.open + 1)) {
        eraseAt(text, ghosts, b.close, 1);
        eraseAt(text, ghosts, b.open, 1);
        caret = afterScripts(structureOf(text), position - (b.open < position) - (b.close < position));
        return true;
    }

    // It becomes a ghost, as far away as it can be.
    const int end = opening ? blockAround(f, {b.open}, false).begin
                            : blockAround(f, {b.close + 1}, true).end;
    const std::string_view between =
        opening ? part(text, end, b.open) : part(text, b.close + 1, end);
    if (b.type == '|' && between.find('|') != between.npos) { // they'd pair up wrongly
        eraseAt(text, ghosts, erased, 1);
        caret = {erased};
        return true;
    }
    if (!opening && !between.empty()) {
        // What's inside mustn't join what follows, as in (x^2)3.
        for (const Script& s : f.scripts) {
            if (s.braces || s.end != b.close || s.begin <= b.open) continue;
            const std::string before = text;
            addBraces(text, s);
            follow(before, text, ghosts);
            caret = {position + 2};
            return eraseBracket(text, caret, ghosts, structureOf(text), direction);
        }
    }
    eraseAt(text, ghosts, erased, 1);
    const int ghost = opening ? end : end - 1;
    insertAt(text, ghosts, ghost, {opening ? &b.type : &closingOf(b.type), 1});
    ghosts.push_back(ghost);
    caret = opening ? Caret{b.open + 1} : outermost(structureOf(text), b.close);
    return true;
}

bool eraseNextTo(std::string& text, Caret& caret, Ghosts& ghosts, int direction) {
    const Formula f = structureOf(text);
    // Next to a fraction, go into it, and from the start of its top, go out.
    if (const Fraction* part = direction < 0 ? fractionBefore(f, caret) : fractionAfter(f, caret)) {
        caret = direction < 0 ? atBottomEnd(f, *part) : atTopStart(f, *part);
        return true;
    }
    if (direction < 0 && caret.outside == 0 && !f.fractionsFrom(caret.position).empty()) {
        caret = inFront(f, caret.position);
        return true;
    }
    const std::string before = text;
    if (!eraseAtScript(text, caret, f, direction)) return eraseBracket(text, caret, ghosts, f, direction);
    follow(before, text, ghosts);
    return true;
}

} // namespace

bool eraseSpecial(std::string& text, Caret& caret, Ghosts& ghosts, int direction) {
    if (!eraseNextTo(text, caret, ghosts, direction)) return false;
    joinScripts(text, caret, ghosts);
    return true;
}

std::pair<int, int> wholeScripts(const Formula& f, int from, int to) {
    for (bool extended = from < to; extended;) {
        extended = false;
        for (const Script& s : f.scripts) {
            if (!s.braces || !s.closed || to <= s.mark || from >= s.close) continue;
            if (from >= s.begin && to <= s.end) continue;
            if (from <= s.mark && to >= s.close) continue;
            from = std::min(from, s.mark);
            to = std::max(to, s.close);
            extended = true;
        }
        for (const Bracket& b : f.brackets) {
            if (!b.closed || (from <= b.open && b.open < to) == (from <= b.close && b.close < to)) continue;
            from = std::min(from, b.open);
            to = std::max(to, b.close + 1);
            extended = true;
        }
    }
    return {from, to};
}

static void eraseBetween(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to) {
    const Formula before = structureOf(text);
    std::tie(from, to) = wholeScripts(before, from, to);
    const bool erasedStar = part(text, from, to) == "*"; // then joining is what's wanted
    // Parentheses that don't show would appear if nothing was left in them.
    for (const Bracket& b : before.brackets) {
        if (!b.hidden || b.open + 1 != from || b.close != to || contains(ghosts, b.open) || contains(ghosts, b.close) ||
            isOneOf(std::string_view(text).substr(std::size_t(b.close) + 1, 1), "+-"))
            continue;
        eraseAt(text, ghosts, b.open, b.close + 1 - b.open);
        caret = {b.open};
        return;
    }
    eraseAt(text, ghosts, from, to - from);
    const Formula f = structureOf(text);
    // Without what was between them, what's next to a fraction mustn't become part of it.
    for (const Fraction& p : before.fractions) {
        if (erasedStar || p.derivative) break;
        const bool left = p.end == from && !isInBottom(before, p, caret);
        const bool right = p.start == to && !isInTop(before, p, caret);
        if (!left && !right) continue;
        const int start = left ? p.start : from, end = left ? from : from + p.end - to;
        if (std::any_of(f.fractions.begin(), f.fractions.end(),
                        [&](const Fraction& q) { return q.start == start && q.end == end; }))
            continue;
        insertAt(text, ghosts, from, "*");
        caret = left ? outermost(structureOf(text), from) : Caret{from};
        tidyInFront(text, caret, ghosts, false);
        return;
    }
    // What's left after 2^3+4 without its + mustn't join the power.
    const Script* joined = nullptr;
    for (const Script& s : before.scripts) {
        if (s.braces || s.end != from || isIn(before, s, caret)) continue;
        for (const Script& t : f.scripts)
            if (t.mark == s.mark && t.end > s.end) joined = &s;
    }
    if (joined) {
        const std::string joining = text;
        addBraces(text, *joined);
        follow(joining, text, ghosts);
        caret = {from + 2};
        return;
    }
    // Stay inside of what the caret was in.
    Caret result{from};
    for (const Script* s : f.endingAt(from)) {
        if (std::any_of(before.scripts.begin(), before.scripts.end(), [&](const Script& t) {
                return t.mark == s->mark && isIn(before, t, caret);
            }))
            break;
        ++result.outside;
    }
    if (caret.outside < 0) {
        result.outside = std::max(caret.outside, inFront(f, from).outside);
    } else if (result.outside == scriptsTo(f, from)) {
        for (const Fraction* part : f.fractionsTo(from)) {
            if (std::any_of(before.fractions.begin(), before.fractions.end(), [&](const Fraction& p) {
                    return p.start == part->start && p.bottomBegin == part->bottomBegin &&
                           isInBottom(before, p, caret);
                }))
                break;
            ++result.outside;
        }
    }
    result.typedBrace = caret.typedBrace;
    caret = result;
    tidyInFront(text, caret, ghosts, false);
}

void eraseRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to) {
    eraseBetween(text, caret, ghosts, from, to);
    if (!isNote(text)) joinScripts(text, caret, ghosts);
}

Caret moveSideways(const Formula& f, Caret caret, int direction) {
    const int position = caret.position, end = int(f.stops.size()) - 1;
    // As in Desmos, the top is the way into a fraction from both sides, and both of its parts
    // lead out of it. Only Up and Down go from one to the other, which is also how it is with a
    // subscript and a superscript in the same place.
    const Script* s = innermost(f, caret);
    const Script* other = s ? partner(f, *s) : nullptr;
    if (direction < 0) {
        if (const Fraction* part = fractionBefore(f, caret)) return atTopEnd(f, *part);
        if (caret.outside > 0) return {position, caret.outside - 1};
        for (const Fraction* part : f.fractionsTo(position)) // after a ) that doesn't show
            if (part->bottomHidden) return moveSideways(f, atBottomEnd(f, *part), direction);
        if (caret.outside > inFront(f, position).outside) return {position, caret.outside - 1};
        for (const Fraction& part : f.fractions)
            if (part.bottomBegin == position || (part.topHidden && part.topBegin == position))
                return before(f, part);
        if (other && !isLow(*s) && position == s->begin) return outermost(f, other->mark);
        return position == 0 ? caret : outermost(f, f.reachable(position - 1, -1));
    }
    if (const Fraction* part = fractionAfter(f, caret)) return atTopStart(f, *part);
    if (caret.outside < outermost(f, position).outside) return {position, caret.outside + 1};
    for (const Fraction* part : f.fractionsFrom(position)) // before a ( that doesn't show
        if (part->topHidden) return moveSideways(f, atTopStart(f, *part), direction);
    for (const Fraction& part : f.fractions)
        if (part.topEnd == position || (part.bottomHidden && part.bottomEnd == position))
            return after(f, part);
    if (other && isLow(*s) && position == s->end) return after(f, *s);
    return position == end ? caret : inFront(f, f.reachable(position + 1, 1));
}

std::optional<Caret> moveVertically(const Formula& f, Caret caret, bool up) {
    auto fits = [&](const Script* s) {
        return s && s->kind != Script::Radicand && isLow(*s) != up;
    };

    // Into something next to the caret, first on its right
    if (const Script* s = scriptAfter(f, caret)) {
        if (!fits(s)) s = partner(f, *s);
        if (fits(s)) return Caret{s->begin};
    }
    if (const Fraction* part = fractionAfter(f, caret))
        return up ? atTopStart(f, *part) : inFront(f, part->bottomBegin);
    if (const Script* s = scriptBefore(f, caret)) {
        if (!fits(s)) s = partner(f, *s);
        if (fits(s)) return atEnd(f, *s);
    }
    if (const Fraction* part = fractionBefore(f, caret))
        return up ? atTopEnd(f, *part) : atBottomEnd(f, *part);

    // Otherwise, to the other part of the innermost thing around it that has one there
    const float x = f.stopAt(caret).x;
    int least = INT_MAX;
    std::optional<Caret> result;
    for (const Fraction& part : f.fractions) {
        const int begin = up ? part.bottomBegin : part.topBegin;
        const int end = up ? part.bottomEnd : part.topEnd;
        if (!(up ? isInBottom(f, part, caret) : isInTop(f, part, caret)) || end - begin >= least) continue;
        least = end - begin;
        result = Caret{f.nearestStop(x, up ? part.topBegin : part.bottomBegin,
                                     up ? part.topEnd : part.bottomEnd)};
    }
    for (const Script& s : f.scripts) {
        if (s.kind == Script::Radicand || isLow(s) != up || !isIn(f, s, caret) ||
            s.end - s.begin >= least)
            continue;
        least = s.end - s.begin;
        if (s.kind == Script::Index) {
            const Script* radicand = radicalOf(f, s).radicand;
            if (radicand) result = Caret{f.nearestStop(x, radicand->begin, radicand->end)};
            continue;
        }
        if (const Script* other = partner(f, s)) {
            result = Caret{f.nearestStop(x, other->begin, other->end)};
            continue;
        }
        // Out of it: after it from its end, otherwise before it
        // (an inner one that also ends there may have a brace in between).
        const bool last = caret.position >= s.end - bracesBefore(f, s);
        result = last ? after(f, s) : outermost(f, s.mark);
    }
    return result;
}

bool openScript(std::string& text, Caret& caret, Ghosts& ghosts, bool up) {
    const std::string before = text;
    if (!(up && addIndex(text, caret)) && !addLimit(text, caret, up)) return false;
    follow(before, text, ghosts);
    return true;
}

} // namespace desmic
