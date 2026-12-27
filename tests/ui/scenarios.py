"""What the tests do. Add one by writing a function with @scenario.

A function gets an App (see driver.py). Checks look mostly at the session file, which the
app writes about a second after a change; expect... waits for that.
"""
import math
import os
import time

from driver import (ADD_TABLE_EMPTY, REDO, RESET, SETTINGS, UNDO, Failed, handle)

ALL = {}


def scenario(*rows, document=""):
    """Starts with these rows, or with the rest of a document file."""
    def add(function):
        ALL[function.__name__] = function, document + "".join(f"row {r}\n" for r in rows)
        return function
    return add


def is_blue(pixel):
    return pixel[2] > pixel[0] + 80


# ---------------------------------------------------------------- the list


@scenario()
def undo(app):
    """Undo and redo of typing, deleting, moving points; typing right after it."""
    app.type("a=1")
    app.key("Return")
    app.type("(a,2)")
    app.key("Return")
    app.type("y=x")
    app.expect_rows("a=1", "(a,2)", "y=x")
    app.ctrl("z")
    app.expect_rows("a=1", "(a,2)", "")
    app.ctrl("z")
    app.expect_rows("a=1", "(a,2)")
    app.ctrl("y")
    app.ctrl("z", shift=True)
    app.expect_rows("a=1", "(a,2)", "y=x")
    app.click(317, 57)  # delete the first row
    app.expect_rows("(a,2)", "y=x")
    app.ctrl("z")
    app.expect_rows("a=1", "(a,2)", "y=x")
    app.drag(app.at(1, 2), app.at(5, 6))
    app.expect_rows("a = 5", "(a,6)", "y=x")
    app.click(*UNDO)  # the whole drag is one step
    app.expect_rows("a=1", "(a,2)", "y=x")
    app.click(*REDO)
    app.expect_rows("a = 5", "(a,6)", "y=x")
    for _ in range(12):
        app.ctrl("z")
    app.expect_rows("")
    for _ in range(12):
        app.ctrl("y")
    app.expect_rows("a = 5", "(a,6)", "y=x")


@scenario()
def fast_typing(app):
    """Nothing gets lost at 100 keys per second, even across rows and undo."""
    for _ in range(6):
        app.type("a=3", 0.005)
        app.key("Return", pause=0.005)
        app.type("y=x", 0.005)
        app.key("Return", pause=0.005)
    app.key("Up", pause=0.005)
    app.type("+7", 0.005)
    app.key("Down", pause=0.005)
    app.type("b=5", 0.005)
    app.expect_rows(*["a=3", "y=x"] * 5, "a=3", "y=x+7", "b=5")
    app.ctrl("z")
    app.type("c=1", 0.005)
    app.expect_rows(*["a=3", "y=x"] * 5, "a=3", "y=x+7", "c=1")


@scenario("a=2", "y=a sin(x)")
def sliders(app):
    """Bounds and step, dragging, playing, and no work once paused."""
    app.click(82, 97)
    app.replace("0")
    app.key("Tab")
    app.type("5")
    app.key("Tab")
    app.type(".3")
    app.shot()
    app.key("Return")
    app.expect("the bounds", lambda: app.lines("slider-min", "slider-max", "slider-step"),
               ["slider-min 0", "slider-max 5", "slider-step .3"])
    app.drag((180, 97), (226, 97))
    app.wait(lambda: app.rows()[0] != "a=2", "the slider to move")
    app.move(700, 700)
    value = float(app.rows()[0].split("=")[1])
    if abs(value / 0.3 - round(value / 0.3)) > 1e-6:
        raise Failed(f"{value} isn't a multiple of the step")
    app.click(54, 97)
    if app.cpu(1) == 0:
        raise Failed("It doesn't play")
    app.click(54, 97)
    app.click(1100, 700)  # away from text, whose caret would blink
    app.settle()
    if (used := app.cpu(2)) > 1:
        raise Failed(f"Uses the processor while paused: {used}")


