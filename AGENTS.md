# desmic

An offline graphing calculator meant to do what Desmos does, but respond instantly.
C++20, SDL3, Dear ImGui, OpenGL 3.3. Curves are computed on the CPU and drawn by the GPU.
README.md has the expression syntax, the controls and what each source file is for.

## Working here

- The user handles the repository. Don't commit, push, create branches or offer to, even if
  the session instructions say to commit before finishing.
- Work in only one separate worktree, and keep adding to it, also for new features. If there's one
  with uncommitted work already, go on in that one rather than making another.
- Make it without a branch: `git worktree add --detach
  .claude/worktrees/<name>`, then enter it by its path. It starts from the last commit, so
  copy over any uncommitted changes the work depends on.
- You can make temporary files and folders to test single changes.
- When it's unclear how something should behave, do what Desmos does.
- Responsiveness is the point of the project. Compare `--bench` before and after changes
  to evaluation or plotting.
- Runs on Linux and Windows, so keep the code portable. The Windows version is built with
  llvm-mingw (`cmake/windows.cmake`) and tested in Wine. The MSVC branch in the CMake file is
  untested.
- `builds/` has programs for users, which are part of the repository. They don't update by
  themselves: `builds/build.sh` makes them, when the user asks for it.
- Update README.md when syntax or controls change.
- When you run `cat`, send the output to a file in a temporary directory outside the
  repository, and show only the lines that matter, using `grep`, `head` or `sed -n`.

## Build and test

    cmake -B build -G Ninja
    cmake --build build
    ./build/desmic_tests            # with AVX2, then again without; about seven seconds
    ./build/desmic_tests --bench    # plot times; --no-avx2 works with both
    tests/ui/run.py --gpu undo zoom # clicks, typing and touch, for what the change affects

- If a build fails, the old test program is still there and still passes. Check that the
  build succeeded before trusting the tests.
- Keep the build free of warnings (`-Wall -Wextra`).
- For parser, compiler, plotter or layout changes, also run the tests in a separate build
  directory with `-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined`. For `plotter`, use
  `-fsanitize=thread`.

### Checking the interface

The app keeps its session and preferences in `$XDG_DATA_HOME/desmic`. Always point that at
a temporary directory when running it, or you'll overwrite the user's own session.

    XDG_DATA_HOME=$(mktemp -d) ./build/desmic --screenshot out.bmp graph.desmic

This renders one frame without showing a window; expressions work in place of the file, and
`--3d` makes them a 3D graph. `.desmic` and `.desmic3d` files are plain text, so any state is
easy to set up.

`tests/ui` works the real app with simulated input, on invisible X servers with their own
data directories. Run it after changes to the interface.

    tests/ui/run.py undo tables     # just these; --list shows all
    tests/ui/run.py --gpu           # draws with the graphics card; all of them take about a minute
    tests/ui/run.py --keep out      # with screenshots, sessions and the app's output
    tests/ui/run.py --app asan/desmic

- `bench.py` measures how long frames take for the interface's thread and the graphics card. After changes to a
  renderer, compare with the program from before: `tests/ui/bench.py --app old/desmic --app build/desmic`. Also
  compare pictures from `--screenshot`, which should be the same to the last bit unless the change is meant to show.
- Run only the scenarios that a change affects, and all of them once at the end if it's to the interface in
  general. Use `--gpu` where there's a graphics card: drawing without one is most of the work, and keeps several
  processors busy. Don't run them together with builds or other tests. Save the output to a file, so that
  there's no need to run them again to see it.
- They must never touch the user's desktop. An X server that's left to pick its own number takes that of the
  desktop and deletes its socket, and then programs like Steam can't open. So `XServer.start` always gives one.
- `scenarios.py` has the tests, and `driver.py` what they can do. To try something out, write
  a scenario with `app.shot()` in it and look at the pictures.
- `memory` mostly fails with the address sanitizer, which keeps freed memory.
- Touch and pasting only work with a shared SDL. In standalone builds, such as those in
  `builds/`, the five scenarios that need them fail.
- They click at fixed positions in a 1280x800 window, with a text size of 17 rather than the
  default. If the layout changes, look at a screenshot from `--keep` to find the new ones.
- Check results with `app.expect...`, which waits: the session file that most checks read is
  written about a second after a change. Avoid fixed delays.

## How it works

