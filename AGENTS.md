# desmic

An offline graphing calculator meant to do what Desmos does, but respond instantly.
C++20, SDL3, Dear ImGui, OpenGL 3.3. Curves are computed on the CPU and drawn by the GPU.
README.md has the expression syntax, the controls and what each source file is for.

## Working here

- The user handles the repository. Don't commit, push or offer to.
- When it's unclear how something should behave, do what Desmos does.
- Responsiveness is the point of the project. Compare `--bench` before and after changes
  to evaluation or plotting.
- Runs on Linux for now, but keep the code portable. The CMake file has an MSVC branch.
- Update README.md when syntax or controls change.

## Build and test

    cmake -B build -G Ninja
    cmake --build build
    ./build/desmic_tests            # under a second
    ./build/desmic_tests --bench    # plot times
    tests/ui/run.py                 # clicks, typing and touch; about 45 seconds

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

This renders one frame without showing a window; expressions work in place of the file.
`.desmic` files are plain text, so any state is easy to set up.

`tests/ui` works the real app with simulated input, on invisible X servers with their own
data directories. Run it after changes to the interface.

    tests/ui/run.py undo tables     # just these; --list shows all
    tests/ui/run.py --keep out      # with screenshots, sessions and the app's output
    tests/ui/run.py --app asan/desmic

- `scenarios.py` has the tests, and `driver.py` what they can do. To try something out, write
  a scenario with `app.shot()` in it and look at the pictures.
- They click at fixed positions in a 1280x800 window. If the layout changes, look at a
  screenshot from `--keep` to find the new ones.
- Check results with `app.expect...`, which waits: the session file that most checks read is
  written about a second after a change. Avoid fixed delays.

## How it works

`tokenize` → `parseList` (syntax tree) → `Compiler` (a graph of shared nodes) → `Program`
(register bytecode, run on blocks of 256 values) → `plot` → `CurveRenderer`.

- `desmic_core` is everything except the interface, and must not depend on ImGui or SDL.
- Lists, points, function calls and derivatives exist only in `Compiler`. A `Program` works
  on plain numbers, so a list of curves becomes several programs in one `Curve`.
- `analyze()` looks at the whole list on every edit. It has to stay fast, and curves that
  didn't change must compare equal so that they aren't plotted again.
- Undefined is NaN. Conditions are nodes with the value 1 or 0.
- `View` and `Geometry` are in units of the axes, which are powers of ten on a logarithmic
  axis. Expressions use world coordinates. Convert with `fromAxis`/`toAxis`,
  `Geometry::worldX` and so on, or `App::toWorld`/`toScreen`.
- Frames are only drawn in response to events, and an idle app must use no CPU. Anything
  that moves by itself has to be reported by `App::animating()`.
- Plotting happens on worker threads, slightly past the edges of the view so that small
  pans need no new plot.

### Adding to it

- **A math function:** `Op` in `program.h` (its order matters: `isLoop`, `isInput` and the
  parser's range of two-argument ops rely on it), `applyOp` and the block evaluator in
  `program.cpp`, `derivative` in `compiler.cpp`, and the table of names in `parser.cpp`.
- **Syntax:** `parser.cpp`, and also `formula.cpp`. The latter has its own tolerant version of
  the grammar, and must group things the same way or the display will be misleading.
- **A saved setting:** `document.h` and both directions in `document.cpp`. Unknown lines are
  skipped when reading, and only values that differ from the defaults are written.
- **Something undoable:** it must be in `RowData`, and compared in `same()` in `history.cpp`.
  Graph settings and the theme aren't part of undo.

### Easy to get wrong

These are deliberate:

- Implicit multiplication binds tighter than `/`: `1/2x` is `1/(2x)`.
- Variables are one letter plus an optional subscript; other adjacent letters multiply.
- `r = ...` is polar only if it contains `theta`. Otherwise `r` is a variable.
- In a point, `t` is the parameter of a curve unless it's defined.
- A trailing `{condition}` applies to the whole line, not to the last factor.
- Touchpad pinch does nothing, as in Desmos. Touchscreen pinch zooms.

In the interface:

- Text fields in the list use `ImGuiInputTextFlags_NoUndoRedo` and set `rowFieldActive_`,
  because the app has its own undo.
- `formulaInput` lets ImGui do the editing but hides its text, and draws the formula itself.
- Moving keyboard focus takes ImGui a few frames, so `main.cpp` holds back input until then.
  Otherwise fast typing after Enter gets lost.
- Include `app.h` before `imgui_stdlib.h`.

## Style

Follow the surrounding code: 4 spaces, about 100 columns, `trailing_` underscores for
members, `kConstants`. Comments say why, in plain words. Error messages tell the user what
to change, without jargon. Tests are `CHECK(condition, "message", ...)` in
`tests/tests.cpp`; compare against known values rather than the program's own output.
