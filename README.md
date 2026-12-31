# desmic

vibecoded graphing calculator that's a lot like desmos because I didn't like that it was online only and dragging a point is slow

## Download

The [builds](builds) folder has programs for Windows and Linux that need no installation.

## Build

Needs a C++20 compiler, CMake 3.24+, SDL 3.2+ and OpenGL 3.3. Dear ImGui is
downloaded the first time you configure; after that, building works offline.

    cmake -B build -G Ninja
    cmake --build build
    ./build/desmic

On Windows, this also downloads SDL and makes a single `desmic.exe` with everything in it.
`-DDESMIC_STANDALONE=ON` does the same on Linux. To build the Windows version on Linux, see
`cmake/windows.cmake`; `builds/build.sh` makes everything in the builds folder.

With GCC and Clang, the program uses AVX2 by itself where the CPU has it. Add
`-DDESMIC_NATIVE=ON` to optimize all of it for your own CPU. Run the tests with
`ctest --test-dir build`, and time the plotter with `./build/desmic_tests --bench`.
`tests/ui/run.py` tests the interface with simulated input; it needs Python and Xvfb.

## What you can type

| Example | Result |
| --- | --- |
| `y = sin(x)/2`, `x^2 - 1`, `x = y^2` | curve |
| `x^2 + y^2 = 9` | implicit curve |
| `y < x^2`, `1 <= x^2 + y^2 < 4` | shaded region; edges that aren't included are dashed |
| `y = x^2 {x > 0}`, `y = x^2 {y < 4}` | only the part where the condition holds |
| `{x < 0: -x, x < 2: x^2, 4}` | piecewise: the first condition that holds decides |
| `(cos(t), sin(2t))` | parametric curve; set the range of t below it |
| `r = 1 + cos(theta)` | polar curve; set the range of θ below it |
| `(1, 2)` or `(1, 2), (3, a)` | points |
| `A = (1, 2)` | named point |
| `(1-t)A + tB` | parametric curve made from points; here, the segment from A to B |
| `f(t) = (cos(t), sin(t))` | function giving a point, drawn as a parametric curve |
| `a = 2` | variable with a slider |
| `f(x) = x^2 + a`, then `f(3)` or `y = f(x - 1)` | function |
| `5! / 3` | value |
| `sqrt(x)`, `cbrt(x)`, `root(5, x)` | square root, cube root, fifth root, which is `x^(1/5)` |
| `y = [1, 2, 3] sin(x)` | a curve for each item of the list |
| `f'(x)`, `d/dx x^3`, `d^2/dx^2 sin(x)` | derivative |
| `sum_{n=1}^{10} x^n/n!`, `prod_{k=1}^{5} k` | sum, product |
| `int_{0}^{x} sin(t^2) dt` | integral; limits can be `infty` |
| `y_1 ~ m x_1 + b` | regression |
| `" text` | note |

Restrictions work on anything drawn. Several in a row must all hold, as in
`{x > 0}{y > 0}`; separated by commas, as in `{x < 0, x > 1}`, any one is enough.
`<=`, `>=`, `≤` and `≥` all work. `r = 2` without θ defines a variable, so it can
have a slider; write `r = 2 + 0theta` for the circle.

Points can be used in expressions: add and subtract them, multiply or divide them by
numbers, and take `A.x`, `A.y`, `distance(A, B)`, `midpoint(A, B)` or `|A|`, the
distance from the origin. Functions can take and give points, as in `M(P) = (P + A)/2`.
`(x, y)` works as a point in equations, so `distance((x, y), A) = 2` is a circle around
A. In a point, `t` is the parameter of a curve unless you define it: add `t = 0.5` and
`(1-t)A + tB` becomes a point that the slider moves along the segment.

A line with a derivative has a "Write out derivative" button. It adds a copy of the line below, with
a formula in place of the derivative: `y = f'(x)` becomes `y = 2a x` if `f(x) = a x^2`. Sliders and
points keep their names there, so the copy moves along with them. If the line is a definition, such
as `g(x) = f'(x)`, the copy gets a name that isn't used yet, like `g_1`. The copy doesn't change
if you edit f later. The derivative of a factorial can't be written this way.

Letters next to each other multiply, so names are one letter plus an optional
subscript: `a`, `a_1`, `v_{max}`. Implicit multiplication binds tighter than
division: `1/2x` is `1/(2x)`. A sum or product takes everything up to the next `+` or
`-`. Angles are in radians, unless you pick degrees in the settings.

Expressions are shown the way you'd write them by hand while you type them as text.
Parentheses around the parts of a fraction, as in `(x+1)/(x-1)`, and braces around a
superscript or subscript, as in `x^{2n}`, disappear from view. To see the plain text
instead, turn off "Formatted math" in the settings.