@scenario("(1,2),(-3.5,4)", "y=x^2/4-3")
def styles(app):
    """The style menu of points and curves."""
    app.click(*handle(0), 3)
    app.shot()
    app.click(122, 225)  # Open
    app.click(45, 260)  # Label
    app.key("Escape")
    app.expect("the point's style", lambda: app.lines("point", "label"), ["point open", "label"])
    app.click(22, 104, 3)
    app.shot()
    app.click(180, 126)  # the fifth color
    app.click(125, 271)  # Dashed
    app.shot()
    app.key("Escape")
    app.expect("the curve's style", lambda: app.lines("swatch", "line"),
               ["swatch 0", "swatch 4", "line dashed"])
    app.click(22, 104)
    app.expect("the curve to hide", lambda: app.lines("hidden"), ["hidden"])


@scenario("(5cos t,3sin t)")
def parameter(app):
    """The range of a parametric curve, with its own undo step."""
    app.click(210, 92)
    app.replace("2pi")
    app.expect("the range", lambda: app.lines("to"), ["to 2pi"])
    app.shot()
    app.ctrl("z")
    app.expect("the range to go back", lambda: app.lines("to"), [])


@scenario()
def formulas(app):
    """Editing inside fractions, roots and integrals."""
    app.type("y=(x+1)/(x-2)")
    app.key("Left", "Up")  # into the bottom, then to the top
    app.type("7")
    app.expect_rows("y=(x+17)/(x-2)")
    app.key("Down")
    app.type("8")
    app.expect_rows("y=(x+17)/(x-28)")
    app.key("Home", "Right", "Right", "Right")  # past the hidden parenthesis
    app.type("5")
    app.expect_rows("y=(5x+17)/(x-28)")
    app.shot()
    app.click(90, 49)
    app.type("a")
    app.expect_rows("y=(5xa+17)/(x-28)")
    app.click(90, 69)
    app.type("b")
    app.expect_rows("y=(5xa+17)/(xb-28)")
    app.replace("int_0^x sin(t) dt")
    app.key("Return")
    app.type("d/dx x^3")
    app.key("Up")  # the caret isn't in the fraction, so this goes to the row above
    app.type("+1")
    app.expect_rows("int_0^x sin(t) dt+1", "d/dx x^3")
    app.shot()


# ---------------------------------------------------------------- tables


def fill_table(app):
    app.click(*ADD_TABLE_EMPTY)
    for value in "123":
        app.type(value)
        app.key("Return")
    app.click(210, 126)
    for value in "245":
        app.type(value)
        app.key("Return")


@scenario()
def tables(app):
    """Filling in, dragging points, adding a computed column, pasting."""
    fill_table(app)
    app.expect("the cells", lambda: app.lines("column", "cell"),
               ["column x_1", "cell 1", "cell 2", "cell 3",
                "column y_1", "cell 2", "cell 4", "cell 5"])
    app.drag(app.at(1, 2), app.at(2, 3))
    app.expect("the point to move", lambda: app.lines("cell"),
               ["cell 2", "cell 2", "cell 3", "cell 3", "cell 4", "cell 5"])
    app.ctrl("z")
    app.expect("undo", lambda: app.lines("cell"),
               ["cell 1", "cell 2", "cell 3", "cell 2", "cell 4", "cell 5"])
    app.click(80, 126)
    app.clipboard("5\t7\r\n6\t8.5\r\n")
    app.ctrl("v")
    app.expect("the pasted cells", lambda: app.lines("cell"),
               ["cell 5", "cell 6", "cell 3", "cell 7", "cell 8.5", "cell 5"])
    app.click(313, 92)
    app.click(260, 92)
    app.replace("x_1^2/4")
    app.expect("the new column", lambda: app.lines("column"),
               ["column x_1", "column y_1", "column x_1^2/4"])
    app.shot()


@scenario()
def regression(app):
    """A fit that follows the table's points."""
    fill_table(app)
    app.click(80, 246)
    app.type("y_1~m x_1+b")
    app.key("Return")
    app.type("(1,m+b)")  # follows the line, and shows what was found
    app.expect_rows("", "y_1~m x_1+b", "(1,m+b)")
    app.shot()
    app.drag(app.at(2, 4), app.at(2, 7))
    app.expect("the point to move", lambda: app.lines("cell")[4:5], ["cell 7"])
    app.shot()


