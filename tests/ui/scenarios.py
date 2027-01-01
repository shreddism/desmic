"""What the tests do. Add one by writing a function with @scenario.

A function gets an App (see driver.py). Checks look mostly at the session file, which the
app writes about a second after a change; expect... waits for that.
"""
import math
import os
import time
from math import cos, exp, hypot, sin

from driver import (ADD, ADD_EXPRESSION, ADD_FOLDER, ADD_NOTE, ADD_TABLE, ADVANCED, DETAIL_MAX,
                    DETAIL_MIN, FUNCTIONS, HEIGHT, MODE, PANEL, REDO, REMEMBER, RESET, SETTINGS,
                    SIMPLIFICATION, UNDO, WIDTH, Failed, handle)

ALL = {}
ON_BOX = "numbers-on-box\n"  # the numbers of the axes in 3D


def scenario(*rows, document="", preferences=""):
    """Starts with these rows, or with the rest of a document file, and with lines for the preferences."""
    def add(function):
        ALL[function.__name__] = function, document + "".join(f"row {r}\n" for r in rows), preferences
        return function
    return add


def COLLAPSE(i):
    return 56, handle(i)[1]


def RUN(i):  # below a slider
    return 65, 169


def REPEAT(i):
    return 125, 169


def is_colored(pixel):
    return max(pixel) - min(pixel) > 60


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
    app.expect_rows("a=1", "(a,2)")
    app.ctrl("z")
    app.expect_rows("a=1")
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
    app.expect_rows()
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


@scenario()
def blank_line(app):
    """The list always ends with one blank line, which isn't saved."""
    app.shot()
    app.type("y=x")
    app.expect_rows("y=x")
    app.shot()
    app.click(200, handle(1)[1])
    app.type("a")
    app.key("BackSpace")  # leaves only one blank line, so this is the one below the first
    app.key("BackSpace")  # to the end of the first
    app.type("+1")
    app.expect_rows("y=x+1")
    app.key("Return")  # to the line that's there already
    app.type("b=2")
    app.key("Up", "Return")  # a new one in between
    app.type("c=3")
    app.expect_rows("y=x+1", "c=3", "b=2")
    app.drag(handle(0), (22, 250))  # onto the blank line, so to the end
    app.expect_rows("c=3", "b=2", "y=x+1")
    app.shot()
    app.click(317, 57)
    app.click(317, 57)
    app.click(317, 57)
    app.expect_rows()
    app.click(317, 57)  # the blank line has no button
    app.settle()
    app.shot()
    app.click(200, 57)
    app.key("Return")  # blank lines can still be made, and removed again
    app.key("Return")
    app.type("d=4")
    app.expect_rows("", "", "d=4")
    app.key(*["BackSpace"] * 5)
    app.expect_rows()
    app.type("e=5")
    app.expect_rows("e=5")
    app.key("Return", "Return")
    app.expect_rows("e=5", "")
    app.quit()
    app.start()
    app.click(200, 57)
    app.type("+1")  # so that it's saved again, with the one at the end
    app.expect_rows("e=5+1", "")


@scenario("a=1", "b=2")
def add_menu(app):
    """Adding things below the selected line, or at the end."""
    app.click(200, 57)
    app.click(*ADD)
    app.shot()
    app.click(*ADD_EXPRESSION)
    app.type("c=3")
    app.expect_rows("a=1", "c=3", "b=2")
    app.click(*ADD)
    app.click(*ADD_NOTE)
    app.type("hello")
    app.expect_rows("a=1", "c=3", '"hello', "b=2")
    app.click(1100, 700)
    app.click(*ADD)
    app.click(*ADD_TABLE)
    app.type("7")
    app.expect("the table", lambda: app.lines("row", "cell"),
               ["row a=1", "row c=3", 'row "hello', "row b=2", "row", "cell 7"])
    app.shot()
    app.ctrl("z")
    app.ctrl("z")
    app.expect_rows("a=1", "c=3", '"hello', "b=2")


@scenario("y=int_0^1 e^(-t x) dt")
def advanced(app):
    """Turning off simplification, which stays after a restart, and turning it on again."""
    def off():
        with open(app.path("preferences")) as f:
            return "no-simplification\n" in f
    app.settle()
    app.click(*SETTINGS)
    app.shot()
    app.click(*ADVANCED)
    app.shot()
    app.click(*SIMPLIFICATION)
    app.expect("whether simplification is off", off, True)
    app.shot()
    app.key("Escape", "Escape")
    app.settle()
    app.quit()
    app.start()
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.shot()
    app.click(*SIMPLIFICATION)
    app.expect("whether simplification is off", off, False)


@scenario("cos(12(x^2+y^2))=0{x^2+y^2<4}")
def plot_detail(app):
    """Plotting dense patterns with more detail, which stays after a restart, and with less."""
    def detail():
        with open(app.path("preferences")) as f:
            return [line.strip() for line in f if line.startswith("plot-detail")]
    def rings():
        pixels = app.server.pixels()
        return [bytes(pixels[(y * WIDTH + 710) * 4:(y * WIDTH + 910) * 4]) for y in range(300, 500)]
    app.settle()
    coarse = rings()
    app.shot()
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.click(*DETAIL_MAX)
    app.expect("the plot detail", detail, ["plot-detail 4"])
    app.key("Escape", "Escape")
    app.settle()
    app.expect("whether the rings changed", lambda: rings() != coarse, True)
    app.shot()
    app.quit()
    app.start()
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.shot()
    app.click(*DETAIL_MIN)
    app.expect("the plot detail", detail, [])
    app.key("Escape", "Escape")
    app.expect("whether the rings are as before", lambda: rings() == coarse, True)
    app.shot()


@scenario("a=0.5", "y=a")
def not_remembering(app):
    """Turning off remembered plots, which stays after a restart, and turning it on again."""
    def off():
        with open(app.path("preferences")) as f:
            return "no-remembered-plots\n" in f

    def line_at(y):
        pixel = app.pixel(*app.at(5.3, y))
        return max(pixel) - min(pixel) > 60
    app.click(*RESET)
    app.settle()
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.shot()
    app.click(*REMEMBER)
    app.expect("whether remembering is off", off, True)
    app.shot()
    app.key("Escape", "Escape")
    app.quit()
    app.start()
    app.drag((200, 97), (250, 97))
    app.expect("whether the slider moved", lambda: app.rows()[0] != "a=0.5", True)
    value = float(app.rows()[0].split("=")[1])
    app.wait(lambda: line_at(value) and not line_at(0.5), "the line to move")
    app.click(*UNDO)
    app.wait(lambda: line_at(0.5) and not line_at(value), "the line to move back")
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.click(*REMEMBER)
    app.expect("whether remembering is off", off, False)


@scenario("y=x^2/4-(x+1)/(x-2)", "a=2", "(5cos t,3sin t)", "y=sin(q x)+B", "L=[1...30]")
def text_size(app):
    """The size of the expressions, which stays after a restart."""
    def sizes():
        with open(app.path("preferences")) as f:
            return [line for line in f if line.startswith("expression-size")]
    app.shot()
    app.click(*SETTINGS)
    app.drag((1071, 659), (1211, 659))
    app.expect("the size", sizes, ["expression-size 36\n"])
    app.shot()
    app.key("Escape")
    app.settle()
    app.quit()
    app.start()
    app.expect("the size", sizes, ["expression-size 36\n"])
    app.shot()
    app.quit()
    os.remove(app.path("preferences"))
    app.start()
    app.click(200, 70)
    app.key("End")
    app.type("+1")
    app.wait(lambda: app.rows()[0] == "y=x^2/4-(x+1)/(x-2)+1", "typing at the default size")
    app.click(24, 60, 3)  # the menu keeps its size
    app.shot()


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


@scenario("a=2", "y=a sin(x)")
def playback(app):
    """Modes and speed of a playing slider, and undoing them."""
    play, once, endless, fastest = (54, 97), (78, 267), (224, 267), (188, 302)

    def settings():
        return app.lines("slider-playback", "slider-speed")

    def value():
        return float(app.rows()[0].split("=")[1])
    app.click(*play, 3)
    app.click(*endless)
    app.shot()
    app.expect("the mode", settings, ["slider-playback endless"])
    app.click(*fastest)
    app.expect("the speed", settings, ["slider-playback endless", "slider-speed 10"])
    app.key("Escape")
    app.click(*play)
    time.sleep(1)  # nothing is saved while it plays
    app.click(*play)
    app.click(1100, 700)
    app.wait(lambda: value() > 30, "the slider to pass its maximum")
    app.settle()
    end = value()
    app.shot()
    app.ctrl("z")
    app.expect("the mode without the speed", settings, ["slider-playback endless"])
    app.ctrl("z")
    app.expect("the normal settings", settings, [])
    if value() != end:
        raise Failed("Undo went back to before it played")

    # The maximum has grown to that value, so it starts over.
    app.click(*play, 3)
    app.click(*once)
    app.key("Escape")
    app.click(*play)
    app.click(1100, 700)
    if app.cpu(1) == 0:
        raise Failed("It doesn't start over")
    time.sleep(3)
    app.settle()
    app.expect("the maximum", value, end)
    if (used := app.cpu(2)) > 1:
        raise Failed(f"Uses the processor after stopping: {used}")


@scenario("y=x+100")
def curve_out_of_view(app):
    """A graph looks like an empty one if there's nothing of its curve to draw, until it's moved there."""
    axis, beside = app.at(0, 1), app.at(0.25, 0.25)

    def check(what):
        app.expect(what, lambda: [max(app.pixel(*axis)) < 150, app.pixel(*beside), max(app.pixel(30, 700)) > 200],
                   [True, (255, 255, 255), True])
    check("the empty graph")
    app.move(700, 300)  # which draws it again
    check("the same")
    app.type("y=2")
    app.expect("another curve", lambda: is_colored(app.pixel(*app.at(1, 2))), True)


@scenario("a=0.5", "y=a")
def remembered_plots(app):
    """Plots that were calculated before or ahead belong to what the list says."""
    app.click(*RESET)
    app.expect_view(0, 0, 20 / 940, 20 / 940)

    def value():
        return float(app.rows()[0].split("=")[1])

    def line_at(y):
        pixel = app.pixel(*app.at(5.3, y))
        return max(pixel) - min(pixel) > 60

    def check():
        app.settle()
        app.wait(lambda: line_at(value()), f"the line at {value()}")
        return value()
    first = check()
    app.move(200, 97)
    time.sleep(0.5)  # to prepare
    app.drag((200, 97), (250, 97), steps=30)
    second = check()
    app.drag((250, 97), (150, 97), steps=5)
    third = check()
    if len({first, second, third}) < 3 or line_at(first) or line_at(second):
        raise Failed(f"The slider didn't move the line: {first}, {second}, {third}")
    app.click(1100, 700)
    for expected in second, first:
        app.ctrl("z")
        if (now := check()) != expected:
            raise Failed(f"Undo went to {now} instead of {expected}")
    app.ctrl("y")
    app.ctrl("y")
    if (now := check()) != third or line_at(second):
        raise Failed(f"Redo went to {now} instead of {third}")
    # In another place, plots for the redo have to be made again.
    app.ctrl("z")
    app.drag((700, 200), (1000, 260))
    app.settle()
    app.ctrl("y")
    app.settle()
    view = app.view()
    app.wait(lambda: max(app.pixel(*app.at(view[0], third, view))) -
             min(app.pixel(*app.at(view[0], third, view))) > 60, "the line after moving")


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


@scenario("a=1", "sin(9a x y)=cos(x)+y/3", "sin(9a x)+sin(9y)<cos(5a x y)")
def memory(app):
    """What plots need is given back without plot caching, and for a new file."""
    def used():
        with open(f"/proc/{app.process.pid}/status") as f:
            return next(int(line.split()[1]) / 1024 for line in f if line.startswith("VmRSS"))

    app.settle()
    before = used()
    for _ in range(3):
        app.drag((105, 97), (300, 97), steps=40)
        app.drag((300, 97), (110, 97), steps=40)
    app.settle()
    if (most := used()) < before + 60:
        raise Failed(f"This only needed {most - before:.0f} MB, which is no test")
    app.ctrl("n")
    app.click(639, 426)  # "Don't save"
    app.expect_rows()
    app.wait(lambda: used() < before + 0.35 * (most - before), f"less than {most:.0f} MB, near {before:.0f}")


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
    app.key("Up")  # from the end of the bottom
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
    app.expect_rows("int_{0}^{x} sin(t) dt+1", "d/dx x^{3}")
    app.shot()