`tokenize` → `parseList` (syntax tree) → `Compiler` (a graph of shared nodes) → `Program`
(register bytecode, run on blocks of 256 values) → `plot` → `CurveRenderer`.

- `desmic_core` is everything except the interface, and must not depend on ImGui or SDL.
- Distributions, tests, colors, polygons and actions are a `Compiler::Object` (`objects.cpp`), which
  `Val::object` refers to. `Compiler::number` rejects them, so use it instead of `Val::x`.
- `Compiler::Geometer` (`geometry.cpp`) has what Desmos's geometry tool can do. Everything in it is calculated with
  nodes, so that `y = area(polygon(A, B, (x, x)))` is a curve like any other. A new function needs a line in `kForms`.
  Angles are objects that act as numbers: what takes a number has to call `withoutAngles` or `number` first.
- `checkArguments` tries a function with examples of arguments until some fit, which happens as it's typed. Each
  attempt that fails costs an exception, so it skips those where nothing changes that `Compiler::Watch` blames for
  the failure. What's worked out from other things than the arguments themselves must not narrow that down.
- `Glide` is the path of a `glider`, for dragging it. Its `closest` has to agree with `Geometer::glider`.
- Angle marks and arrowheads have a fixed size on the screen, so the plotter makes them (`plotAngles`).
- A complex number is a `Val` with two nodes, its real and imaginary part, so that a `Program` doesn't
  know about them (`complex.cpp`). In complex mode, functions like `sqrt(x)` give one as well, marked
  `Maybe` as it's meant to be real. `Compiler::knownReal` remembers the usual formula for these, which
  is what's plotted. `testComplex` checks that ordinary graphs are calculated like without the mode.
- 2D and 3D are separate graphs (`App::OtherGraph`), and `switchMode` swaps everything that belongs to one.
  A new member of `App` that does has to be part of that. Each has its own session file, and
  `Preferences::space` says which one was shown last. Rows go away in `switchMode`, so set `switching_`
  instead of calling it while drawing.
- 3D is a mode (`GraphSettings::space`). In it, z is the third input of a `Program`
  (`Compiler::z`, `emitSpace`), points can have three coordinates (`Val::z`), and what `Curve` has apart
  from `space` is in the plane where z is 0. Elsewhere, "space" means 3D.
- In 3D, `View` is a cube with sides of `kSpacePixels`, whatever size the window has, and `Geometry` only
  has a `Mesh` in it. `SpaceView` adds where it's seen from, which plots don't depend on: rotating must
  never need a new one.
- `GridMesher` (`surface.cpp`) is for surfaces with two parameters, and cuts triangles where the surface ends
  or jumps. `ImplicitMesher` looks for an equation's surface in cubes, but only in blocks where `rangesOf`
  allows one. `testSpace` compares areas with known ones, which finds almost any mistake there.
  Its threads each take some rows, and `append` puts together what they make, always in the same order.
- Planes are known from their program (`Surface::flat`), and `plotPlane` makes a single polygon of them.
- `trace` goes through groups of lines and triangles (`Mesh::extents`, `Mesh::lineExtents`), and skips those
  that are too far from the mouse.
- `SceneRenderer` draws surfaces with an opacity below 1 separately, without sorting them. Its images for
  those take a lot of memory, so they're only there when needed.
  While nothing in `Scene` changes, it shows the finished image again. What a drawing depends on has to be in there.
  If only marks changed, like the dot under the mouse, it just draws what's around them again (`changesFor`), and
  leaves out the triangles elsewhere. Some graphics cards then round a pixel or two in another way.
  `CurveRenderer` does the same with the layers of up to eight, before they're blended.
- Most of the time for drawing goes to whole images: clearing, blending, and making one sample of several. So both
  renderers only do that in the `PixelBox` with something in it, which has to include everything they draw.
- `App::numberedEdge` says where the numbers of an axis are in 3D: on the axis, or on an edge of the box
  (`Preferences::numbersOnBox`). What Shift, Ctrl and pinching do there goes by it too, so they always agree.
- Points can't be dragged in 3D. In 2D, `App::dragsAlong` says along which axes, going by `Style::drag` too.
- Only source files may include `gl.h`: on Windows it brings in `windows.h`, where `near`, `far` and
  `small` are macros.
- `Compiler::number` makes a complex number undefined where it isn't real.
- `Op::Statistic` is any of the functions in `statistics.h`. They must not use `std::lgamma`, which
  isn't safe with several threads.