After `^` or `_`, what you type goes into the superscript or subscript until you leave it
with Right or Down. So for x²/3, type `x^2`, Right, `/3`; without Right, the exponent is
2/3. Typing `+`, `-`, `=`, a space or the closing bracket of something around it
also leaves a superscript. If you type its braces yourself, only `}` does. The arrow keys
work as in Desmos: Up and Down go into the superscript or subscript next to the cursor, back
out of it, and between the top and bottom of a fraction. Backspace after a superscript goes
into it.

Left and Right leave a fraction from either of its parts, so there's no need to go through the
bottom to get past it, and they enter it at the top. Up and Down go between the two. What you
type next to a fraction stays out of it. If that multiplies it, a `*` appears in between: type
`1/2`, Right, `x` for `1/2*x`, since `1/2x` is `1/(2x)`.

Brackets come in pairs, as in Desmos: type `(`, `[`, `{` or `|`, and the closing one appears
at the end of the expression, or of the part of it that you're in. It's faint until you
type it, which puts it where the cursor is, or type something after it. A closing one without
an opening one works the same way to the left. Erasing one of a pair makes it faint again,
and erasing the other one too removes both. With something selected, typing a bracket puts a
pair around it.

Typing `sqrt`, `cbrt` or `root` (or `nthroot`) opens a radical, and as in Desmos,
everything goes into it until you leave it with Right or with a closing parenthesis. There's
no need to type parentheses; if you do, they show. Which root it is can be edited: `cbrt`
becomes `root(3, ...)`, and Up or Backspace at the start of what's under a radical goes to
its small number. In a square root, Up there makes room for one, unless there's something
else above, such as the top of a fraction. Erase the number, and Backspace again, to get a
square root back.

### Lists

| Example | Result |
| --- | --- |
| `L = [1, 4, 9]`, `[1...10]`, `[0, 0.5...3]` | list, range, range with a step |
| `L^2 + 1`, `sin(L)` | applied to each item; with several lists, up to the shortest |
| `(L, L^2)` | list of points |
| `L[2]`, `L[2...4]`, `L[2...]`, `L[L > 3]` | one item, some of them, those that match |
| `[n^2 for n = [1...5]]`, `[(a, b) for a = L, b = L]` | built from other lists |
| `length`, `total`, `mean`, `median`, `min`, `max` | `mean(L)` and `L.mean` both work |
| `stdev`, `stdevp`, `var`, `varp`, `mad`, `quantile(L, 0.9)`, `corr`, `cov`, `covp` | statistics |
| `sort(L)`, `sort(L, by)`, `unique`, `join(L, M)`, `repeat(L, 3)` | rearranged |

A list can have up to 10000 items, and a line up to 500 curves.

### Tables and regressions

The + menu at the top left adds a table, and so does typing `table` and pressing Enter. The columns are
lists that you can use anywhere by the name at the top. Each column after the first is
plotted against the first; click its dot for color, style and connecting lines. If the
top of a column is an expression such as `x_1^2`, it fills in the values. You can drag
the points, and paste cells from a spreadsheet. Right-click the top of a column to
delete it.

In a regression, names that aren't defined yet are the ones to find. They can be used in
other expressions afterwards.

## Files

The File menu, or Ctrl+N, Ctrl+O, Ctrl+S and Ctrl+Shift+S, handles files. You can
also drop a file on the window or run `desmic graph.desmic`. Files are plain text.

Started without arguments, desmic continues where you left off, including changes you
haven't saved to a file. That session is kept in `~/.local/share/desmic` on Linux
and `%APPDATA%\desmic` on Windows.
Started with a file or expressions, it leaves the session alone and asks about
unsaved changes when you quit.

## Controls

**Rows.** There's always a blank line at the end to write in. Enter goes to a new line
below, Backspace in an empty one deletes it, and Up/Down move between them. The + menu at
the top left adds an expression, note or table below the line you were in or whose curve you
clicked, or at the end if you've clicked an empty part of the graph since. Click the dot at the left to hide or show a graph, right-click it for
color, opacity, fill, line and point styles, and drag it to reorder.

**Undo.** Ctrl+Z, and Ctrl+Y or Ctrl+Shift+Z to redo, or the arrows at the top. This
covers everything in the expression list: adding, deleting, moving and editing rows,
dragging points and sliders, and styles. Moving and zooming the graph are steps too, where a
drag, a pinch or scrolling without a pause is a single one. If you undo some editing and then
move the graph, you can still redo the editing. Opening a file starts over.

