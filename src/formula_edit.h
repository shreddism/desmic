// Editing the text of an expression through its formula, with the caret moving in and out of
// scripts as in Desmos. The braces around scripts are looked after here, as they don't show.
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "formula.h"

namespace desmic {

// Brackets that were added to go with one that was typed, by their positions. They're in the
// text like any other, but until something is typed after them, typing one moves them there.
using Ghosts = std::vector<int>;

// Next to a fraction, a * keeps what's typed out of it, as 1/2x would mean 1/(2x).
//
// Types one character. ^ and _ open a script, which takes in what follows until the caret
// leaves it, or until something that can't belong to it, such as + at the end of a power.
// Anything can only have one of each: another one joins the first. Without anything that it could
// belong to, it isn't typed at all. The last letter of sqrt, cbrt or root opens a radical. Brackets come in pairs: the other one
// is a ghost at the far end of what the caret is in.
void typeCharacter(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view character);
// Puts brackets around a range, if `character` is one. Otherwise returns false.
bool wrapRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to,
               std::string_view character);
// Makes a range the top of a new fraction, with the caret at its bottom. Returns false if it can't.
bool divideRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to);
// Inserts text as it is.
void insertText(std::string& text, Caret& caret, Ghosts& ghosts, std::string_view inserted);
// Backspace if `direction` is -1, Delete if it's 1. Returns false, and does nothing, if
// deleting the next character is all there is to it. Erasing one of two brackets makes it a
// ghost, and erasing the other one as well removes both.
bool eraseSpecial(std::string& text, Caret& caret, Ghosts& ghosts, int direction);
// Erases a range, along with all of any script or brackets that it only partly includes.
void eraseRange(std::string& text, Caret& caret, Ghosts& ghosts, int from, int to);
// Extends a range so that it doesn't include just one of two brackets, or of a script's braces.
std::pair<int, int> wholeScripts(const Formula& formula, int from, int to);

// Left if `direction` is -1, Right if it's 1
Caret moveSideways(const Formula& formula, Caret caret, int direction);
// Up and Down: between the parts of a fraction, and in and out of scripts. Returns nothing if
// there's nowhere to go.
std::optional<Caret> moveVertically(const Formula& formula, Caret caret, bool up);
// Up and Down where there could be something that isn't there yet: the index of a radical, which
// makes it root(3, x), or root(, x) for a square root, and the limits of an integral, sum or product.
// Returns false, and does nothing, if the caret isn't there.
bool openScript(std::string& text, Caret& caret, Ghosts& ghosts, bool up);
// After everything that ends at a position, and before everything that starts there
Caret outermost(const Formula& formula, int position);
Caret inFront(const Formula& formula, int position);
// Just the structure of a formula, for text that isn't shown yet
Formula structureOf(std::string_view text);

} // namespace desmic