- Random numbers must not change by themselves, or plots would never be done. They depend only on the
  seed in `GraphSettings` and on where they are (`Compiler::place_`): in a variable, on its name.
- Lists, points, function calls and derivatives exist only in `Compiler`. A `Program` works
  on plain numbers, so a list of curves becomes several programs in one `Curve`.
- `Compiler::emit` first replaces integrals that have a formula (`integrals.cpp`). Not
  earlier, since `derivative` needs the original integral and doesn't know the operations
  that stand for solved ones, like `ExpMoment`. A formula has to be as accurate as the
  quadrature everywhere: near 0/0, with limits close together, and undefined across a pole or where a
  limit is. If the result is a whole number, `floor` shows even the smallest error (`aroundMiddle`).
- The other integrals and sums are evaluated in `runLoops`. If only a limit varies within a
  block, as in `int_0^x f(t) dt`, each value continues from the previous one.
- `writeDerivatives` replaces f'(x) in the text of a line with a formula. `Compiler::keep` makes the
  compiler use nodes that stand for names instead of the values of sliders, pi and so on, and
  `formulaOf` tries again with fewer names if that fails, as for the size of a list.
  `Compiler::Writer` (`writer.cpp`) tidies that up and makes text. It may only combine powers if the
  result is defined for the same values: `sqrt(x)sqrt(x)` isn't `x`. After changes, compare random
  expressions with their copies, as most mistakes only show in unusual ones.
- "Expression simplification" in the advanced settings turns off solved integrals, `runLoops`,
  the rewritten powers in `Compiler::power`, `Compiler::waves`, `Program::hasRange` and
  `Parametric::straight` and `Surface::flat`. New shortcuts like these must
  follow it too (`Compiler::simplifies_`), as it's there to compare results with and without them.
- The app uses `Analyzer`, which only looks at lines again if they changed or mention a name that did,
  directly or by way of other definitions (`namesIn`, `definedIn`). So if a line begins to depend on
  something else, such as another setting or line, `Analyzer::Memory::update` has to know. `testAnalyzer`
  compares it with a new `analyze()` after random edits.
- `Compiler::findNumbers` calculates a variable once for all lines, if it's just numbers, and always on its
  own. Otherwise the nodes of the first line that uses it would be in another order, and so its programs.
- Analyzing has to stay fast, as moving a slider can change every line, and curves that
  didn't change must compare equal so that they aren't plotted again. All lines share one graph of
  nodes, so go through what a curve needs with `nodesFor`, never through all of it for every item
  of a list.
- `rangesOf` (`ranges.cpp`) finds the range of an equation's values in a rectangle, so that `march`
  only evaluates where the sign may change. A range may be too wide but never too narrow, and is
  NaN if a value there may be undefined. A new `Op` works without one (`hasRange(Op)`), just slower.
- `program.cpp` has the operations twice, with and without AVX2, and picks an `Evaluator` at
  startup (not with MSVC). What the AVX2 functions call has to be `DESMIC_INLINE`, or it runs
  without AVX2, is slow, and may round differently. Hardly anything else gains from AVX2. Don't
  build source files with their own `-m` options: the linker may share their inline functions
  with the rest, which then crashes on older processors.
- Undefined is NaN. Conditions are nodes with the value 1 or 0.
- `intersections` takes candidates from the plotted segments and solves the functions from
  there, so what isn't plotted has none. `Geometry::ends` tells which boundary a segment is
  from. `Plotter::intersect` looks for them again whenever a plot changes.
- `View` and `Geometry` are in units of the axes, which are powers of ten on a logarithmic
  axis. Expressions use world coordinates. Convert with `fromAxis`/`toAxis`,
  `Geometry::worldX` and so on, or `App::toWorld`/`toScreen`.
- Frames are only drawn in response to events, and an idle app must use no CPU. Anything
  that moves by itself has to be reported by `App::animating()`.
- `Plotter` remembers plots by curve and view, so `request` often has the result right away.
  Anything new that a plot depends on must be part of `Curve`, `View` or the detail, or else old
  plots come back. Those seen for a moment are kept longer than those from the middle of a drag.
- `App::prepareAhead` has idle threads plot the positions of a slider, or else the next steps of
  scrolling and those next to the current one in the history. The text must be exactly what
  `setSlider` writes, or it's no use. All of that pauses while something on the screen is plotted
  (`Urgent`, `InBackground`), as the interface has to wait if every processor is busy.