@scenario("y=x^2", "a=x^(2n)+x_(1)")
def scripts(app):
    """Getting in and out of superscripts and subscripts, and editing around them."""
    app.shot()  # with parentheses
    app.click(200, 57)
    app.key("Down", "Up")  # out of the row and back, to its end
    app.key("Left")  # into the power, without changing the text
    app.shot()
    app.type("n")
    app.key("Right")
    app.shot()
    app.type("2x")
    app.expect_rows("y=x^{2n}2x", "a=x^(2n)+x_(1)")
    app.replace("y^2")
    app.key("Right")
    app.type("2x")
    app.expect_rows("y^{2}2x", "a=x^(2n)+x_(1)")
    app.key("Left", "Left", "Up")
    app.type("3")
    app.key("Down")
    app.type("+x_1^2")
    app.key("Down")  # to the subscript
    app.type("5")
    app.key("Up")
    app.type("7", 0.005)
    app.expect_rows("y^{23}+x_{15}^{27}2x", "a=x^(2n)+x_(1)")
    app.shot()
    app.key("End", "BackSpace", "BackSpace", "BackSpace", "BackSpace", "BackSpace")
    app.expect_rows("y^{23}+x_{15}^{}", "a=x^(2n)+x_(1)")
    app.shot()
    app.key("BackSpace")
    app.expect_rows("y^{23}+x_{15}", "a=x^(2n)+x_(1)")
    app.ctrl("z")
    app.wait(lambda: app.rows()[0] != "y^{23}+x_{15}", "undo")
    app.replace("x^23")
    with app.holding("Shift"):
        app.key("Left")
    app.ctrl("c")
    app.key("End")
    app.ctrl("v")
    app.expect_rows("x^{23}3", "a=x^(2n)+x_(1)")
    with app.holding("Shift"):
        app.key("Left", "Left", "Left")  # part of the power, so all of it
    app.shot()
    app.ctrl("x")
    app.expect_rows("x", "a=x^(2n)+x_(1)")
    app.ctrl("v")
    app.type("+1")
    app.expect_rows("x^{23}3+1", "a=x^(2n)+x_(1)")
    app.replace("e^x^2")
    app.key("Return")
    app.type("sum_{n=1}^{5} n x", 0.005)
    app.expect_rows("e^{x^{2}}", "sum_{n=1}^{5} n x", "a=x^(2n)+x_(1)")
    app.shot()


@scenario()
def limits(app):
    """One superscript and subscript for anything, and Up and Down between the limits of integrals."""
    app.type("int_0")
    app.key("Up")
    app.shot()
    app.type("1")
    app.expect_rows("int_{0}^{1}")
    app.key("Down")
    app.type("5")
    app.key("Up")
    app.type("2")
    app.key("Right")
    app.type("x dx")
    app.expect_rows("int_{05}^{12}x dx")
    app.shot()
    app.key("Home", "Down")  # from the symbol
    app.type("3")
    app.expect_rows("int_{305}^{12}x dx")
    app.key("End", "Return")
    app.type("sum")
    app.key("Down")
    app.type("n=1")
    app.key("Up")
    app.type("4")
    app.key("Right")
    app.type("n^2")
    app.key("Right")
    app.type("_3")  # not for the 2
    app.expect_rows("int_{305}^{12}x dx", "sum_{n=1}^{4}n_{3}^{2}")
    app.shot()
    app.key("Right")  # past the superscript
    app.type("a^5")
    app.key("Left", "Left", "BackSpace")  # what was between two of them
    app.expect_rows("int_{305}^{12}x dx", "sum_{n=1}^{4}n_{3}^{25}")
    app.key("End")
    app.type("+^")
    app.type("7")
    app.expect_rows("int_{305}^{12}x dx", "sum_{n=1}^{4}n_{3}^{25}+7")
    app.ctrl("z")
    app.expect("undo", lambda: "sum_{n=1}^{4}n_{3}^{25}+7" in app.rows(), False)


@scenario()
def fractions(app):
    """Left and Right going past fractions, and typing next to them."""
    app.type("1/2")
    app.key("Right")
    app.shot()
    app.type("x")
    app.expect_rows("1/2*x")
    app.shot()
    app.key("Left", "Left", "Left")  # to the end of the top
    app.type("0")
    app.key("Right")
    app.type("+3")
    app.expect_rows("10/2+3*x")
    app.key("Home")
    app.shot()
    app.type("y=")
    app.expect_rows("y=10/2+3*x")
    app.key("Right", "Left")  # in and out again
    app.type("4")
    app.expect_rows("y=4*10/2+3*x")
    app.shot()
    app.ctrl("a")
    app.key("BackSpace")
    app.type("(x+1)/(x-1)")
    app.key("Up", "Right")
    app.type("sin x")
    app.expect_rows("(x+1)/(x-1)*sin x")
    app.shot()
    app.ctrl("a")
    app.key("BackSpace")
    app.type("7/8")
    app.click(250, 60)  # to the right of it
    app.type("y")
    app.expect_rows("7/8*y")
    app.shot()
    app.replace("y=(1/x+2*x-3)+4")  # + - and * stay at the bottom, and the bracket ends it
    app.expect_rows("y=(1/(x+2*x-3))+4")
    app.replace("1/x+2/3")
    app.expect_rows("1/(x+2/3)")
    app.shot()
    app.key("Right", "Right")  # out of both
    app.type("/4")
    app.expect_rows("1/(x+2/3)/4")
    app.shot()
    app.key("Home", "Right", "Right")  # to the start of the innermost top
    app.type("/")
    app.shot()
    app.type("5")
    app.expect_rows("(5/*1)/(x+2/3)/4")
    app.ctrl("a")
    app.key("BackSpace")
    app.type("/")  # begins at the top
    app.shot()
    app.type("x+1")
    app.key("Down")
    app.type("2")
    app.expect_rows("(x+1)/2")
    app.ctrl("a")
    app.type("/3")  # with all of it at the top
    app.expect_rows("(x+1)/2/3")
    app.shot()
    app.ctrl("z")
    app.expect("undo", lambda: app.rows()[0] != "(x+1)/2/3", True)
    app.replace("2x+5")
    with app.holding("Shift"):
        app.key("Left", "Left", "Left")
    app.type("/7")
    app.expect_rows("2*(x+5)/7")
    app.shot()


@scenario("y=x")
def radicals(app):
    """Typing in radicals, and changing which root they are."""
    app.click(200, 57)
    app.key("Down")
    app.type("sqrt", 0.005)
    app.expect_rows("y=x", "sqrt()")
    app.shot()
    app.type("x+1", 0.005)
    app.key("Right")
    app.type("+cbrtx", 0.005)
    app.expect_rows("y=x", "sqrt(x+1)+root(3,x)")
    app.shot()
    app.key("Left", "Up", "BackSpace")
    app.shot()
    app.type("n+1")
    app.key("Down")
    app.type("2")
    app.expect_rows("y=x", "sqrt(x+1)+root(n+1,2x)")
    app.shot()
    app.key("Home", "Right", "Up")  # room for an index
    app.type("5")
    app.expect_rows("y=x", "root(5,x+1)+root(n+1,2x)")
    app.shot()
    app.ctrl("a")
    app.type("1/nthroot4,x^2", 0.005)
    app.key("Right", "Right")
    app.type("=y")
    app.expect_rows("y=x", "1/root(4,x^{2})=y")
    app.shot()
    app.key("Home", "Up", "Up")  # to the top of the fraction, then the row above
    app.type("3")
    app.expect("the row above", lambda: "3" in app.rows()[0], True)


@scenario("y=x")
def brackets(app):
    """The other bracket appears by itself, and stays a ghost until it's settled."""
    app.click(200, 57)
    app.key("Down")
    app.type("2(x+1", 0.005)
    app.expect_rows("y=x", "2(x+1)")
    app.shot()  # with a faint one
    app.type(")3", 0.005)
    app.expect_rows("y=x", "2(x+1)3")
    app.shot()
    app.key("Left", "BackSpace")  # it moves to the end
    app.expect_rows("y=x", "2(x+13)")
    app.shot()
    app.key("BackSpace", "BackSpace")
    app.type(")")  # and here it goes back to where it's typed
    app.expect_rows("y=x", "2(x)3")
    app.ctrl("z")
    app.expect("undo", lambda: "2(x)3" in app.rows(), False)
    app.ctrl("y")
    app.expect_rows("y=x", "2(x)3")
    app.click(200, 57)
    app.key("Down")
    app.replace("x+1")
    with app.holding("Shift"):
        app.key("Left", "Left", "Left")
    app.type("(")
    app.expect_rows("y=x", "(x+1)")
    app.key("End")
    app.type("/[(x,2", 0.005)
    app.expect_rows("y=x", "(x+1)/[(x,2)]")
    app.shot()
    app.ctrl("a")
    app.key("BackSpace")  # or they'd go around what's selected
    app.type("{x>0:|x|,1/(x+2")
    app.expect_rows("y=x", "{x>0:|x|,1/(x+2)}")
    app.key("Up")
    app.shot()


def structure(app):
    """The rows, with > in front of folders and + in front of what's in one."""
    rows = []
    for line in app.session():
        key, _, value = line.partition(" ")
        if key == "row":
            rows.append(value)
        elif key == "folder":
            rows[-1] = ">" + rows[-1]
        elif key == "in-folder":
            rows[-1] = "+" + rows[-1]
    return rows


def expect_structure(app, *expected):
    app.expect("the folders", lambda: structure(app), list(expected))


@scenario()
def folders(app):
    """Making a folder, writing in it, collapsing and hiding it, and undo."""
    app.type("y=1")
    app.click(*ADD)
    app.click(*ADD_FOLDER)
    app.type("Lines")
    app.key("Return")
    app.type("y=3")
    app.key("Return")
    app.type("y=5")
    expect_structure(app, "y=1", ">Lines", "+y=3", "+y=5")
    app.shot()
    app.key("Down")
    app.type("y=7")
    expect_structure(app, "y=1", ">Lines", "+y=3", "+y=5", "y=7")
    line = app.at(-5, 3)
    shown = lambda: is_colored(app.pixel(*line))
    app.wait(shown, "a line from the folder")
    app.click(*handle(1))  # hides what's in it
    app.wait(lambda: not shown(), "it to be hidden")
    app.expect("only the folder is hidden", lambda: len(app.lines("hidden")), 1)
    app.click(*handle(1))
    app.wait(shown, "it to be shown again")

    app.click(*COLLAPSE(1))
    app.expect("it's collapsed", lambda: len(app.lines("collapsed")), 1)
    if not shown():
        raise Failed("Collapsing hides the line")
    app.shot()
    app.click(150, handle(1)[1])
    app.key("Down")  # over what isn't listed
    app.type("+1")
    expect_structure(app, "y=1", ">Lines", "+y=3", "+y=5", "y=7+1")
    app.click(*COLLAPSE(1))
    app.click(317, handle(1)[1])  # deletes it with everything in it
    expect_structure(app, "y=1", "y=7+1")
    app.ctrl("z")
    expect_structure(app, "y=1", ">Lines", "+y=3", "+y=5", "y=7+1")
    app.click(*handle(1), which=3)
    app.shot()
    app.click(handle(1)[0] + 40, handle(1)[1] + 18)  # Ungroup
    expect_structure(app, "y=1", "y=3", "y=5", "y=7+1")
    app.ctrl("z")
    expect_structure(app, "y=1", ">Lines", "+y=3", "+y=5", "y=7+1")