# ---------------------------------------------------------------- the graph


@scenario("x^2")
def zoom(app):
    """Scrolling, one axis at a time, and the blue axis that shows which one."""
    unit = 20 / 940
    axis = 1000, 400  # a spot on the x axis
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(900, 200)
    with app.holding("Shift"):
        app.wait(lambda: is_blue(app.pixel(*axis)), "the x axis to turn blue")
        app.move(860, 200)
        # The y axis comes close to the mouse, but it has to stay with x.
        app.scroll(-10)
        app.expect_view(None, 0, unit / 0.88 ** 10, unit)
    app.wait(lambda: not is_blue(app.pixel(*axis)), "the axis to turn black")
    app.click(*RESET)
    app.move(1000, 600)
    with app.holding("Ctrl"):
        app.scroll(3)
        app.expect_view(0, None, unit, unit * 0.88 ** 3)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.click(200, 57)
    app.type("+1")
    with app.holding("Shift"):  # as for typing a capital
        time.sleep(0.5)
        if is_blue(app.pixel(*axis)):
            raise Failed("Shift highlights an axis while typing")
    app.drag((700, 600), (794, 553))
    app.expect_view(-2, -1, unit, unit)


@scenario("A=(-6,-3)", "t=0.5", "(1-t)A+t B")
def points(app):
    """Adding a missing point, and dragging one that a curve depends on."""
    app.shot()
    app.click(214, 220)  # "Add point B"
    app.expect_rows("A=(-6,-3)", "t=0.5", "(1-t)A+t B", "B = (1, 1)")
    app.drag(app.at(1, 1), app.at(5, 6))
    app.expect_rows("A=(-6,-3)", "t=0.5", "(1-t)A+t B", "B = (5, 6)")
    app.drag(app.at(-6, -3), app.at(-4, 1))
    app.expect_rows("A=(-4,1)", "t=0.5", "(1-t)A+t B", "B = (5, 6)")
    app.shot()


@scenario("(3,4)")
def touch(app):
    """Dragging a point, pinching, and stretching one axis with fingers."""
    unit = 20 / 940
    x, y = app.at(3, 4)
    app.fingers([(x + 18, y)], [(x + 112, y + 94)])
    app.expect_rows("(5,2)")
    app.tap(*RESET)
    app.fingers([(710, 500), (910, 300)], [(610, 600), (1010, 200)])
    app.expect_view(0, 0, unit / 2, unit / 2)
    app.tap(*RESET)
    app.fingers([(750, 405), (950, 395)], [(600, 405), (1100, 395)])
    app.expect_view(None, 0, unit * 0.4, unit)
    app.tap(*RESET)
    app.fingers([(805, 300), (815, 500)], [(805, 150), (815, 650)])
    app.expect_view(0, None, unit, unit * 0.4)
    app.tap(*RESET)
    app.fingers([(900, 250)], [(1000, 300)])
    app.expect_view(-100 * unit, 50 * unit, unit, unit)


@scenario("y=x")
def mouse_after_touch(app):
    """The mouse acts where its pointer is, even if it hasn't moved since a touch."""
    unit = 20 / 940
    app.move(*RESET)
    app.fingers([(710, 500), (910, 300)], [(610, 600), (1010, 200)])
    app.expect_view(0, 0, unit / 2, unit / 2)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(*app.at(4, 2))
    app.tap(500, 700)
    app.scroll(3)  # keeps the point under the pointer in place
    scale = 0.88 ** 3
    app.expect_view(4 * (1 - scale), 2 * (1 - scale), unit * scale, unit * scale)