- `PackedGeometry` has to give back the same bits. `Segment::start` and `Geometry::extents` aren't
  stored, as `measureRuns` and `measureExtents` calculate them again.
- "Remember plots" in the advanced settings turns all of that off.
- Parametric curves consist of parts that begin at fixed multiples of a length (`PartedRange`), whatever their
  range is. `CurveParts` remembers them, so a slider for the range only needs the part at its end. A part
  must not depend on the range, and is always calculated as a whole.
- Freed memory stays with the program, in a pool for each thread. A worker gives it back (`Plotter::tidy`)
  after a while without plots, or after something was dropped. Only a thread itself can empty the end of
  its pool (`emptyPool`), so new threads that plot have to do that as well when `poolIsDue`.
  A software renderer hides such mistakes, as it needs a lot of memory too: measure on a graphics card.
  Use `Plotter::forget` for a line that's deleted, `clear` for another file, and `remove` for what may
  come back.
- Plotting happens on worker threads, slightly past the edges of the view so that small
  pans need no new plot.
- A frame that requested plots waits for them, for up to a third of the time between frames. So most
  appear together with what caused them, and slow ones still don't hold anything up.
- Curves that took longer than that the last time are first plotted as a draft, with 1/2 or 1/4 of
  the detail. `Plotter` replaces it by itself once there was no request for a moment. A new request
  stops a plot that does so. Drafts aren't remembered.
- Any other plot that's not up to date anymore goes on while something moves, or nothing would be shown until
  then, and is stopped afterwards (`Stop::at`). Loops that can take long have to ask `stopped()`, and whatever
  they've calculated must not be kept if it says so.
- No fixed times for what happens in a frame: displays have 60 to 240 Hz and more, so go by
  `App::frameTime`. A steady rate matters more than any single plot. Nothing in the interface's
  thread may take a noticeable part of 4 ms, which includes going through all segments.
- `Sender` sends large plots over several frames, in small pieces, for both renderers. In a single piece, some
  drivers take 50 ms for what otherwise takes 2. Until then, it shows the one before.
- Where a sine goes through a whole period between two samples, `drawBands` draws rectangles instead
  of a line (`kFilled`). `Compiler::waves` finds the sines, and gives up if there may be a jump that
  it doesn't know about: a rectangle across one would show something that isn't there.
- `Pacer` in `main.cpp` holds back input until shortly before a frame is due, so that what's shown is
  recent. It begins earlier again after a frame that came too late. On Wayland, that needs
  `SDL_HINT_VIDEO_DOUBLE_BUFFER`, or else SDL keeps each finished frame until the next one is due.
- `parallelFor` divides a slow plot between threads. Results must not depend on how many there are.
- Hovering shows one coordinate rounded to pixels, and the other calculated from exactly that number
  (`trace`). Rounding both to pixels would lose sin(x) when zoomed out.
- ImGui takes either mouse movement or scrolling in a frame, and leaves the rest for the next.
  `catchUpWithMouse` in `main.cpp` turns that off when there's nothing else, or the graph falls
  behind.

### Adding to it

- **A graph for testing:** `tests/graphs.h` has whole graphs whose lines depend on the first one.
  `--bench` times all of them while that moves, and then while a line that needs the others is typed.
  `testGraphs` checks their values. They can be in 3D or complex mode, and have ranges for parameters.