@scenario("y=1", "F\n folder", "y=3\n in-folder", "y=5", "G\n folder")
def folder_dragging(app):
    """Rows go in and out of folders, and folders move with what's in them."""
    expect_structure(app, "y=1", ">F", "+y=3", "y=5", ">G")
    app.drag(handle(0), handle(1))
    expect_structure(app, ">F", "+y=1", "+y=3", "y=5", ">G")
    app.drag((39, handle(2)[1]), handle(3))
    expect_structure(app, ">F", "+y=1", "y=5", "y=3", ">G")
    app.drag(handle(0), handle(3))
    expect_structure(app, "y=5", "y=3", ">F", "+y=1", ">G")
    app.drag(handle(2), handle(4))
    expect_structure(app, "y=5", "y=3", ">G", ">F", "+y=1")
    app.drag((39, handle(4)[1]), handle(5))  # onto the blank line
    expect_structure(app, "y=5", "y=3", ">G", ">F", "y=1")
    app.click(150, handle(2)[1])
    app.click(*ADD)
    app.click(*ADD_EXPRESSION)
    app.type("a=2")
    expect_structure(app, "y=5", "y=3", ">G", "+a=2", ">F", "y=1")
    for _ in range(3):
        app.key("BackSpace")
    expect_structure(app, "y=5", "y=3", ">G", "+", ">F", "y=1")
    app.key("BackSpace")
    expect_structure(app, "y=5", "y=3", ">G", ">F", "y=1")


@scenario("y=2x")
def function_menu(app):
    """Choosing a function types it where the caret was."""
    app.click(150, 57)
    app.key("End")
    app.type("+")
    app.click(*FUNCTIONS)
    app.shot()
    app.type("hyperbolic cos")
    app.shot()
    app.key("Return")
    app.type("x")
    app.expect_rows("y=2x+cosh(x)")
    app.type(")-1")  # the bracket that's already there
    app.expect_rows("y=2x+cosh(x)-1")
    app.click(*FUNCTIONS)
    app.type("sqrt")
    app.key("Return")
    app.type("9")
    app.expect_rows("y=2x+cosh(x)-1sqrt(9)")
    app.key("Down")
    app.click(*FUNCTIONS)
    app.click(200, 122)  # the first in the list
    app.type("1")
    app.expect_rows("y=2x+cosh(x)-1sqrt(9)", "sin(1)")
    app.click(*FUNCTIONS)
    app.key("Escape")
    app.settle()
    app.expect_rows("y=2x+cosh(x)-1sqrt(9)", "sin(1)")


@scenario("a = 1", "a -> a + 1", "(2, 3)\n on-click a -> 10a",
          "polygon((-8,-8),(-2,-8),(-2,-2),(-8,-2))\n on-click a -> 0",
          "b = 2\n slider-min 0\n slider-max 3\n slider-step", "b -> b + 5")
def actions(app):
    """Running actions with buttons, clicks and by themselves."""
    first = lambda: app.rows()[0]
    app.shot()
    app.click(*RUN(1))
    app.expect("one more", first, "a = 2")
    app.click(*RUN(1))
    app.expect("one more", first, "a = 3")
    app.ctrl("z")
    app.expect("undone", first, "a = 2")
    app.click(*app.at(2, 3))
    app.expect("a click on the point", first, "a = 20")
    app.click(*app.at(-5, -5))
    app.expect("a click in the polygon", first, "a = 0")
    app.click(*app.at(5, -5))
    app.settle()
    app.expect("a click on nothing", first, "a = 0")
    app.click(65, 414)  # the other one's button
    app.expect("the slider's maximum", lambda: app.rows()[4], "b = 3")


@scenario("a = 0", "a -> a + 1\n interval 100", "b = 0")
def repeating(app):
    """An action that repeats isn't something to undo, and stops."""
    first = lambda: float(app.rows()[0][4:])
    app.click(*REPEAT(1))
    time.sleep(2.5)  # nothing is saved until it stops
    app.click(*REPEAT(1))
    app.wait(lambda: first() != 0, "it to repeat")
    last = first()
    if not 15 <= last <= 30:
        raise Failed(f"It ran {last} times in 2.5 seconds")
    app.settle()
    app.expect("it stopped", first, last)
    app.ctrl("z")
    app.settle()
    app.expect("nothing to undo", first, last)


@scenario("random()", "C = rgb(0, 0, 255)", "y = 2", "a = 3")
def colors_and_copies(app):
    """New random numbers, a color from a variable, and copies of rows."""
    app.shot()
    before = app.lines("seed")
    app.click(120, 118)  # New random numbers
    app.wait(lambda: app.lines("seed") not in (before, []), "another seed")
    app.click(22, 220, which=3)
    app.click(44, 269)  # the color
    app.expect("its color", lambda: app.lines("color-name"), ["color-name C"])
    app.wait(lambda: is_blue(app.pixel(*app.at(5, 2))), "a blue line")
    app.click(60, 487)  # Duplicate
    app.expect_rows("random()", "C = rgb(0, 0, 255)", "y = 2", "y = 2", "a = 3")
    app.expect("the same style", lambda: app.lines("color-name"), ["color-name C"] * 2)
    app.click(22, 303, which=3)
    app.click(60, 318)
    app.expect_rows("random()", "C = rgb(0, 0, 255)", "y = 2", "y = 2", "a = 3", "a_1 = 3")
    app.shot()


# ---------------------------------------------------------------- tables


def fill_table(app):
    app.click(*ADD)
    app.click(*ADD_TABLE)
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
    app.replace("x_1^2")
    app.key("Right")
    app.type("/4")
    app.expect("the new column", lambda: app.lines("column"),
               ["column x_1", "column y_1", "column x_{1}^{2}/4"])
    app.shot()


@scenario()
def regression(app):
    """A fit that follows the table's points."""
    fill_table(app)
    app.click(80, 246)
    app.type("y_1~m x_1+b")
    app.key("Return")
    app.type("(1,m+b)")  # follows the line, and shows what was found
    app.expect_rows("", "y_{1}~m x_{1}+b", "(1,m+b)")
    app.shot()
    app.drag(app.at(2, 4), app.at(2, 7))
    app.expect("the point to move", lambda: app.lines("cell")[4:5], ["cell 7"])
    app.shot()


# ---------------------------------------------------------------- the graph


@scenario("x^2")
def scroll_moving(app):
    """Scrolling while the mouse moves doesn't leave the graph behind."""
    app.click(*RESET)
    app.expect_view(0, 0, 20 / 940, 20 / 940)
    for i in range(300):
        app.server.send("Motion", -1, 900 + i % 40, 300)
        for down in (True, False):
            app.server.send("Button", 5 if i < 20 else 4 + i % 2, down)
    unit = 20 / 940 / 0.88 ** 20
    app.wait(lambda: abs(app.view()[2] / unit - 1) < 0.001, "the graph to catch up", 3)


def is_line(pixel):
    red, green, blue = pixel
    return red > green + 60 and red > blue + 60


@scenario("A = (-5, -2)", "B = (0, 4)", "C = (6, -1)", "(1-t)A + t B", "(1-t)B + t C",
          "(1-t)^2 A + 2t(1-t)B + t^2 C", "(1-t)(1-2t)A + 4t(1-t)B + t(2t-1)C",
          "A cos(pi t/2)^2 + C sin(pi t/2)^2 + B sin(pi t)", "distance((x, y), B) = distance(A, B)")
def interpolation(app):
    """Dragging a point takes along all curves that depend on it."""
    # The middle of the Bezier curve, and the right of the circle
    def bezier(x, y):
        return app.at((-5 + 2 * x + 6) / 4, (-2 + 2 * y - 1) / 4)

    def circle(x, y):
        return app.at(x + ((x + 5) ** 2 + (y + 2) ** 2) ** 0.5, y)

    app.wait(lambda: is_line(app.pixel(*bezier(0, 4))) and is_line(app.pixel(*circle(0, 4))),
             "the curves")
    at = 0, 4
    for to in ((-3, 5), (1, 3), (-1, -5)):
        before = at
        app.drag(app.at(*at), app.at(*to), steps=40)
        at = to
        app.wait(lambda: is_line(app.pixel(*bezier(*at))) and is_line(app.pixel(*circle(*at))),
                 f"the curves to follow to {at}")
        if is_line(app.pixel(*circle(*before))):
            raise Failed(f"The circle is still where it was with {before}")
    app.expect_rows("A = (-5, -2)", "B = (-1, -5)", *app.rows()[2:])


def expect_lines(app, what, *places):
    """Waits until lines go through all of these places on the graph."""
    app.wait(lambda: all(is_line(app.pixel(*app.at(x, y))) for x, y in places), what)


def slide(app, to):
    """Drags the slider of the first line, and returns the value it ends at."""
    before = app.rows()[0]
    app.drag((200, 97), (to, 97), steps=40)
    app.wait(lambda: app.rows()[0] != before, "the slider to move")
    app.settle()
    return float(app.rows()[0].split("=")[1])


@scenario("c=1", "f(x)=3sin(x)+x^3/60", "y=f(x)", "y=f'(x)", "y=f'(c)(x-c)+f(c)",
          "y=f(c)+f'(c)(x-c)+f''(c)(x-c)^2/2", "(c,f(c)),(c,f'(c))", "y=int_0^x f(t) dt-5")
def derivatives(app):
    """Everything made from the derivatives at a slider's position goes along with it."""
    def f(x):
        return 3 * sin(x) + x ** 3 / 60

    def slope(x):
        return 3 * cos(x) + x ** 2 / 20

    def places(c):
        bend = -3 * sin(c) + c / 10
        tangent = [(c + d, f(c) + slope(c) * d) for d in (-1.2, 1.2)]
        parabola = [(c + d, f(c) + slope(c) * d + bend * d ** 2 / 2) for d in (-1.2, 1.2)]
        return tangent + parabola

    still = [(2, f(2)), (4, slope(4)), (3, 3 - 3 * cos(3) + 3 ** 4 / 240 - 5)]
    expect_lines(app, "the graph", *places(1), *still)
    for to in (188, 214, 206):
        c = slide(app, to)
        expect_lines(app, f"the tangent and the parabola at {c}", *places(c), *still)


@scenario("a=2", "f(x)=a x^2/4-3", "y=f'(x)", "d/dx x!")
def written_derivative(app):
    """The button adds a copy with a formula, which goes along with the slider and can be undone."""
    app.shot()
    app.click(115, 225)
    copy = "y=a x/2"
    app.expect_rows("a=2", "f(x)=a x^2/4-3", "y=f'(x)", copy, "d/dx x!")
    app.click(22, 189)  # hides the original
    a = slide(app, 230)
    # In black, the next color
    app.wait(lambda: all(max(app.pixel(*app.at(x, a * x / 2))) < 90 for x in (-2, 1.5)), "the copy")
    app.ctrl("z")
    app.ctrl("z")
    app.ctrl("z")
    app.expect_rows("a=2", "f(x)=a x^2/4-3", "y=f'(x)", "d/dx x!")
    app.click(115, 312)  # There's no formula, and a window says so.
    app.shot()
    app.key("Escape")
    app.click(115, 225)
    app.expect_rows("a=2", "f(x)=a x^2/4-3", "y=f'(x)", copy, "d/dx x!")


@scenario("A=(-5,-3)", "B=(0,5)", "C=(6,-2)", "(1-t)A+t B", "(1-t)B+t C", "(1-t)C+t A",
          "M(P,Q)=(P+Q)/2", "(1-t)A+t M(B,C)", "s(P)=P.x^2+P.y^2",
          "d=2(A.x(B.y-C.y)+B.x(C.y-A.y)+C.x(A.y-B.y))",
          "O=(s(A)(B.y-C.y)+s(B)(C.y-A.y)+s(C)(A.y-B.y),s(A)(C.x-B.x)+s(B)(A.x-C.x)+s(C)(B.x-A.x))/d",
          "distance((x,y),O)=distance(A,O)", "distance((x,y),A)=distance((x,y),B)")
