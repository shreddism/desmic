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
division: `1/2x` is `1/(2x)`. Angles are in radians.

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
"Settings" has the grid options and exact axis ranges.

## Layout

- `expression` parses the list and compiles it to a `Program`
- `program` is the bytecode evaluator, which works on blocks of points
- `plot` turns a curve into line segments and triangles; `plotter` runs that on worker
  threads
- `document` reads and writes files; `history` keeps the steps for undo
- `curve_renderer` draws the results with OpenGL
- `app.h` is the interface: `panel` has the expression list, `graph` the
  graph, and `files` saving, loading and the session
- `main` sets up the window and runs the event loop
