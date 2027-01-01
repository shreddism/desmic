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

The f(x) button at the top lists every function, with a search. Choosing one types it where the
cursor was.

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
There, you can also turn on [complex numbers](#complex-numbers) and switch to [3D](#3d).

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

There's only one superscript and one subscript for anything, and the subscript comes first. In which order
you type them makes no difference: `x^2`, Right, `_1` is `x_1^2`. Another one continues the first, and
without anything that it could belong to, `^` or `_` does nothing. Up and Down go between the limits of an
integral, sum or product, and from its symbol to either. If one isn't there yet, they make room for it, so
you can type `int_0`, Up, `1`, Right, `x dx`.

`+`, `-`, `*` and `/` stay in the part of a fraction that you're in: `1/x+2` is typed as 1/(x+2), and
for 1/x+2, press Right before the `+`. A `/` there makes a fraction of what's to its left, up to the
operator before it, and one to the right of a whole fraction puts that at the top of a new one. With
nothing to its left, you begin at the top, and with something selected, that becomes the top. `=`, a
comma, or the closing bracket of something around a fraction leaves its bottom by itself.

Left and Right leave a fraction from either of its parts, so there's no need to go through the
bottom to get past it, and they enter it at the top. Up and Down go between the two. In the same way, Right
at the end of a subscript goes past a superscript above it, and Left at the start of that goes past both. What you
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
| `quartile(L, 1)`, `stats(L)`, `spearman(L, M)` | quartile, minimum to maximum at once, correlation of ranks |
| `sort(L)`, `sort(L, by)`, `shuffle(L)`, `unique`, `join(L, M)`, `repeat(L, 3)` | rearranged |

A list can have up to 10000 items, and a line up to 500 curves.

### Statistics

| Example | Result |
| --- | --- |
| `histogram(L)`, `histogram(L, 0.5)`, `dotplot(L)` | bars or dots; the second number is the width of the bins |
| `boxplot(L)`, `boxplot(L, 3, 1)` | box plot; its height in the graph and how thick it is |
| `normaldist(0, 1)`, `tdist(5)`, `chisqdist(4)`, `uniformdist(0, 1)` | distribution, drawn as its density |
| `binomialdist(10, 0.5)`, `poissondist(4)`, `geodist(0.3)` | the same for whole numbers, drawn as points |
| `D.pdf(x)`, `D.cdf(1)`, `D.cdf(-1, 1)`, `D.inversecdf(0.9)`, `D.mean` | values of a distribution D |
| `random()`, `random(5)`, `random(L, 5)`, `random(D, 5)` | random numbers from 0 to 1, from a list or from a distribution |
| `ttest(L)`, `ttest(L, M)`, `ttest(20, 5.1, 2)` | t-test; the last one is given the size, mean and standard deviation |
| `ztest(L, 2)`, `ztest(L, M, 2, 3)` | z-test with known standard deviations |
| `zproptest(14, 20)`, `zproptest(14, 20, 9, 22)` | test of proportions: successes and trials |
| `chisqtest([10, 20], [15, 12])`, `chisqgof(observed, expected)` | chi-squared tests: of independence, with a list for each row, and of fit |
| `T.null(5)`, `T.p`, `T.pleft`, `T.pright`, `T.score`, `T.dof`, `T.stderr`, `T.estimate` | another null hypothesis for a test T, and its results |
| `T.conf(0.95)`, `T.conf(0.95).lower` | confidence interval, and one end of it |

A test on its own line shows all its results. The null hypothesis is 0 unless you change it, or 0.5
for a single proportion. Comparing two samples with `ttest` doesn't assume that they have the same
variance. Each of these also works the other way around, as in `cdf(D, 1)`.

A variable like `a = random()` has the same value everywhere. "New random numbers", below lines with
something random, changes all of them. With a seed, as in `random(5, 1)` or `random(L, 5, 1)`, the
numbers always stay the same.

### Shapes and colors

`polygon((0, 0), (3, 0), (1, 2))` is a filled shape, and also takes a list of points. `rgb(200, 80, 0)`,
`hsv(30, 1, 0.8)`, `oklab(0.7, 0.1, 0.1)` and `oklch(0.7, 0.15, 60)` are colors. Give one a name, as in
`C = rgb(200, 80, 0)`, to choose it in the menu of a row's dot. For points, it can be a list with a
color for each.

### Geometry

These do the same as the tools in Desmos's geometry tool. Like points, they can have names, be in lists
and be what functions take and give, as in `T(P) = rotate(P, A, 90°)`.

| | |
|---|---|
| `segment(A, B)`, `line(A, B)`, `ray(A, B)`, `vector(A, B)` | straight lines; a ray begins at A |
| `circle(A, 2)`, `circle(A, B)` | circle around A with that radius, or through B |
| `arc(A, B, C)` | part of a circle, from A through B to C |
| `polygon(A, B, C)`, `triangle(A, B, C)` | filled |
| `parallel(s, P)`, `perpendicular(s, P)` | line through P, where s is a line, segment, ray or vector |
| `anglebisector(A, B, C)` | ray from B that divides the angle there in half; also takes an angle |
| `midpoint(A, B)`, `midpoint(s)` | the middle |
| `intersection(s, c)` | where two lines, circles or arcs meet, or would if they were longer |
| `strictintersection(s, c)` | only where they really do |
| `glider(c, 0.25)` | point at that part of the way, which you can drag along c |
| `angle(A, B, C)`, `directedangle(A, B, C)` | angle at B, drawn with a mark; a directed one is negative if it's clockwise |
| `angles(p)`, `directedangles(p)` | all those inside a polygon, as a list |
| `coterminal(a)`, `supplement(a)` | the same angle the other way around, and what's left up to a straight line |
| `p.area`, `p.perimeter`, `p.vertices`, `p.segments` | of a polygon; a circle has the first two |
| `c.center`, `c.radius`, `s.length`, `s.start`, `s.end` | of a circle, arc, segment or vector |
| `translate(p, A, B)`, `translate(p, v)` | moves p as far as from A to B, or along a vector |
| `rotate(p, A, 90°)` | turns p around A, counterclockwise |
| `dilate(p, A, 2)` | makes p larger, with A staying in place |
| `reflect(p, s)` | mirrors p at a line |

`area(p)` is the same as `p.area`, and so on. An angle is a number too, so `sin(angle(A, B, C))` works. It's in
radians or degrees, as in the settings, while `30°` always means degrees.

Two circles, or a line and a circle, can meet twice. `intersection(a, b)` is one of the places, and
`intersection(b, a)` or `intersection(a, b, 2)` the other. `intersection(a, b, [1, 2])` is both. With a line, the
first is where it enters the circle, going from its first point to the second.

With a glider's number you can also use a slider, as in `glider(c, a)`, which then moves when you drag the point.
On a line, 0 and 1 are the points it was made with. On a circle, it starts on the right.

Most of this also works in [3D](#3d): all but circles and directed angles can have points with three coordinates.
There, `rotate(p, line(A, B), 90°)` turns around a line, `reflect` also takes a triangle for the plane it's in,
and `intersection` finds where lines meet each other, a triangle's plane or a sphere.

### Actions

`a -> a + 1` changes the definition of a when you press "Run" below it. "Repeat" goes on by itself,
with as many milliseconds in between as you like. Several with commas between them, as in
`a -> b, b -> a`, happen at once. `{a < 5: a -> a + 1, a -> 0}` depends on a condition, and `A = a -> 0`
gives an action a name to use in others. Write one next to "On click" in the menu of a row's dot, and
clicking its points, curve or filled part in the graph runs it. The bounds of a slider hold if you
chose them.

### Complex numbers

"Complex mode" in the settings makes `i` the imaginary unit. If you type `i` without it, there's a button
that turns it on. Complex numbers are drawn as points: `z = 1 + 2i` is at (1, 2). You can drag it, also
if it's written with sliders, as in `a + b i`. Lists like `e^(2pi i [0...4]/5)` are several points,
and with t, as in `e^(i t)`, they are a curve.

- `real(z)`, `imag(z)`, `conj(z)`, `arg(z)` and `|z|` are the parts, the conjugate, the angle and the size.
- Powers, roots, logarithms, and trigonometric and hyperbolic functions work with complex numbers, and so
  do sums, products, integrals, lists, conditions with `=`, `polygon` and actions. Things that need an order,
  like `<`, `max` and `floor`, need real numbers.
- `sqrt(-1)` is `i`, and `ln(-1)` is `i pi`. Roots are the principal ones, so `(-8)^(1/3)` is `1 + 1.73i`
  rather than -2, and `y = x^(1/3)` ends at 0.
- To define functions, write `f(z) = z^2 + 1`, and then `f(1 + i)` or `f'(1 + i)`. For functions
  that don't have a derivative, like `conj(z)`, it's the Wirtinger derivative.
- Equations and inequalities need real numbers on both sides. Use `x + i y` for the point in the plane:
  `real(f(x + i y)) = 1`, `|f(x + i y)| < 2`.

Angles are always in radians then, and nothing else can be called i, except in a sum like
`sum_{i=1}^{5} i^2`, a list or the parameter of a function.

### 3D

"3D mode", next to "Advanced" in the settings, goes to a graph where z is the third coordinate, and "2D mode"
in the same place goes back. The two are separate graphs. Each has its own expressions, settings, file and
steps to undo, and is as you left it when you return. Expressions work the same in both. If a line in 2D
needs the third coordinate, "Graph in 3D mode" below it adds the line to the 3D graph.

| Example | Result |
| --- | --- |
| `z = x^2 - y^2`, `sin(x) cos(y)` or `f(x, y) = x y` | surface |
| `x^2 + y^2 + z^2 = 9`, `y = z^2` | surface |
| `x^2 + y^2 < z`, `0 < z < 1` | solid |
| `z = x {x^2 + y^2 < 4}` | only the part where the condition holds |
| `(1, 2, 3)` | point; `A.z` is its height |
| `(cos(t), sin(t), t/5)` | curve |
| `(cos(u), sin(u), v)` | surface with two parameters, whose ranges are below it |
| `r = 2 + sin(z)`, `z = r cos(theta)` | cylindrical coordinates: the distance from the z axis, the angle around it, and z |
| `rho = 1 + cos(phi)` | spherical coordinates: the distance from the origin, `theta` around the z axis, and `phi` down from it |
| `sphere((0, 0, 1), 2)`, `vector(A, B)`, `triangle(A, B, C)` | shapes, and most others from [Geometry](#geometry) |
| `polyhedron(A, B, C, D, A, B)` | triangles between each point and the two before it |
| `A * B`, `A cross B` or `A × B` | dot and cross product |

`polygon` connects its last point to the first, while `polyhedron` only goes on from the last two. So
`polyhedron(A, B, C, D, A, B)` looks the same as `polygon(A, B, C)`, `polygon(B, C, D)`, `polygon(C, D, A)` and
`polygon(D, A, B)`, which is a closed shape. It also takes a list of points, and gives a list of triangles: with a
name, as in `P = polyhedron(...)`, `P[1]` is the first and `total(P.area)` the area of the surface.

What has no z in it is in the plane where z is 0, such as `y = x^2` or `(1, 2)`. To have it for every z,
turn on "Extend to 3D" in the menu of the row's dot, or add `+ 0z`. `r = 2` still defines a variable, so
write `r = 2 + 0z` for a cylinder.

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
also drop a file on the window. Files are plain text. Those for 2D end in `.desmic` and those for
[3D](#3d) in `.desmic3d`. Opening one switches to its mode and replaces the graph there, but not the
one in the other mode. 3D graphs from before that, in `.desmic` files, still open, and get the new
ending when you save them.

| Command | Starts with |
| --- | --- |
| `desmic` | where you left off, including changes you haven't saved to a file |
| `desmic --3d` | the same, in 3D mode |
| `desmic graph.desmic` or `desmic graph.desmic3d` | that file, in its mode |
| `desmic "y = x^2" "a = 1"` | these expressions; with `--3d`, in 3D mode |

The session it continues with is kept in `~/.local/share/desmic` on Linux
and `%APPDATA%\desmic` on Windows.
Started with a file or expressions, it leaves the session alone and asks about
unsaved changes when you quit.

An asterisk after the name of the file says that there's something to save. Moving, zooming or
rotating the graph counts as a change too, until you go back to the view in the file.

## Controls

**Rows.** There's always a blank line at the end to write in. Enter goes to a new line
below, Backspace in an empty one deletes it, and Up/Down move between them. The + menu at
the top left adds an expression, note, table or folder below the line you were in or whose curve you
clicked, or at the end if you've clicked an empty part of the graph since. Click the dot at the left to hide or show a graph, right-click it for
color, opacity, fill, line and point styles, and drag it to reorder.

**Folders.** The + menu also makes folders. Enter in the title or in a row inside adds a row to the
folder, and dragging takes rows in and out: onto the folder's title to put one inside. The triangle
collapses it, and the folder symbol hides or shows everything in it. Dragging that symbol moves the
folder. Right-click it to ungroup, which keeps the rows; the x deletes them too.

**Copies.** "Duplicate" is in the menu that opens by right-clicking the left end of a row. If the row
defines something, the copy gets a name that isn't used yet.

**Labels.** In the label of a point, `${a}` stands for the value of a, or of an expression.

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
| Ctrl+drag on an axis | pan only along that axis |
| Shift+scroll | zoom only the axis that the mouse is close to |
| Shift+drag on an axis | zoom that axis, with the origin staying in place, or the edge closest to it if it's out of view |
| Shift+drag elsewhere | zoom both axes like that, with the same proportions, by dragging away from the origin or toward it |
| Alt+drag | zoom like with Shift, but each axis as far as you drag along it |
| Drag a point | moves it, if its coordinates are numbers or slider variables, or along something if it's a glider; those have a ring |
| Click a curve | shows where it meets the others, as gray dots |
| Click a dot | keeps its coordinates visible, or hides them again |
| Hover over a curve, point or dot | shows coordinates, as `(t, (x, y))` on parametric curves |

To keep a point where it is, turn off "Draggable" in the menu of its row's dot. If both of its
coordinates can change, "X" and "Y" next to that choose along which axes it can be dragged.

The dots also show while you type in the curve's line in the list. Click an empty part of the
graph to hide them. They're there for every kind of curve, including the edges of
inequalities and the curves of a list, but not where two curves run along each other or
meet too often to tell the dots apart.

Scrolling zooms around the mouse. Close to the origin, zooming in keeps the origin in place
instead, and zooming out moves it toward the mouse.

While you hold Shift close to an axis, it's blue, and scrolling or dragging zooms only that one. Away
from both axes, Shift+scroll does nothing. Once you start, it stays with that axis until
you let go of Shift or move the mouse away.

**Touchscreen.** Pinch to zoom and pan with two fingers. With both fingers on an axis,
only that axis stretches. One finger pans, or drags a point. In the list, slide a finger
to scroll, and hold it on a dot for color and style.

"1:1" appears when the axes have different scales and makes them equal again.

**In 3D.**

| Action | Effect |
| --- | --- |
| Drag | rotate |
| Scroll / pinch | zoom |
| Ctrl+drag, or drag with two fingers | move what's in the box |
| Ctrl+drag at an axis | moves it only along that axis |
| Shift+drag at an axis | zooms that axis, with 0 staying in place, or the side of the box closest to it |
| Shift+drag elsewhere | zoom with the origin staying in place, by dragging away from it or toward it |
| Shift+scroll at an axis | zooms only that axis, around the mouse |
| Pinch with both fingers at an axis | stretches and moves only that axis |
| Hover over a surface, curve or point | shows coordinates |

Holding Shift or Ctrl near an axis turns it blue, as long as it's what dragging and scrolling change.
If the numbers are on the box ("3D numbers" in the advanced settings), it's the edge with the numbers
that does all of this, not the axis. Close to 0 on an axis, scrolling in with Shift keeps 0 in place, and
scrolling out moves it toward the mouse, as in 2D. Points can't be dragged there, so to move one, give it
sliders as coordinates or edit its text. There are no dots where curves meet in 3D, and no logarithmic axes.

**Settings.** Grid lines, polar grid, numbers, radians or degrees, complex mode, and for each axis its
range, label, logarithmic scale and the step between lines, which can be something like
`pi/2`. These are saved with the graph. "Theme" sets the colors of the background, grid,
text and the six graph colors for the whole app, starting from the light or dark ones.
"Expression size" is the size of the text in the expression list, also for the whole app.

"3D mode" switches to [3D](#3d). There, the grid is the plane where z is 0, or the bottom or top
of the box if that's out of view. The axes stay in the box in the same way. "Box" is the edges around
the graph, and "Perspective" is how much larger to show what's closer. At 0%, parallel lines stay
parallel.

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
calculated ahead of time. All of this can use up to about 270 MB of memory. Turning it off frees that,
and so does opening another file. If you delete a line, only its last plot is kept, for undo.

"3D numbers", also there in 3D mode, chooses where the numbers are and where Shift and Ctrl change a single
axis: "On axes", in the middle of the graph, or "On box", at the edges of the box. If the box is hidden,
they're always on the axes. This is for the whole app.

## Layout

- `parser` turns text into a syntax tree, and `compiler` turns that into a `Program`; lists,
  derivatives and simplification happen there
- `objects` is the part of `compiler` for what isn't a number, point or list: distributions, tests,
  colors, shapes and actions; `statistics` has the functions behind them
- `geometry` is the part of `compiler` for constructions, such as circles through points and where they meet
- `complex` is the part of `compiler` for complex numbers
- `catalog` lists everything that can be typed, for the menu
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
- `surface` plots 3D graphs as triangles, and `camera` is how they're seen on the screen
- `trace` finds the exact coordinates to show when hovering over a curve
- `plot_cache` remembers plots, and `packed` makes them small for that; `curve_parts` remembers parts of
  parametric curves, for when only their range changes
- `memory_pools` gives freed memory back to the system once there's nothing to plot
- `intersections` finds where curves meet, starting from their plots; `plotter` runs that too
- `document` reads and writes files; `history` keeps the steps for undo;
  `folders` finds and moves what's in a folder
- `curve_renderer` draws the results with OpenGL, and `scene_renderer` those in 3D;
  `gl` loads its functions, and `sender` keeps the plots on the graphics card
- `app.h` is the interface: `panel` has the expression list, `table` tables,
  `function_menu` the menu of functions, `formula_input` the text fields, `graph` the graph, `space` the graph in 3D, `settings` the settings and theme,
  and `files` saving, loading and the session
- `main` sets up the window and runs the event loop
