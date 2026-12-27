# desmic

vibecoded graphing calculator because I didn't like that it was online only and dragging a point is slow

## Build

Needs a C++20 compiler, CMake 3.24+, SDL 3.2+ and OpenGL 3.3. Dear ImGui is
downloaded the first time you configure; after that, building works offline.

    cmake -B build -G Ninja
    cmake --build build
    ./build/desmic

Add `-DDESMIC_NATIVE=ON` to optimize for your own CPU. Run the tests with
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

Letters next to each other multiply, so names are one letter plus an optional
subscript: `a`, `a_1`, `v_{max}`. Implicit multiplication binds tighter than
division: `1/2x` is `1/(2x)`. A sum or product takes everything up to the next `+` or
`-`. Angles are in radians, unless you pick degrees in the settings.

Expressions are shown the way you'd write them by hand while you type them as text.
Parentheses and braces that only group, as in `(x+1)/(x-1)` or `x^(2n)`, disappear from
view. Up and Down move between the top and bottom of a fraction. To see the plain text
instead, turn off "Formatted math" in the settings.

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

"+ Table" adds a table, and so does typing `table` and pressing Enter. The columns are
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
haven't saved to a file. That session is kept in `~/.local/share/desmic` on Linux.
Started with a file or expressions, it leaves the session alone and asks about
unsaved changes when you quit.

## Controls

**Rows.** Enter adds a row, Backspace in an empty row deletes it, and Up/Down move
between rows. Click the dot at the left to hide or show a graph, right-click it for
color, opacity, fill, line and point styles, and drag it to reorder.

**Undo.** Ctrl+Z, and Ctrl+Y or Ctrl+Shift+Z to redo, or the arrows at the top. This
covers everything in the expression list: adding, deleting, moving and editing rows,
dragging points and sliders, and styles. Opening a file starts over.

**Sliders.** Click either bound to set the minimum, maximum and step. The triangle
plays the slider back and forth.

**Graph.**

| Action | Effect |
| --- | --- |
| Drag / scroll | pan / zoom |
| Shift+scroll | zoom the x axis, or the y axis when the mouse is over it |
| Ctrl+scroll | zoom the y axis |
| Shift+drag | stretch whichever axis you drag along |
| Drag a point | moves it, if its coordinates are numbers or slider variables; those have a ring |
| Hover over a curve or point | shows coordinates, as `(t, (x, y))` on parametric curves |

While you hold Shift over the graph, the axis that scrolling would zoom is blue. Once you
start, it stays with that axis until you let go of Shift or move the mouse away.

**Touchscreen.** Pinch to zoom and pan with two fingers. With both fingers on an axis,
only that axis stretches. One finger pans, or drags a point. In the list, slide a finger
to scroll, and hold it on a dot for color and style.

"1:1" appears when the axes have different scales and makes them equal again.

**Settings.** Grid lines, polar grid, numbers, radians or degrees, and for each axis its
range, label, logarithmic scale and the step between lines, which can be something like
`pi/2`. These are saved with the graph. "Theme" sets the colors of the background, grid,
text and the six graph colors for the whole app, starting from the light or dark ones.

## Layout

- `parser` turns text into a syntax tree, and `compiler` turns that into a `Program`; lists,
  derivatives and simplification happen there
- `expression` works out what each line means: a curve, points, a slider, a table...
- `program` is the bytecode evaluator, which works on blocks of points
- `regression` finds the best values for a regression
- `formula` lays out expressions for display
- `plot` turns a curve into line segments and triangles; `plotter` runs that on worker
  threads
- `document` reads and writes files; `history` keeps the steps for undo
- `curve_renderer` draws the results with OpenGL
- `app.h` is the interface: `panel` has the expression list, `table` tables,
  `formula_input` the text fields, `graph` the graph, `settings` the settings and theme,
  and `files` saving, loading and the session
- `main` sets up the window and runs the event loop