def triangle(app):
    """Dragging a corner takes along what is calculated from it by way of other lines."""
    b, c = (0, 5), (6, -2)

    def places(a):
        def square(p):
            return p[0] ** 2 + p[1] ** 2

        d = 2 * (a[0] * (b[1] - c[1]) + b[0] * (c[1] - a[1]) + c[0] * (a[1] - b[1]))
        x = (square(a) * (b[1] - c[1]) + square(b) * (c[1] - a[1]) + square(c) * (a[1] - b[1])) / d
        y = (square(a) * (c[0] - b[0]) + square(b) * (a[0] - c[0]) + square(c) * (b[0] - a[0])) / d
        radius = hypot(a[0] - x, a[1] - y)
        circle = [(x + radius * cos(t), y + radius * sin(t)) for t in (0.2, 2.9, 3.6, 5.5)]
        side = [(0.7 * a[0] + 0.3 * q[0], 0.7 * a[1] + 0.3 * q[1]) for q in (b, c)]
        median = (0.6 * a[0] + 0.2 * (b[0] + c[0]), 0.6 * a[1] + 0.2 * (b[1] + c[1]))
        middle = (a[0] + b[0]) / 2, (a[1] + b[1]) / 2
        bisector = [(middle[0] + k * (x - middle[0]), middle[1] + k * (y - middle[1])) for k in (0.3, 0.8)]
        return circle + side + bisector + [median]

    at = -5, -3
    expect_lines(app, "the triangle", *places(at))
    for to in ((-7, 1), (-3, -5), (-6, -2)):
        app.drag(app.at(*at), app.at(*to), steps=40)
        at = to
        expect_lines(app, f"everything to follow to {at}", *places(at))
    app.expect_rows("A=(-6,-2)", *app.rows()[1:])


@scenario("P=(2,1)", "g(x,y)=2sin(x)cos(y)+x y/6", "0=g(x,y)-g(P.x,P.y)", "y=g(x,P.y)",
          "h(x,y)=d/dy g(x,y)", "x=h(P.x,y)", "g(x,y)>g(P.x,P.y)+2")
def surface(app):
    """Level lines and partial derivatives at a point that moves."""
    def g(x, y):
        return 2 * sin(x) * cos(y) + x * y / 6

    def level(value, x, start):
        """Where the level line goes through this x, next to `start`"""
        y = start
        for _ in range(50):
            y -= (g(x, y) - value) / (-2 * sin(x) * sin(y) + x / 6)
        return x, y

    at = 2, 1
    for to in (None, (3, -2), (-2, 2), (1, 2)):
        if to:
            app.drag(app.at(*at), app.at(*to), steps=40)
            at = to
        x, y = at
        section = [(d, g(d, y)) for d in (-4, -1.3, 1.1, 4.5)]
        partial = [(-2 * sin(x) * sin(d) + x / 6, d) for d in (-5, -2.6, 0.4, 5)]
        expect_lines(app, f"the lines for {at}", *section, *partial, level(g(x, y), x + 0.3, y))


@scenario("a=1", "f(x,y)=a sin(x)-y/2", "D(P)=0.7P/distance(P,(0,0))",
          "[(i,j)+t D((1,f(i,j))) for i=[-9...9],j=[-7...7]]", "0=f(x,y)-0.25",
          "y=a(sin(x)/2-cos(x))/1.25+3e^(-x/2)")
def field(app):
    """Hundreds of short lines that all depend on a slider."""
    def places(a):
        ends = []
        for i, j in ((-8, 3), (-3, -4), (2, 5), (6, -6), (8, 1)):
            slope = a * sin(i) - j / 2
            length = 0.7 / hypot(1, slope)
            ends += [(i + k * length, j + k * length * slope) for k in (0.2, 0.8)]
        return ends + [(x, a * (sin(x) / 2 - cos(x)) / 1.25 + 3 * exp(-x / 2)) for x in (0.5, 4.5)]

    expect_lines(app, "the field", *places(1))
    for to in (188, 214):
        a = slide(app, to)
        expect_lines(app, f"the field for {a}", *places(a))
    if (used := app.cpu(2)) > 1:
        raise Failed(f"Uses the processor after that: {used}")


@scenario("a=1", "y=4sin(1000a x)", "sin(x y)>2-a")
def dense(app):
    """Waves too dense to follow, and much to send to the graphics card."""
    app.wait(lambda: is_line(app.pixel(*app.at(3, 3.5))), "the wave")
    if is_line(app.pixel(*app.at(3, 4.5))) or is_line(app.pixel(*app.at(3, -4.5))):
        raise Failed("The wave is too high")
    app.move(900, 400)
    app.scroll(-12)  # zooming out
    unit = 20 / 940 / 0.88 ** 12
    app.wait(lambda: abs(app.view()[2] / unit - 1) < 0.001, "zooming out")
    app.drag((200, 97), (190, 97), steps=20)  # the slider: a lower a has a smaller region
    app.settle()
    app.wait(lambda: is_line(app.pixel(*app.at(3, 0.5, app.view()))), "the wave after that")
    if (used := app.cpu(2)) > 1:
        raise Failed(f"Uses the processor after that: {used}")


@scenario("x^2")
def zoom(app):
    """Scrolling, one axis at a time, and the blue axis that shows which one."""
    unit = 20 / 940
    axis = 1000, 400  # a spot on the x axis
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(900, 200)
    with app.holding("Shift"):  # does nothing away from the axes
        app.scroll(-5)
        time.sleep(0.5)
        if is_blue(app.pixel(*axis)):
            raise Failed("Shift highlights an axis that's far away")
        app.settle()
        app.expect_view(0, 0, unit, unit)
        app.move(817, 404)  # close to both, but closer to x
        app.wait(lambda: is_blue(app.pixel(*axis)), "the x axis to turn blue")
        app.move(814, 300)
        app.wait(lambda: not is_blue(app.pixel(*axis)), "the y axis to take over")
        app.scroll(-3)
        app.expect_view(0, None, unit, unit / 0.88 ** 3)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(860, 420)
    with app.holding("Shift"):
        app.wait(lambda: is_blue(app.pixel(*axis)), "the x axis to turn blue again")
        # The y axis comes close to the mouse, but it has to stay with x.
        app.scroll(-10)
        app.expect_view(None, 0, unit / 0.88 ** 10, unit)
    app.wait(lambda: not is_blue(app.pixel(*axis)), "the axis to turn black")
    app.click(*RESET)
    app.move(1000, 600)
    app.expect_view(0, 0, unit, unit)
    with app.holding("Ctrl"):  # does nothing
        app.scroll(3)
        app.settle()
        app.expect_view(0, 0, unit, unit)
    app.click(200, 57)
    app.type("+1")
    with app.holding("Shift"):  # as for typing a capital
        time.sleep(0.5)
        if is_blue(app.pixel(*axis)):
            raise Failed("Shift highlights an axis while typing")
    app.drag((700, 600), (794, 553))
    app.expect_view(-2, -1, unit, unit)


@scenario("x^2")
def zoom_origin(app):
    """Close to the origin, zooming in keeps it in place and zooming out attracts it."""
    unit = 20 / 940
    near = 0.88 ** 3
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(850, 370)  # 40 pixels to the right and 30 up
    app.scroll(3)
    app.expect_view(0, 0, unit * near, unit * near)
    app.scroll(-3)
    app.expect_view(-40 * (1 - near) * unit, -30 * (1 - near) * unit, unit, unit)
    app.scroll(-30)  # all the way to the mouse
    far = unit / 0.88 ** 30
    app.expect_view(-40 * far, -30 * far, far, far)
    app.scroll(30)  # and it stays there
    app.expect_view(-40 * unit, -30 * unit, unit, unit)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(850, 395)
    with app.holding("Shift"):  # the same for one axis
        app.scroll(3)
        app.expect_view(0, 0, unit * near, unit)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.move(870, 400)  # too far away, so it zooms around the mouse
    app.scroll(3)
    app.expect_view(60 * (1 - near) * unit, 0, unit * near, unit * near)


@scenario("x^2")
def undo_view(app):
    """Undo and redo of panning, zooming and Reset."""
    unit = 20 / 940
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.drag((700, 600), (794, 553))
    app.expect_view(-2, -1, unit, unit)
    app.move(1200, 700)
    app.scroll(-4)  # all of it is one step
    far = unit / 0.88 ** 4
    app.expect_view(None, None, far, far)
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.ctrl("z")
    app.expect_view(None, None, far, far)
    app.ctrl("z")
    app.expect_view(-2, -1, unit, unit)
    app.click(*UNDO)
    app.expect_view(0, 0, unit, unit)
    app.click(*REDO)
    app.expect_view(-2, -1, unit, unit)
    # A click that moves a little isn't a step, and keeps the view.
    app.drag((900, 700), (902, 700), steps=2)
    app.settle()
    app.ctrl("z")
    app.expect_view(0, 0, unit, unit)


@scenario("x^2")
def undo_view_typing(app):
    """Undo and redo of moving the graph between changes of the list."""
    unit = 20 / 940
    far = unit / 0.88 ** 4
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    # Typing can go on after undoing a move.
    app.click(200, 57)
    app.type("+1")
    app.expect_rows("x^2+1")
    app.move(1200, 700)
    app.scroll(-4)
    app.expect_view(None, None, far, far)
    app.key("Left")
    app.ctrl("z")
    app.expect_view(0, 0, unit, unit)
    app.type("3")
    app.expect_rows("x^2+31")
    app.ctrl("z")
    app.expect_rows("x^2+1")
    app.ctrl("z")
    app.expect_rows("x^2")
    # Looking around keeps what was undone.
    app.drag((700, 600), (794, 553))
    app.expect_view(-2, -1, unit, unit)
    app.ctrl("y")
    app.expect_rows("x^2+1")
    app.expect_view(-2, -1, unit, unit)