**Sliders.** Click either bound to set the minimum, maximum and step. The triangle
plays the slider. The same menu, which also opens by right-clicking the triangle, has how it
plays: back and forth, repeating from the minimum, once, or endlessly beyond the maximum. The
speed goes from 0.1x to 10x, where 1x takes four seconds from one bound to the other.

**Graph.**

| Action | Effect |
| --- | --- |
| Drag / scroll | pan / zoom |
| Shift+scroll | zoom only the axis that the mouse is close to |
| Shift+drag | stretch whichever axis you drag along |
| Drag a point | moves it, if its coordinates are numbers or slider variables; those have a ring |
| Click a curve | shows where it meets the others, as gray dots |
| Click a dot | keeps its coordinates visible, or hides them again |
| Hover over a curve, point or dot | shows coordinates, as `(t, (x, y))` on parametric curves |

The dots also show while you type in the curve's line in the list. Click an empty part of the
graph to hide them. They're there for every kind of curve, including the edges of
inequalities and the curves of a list, but not where two curves run along each other or
meet too often to tell the dots apart.

Scrolling zooms around the mouse. Close to the origin, zooming in keeps the origin in place
instead, and zooming out moves it toward the mouse.

While you hold Shift close to an axis, it's blue, and scrolling zooms only that one. Away
from both axes, Shift+scroll does nothing. Once you start, it stays with that axis until
you let go of Shift or move the mouse away.

**Touchscreen.** Pinch to zoom and pan with two fingers. With both fingers on an axis,
only that axis stretches. One finger pans, or drags a point. In the list, slide a finger
to scroll, and hold it on a dot for color and style.

"1:1" appears when the axes have different scales and makes them equal again.

**Settings.** Grid lines, polar grid, numbers, radians or degrees, and for each axis its
range, label, logarithmic scale and the step between lines, which can be something like
`pi/2`. These are saved with the graph. "Theme" sets the colors of the background, grid,
text and the six graph colors for the whole app, starting from the light or dark ones.
"Expression size" is the size of the text in the expression list, also for the whole app.

"Advanced" has "Expression simplification", which is on unless you turn it off. It calculates
integrals, sums and powers in faster ways where there are any, for example with
`(e^(x y)-1)/(x y)` instead of `int_0^1 e^(t x y) dt`. It also fills in waves that go up and down
within a pixel, such as `sin(1000x)`, instead of following them, and skips the parts of the view
where an equation or inequality can't have an edge. Graphs should look the same
without it, only slower and with less of such waves, so turning it off is a way to check them.
This is for the whole app too.

"Plot detail", also there, helps when a very dense pattern has parts missing or shows shapes
that shouldn't be there, as `tan(3000x)` or `cos(3(x^2+y^2))=0` do at 1x. Functions and
parametric curves may then be evaluated at more places before desmic gives up on following
them, and equations and inequalities are checked on a finer grid: every 4 pixels at 1x, and
every pixel at 4x. Dense graphs can take up to 16 times as long to plot at 4x.

"Remember plots", also there and on unless you turn it off, keeps plots in a compact form, so
that undo, redo and going back to an earlier view or slider position show them right away.
While you use a slider, or have the mouse on it, the plots for its other positions are
calculated ahead of time. All of this can use up to 256 MB of memory. Turning it off frees that.

## Layout

- `parser` turns text into a syntax tree, and `compiler` turns that into a `Program`; lists,
  derivatives and simplification happen there
- `integrals` finds formulas for integrals, such as `(e^(x y)-1)/(x y)` for
  `int_0^1 e^(t x y) dt`, which are much faster to plot than adding up the integrand
- `writer` turns what `compiler` has calculated back into text, such as the formula of a derivative
- `expression` works out what each line means: a curve, points, a slider, a table...
- `program` is the bytecode evaluator, which works on blocks of points; `vector_math` has
  the sine, exponential and so on of many values at once for it
- `regression` finds the best values for a regression
- `formula` lays out expressions for display, and `formula_edit` edits their text accordingly
- `plot` turns a curve into line segments and triangles; `plotter` runs that on worker
  threads, and `parallel` divides a slow plot between several
- `ranges` finds out where an equation can't have a solution, so that `plot` can skip that
- `trace` finds the exact coordinates to show when hovering over a curve
- `plot_cache` remembers plots, and `packed` makes them small for that
- `intersections` finds where curves meet, starting from their plots; `plotter` runs that too
- `document` reads and writes files; `history` keeps the steps for undo
- `curve_renderer` draws the results with OpenGL
- `app.h` is the interface: `panel` has the expression list, `table` tables,
  `formula_input` the text fields, `graph` the graph, `settings` the settings and theme,
  and `files` saving, loading and the session
- `main` sets up the window and runs the event loop