- **A math function:** `Op` in `program.h` (its order matters: `isLoop`, `isInput` and the
  parser's range of two-argument ops rely on it), `evaluate` in `program.cpp`, `derivative` in
  `compiler.cpp`, `functionName` in `writer.cpp`, and the table of names in `parser.cpp`.
- **Any function:** an entry in `catalog.cpp` for the menu. `testCatalog` finds those without one,
  and tries the examples.
- **A function of lists, or that makes something else:** `kListFunctions` in `parser.cpp`, and
  `Compiler::listFunction`, `specialFunction` or `Geometer::makeOne`. If it makes a new kind of object, functions
  also need an example of one (`example` in `expression.cpp`).
- **A menu that opens from a button:** `beginMenu` with a place, or else it's wherever the mouse was.
- **A math function that works with complex numbers:** `ComplexMath` in `complex.cpp`, and
  `leavesReals` if the result can be complex for real numbers.
- **Syntax:** `parser.cpp`, and also `formula.cpp`. The latter has its own tolerant version of
  the grammar, and must group things the same way or the display will be misleading.
- **Something for 3D:** the parts of `Space` in `expression.h`, `plotSpace`, and `hashOf` and `bytesOf` in
  `plot_cache.cpp`.
- **A saved setting:** `document.h` and both directions in `document.cpp`. Unknown lines are
  skipped when reading, and only values that differ from the defaults are written.
- **Something undoable:** it must be in `RowData`, and compared in `sameRows()` in `history.cpp`.
  The view is part of undo as well, but graph settings and the theme aren't. If the view changes
  without the user moving it, call `History::amendView`, or it becomes a step.
- **Unsaved changes:** `App::isModified` compares the document with `savedContent_`, and the view with
  `savedView_` or `savedSpace_`, by the same rules as undo. Use `App::amendView` for what shouldn't count there either.

### Easy to get wrong

These are deliberate:

- Implicit multiplication binds tighter than `/`: `1/2x` is `1/(2x)`.
- Variables are one letter plus an optional subscript; other adjacent letters multiply.
- `r = ...` is polar only if it contains `theta`, or z in 3D. Otherwise `r` is a variable.
- In a point, `t` is the parameter of a curve unless it's defined.
- A trailing `{condition}` applies to the whole line, not to the last factor.
- Touchpad pinch does nothing, as in Desmos. Touchscreen pinch zooms.

In the interface:

- Text fields in the list use `ImGuiInputTextFlags_NoUndoRedo` and set `rowFieldActive_`,
  because the app has its own undo.
- `formulaInput` lets ImGui do the editing but hides its text, and draws the formula itself.
  Typed characters and anything near a superscript or subscript go through `formula_edit`.
- `x^2` ends at the same place in the text as its exponent, so a position isn't enough to
  say where the caret is: `Caret::outside` tells. Braces are added once they're needed.
- The same goes for fractions: `1/2` starts and ends where its parts do. `Caret::outside` counts
  the scripts and then the fractions that the caret has left there, and is negative in front of
  a fraction. `prepareNextTo` adds the `*` or parentheses that keep typed text out of it.
- Nothing has more than one superscript and subscript, in the order that the parser needs. After each change,
  `joinScripts` puts those together that follow each other, also because what was between them is gone. Files may
  have others. They're `Script`s too, but not `attached`, and are an error.
- What's typed in a part of a fraction stays there, as in Desmos, so `1/2+` becomes `1/(2+)` (`encloseFor`).
  Those parentheses don't show, so they mustn't make a difference to what's typed after them (`leavesBottom`).
  `/*` separates an empty bottom from what follows. `divideRange` is for a `/` typed over a selection.
- The parts of a radical are `Formula::Script`s too, with parentheses for braces, because the
  caret treats them alike. In `sqrt x`, from a file, the parentheses are added when needed.
  `formula_edit` turns `cbrt` into `root(3, ...)` as it's typed; the parser takes either.
- The bracket that appears by itself is in the text like any other, so files and the parser
  don't know about it. `Ghosts` has the positions of those that are still faint; it belongs to
  the text field and is forgotten when the text changes from elsewhere, as by undo. Typing a
  bracket over a selection wraps it, so UI tests have to erase first to replace something.
- What's in a folder are the rows below it with `inFolder` (`folders.h`). In the graph, go by
  `Row::shown` rather than `visible`, as the folder can be hidden, and in the list by `Row::listed`.
  Collapsing isn't a step to undo.
- Actions change the text of rows. If they repeat, that uses `History::amend`, like playing sliders.
- `rows_` always ends with a blank line, which isn't part of the document or the undo steps.
  Use `writtenRows()` to leave it out, and `keepBlankLine()` after replacing rows.
- Rows are drawn in the "Expression size" setting. Menus and tooltips opened from them need
  `InterfaceFont` or `tooltip()` to keep the normal size.
- Moving keyboard focus takes ImGui a few frames, so `main.cpp` holds back input until then.
  Otherwise fast typing after Enter gets lost.
- Include `app.h` before `imgui_stdlib.h`.

## Style

Follow the surrounding code: 4 spaces, about 100 columns, `trailing_` underscores for
members, `kConstants`. Comments say why, in plain words. Error messages tell the user what
to change, without jargon. Tests are `CHECK(condition, "message", ...)` in
`tests/tests.cpp`; compare against known values rather than the program's own output.