@scenario("x^2")
def undo_view_log(app):
    """Undoing moves from before an axis became logarithmic, which isn't undone itself."""
    unit = 20 / 940
    app.click(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.drag((1200, 600), (400, 600))
    app.expect_view(800 * unit, 0, unit, unit)
    app.click(200, 57)
    app.type("+1")
    app.expect_rows("x^2+1")
    app.click(*SETTINGS)
    app.click(1057, 261)
    app.key("Escape")
    low, high = math.log10(800 * unit - 10), math.log10(800 * unit + 10)
    moved = (low + high) / 2, 0, (high - low) / 940, unit
    app.expect_view(*moved)
    app.ctrl("z")
    app.expect_rows("x^2")
    app.expect_view(*moved)
    app.click(*UNDO)
    app.expect_view(-0.5, 0, 3 / 940, unit)  # from 0.01 to 10
    app.click(*REDO)
    app.expect_view(*moved)
    app.click(*REDO)
    app.expect_rows("x^2+1")
    app.expect_view(*moved)
    app.expect("the axis", lambda: app.lines("x-log"), ["x-log"])


@scenario("(3,4)")
def undo_pinch(app):
    """A pinch is one step, even if the fingers aren't lifted together."""
    unit = 20 / 940
    app.tap(*RESET)
    app.expect_view(0, 0, unit, unit)
    app.fingers([(710, 500), (910, 300)], [(610, 600), (1010, 200)], lift=False)
    app.finger("up", 0, 610, 600)
    time.sleep(0.2)
    app.finger("move", 1, 1030, 220)
    time.sleep(0.2)
    app.finger("up", 1, 1030, 220)
    app.expect_view(-20 * unit / 2, 20 * unit / 2, unit / 2, unit / 2)
    app.tap(*UNDO)
    app.expect_view(0, 0, unit, unit)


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


@scenario("y=x")
def stretching(app):
    """Dragging with Shift: the origin stays, and what was under the mouse follows it."""
    unit = 20 / 940
    app.click(*RESET)
    app.drag((700, 600), (800, 550))  # so the origin is at 910, 350
    app.expect_view(-100 * unit, -50 * unit, unit, unit)

    def drag(start, end, key="Shift"):
        with app.holding(key):
            app.drag(start, end)

    x = 200 / 300
    drag((1110, 345), (1210, 390))  # only the axis it began at
    app.expect_view(-100 * unit * x, -50 * unit, unit * x, unit)
    y = 200 / 100
    drag((905, 550), (950, 450))
    app.expect_view(-100 * unit * x, -50 * unit * y, unit * x, unit * y)
    app.ctrl("z")
    app.ctrl("z")
    app.expect_view(-100 * unit, -50 * unit, unit, unit)
    # Away from both, the proportions stay the same, and only the diagonal counts.
    both = 400 / 500
    drag((1110, 150), (1160, 100))  # from 200 + 200 pixels away
    app.expect_view(-100 * unit * both, -50 * unit * both, unit * both, unit * both)
    app.ctrl("z")
    app.expect_view(-100 * unit, -50 * unit, unit, unit)
    drag((1110, 150), (1030, 70))  # to the left and up
    app.settle()
    app.expect_view(-100 * unit, -50 * unit, unit, unit)
    both = 350 / 250
    drag((710, 500), (760, 450))  # toward the origin from the other side
    app.expect_view(-100 * unit * both, -50 * unit * both, unit * both, unit * both)
    app.ctrl("z")
    app.expect_view(-100 * unit, -50 * unit, unit, unit)
    # With Alt, each axis is on its own.
    both_x, both_y = 200 / 250, 150 / 300
    drag((710, 500), (660, 650), "Alt_L")
    app.expect_view(-100 * unit * both_x, -50 * unit * both_y, unit * both_x, unit * both_y)
    app.ctrl("z")
    app.expect_view(-100 * unit, -50 * unit, unit, unit)
    drag((1010, 350), (700, 350))  # past the origin, which it can't turn around
    app.expect_view(-100 * unit * 10, -50 * unit, unit * 10, unit)
    app.click(*RESET)
    app.expect_rows("y=x")


@scenario("(3,0)", "y=x")
def moving_along(app):
    """Dragging with Ctrl moves only along the axis that it began at, and everything elsewhere."""
    unit = 20 / 940
    axis = 1100, 400
    app.click(*RESET)
    app.move(1000, 395)
    with app.holding("Ctrl"):
        app.wait(lambda: is_blue(app.pixel(*axis)), "the x axis to turn blue")
        app.drag(app.at(3, 0), (1050, 440))  # not the point there
        app.expect_view(-(1050 - 951) * unit, 0, unit, unit)
        app.scroll(3)  # does nothing
    app.wait(lambda: not is_blue(app.pixel(*axis)), "the axis to turn black")
    app.ctrl("z")
    app.expect_view(0, 0, unit, unit)
    with app.holding("Ctrl"):
        app.drag((812, 600), (900, 550))
        app.expect_view(0, -50 * unit, unit, unit)
        app.drag((1000, 600), (1100, 620))
        app.expect_view(-100 * unit, -30 * unit, unit, unit)
    app.expect_rows("(3,0)", "y=x")


@scenario("y=x")
def stretching_edge(app):
    """Dragging an axis with Shift while the origin is out of view: the edge closest to it stays."""
    unit = 20 / 940

    def drag(start, end, key="Shift"):
        with app.holding(key):
            app.drag(start, end)

    app.click(*RESET)
    drag((1200, 400), (600, 400), "Ctrl")  # 0 is now 130 pixels to the left of the view
    app.expect_view(600 * unit, 0, unit, unit)
    drag((540, 400), (740, 400))  # from 200 to 400 pixels away from the left edge
    app.expect_view((130 + 235) * unit, 0, unit / 2, unit)
    app.click(*RESET)
    drag((500, 400), (1100, 400), "Ctrl")  # and to the right of it
    drag((1080, 400), (1180, 400))
    app.expect_view((-130 - 940) * unit, 0, unit * 2, unit)
    app.click(*RESET)
    drag((810, 700), (810, 200), "Ctrl")  # and above
    app.expect_view(0, -500 * unit, unit, unit)
    drag((810, 200), (810, 400))
    app.expect_view(0, (-100 - 200) * unit, unit, unit / 2)


@scenario("y=x", document="x-log\n")
def stretching_log(app):
    """The same on a logarithmic axis, which keeps its left end."""
    app.click(*RESET)
    app.settle()
    left = lambda: app.view()[0] - 470 * app.view()[2]
    at, scale = left(), app.view()[2]
    with app.holding("Shift"):
        app.drag((540, 400), (740, 400))  # 200 and 400 from the edge
    app.wait(lambda: abs(app.view()[2] - scale / 2) < 0.01 * scale, "the axis to be zoomed")
    if abs(left() - at) > 0.01:
        raise Failed(f"The left end moved from {at} to {left()}")


@scenario("(1,2)", "a=3", "(a,-2)")
def point_dragging(app):
    """The style menu decides whether a point can be dragged, and along which axes."""
    draggable, x, y = (45, 329), (153, 329), (204, 329)

    def choose(row, *places):
        app.click(*handle(0) if row == 0 else (22, 174), 3)
        for px, py in places:
            app.click(px, py + (117 if row else 0))  # the menu opens at the dot
        app.shot()
        app.key("Escape")

    choose(0, x)
    app.expect("only up and down", lambda: app.lines("drag"), ["drag y"])
    app.drag(app.at(1, 2), app.at(4, 5))
    app.expect_rows("(1,5)", "a=3", "(a,-2)")
    choose(0, x, y)
    app.expect("only to the sides", lambda: app.lines("drag"), ["drag x"])
    app.drag(app.at(1, 5), app.at(4, 7))
    app.expect_rows("(4,5)", "a=3", "(a,-2)")
    choose(0, draggable)
    app.expect("not at all", lambda: app.lines("drag"), ["drag none"])
    app.drag(app.at(4, 5), app.at(6, 5))  # moves the graph instead
    app.expect_view(-2, None, None, None)
    app.expect_rows("(4,5)", "a=3", "(a,-2)")
    app.ctrl("z")
    app.ctrl("z")
    app.expect("undo", lambda: app.lines("drag"), ["drag x"])
    choose(0, draggable, draggable)
    app.expect("both again", lambda: app.lines("drag"), [])
    app.drag(app.at(4, 5), app.at(2, 1))
    app.expect_rows("(2,1)", "a=3", "(a,-2)")
    # A slider is only changed if its axis can be
    choose(2, x)
    app.drag(app.at(3, -2), app.at(5, -4))
    app.expect_rows("(2,1)", "a=3", "(a,-4)")
    choose(2, x)
    app.drag(app.at(3, -4), app.at(5, -4))
    app.expect_rows("(2,1)", "a = 5", "(a,-4)")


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


def is_gray(pixel):
    return max(pixel[:3]) - min(pixel[:3]) < 12 and 60 < pixel[0] < 190


@scenario("a=2", "y=x^2", "y=x+a", "b=1")
def intersections(app):
    """Dots where the clicked curve meets others, their coordinates, and sliders moving them."""
    left, right = app.at(-1, 1), app.at(2, 4)
    away = app.at(-6, -6)

    def dots(*places):
        return lambda: [is_gray(app.pixel(*p)) for p in places]

    def labeled(place):  # those dots are darker
        return app.pixel(*place)[0] < 110

    def label(place):  # the lower edge of its box
        return [app.pixel(place[0] + 30, place[1] - y) for y in range(10, 16)]

    app.click(*away)
    app.expect("dots before clicking", dots(left, right), [False, False])
    app.click(*app.at(1, 1))
    app.move(*away)
    app.expect("dots after clicking the curve", dots(left, right), [True, True])
    app.shot()
    empty = label(left)
    app.move(left[0] + 5, left[1] + 3)
    app.wait(lambda: label(left) != empty, "the coordinates")
    app.shot()
    app.move(*away)
    app.wait(lambda: label(left) == empty, "the coordinates to disappear")
    app.click(*left)
    app.move(*away)
    time.sleep(0.2)
    app.wait(lambda: label(left) != empty, "the coordinates to stay after a click")
    app.shot()
    # They follow a slider. It has to start at the knob, or a would be negative at first.
    app.drag((221, 92), (260, 92))
    app.wait(lambda: app.rows()[0] != "a=2", "the slider to move")
    a = float(app.rows()[0].split("=")[1])
    x = (1 - math.sqrt(1 + 4 * a)) / 2
    moved = app.at(x, x * x)
    app.move(*away)
    app.expect("dots after moving the slider", dots(moved, left), [True, False])
    app.wait(lambda: labeled(moved), "the coordinates to follow")
    app.shot()
    app.click(*moved)  # hides them again
    app.move(*away)
    app.wait(lambda: not labeled(moved), "the coordinates to disappear after another click")
    # Panning keeps them, and clicking somewhere else doesn't.
    app.drag(away, (away[0] + 94, away[1]))
    app.move(*away)
    app.expect("dots after panning", dots((moved[0] + 94, moved[1])), [True])
    app.click(*ADD)  # below the curve that was clicked
    app.click(*ADD_EXPRESSION)
    app.type("c=3")
    app.wait(lambda: app.rows()[2:3] == ["c=3"], "a new line below the clicked curve")
    app.click(*app.at(-6, -6))
    app.expect("dots after clicking elsewhere", dots((moved[0] + 94, moved[1])), [False])


@scenario("y=x^2", "y=x+2")
def intersections_from_list(app):
    """The same dots while typing in the list, and with a finger."""
    left, right = app.at(-1, 1), app.at(2, 4)
    app.click(200, 57)
    app.expect("dots for the row", lambda: [is_gray(app.pixel(*p)) for p in (left, right)], [True, True])
    app.key("End")
    app.type("+2")  # now they meet at 0 and 1
    app.expect("dots after typing", lambda: [is_gray(app.pixel(*p)) for p in (left, app.at(1, 3))],
               [False, True])
    app.tap(*app.at(-6, -6))
    app.expect("no dots", lambda: is_gray(app.pixel(*app.at(1, 3))), False)
    x, y = app.at(2, 6)
    app.tap(x + 15, y + 5)  # fingers don't have to be as precise
    app.expect("dots after tapping", lambda: is_gray(app.pixel(*app.at(1, 3))), True)
    app.tap(*app.at(1, 3))
    app.shot()
    app.fingers([(710, 500), (910, 300)], [(610, 600), (1010, 200)])
    app.shot()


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


# ---------------------------------------------------------------- constructions

@scenario("A=(0,0)", "B=(4,0)", "k=circle(A,B)", "P=glider(k,0.125)", "a=0.25", "glider(segment(A,(-4,4)),a)", "line(A,P)")
def gliders(app):
    """Points on a circle and a segment follow the mouse along those, and what depends on them moves."""
    def place():
        return float(app.rows()[3].split(",")[1].rstrip(")"))
    app.click(*RESET)
    app.settle()
    half = 4 / math.sqrt(2)
    app.shot()
    app.drag(app.at(half, half), app.at(3, 3 * math.sqrt(3)))
    app.wait(lambda: abs(place() - 1 / 6) < 0.002, "the glider to move to 60°")
    app.expect("the line to follow", lambda: is_colored(app.pixel(*app.at(-3, -3 * math.sqrt(3)))), True)
    app.shot()
    app.drag(app.at(-1, 1), app.at(-3, 3))
    app.wait(lambda: abs(float(app.rows()[4].split("=")[1]) - 0.75) < 0.003, "the slider to follow")
    app.drag(app.at(-3, 3), app.at(-6, 6.5))
    app.expect("the end of the segment", lambda: app.rows()[4], "a = 1")
    app.drag(app.at(4, 0), app.at(6, 0))  # B, which makes the circle larger
    app.expect("the point", lambda: app.rows()[1].replace(" ", ""), "B=(6,0)")
    app.ctrl("z")
    app.ctrl("z")
    app.expect("what undo brings back", lambda: app.rows()[4] != "a = 1", True)
    app.shot()


@scenario("A=(1,2)")
def construct(app):
    """Typing names that contain others, like int and arc, and degrees from the menu."""
    def row(i):
        return (app.rows()[i:] or [None])[0]
    app.click(200, 98)
    app.type("P=intersection(line(A,(3,2)),circle(A,2))", 0.01)
    app.expect("the line", lambda: row(1), "P=intersection(line(A,(3,2)),circle(A,2))")
    app.key("Return")
    app.type("strictintersection(arc((0,0),(1,1),(2,0)),ray(A,(1,0)))", 0.01)
    app.key("Return")
    app.type("directedangle(P,A,(1,5))", 0.01)
    app.key("Return")
    app.type("sin(30", 0.01)
    app.click(*FUNCTIONS)
    app.type("Degrees, also", 0.01)
    app.key("Return")
    app.expect("the degrees", lambda: row(4), "sin(30°)")
    app.key("BackSpace")
    app.expect("nothing left of it", lambda: row(4), "sin(30)")
    app.shot()


# ---------------------------------------------------------------- settings and files


@scenario("y=x^2", "(2,4)")
def log_axes(app):
    """Logarithmic axes from the settings, and dragging a point on them."""
    app.click(*SETTINGS)
    app.click(1057, 261)
    app.click(1057, 395)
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
    app.click(1057, 197)  # Polar grid
    app.click(981, 331)  # Step
    app.replace("pi/2")
    app.click(1121, 331)  # Label
    app.type("time")
    app.click(1057, 529)  # Degrees
    app.shot()
    app.expect("the settings", lambda: app.lines("polar-grid", "degrees", "x-label", "x-step"),
               ["polar-grid", "degrees", "x-label time", "x-step pi/2"])


@scenario("y=x")
def settings_place(app):
    """The settings open next to their button, wherever that's clicked, and stay there."""
    def menu(right=WIDTH, y=135):
        """What's dark there, as the grid shows through a little."""
        pixels, x = app.server.pixels(), right - 420
        return [bytes(v < 150 for v in pixels[(row * WIDTH + x) * 4:(row * WIDTH + x + 320) * 4])
                for row in range(y, y + 300)]
    app.click(1200, 138)
    app.move(700, 700)
    time.sleep(0.3)
    first = menu()
    app.shot()
    app.click(700, 700)
    app.expect("whether it closed", lambda: menu() != first, True)
    app.click(1262, 160)
    app.move(700, 700)
    app.expect("the same place", lambda: menu() == first, True)
    # The range of the x axis depends on the width, so this compares what's above it.
    app.resize(1000, 800)
    app.expect("the place in a narrow window", lambda: menu(1000)[:130] == first[:130], True)
    app.shot()
    app.resize(1280, 700)  # not enough room below
    app.expect("the place in a low window", lambda: menu(y=107)[:130] == first[:130], True)
    app.shot()
    app.resize(WIDTH, HEIGHT)
    app.expect("the first place", lambda: menu() == first, True)


@scenario("z = 1 + 2i", "z^2", "y = sqrt(-1)x")
def complex_mode(app):
    """Turning it on from an error, dragging a complex number, and the setting."""
    app.shot()
    app.click(130, 118)  # Turn on complex mode
    app.expect("the mode", lambda: app.lines("complex"), ["complex"])
    app.shot()
    app.drag(app.at(1, 2), app.at(3, -1))
    app.expect("the number to move", lambda: app.rows()[0], "z = 3 - 1i")
    app.drag(app.at(3, -1), app.at(-2, 4))
    app.expect("the number to move back", lambda: app.rows()[0], "z = -2 + 4i")
    app.shot()
    app.click(*SETTINGS)
    app.shot()
    app.click(1057, 523)  # Degrees, which this mode doesn't have
    app.click(882, 558)  # Complex mode
    app.expect("the mode", lambda: app.lines("complex", "degrees"), [])


@scenario("y=x")
def theme(app):
    """Choosing colors, which stay after a restart."""
    app.click(*SETTINGS)
    app.click(921, 622)
    app.shot()
    app.click(960, 442)  # Dark
    app.click(927, 483)  # Background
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
    app.type("y=x^2")
    app.key("Right")
    app.type("/4")
    app.key("Return")
    app.type("a=3")
    app.expect_rows("y=x^{2}/4", "a=3")
    app.kill()
    app.start()
    app.expect_rows("y=x^{2}/4", "a=3")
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
    app.expect_rows("y=x^{2}/4", "a=37")
    app.ctrl("n")
    time.sleep(0.4)
    app.shot()  # asks about the change
    app.key("Escape")
    app.settle()
    app.expect_rows("y=x^{2}/4", "a=37")
    app.ctrl("s")
    app.wait(lambda: "row a=37\n" in open(saved), "the change to be saved")
    app.ctrl("n")
    app.expect_rows()
    app.ctrl("o")
    time.sleep(0.4)
    app.replace("graph.desmic")
    app.key("Return")
    app.expect_rows("y=x^{2}/4", "a=37")


@scenario("random(3)", "y=x")
def random_file(app):
    """Opening a file with random numbers isn't a change, but getting others is."""
    app.expect_title("Untitled*")
    app.ctrl("s")
    time.sleep(0.4)
    app.type("random")
    app.key("Return")
    app.expect_title("random.desmic")
    write(app, "typed.desmic", "row random(3)\n")  # without a seed
    for name in "typed.desmic", "random.desmic":
        open_file(app, name)
        app.expect_title(name)
        app.settle()
        app.expect_title(name)
        app.quit()
        app.start()
        app.settle()
        app.expect_title(name)
    app.click(125, 116)  # New random numbers
    app.expect_title("random.desmic*")


@scenario()
def moved_view(app):
    """Moving the graph is a change to save, but not clicking it, or moving it back."""
    unit = 20 / 940
    write(app, "graph.desmic", f"view 0 0 {unit} {unit}\nrow y=x\n")
    write(app, "default.desmic", "row y=x^2\n")
    app.drag((700, 600), (794, 553))
    app.expect_view(-2, -1, unit, unit)
    app.expect_title("Untitled")  # there's nothing in it to save
    open_file(app, "graph.desmic")  # so there's no question either
    app.expect_title("graph.desmic")
    app.drag((900, 700), (902, 700), steps=2)  # a click
    app.settle()
    app.expect_title("graph.desmic")
    app.quit()
    app.start()
    app.settle()
    app.expect_title("graph.desmic")
    app.drag((700, 600), (794, 553))
    app.expect_title("graph.desmic*")
    app.ctrl("z")
    app.expect_title("graph.desmic")
    app.ctrl("y")
    app.expect_title("graph.desmic*")
    app.settle()
    app.quit()
    app.start()
    app.settle()
    app.expect_title("graph.desmic*")
    app.ctrl("n")
    time.sleep(0.4)
    app.shot()  # asks about it
    app.key("Escape")
    app.settle()
    app.expect_rows("y=x")
    app.ctrl("s")
    app.expect_title("graph.desmic")
    with open(os.path.join(app.folder, "graph.desmic")) as f:
        saved = next(line for line in f if line.startswith("view ")).split()
    if abs(float(saved[1]) + 2) > 0.1 or abs(float(saved[2]) + 1) > 0.1:
        raise Failed(f"Saved {saved}")
    open_file(app, "default.desmic")  # without a view
    app.expect_rows("y=x^2")
    app.expect_title("default.desmic")
    app.server.resize(app.server.windows()[-1], 1100, 700)  # isn't a change
    app.settle()
    app.expect_title("default.desmic")
    app.server.resize(app.server.windows()[-1], WIDTH, HEIGHT)
    app.settle()
    app.expect_title("default.desmic")
    app.move(1000, 600)
    app.scroll(-2)
    app.expect_title("default.desmic*")
    app.click(*RESET)
    app.expect_title("default.desmic")


@scenario("L=[1...5]", "y=L sin(x)", "int_0^x sin(t^2) dt", "r=theta")
def idle(app):
    """Uses no processor time when nothing happens."""
    app.click(1100, 700)
    app.settle()
    if (used := app.cpu(4)) > 1:
        raise Failed(f"Used {used / 100} s of processor time in 4 s")


# ---------------------------------------------------------------- 3D


def numbers(text):
    return [float(n) for n in text.strip("()").split(",")]


@scenario("z=x^2-y^2", "(1,2)")
def space_mode(app):
    """Into 3D and back, with a graph for each; rotating, zooming, undo, restarting."""
    middle = 810, 400
    app.expect("nothing in 2D", lambda: is_colored(app.pixel(830, 420)), False)
    app.click(115, 133)  # Graph in 3D mode
    app.expect("the mode", app.in_3d, True)
    app.expect_rows("z=x^2-y^2")  # only that line comes along
    app.expect("a surface", lambda: is_colored(app.pixel(830, 420)), True)
    app.shot()
    app.click(*SETTINGS)
    app.shot()
    app.key("Escape")
    app.drag(middle, (910, 450))
    unit = 10 / 800
    app.expect("the angles", app.space_view, [0, 0, 0, unit, unit, unit, 15, 29.5])
    app.shot()
    app.ctrl("z")
    app.expect("the angles before", app.space_view, [0, 0, 0, unit, unit, unit, 30, 22])
    app.ctrl("y")
    app.expect("the angles again", app.space_view, [0, 0, 0, unit, unit, unit, 15, 29.5])
    app.move(*middle)
    app.scroll(1)
    zoomed = round(unit * 0.88, 4)
    app.expect("the zoom", app.space_view, [0, 0, 0, zoomed, zoomed, zoomed, 15, 29.5])
    app.settle()
    app.quit()
    app.start()
    app.expect_rows("z=x^2-y^2")
    app.expect("a surface after a restart", lambda: is_colored(app.pixel(650, 610)), True)
    app.click(*SETTINGS)
    app.click(1063, 705)  # 2D mode
    app.expect("the mode", app.in_3d, False)
    app.expect("nothing in 2D", lambda: is_colored(app.pixel(650, 610)), False)
    app.expect_rows("z=x^2-y^2", "(1,2)")
    app.type("y=3")  # changes only this graph
    app.expect_rows("z=x^2-y^2", "(1,2)", "y=3")
    app.click(115, 133)  # the line is there already
    app.expect("the mode", app.in_3d, True)
    app.expect_rows("z=x^2-y^2")
    app.click(200, 98)
    app.type("(0,0,1)")
    app.expect_rows("z=x^2-y^2", "(0,0,1)")
    app.click(*SETTINGS)
    app.click(1063, 705)
    app.expect("the mode", app.in_3d, False)
    app.expect_rows("z=x^2-y^2", "(1,2)", "y=3")
    app.ctrl("z")  # what was done here, not in 3D
    app.expect_rows("z=x^2-y^2", "(1,2)")
    app.click(*SETTINGS)
    app.click(*MODE)
    app.expect("the mode", app.in_3d, True)
    app.ctrl("z")
    app.expect_rows("z=x^2-y^2")
    app.expect("the same view", app.space_view, [0, 0, 0, zoomed, zoomed, zoomed, 15, 29.5])
    app.click(*RESET)
    app.expect("the default view", app.space_view, [0, 0, 0, unit, unit, unit, 30, 22])


def write(app, name, text):
    with open(os.path.join(app.folder, name), "w") as f:
        f.write("desmic 1\n" + text)


def open_file(app, name):
    app.ctrl("o")
    time.sleep(0.4)
    app.replace(name)
    app.key("Return")


@scenario("(1,2,3)", document="3d\n")
def space_files(app):
    """Files of both kinds, each of which replaces only the graph of its own mode."""
    app.ctrl("s")
    time.sleep(0.4)
    app.type("graph")
    app.key("Return")
    saved = os.path.join(app.folder, "graph.desmic3d")
    app.wait(lambda: os.path.exists(saved), "the file with the ending for 3D")
    write(app, "plane.desmic", "row y=x\n")
    write(app, "cone.desmic3d", "row z^2=x^2+y^2\n")  # the name is enough
    write(app, "old.desmic", "3d\nrow (3,2,1)\n")  # from when there was only one kind
    open_file(app, "plane.desmic")
    app.expect("the mode", app.in_3d, False)
    app.expect_rows("y=x")
    app.type("a=3")
    app.expect_rows("y=x", "a=3")
    open_file(app, "cone.desmic3d")  # the change in 2D stays, so there's no question
    app.expect("the mode", app.in_3d, True)
    app.expect_rows("z^2=x^2+y^2")
    app.type("b=1")
    app.expect_rows("z^2=x^2+y^2", "b=1")
    app.click(*SETTINGS)
    time.sleep(0.3)
    app.click(1063, 705)  # 2D mode
    app.expect("the mode", app.in_3d, False)
    app.expect_rows("y=x", "a=3")
    open_file(app, "old.desmic")  # asks about the 3D graph
    time.sleep(0.4)
    app.shot()
    app.expect("the mode", app.in_3d, True)
    app.expect_rows("z^2=x^2+y^2", "b=1")
    app.click(645, 414)  # Don't save
    app.expect_rows("(3,2,1)")
    app.ctrl("s")  # suggests the name with the new ending
    time.sleep(0.4)
    app.shot()
    app.key("Return")
    app.wait(lambda: os.path.exists(os.path.join(app.folder, "old.desmic3d")), "the converted file")


@scenario(document="3d\n")
def moved_space_view(app):
    """The same as moved_view in 3D, where dragging rotates, and the strength of the perspective."""
    write(app, "graph.desmic3d", "row z=x^2-y^2\n")
    open_file(app, "graph.desmic3d")
    app.expect_rows("z=x^2-y^2")
    app.expect_title("graph.desmic3d")
    app.drag((900, 700), (902, 700), steps=2)  # a click
    app.settle()
    app.expect_title("graph.desmic3d")
    app.quit()
    app.start()
    app.settle()
    app.expect_title("graph.desmic3d")
    app.drag((900, 500), (1000, 500))
    app.expect_title("graph.desmic3d*")
    app.ctrl("n")
    time.sleep(0.4)
    app.shot()
    app.key("Escape")
    app.click(*RESET)
    app.expect_title("graph.desmic3d")
    app.click(*SETTINGS)
    app.drag((1071, 222), (1211, 222))
    app.shot()
    app.expect("the perspective", lambda: app.lines("perspective"), ["perspective 100"])
    app.expect_title("graph.desmic3d*")
    app.drag((1168, 222), (900, 222))
    app.shot()
    app.expect("the perspective", lambda: app.lines("perspective"), ["perspective 0"])


@scenario("y=x^2", "a=1")
def arguments(app):
    """Starting with --3d or a file, and an old session in 3D."""
    app.quit()
    app.start("--3d")
    app.expect("the mode", app.in_3d, True)
    app.expect_rows()
    app.type("z=x")
    app.expect_rows("z=x")
    app.quit()
    app.start()
    app.expect_rows("z=x")

    # With files, the session stays as it is. Quitting asks about both graphs.
    app.quit()
    write(app, "plane.desmic", "row y=1\n")
    app.start("--3d", "plane.desmic")  # the file knows better
    app.type("y=2")
    app.click(*SETTINGS)
    app.click(*MODE)
    time.sleep(0.3)
    app.type("z=y")
    app.process.terminate()
    time.sleep(0.6)
    app.shot("first question")
    app.click(645, 414)  # Don't save
    time.sleep(0.4)
    app.shot("second question")
    if app.process.poll() is not None:
        raise Failed("It didn't ask about the 2D graph")
    app.close_pipe()
    app.click(645, 414)
    app.quit()
    app.expect("the mode of the session", app.in_3d, True)
    app.expect_rows("z=x")

    # From before each mode had a session.
    os.remove(app.path("session.desmic3d"))
    with open(app.path("preferences")) as f:
        rest = f.read().replace("3d\n", "")
    with open(app.path("preferences"), "w") as f:
        f.write(rest)
    with open(app.path("session.desmic"), "w") as f:
        f.write("desmic 1\n3d\nrow (1,2,3)\n")
    app.start()
    app.expect("the mode of the old session", app.in_3d, True)
    app.expect_rows("(1,2,3)")


@scenario("polyhedron((3,0,-2),(-2,3,-2),(-2,-3,-2),(0,0,3),(3,0,-2),(-2,3,-2))", document="3d\n")
def space_zoom_back(app):
    """Zooming in and out again leaves rounding errors, and surfaces can still be found under the mouse."""
    def colors():
        """Around the mouse, where the dot would be."""
        pixels = app.server.pixels()
        return [pixels[(y * WIDTH + 790) * 4:(y * WIDTH + 811) * 4] for y in range(410, 431)]
    app.move(360, 780)
    app.settle()
    without = colors()
    for steps in 5, 20:
        app.move(800, 420)
        app.expect(f"a dot before {steps} steps", lambda: colors() != without, True)
        app.scroll(steps)
        app.settle()
        app.scroll(-steps)
        app.expect(f"a dot after {steps} steps", lambda: colors() != without, True)
        app.move(360, 780)
        app.expect("no dot", lambda: colors() == without, True)


@scenario("z=[-3,0,3]+sin(3x)cos(y)\n  opacity 0.4", "z=x/2", document="3d\n")
def space_hovering(app):
    """The dot under the mouse in 3D leaves nothing behind, although only what's around it is drawn again."""
    places = [(700, 300), (760, 420), (900, 380), (1000, 500), (840, 560), (701, 302)]

    def graph():
        """As soon as it stays the same."""
        def now():
            pixels = app.server.pixels()
            return [pixels[(y * WIDTH + PANEL + 5) * 4:(y + 1) * WIDTH * 4] for y in range(HEIGHT)]
        seen = [now()]

        def stays():
            seen.append(now())
            return len(seen) > 4 and seen[-1] == seen[-2] == seen[-3] == seen[-4]
        app.wait(stays, "the graph to be done")
        return seen[-1]

    def like(before):
        """Graphics cards may round a few pixels in another way if they only draw a part."""
        return all(a == b or max(abs(p - q) for p, q in zip(a, b)) <= 2 for a, b in zip(before, graph()))
    app.move(300, 700)
    without = graph()
    app.move(*places[0])
    first = graph()
    if first == without:
        raise Failed("There's no dot")
    for place in places:
        app.move(*place)
    app.move(*places[0])
    app.shot()
    app.expect("the same as at first", lambda: like(first), True)
    app.move(300, 700)
    app.expect("no dot", lambda: like(without), True)


@scenario("(1,2,3)", "a=2", "(a,-1,0)", document="3d\n")
def space_points(app):
    """Points in 3D can't be dragged. Doing so rotates or moves the graph like anywhere else."""
    app.move(*app.in_space(1, 2, 3))
    app.settle()
    app.shot()
    app.drag(app.in_space(1, 2, 3), app.in_space(3, -1, 3))
    app.wait(lambda: app.space_view() and app.space_view()[6:] != [30, 22], "the graph to rotate")
    app.click(*RESET)
    app.wait(lambda: not app.space_view() or app.space_view()[6:] == [30, 22], "the graph to go back")
    with app.holding("Ctrl"):
        app.drag(app.in_space(2, -1, 0), app.in_space(4, 2, 0))
    app.settle()
    app.shot()
    app.type("")
    app.expect_rows("(1,2,3)", "a=2", "(a,-1,0)")
    if (used := app.cpu(3)) > 1:
        raise Failed(f"Used {used / 100} s of processor time in 3 s")


@scenario(document="3d\nrow b=1\n  slider-min 0\n  slider-max 1\nrow a=-3\nrow A=(a,-2,1)\nrow B=(0,4,-3)\nrow C=(4,-1,3)\n"
                   "row (1-t)A+t B\nrow (1-t)B+t C\nrow (1-t)^2 A+2t(1-t)B+t^2 C\n  to b\n"
                   "row (1-t)(1-2t)A+4t(1-t)B+t(2t-1)C\n  to b\n")
def space_interpolation(app):
    """Curves between three points in 3D follow a point, and end where a slider says."""
    b, c = (0, 4, -3), (4, -1, 3)

    def bezier(a, t):
        return [(1 - t) ** 2 * p + 2 * t * (1 - t) * q + t ** 2 * r for p, q, r in zip(a, b, c)]

    def shows(place):
        x, y = map(round, app.in_space(*place))
        return any(is_colored(app.pixel(x + i, y + j)) for i in (-1, 0, 1) for j in (-1, 0, 1))

    def values():
        rows = app.rows()
        return [float(rows[i].split("=")[1]) for i in (0, 1)]

    app.wait(lambda: all(shows(bezier((-3, -2, 1), t)) for t in (0.3, 0.6, 0.9)), "the curve")
    app.shot()
    app.drag((296, 92), (220, 92), steps=40)
    app.wait(lambda: 0 < values()[0] < 0.9, "the first slider to move")
    app.settle()
    end = values()[0]
    app.wait(lambda: shows(bezier((-3, -2, 1), end - 0.05)) and not shows(bezier((-3, -2, 1), end + 0.08)),
             f"the curve to end at {end}")
    app.shot()
    app.drag((174, 168), (200, 168), steps=40)
    app.wait(lambda: values()[1] != -3, "the second slider to move")
    app.settle()
    app.shot()
    a = values()[1], -2, 1
    app.wait(lambda: all(shows(bezier(a, t)) for t in (end * 0.4, end * 0.8)), f"the curve to follow to {a}")


@scenario(document="3d\nview-3d 0 0 4 0.0125 0.0125 0.0125 30 22\n", preferences=ON_BOX)
def space_grid(app):
    """The grid and the x and y axes stay at the bottom or top of the box when z = 0 is out of view."""
    def has_grid(height):
        """Whether there are lines at that height, where the edges of the box aren't."""
        def dark(x, y, most=225):
            px, py = map(round, app.in_space(x, y, height))
            return min(min(app.pixel(px + i, py + j)) for i in (-1, 0, 1) for j in (-1, 0, 1)) < most
        return all(dark(x, y) for x, y in ((3, 2), (-3, 2), (2, -3), (4, 1))) and \
            dark(3.25, 0, 100) and dark(0, 3.25, 100)  # the axes are darker

    def move(pixels):
        with app.holding("Ctrl"):
            x, y = app.in_space(5, -5, 0)  # at the numbers of z
            app.drag((x, y), (x, y + pixels))

    app.move(600, 700)
    app.wait(lambda: has_grid(-4) and not has_grid(-5), "the grid at 0")
    move(160)
    app.wait(lambda: has_grid(-5) and not has_grid(-4), "the grid at the bottom")
    app.shot()
    move(-350)
    move(-350)
    app.wait(lambda: has_grid(5) and not has_grid(-5), "the grid at the top")
    app.shot()


@scenario(document="3d\nview-3d 9 9 9 0.0125 0.0125 0.0125 30 22\n", preferences=ON_BOX)
def space_axis_lines(app):
    """Each axis stays at the closest side of the box when it's out of view."""
    def expect(x, y, z):
        """That the axes cross there, from -5 to 5"""
        def dark(*place):
            px, py = map(round, app.in_space(*place))
            return min(max(app.pixel(px + i, py + j)) for i in (-1, 0, 1) for j in (-1, 0, 1)) < 100
        app.wait(lambda: all(dark(v, y, z) and dark(x, v, z) and dark(x, y, v) for v in (-3.3, 1.3, 3.3)),
                 f"the axes to cross at {x, y, z}")
        app.shot()

    def move(start, end):
        with app.holding("Ctrl"):
            app.drag(app.in_space(*start), app.in_space(*end))

    app.move(600, 700)
    expect(-5, -5, -5)
    for _ in range(2):
        move((5, -4, -5), (5, 4, -5))  # at the numbers of y, which then go from -12 to -2
    expect(-5, 5, -5)
    for _ in range(2):
        move((-4, 5, -5), (4, 5, -5))
    expect(5, 5, -5)
    for _ in range(2):
        move((5, -5, -4), (5, -5, 4))
    expect(5, 5, 5)


@scenario("z=sin(x)", document="3d\n", preferences=ON_BOX)
def space_axes(app):
    """At an edge with numbers in 3D, dragging with Ctrl moves only that axis, and scrolling with Shift zooms it."""
    unit = 10 / 800
    zoomed = round(unit * 0.88, 4)

    def expect(*view):
        app.wait(lambda: app.space_view() and all(abs(a - b) < 0.05 if i < 3 else abs(a - b) < 1e-4
                 for i, (a, b) in enumerate(zip(app.space_view(), [*view, 30, 22]))), f"the view {view}")

    def on_edge(x, y, z):
        return is_blue(app.pixel(*map(round, app.in_space(x, y, z))))

    app.move(*app.in_space(5, 0, -5))
    app.expect("no highlight yet", lambda: on_edge(5, 1, -5), False)
    with app.holding("Ctrl"):
        app.expect("a highlight", lambda: on_edge(5, 1, -5), True)
        app.shot()
        app.drag(app.in_space(5, 0, -5), app.in_space(5, 3, -5))
        app.shot()
    app.expect("no highlight", lambda: on_edge(5, 1, -5), False)
    expect(0, -3, 0, unit, unit, unit)  # exactly as far as the mouse, also with perspective
    with app.holding("Shift_L"):
        app.scroll(1)  # y is still 0 at the mouse
        expect(0, -2.64, 0, unit, zoomed, unit)
        app.move(*app.in_space(-1, 5, -5))
        app.expect("the highlight of x", lambda: on_edge(1, 5, -5), True)
        app.shot()
    with app.holding("Ctrl"):
        app.drag(app.in_space(-1, 5, -5), app.in_space(3, 5, -5))
    expect(-4, -2.64, 0, unit, zoomed, unit)
    with app.holding("Shift_L"):
        app.move(*app.in_space(5, -5, 2))
        app.expect("the highlight of z", lambda: on_edge(5, -5, 1), True)
        app.shot()
        app.scroll(1)  # and z is 2
        expect(-4, -2.64, 0.24, unit, zoomed, zoomed)
    with app.holding("Ctrl"):
        app.drag(app.in_space(5, -5, 2), app.in_space(5, -5, 1))
        expect(-4, -2.64, 1.12, unit, zoomed, zoomed)
    app.ctrl("z")
    expect(-4, -2.64, 0.24, unit, zoomed, zoomed)
    app.click(*RESET)
    expect(0, 0, 0, unit, unit, unit)
    app.move(810, 400)
    with app.holding("Shift_L"):  # away from the edges, it's everything
        app.scroll(1)
    expect(0, 0, 0, zoomed, zoomed, zoomed)


@scenario("z=sin(x)", document="3d\n", preferences=ON_BOX)
def space_pinch(app):
    """In 3D, two fingers on an edge with numbers stretch and move only that axis."""
    unit = 10 / 800

    def expect(*view):
        app.wait(lambda: app.space_view() and all(abs(a - b) < 0.05 if i < 3 else abs(a - b) < 2e-4
                 for i, (a, b) in enumerate(zip(app.space_view(), [*view, 30, 22]))), f"the view {view}")

    def on_edge(*places, aside=0):
        """That many pixels away from the edge, at a right angle."""
        points = [app.in_space(*p) for p in places]
        (ax, ay), (bx, by) = points
        length = hypot(bx - ax, by - ay)
        return [(x + aside * (by - ay) / length, y - aside * (bx - ax) / length) for x, y in points]

    def is_highlighted(x, y, z):
        return is_blue(app.pixel(*map(round, app.in_space(x, y, z))))

    # What was at -3 and 1 is then at -1 and 4, also with perspective.
    app.fingers(on_edge((5, -3, -5), (5, 1, -5)), on_edge((5, -1, -5), (5, 4, -5)), lift=False)
    app.expect("the highlight of y", lambda: is_highlighted(5, 0, -5), True)
    app.shot()
    for i in range(2):
        app.finger("up", i)
    app.expect("no highlight", lambda: is_highlighted(5, 0, -5), False)
    expect(0, -2.2, 0, unit, unit * 0.8, unit)
    app.fingers(on_edge((-2, 5, -5), (2, 5, -5)), on_edge((-4, 5, -5), (4, 5, -5)))
    expect(0, -2.2, 0, unit / 2, unit * 0.8, unit)
    # On the numbers rather than the edge
    app.fingers(on_edge((5, -5, -4), (5, -5, 4), aside=30), on_edge((5, -5, -2), (5, -5, 2), aside=30))
    expect(0, -2.2, 0, unit / 2, unit * 0.8, unit * 2)
    app.ctrl("z")
    expect(0, -2.2, 0, unit / 2, unit * 0.8, unit)
    app.tap(*RESET)
    expect(0, 0, 0, unit, unit, unit)
    # With just one of them there, it's everything.
    start = [app.in_space(5, 0, -5), (810, 400)]
    app.fingers(start, [start[0], (810, 300)])
    app.wait(lambda: app.space_view()[3] < unit * 0.9, "the pinch to zoom")
    app.expect("the same scales", lambda: len(set(app.space_view()[3:6])), 1)


@scenario(document="3d\n")
def space_numbers(app):
    """In 3D, the advanced settings have the numbers and what Shift does on the axes or on the box."""
    unit = 10 / 800

    def highlighted(x, y, z):
        return is_blue(app.pixel(*map(round, app.in_space(x, y, z))))

    with app.holding("Shift_L"):
        app.move(*app.in_space(0, 2.3, 0))
        app.expect("the highlight of the axis", lambda: highlighted(0, 3.3, 0), True)
        app.shot()
    with app.holding("Ctrl"):
        app.drag(app.in_space(0, 1.3, 0), app.in_space(0, 3.3, 0))
        app.wait(lambda: app.space_view() and abs(app.space_view()[1] + 2) < 0.05, "y to move")
    with app.holding("Shift_L"):
        app.move(*app.in_space(5, 1.3, -5))
        app.expect("nothing at the edge", lambda: highlighted(5, 2.3, -5), False)
        app.scroll(1)  # so this zooms everything
        app.wait(lambda: len(set(app.space_view()[3:6])) == 1 and app.space_view()[3] < unit, "the zoom")
    app.click(*RESET)
    app.fingers([app.in_space(0, -2, 0), app.in_space(0, 2, 0)], [app.in_space(0, -4, 0), app.in_space(0, 4, 0)])
    app.wait(lambda: app.space_view() and abs(app.space_view()[4] - unit / 2) < 1e-4, "the pinch to stretch y")
    app.expect("the others", lambda: app.space_view()[3:6:2], [unit, unit])
    app.click(*RESET)
    app.click(*SETTINGS)
    app.click(*ADVANCED)
    app.shot()
    app.click(1077, 771)  # On box
    app.key("Escape")
    app.key("Escape")
    with app.holding("Shift_L"):
        app.move(*app.in_space(5, 1.3, -5))
        app.expect("the highlight of the edge", lambda: highlighted(5, 2.3, -5), True)
        app.shot()
        app.move(*app.in_space(0, 2.3, 0))
        app.expect("nothing at the axis", lambda: highlighted(0, 3.3, 0), False)
    app.quit()
    with open(app.path("preferences")) as f:
        if "numbers-on-box" not in f.read():
            raise Failed("The setting isn't saved")


def keeps_zero(app, place):
    """Scrolls with Shift close to y = 0, and further away. `place` is where a value of y is at first."""
    unit = 10 / 800

    def expect(center, scale):
        app.wait(lambda: app.space_view() and abs(app.space_view()[1] - center) < 0.004 and
                 abs(app.space_view()[4] - unit * scale) < 1e-4, f"y to be around {center}, scaled by {scale}")

    app.move(*app.in_space(*place(0.6)))
    with app.holding("Shift_L"):
        app.scroll(1)
        expect(0, 0.88)  # 0 stays in the middle
        app.scroll(1)
        expect(0, 0.88 ** 2)
        app.scroll(-1)
        expect(0.6 * (0.88 ** 2 - 0.88), 0.88)  # and is moved toward the mouse
        app.scroll(-1)
        expect(0.6 * (0.88 ** 2 - 1), 1)
    app.click(*RESET)
    app.move(*app.in_space(*place(3)))
    with app.holding("Shift_L"):
        app.scroll(1)  # around the mouse
        expect(3 * (1 - 0.88), 0.88)
    if app.space_view()[3] != unit or app.space_view()[5] != unit:
        raise Failed(f"Other axes changed: {app.space_view()}")


@scenario(document="3d\n")
def space_zero_on_axis(app):
    """Shift+scroll close to 0 on an axis in 3D treats it like the origin in 2D."""
    keeps_zero(app, lambda y: (0, y, 0))


@scenario(document="3d\n", preferences=ON_BOX)
def space_zero_on_box(app):
    """The same on an edge of the box."""
    keeps_zero(app, lambda y: (5, y, -5))


def stretches_space(app, place):
    """Drags with Shift. `place` is where a value of y is at first."""
    unit = 10 / 800

    def expect(*view):
        app.wait(lambda: app.space_view() and all(abs(a - b) < 0.06 if i < 3 else abs(a - b) < 2e-4
                 for i, (a, b) in enumerate(zip(app.space_view(), [*view, 30, 22]))), f"the view {view}")

    def drag(start, end, key="Shift"):
        with app.holding(key):
            app.drag(start, end)

    drag(app.in_space(*place(2)), app.in_space(*place(4)))
    expect(0, 0, 0, unit, unit / 2, unit)
    app.click(*RESET)
    drag(app.in_space(*place(1)), app.in_space(*place(3)), "Ctrl")  # so y = 0 is at 2
    expect(0, -2, 0, unit, unit, unit)
    drag(app.in_space(*place(-1)), app.in_space(*place(-4)))  # from 3 to 6 away from it
    expect(0, -1, 0, unit, unit / 2, unit)
    app.ctrl("z")
    expect(0, -2, 0, unit, unit, unit)
    app.click(*RESET)
    drag(app.in_space(*place(-4)), app.in_space(*place(4)), "Ctrl")  # 0 is past the end, which is then -3
    expect(0, -8, 0, unit, unit, unit)
    drag(app.in_space(*place(2)), app.in_space(*place(-1)))  # from 3 to 6 away from that
    expect(0, -5.5, 0, unit, unit / 2, unit)
    app.click(*RESET)
    # Away from the axes, everything by the same factor, and only along the diagonal
    drag((910, 250), (970, 210))  # from 100 + 150 pixels away from the origin
    expect(0, 0, 0, *[unit * 250 / 350] * 3)
    app.ctrl("z")
    expect(0, 0, 0, unit, unit, unit)
    drag((910, 250), (870, 210))
    app.settle()
    expect(0, 0, 0, unit, unit, unit)
    # The origin stays where it is.
    drag((910, 250), (810 + 100 + 60, 250), "Ctrl")
    app.wait(lambda: abs(app.space_view()[0]) > 0.3, "the graph to move")
    app.settle()
    before = app.space_view()
    drag((1010, 200), (1080, 150))
    app.wait(lambda: app.space_view()[3] < before[3] * 0.9, "the graph to be zoomed")
    app.settle()
    after = app.space_view()
    for i in range(3):
        if abs(before[i] / before[3] - after[i] / after[3]) > 3:
            raise Failed(f"The origin moved: {before} became {after}")


@scenario(document="3d\n")
def space_stretching(app):
    """Dragging with Shift in 3D zooms with the origin in place, and one axis if it began there."""
    stretches_space(app, lambda y: (0, y, 0))


@scenario(document="3d\n", preferences=ON_BOX)
def space_stretching_box(app):
    """The same at the edges of the box."""
    stretches_space(app, lambda y: (5, y, -5))


@scenario("z=sin(x)", document="3d\nhide-box\n")
def space_scroll(app):
    """Without the box, scrolling with Shift stays on the axis it began on when others get closer."""
    unit = 10 / 800
    x, y = app.in_space(0, 2, 0)
    app.move(x, y - 12)
    with app.holding("Shift_L"):
        app.scroll(-25)  # brings the other two to the mouse
        app.wait(lambda: app.space_view() and app.space_view()[4] > 20 * unit, "y to be zoomed out")
        app.settle()
        app.shot()
        view = app.space_view()
        app.expect("only y to change", lambda: view[:1] + view[2:4] + view[5:], [0, 0, unit, unit, 30, 22])
        if abs(view[4] - unit / 0.88 ** 25) > 0.001:
            raise Failed(f"Some of the scrolling is missing: {view}")
        app.move(*app.in_space(0, 1.9, 3))  # another axis, after moving there
        app.scroll(1)
        app.expect("z to change", lambda: app.space_view()[5], round(unit * 0.88, 4))


@scenario("y=x^2", "(cos(u),sin(u),v)", document="3d\n")
def space_ranges(app):
    """Extending a curve to 3D, and the ranges of a surface's two parameters."""
    app.expect("only a line", lambda: is_colored(app.pixel(*map(round, app.in_space(1, 1, 2)))), False)
    app.click(*handle(0), which=3)
    time.sleep(0.3)
    app.shot()
    app.click(76, 183)  # Extend to 3D
    app.key("Escape")
    app.expect("the setting", lambda: app.lines("extended"), ["extended"])
    app.expect("a surface", lambda: is_colored(app.pixel(*map(round, app.in_space(1, 1, 2)))), True)
    app.click(220, 134)
    app.type("2pi")
    app.click(220, 168)
    app.type("3")
    app.expect("the ranges", lambda: app.lines("to", "to-2"), ["to 2pi", "to-2 3"])
    app.shot()
    unit = 10 / 800
    app.fingers([(650, 250), (750, 250)], [(600, 250), (800, 250)])  # away from the axes
    app.wait(lambda: app.space_view() and abs(app.space_view()[3] - unit / 2) < 1e-3, "the pinch to zoom")