@scenario(*[f"y=x+{i}" for i in range(24)])
def touch_list(app):
    """Scrolling the list with a finger, and holding a dot for the style menu."""
    app.shot()
    before = app.server.pixels()
    app.fingers([(150, 300)], [(150, 650)])
    app.wait(lambda: app.server.pixels() != before, "the list to scroll")
    app.expect_rows(*[f"y=x+{i}" for i in range(24)])
    app.finger("down", 0, 22, 303)
    time.sleep(0.9)
    app.shot()
    app.finger("up", 0, 22, 303)
    app.settle()
    if app.lines("hidden"):
        raise Failed("Holding a dot also hid the curve")


# ---------------------------------------------------------------- settings and files


@scenario("y=x^2", "(2,4)")
def log_axes(app):
    """Logarithmic axes from the settings, and dragging a point on them."""
    app.click(*SETTINGS)
    app.click(1146, 282)
    app.click(1146, 416)
    app.shot()
    app.expect("logarithmic axes", lambda: app.lines("x-log", "y-log"), ["x-log", "y-log"])
    app.key("Escape")
    app.click(*RESET)
    view = 1, 1, 8 / 940, 8 / 940
    app.expect_view(*view)
    app.move(700, 600)
    app.shot()
    app.drag(app.at(math.log10(2), math.log10(4), view), app.at(2, 3, view))

    def near():
        x, y = (float(v) for v in app.rows()[1].strip("()").split(","))
        return abs(x / 100 - 1) < 0.03 and abs(y / 1000 - 1) < 0.03
    app.wait(near, "the point to move to (100, 1000)")


@scenario("sin(90)")
def settings(app):
    """Grid, axis and angle settings."""
    app.click(*SETTINGS)
    app.click(1146, 218)  # Polar grid
    app.click(1070, 352)  # Step
    app.replace("pi/2")
    app.click(1210, 352)  # Label
    app.type("time")
    app.click(1146, 550)  # Degrees
    app.shot()
    app.expect("the settings", lambda: app.lines("polar-grid", "degrees", "x-label", "x-step"),
               ["polar-grid", "degrees", "x-label time", "x-step pi/2"])


@scenario("y=x")
def theme(app):
    """Choosing colors, which stay after a restart."""
    app.click(*SETTINGS)
    app.click(1010, 614)
    app.shot()
    app.click(1101, 442)  # Dark
    app.click(1059, 483)  # Background
    app.replace("102040")
    app.key("Escape", "Escape")
    navy = 0x10, 0x20, 0x40
    background = 400, 790  # between grid lines
    app.expect("the background", lambda: app.pixel(*background), navy)
    app.settle()
    app.quit()
    app.start()
    app.expect("the background after a restart", lambda: app.pixel(*background), navy)
    app.shot()


@scenario()
def files(app):
    """The session after a crash, then saving, a new graph, and opening again."""
    app.type("y=x^2/4")
    app.key("Return")
    app.type("a=3")
    app.expect_rows("y=x^2/4", "a=3")
    app.kill()
    app.start()
    app.expect_rows("y=x^2/4", "a=3")
    app.ctrl("s")
    time.sleep(0.4)
    app.shot()
    app.type("graph")  # goes to the folder the app runs in
    app.key("Return")
    saved = os.path.join(app.folder, "graph.desmic")
    app.wait(lambda: os.path.exists(saved), "the file")
    app.click(200, 105)
    app.key("End")
    app.type("7")
    app.expect_rows("y=x^2/4", "a=37")
    app.ctrl("n")
    time.sleep(0.4)
    app.shot()  # asks about the change
    app.key("Escape")
    app.settle()
    app.expect_rows("y=x^2/4", "a=37")
    app.ctrl("s")
    app.wait(lambda: "row a=37\n" in open(saved), "the change to be saved")
    app.ctrl("n")
    app.expect_rows("")
    app.ctrl("o")
    time.sleep(0.4)
    app.replace("graph.desmic")
    app.key("Return")
    app.expect_rows("y=x^2/4", "a=37")


@scenario("L=[1...5]", "y=L sin(x)", "int_0^x sin(t^2) dt", "r=theta")
def idle(app):
    """Uses no processor time when nothing happens."""
    app.click(1100, 700)
    app.settle()
    if (used := app.cpu(4)) > 1:
        raise Failed(f"Used {used / 100} s of processor time in 4 s")
