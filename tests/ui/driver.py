"""Runs desmic on an X server of its own and works it like a person would.

Nothing here touches the user's screen, session or preferences.
"""
import contextlib
import ctypes
import math
import os
import re
import signal
import struct
import subprocess
import time
import zlib

WIDTH, HEIGHT = 1280, 800
PANEL = 340  # width of the expression list

# Where things are in a window of that size, with rows that are one line high and text of
# the size below. The app's own default is bigger; there's a scenario for that.
TEXT_SIZE = 17
UNDO, REDO = (111, 23), (147, 23)
ADD = (22, 23)
ADD_EXPRESSION, ADD_NOTE, ADD_TABLE = (50, 62), (50, 85), (50, 108)  # in its menu
RESET, SETTINGS = (1230, 107), (1230, 150)
ADVANCED, SIMPLIFICATION = (914, 699), (894, 701)  # from the settings
DETAIL_MIN, DETAIL_MAX = (960, 736), (1099, 736)  # the ends of the slider below that
REMEMBER = (894, 771)
MODE = (1063, 699)  # in the settings, to 3D


ADD_FOLDER = (50, 131)
FUNCTIONS = (186, 23)


def handle(i):
    """The dot in front of row i."""
    return 22, 57 + 41 * i


class Failed(Exception):
    pass


# Xlib's own handler ends the program. Whatever goes wrong shows up in the results anyway.
@ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
def _ignore_error(display, event):
    return 0


class _XImage(ctypes.Structure):
    _fields_ = [("width", ctypes.c_int), ("height", ctypes.c_int), ("xoffset", ctypes.c_int),
                ("format", ctypes.c_int), ("data", ctypes.c_void_p), ("byte_order", ctypes.c_int),
                ("bitmap_unit", ctypes.c_int), ("bitmap_bit_order", ctypes.c_int),
                ("bitmap_pad", ctypes.c_int), ("depth", ctypes.c_int),
                ("bytes_per_line", ctypes.c_int)]


class XServer:
    """An Xvfb with functions to press keys, move the mouse and take pictures.

    That draws without a graphics card. To use it, there's an Xwayland instead, in a KWin that isn't
    shown anywhere. Each has one of its own, or they would take the keyboard from each other.
    """

    def __init__(self, folder, gpu=False):
        self.compositor = None
        command, environment = ["Xvfb", "-screen", "0", f"{WIDTH}x{HEIGHT}x24"], None
        if gpu:
            environment = self.start_compositor(folder)
            # If the window covered all of it, its frames wouldn't be in the pictures taken of the screen.
            command = ["Xwayland", "-geometry", f"{WIDTH + 1}x{HEIGHT}"]
        self.start(command, environment)
        self.x = ctypes.CDLL("libX11.so.6")
        self.test = ctypes.CDLL("libXtst.so.6")
        self.x.XSetErrorHandler(_ignore_error)
        pointer, number, integer = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int
        for library, name, result, arguments in [
                (self.x, "XOpenDisplay", pointer, [ctypes.c_char_p]),
                (self.x, "XDefaultRootWindow", number, [pointer]),
                (self.x, "XKeysymToKeycode", ctypes.c_ubyte, [pointer, number]),
                (self.x, "XkbKeycodeToKeysym", number,
                 [pointer, ctypes.c_ubyte, integer, integer]),
                (self.x, "XStringToKeysym", number, [ctypes.c_char_p]),
                (self.x, "XkbLockModifiers", integer, [pointer, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint]),
                (self.x, "XSync", integer, [pointer, integer]),
                (self.x, "XQueryTree", integer, [pointer, number] + [pointer] * 4),
                (self.x, "XMoveResizeWindow", integer,
                 [pointer, number, integer, integer, ctypes.c_uint, ctypes.c_uint]),
                (self.x, "XSetInputFocus", integer, [pointer, number, integer, number]),
                (self.x, "XGetImage", ctypes.POINTER(_XImage),
                 [pointer, number, integer, integer, ctypes.c_uint, ctypes.c_uint, number, integer]),
                (self.x, "XDestroyImage", integer, [ctypes.POINTER(_XImage)]),
                (self.x, "XFetchName", integer, [pointer, number, ctypes.POINTER(ctypes.c_char_p)]),
                (self.x, "XCloseDisplay", integer, [pointer]),
                (self.test, "XTestFakeKeyEvent", integer, [pointer, ctypes.c_uint, integer, number]),
                (self.test, "XTestFakeButtonEvent", integer,
                 [pointer, ctypes.c_uint, integer, number]),
                (self.test, "XTestFakeMotionEvent", integer,
                 [pointer, integer, integer, integer, number])]:
            function = getattr(library, name)
            function.restype, function.argtypes = result, arguments
        self.display = self.x.XOpenDisplay(self.name.encode())
        if not self.display:
            raise Failed("Couldn't connect to the X server")

    def start(self, command, environment):
        # If it's left to pick a number, it may take that of the user's desktop and delete its socket.
        first = 100 + os.getpid() % 10000
        for number in range(first, first + 50):
            if os.path.lexists(f"/tmp/.X11-unix/X{number}") or os.path.lexists(f"/tmp/.X{number}-lock"):
                continue
            read, write = os.pipe()
            self.process = subprocess.Popen([*command, f":{number}", "-displayfd", str(write)], env=environment,
                                            pass_fds=[write], stderr=subprocess.DEVNULL)
            os.close(write)
            with os.fdopen(read) as f:
                if f.readline():  # it's ready
                    self.name = f":{number}"
                    return
            self.process.wait()  # something else has that number
        self.stop_compositor()
        raise Failed("The X server didn't start")

    def start_compositor(self, folder):
        """Returns the environment for what runs in it."""
        os.makedirs(folder, mode=0o700)
        # Nothing of the user's own desktop: not its display, settings or message bus
        environment = {"PATH": os.environ["PATH"], "HOME": folder, "XDG_RUNTIME_DIR": folder,
                       "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nonexistent"}
        with open(os.path.join(folder, "output.txt"), "w") as log:
            self.compositor = subprocess.Popen(
                ["kwin_wayland", "--virtual", "--no-lockscreen", "--no-global-shortcuts", "--socket", "test",
                 "--width", str(WIDTH), "--height", str(HEIGHT)], env=environment, stdout=log, stderr=log)
        end = time.time() + 10
        while not os.path.exists(os.path.join(folder, "test")):
            if self.compositor.poll() is not None or time.time() > end:
                self.stop_compositor()
                raise Failed(f"KWin didn't start, see {log.name}")
            time.sleep(0.02)
        return environment | {"WAYLAND_DISPLAY": "test"}

    def stop_compositor(self):
        if self.compositor:
            self.compositor.kill()
            self.compositor.wait()

    def close(self):
        self.x.XCloseDisplay(self.display)
        self.process.terminate()
        self.process.wait()
        self.stop_compositor()

    def windows(self):
        root, parent = ctypes.c_ulong(), ctypes.c_ulong()
        children, count = ctypes.POINTER(ctypes.c_ulong)(), ctypes.c_uint()
        self.x.XQueryTree(self.display, self.x.XDefaultRootWindow(self.display),
                          *map(ctypes.byref, (root, parent, children, count)))
        return [children[i] for i in range(count.value)]

    def title(self, window):
        name = ctypes.c_char_p()
        self.x.XFetchName(self.display, window, ctypes.byref(name))
        return (name.value or b"").decode()

    def resize(self, window, width, height):
        self.x.XMoveResizeWindow(self.display, window, 0, 0, width, height)
        self.x.XSync(self.display, 0)

    def focus(self, window):
        """There's no window manager to do this."""
        self.resize(window, WIDTH, HEIGHT)
        self.x.XSetInputFocus(self.display, window, 2, 0)
        self.x.XSync(self.display, 0)

    def send(self, kind, *arguments):
        getattr(self.test, f"XTestFake{kind}Event")(self.display, *arguments, 0)
        self.x.XSync(self.display, 0)

    def modify(self, mask, down):
        """Says that Shift or Ctrl is held. KWin's keyboard layout has these keys, but not what they do."""
        self.x.XkbLockModifiers(self.display, 0x100, mask, mask if down else 0)  # of the usual keyboard
        self.x.XSync(self.display, 0)

    def keycode(self, symbol):
        code = self.x.XKeysymToKeycode(self.display, symbol)
        if not code:
            raise Failed(f"No key for {symbol:#x}")
        return code

    def pixels(self):
        """The screen as rows of 4 bytes per pixel: blue, green, red and nothing."""
        image = self.x.XGetImage(self.display, self.x.XDefaultRootWindow(self.display), 0, 0,
                                 WIDTH, HEIGHT, 0xFFFFFFFF, 2)
        data = ctypes.string_at(image.contents.data, WIDTH * HEIGHT * 4)
        self.x.XDestroyImage(image)
        return data


def write_png(path, pixels):
    lines = bytearray()
    for y in range(HEIGHT):
        line = pixels[y * WIDTH * 4:(y + 1) * WIDTH * 4]
        rgb = bytearray(WIDTH * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        lines += b"\0" + rgb

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(
            ">I", zlib.crc32(kind + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" +
                chunk(b"IHDR", struct.pack(">2I5B", WIDTH, HEIGHT, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(bytes(lines), 6)) + chunk(b"IEND", b""))


class App:
    """A running desmic. `document` is what it finds as its last session."""

    def __init__(self, binary, folder, document="", inject=None, preferences="", gpu=False):
        self.binary, self.folder, self.inject = os.path.abspath(binary), folder, inject
        self.data = os.path.join(folder, "data", "desmic")
        os.makedirs(self.data)
        os.makedirs(os.path.join(folder, "runtime"), mode=0o700)
        space = document.startswith("3d\n")
        with open(self.path("preferences"), "w") as f:
            f.write(f"expression-size {TEXT_SIZE}\n" + ("3d\n" if space else "") + preferences)
        self.shots = 0
        self.pipe = None
        if document:
            with open(self.path("session.desmic3d" if space else "session.desmic"), "w") as f:
                f.write("desmic 1\n" + document)
        # Every now and then, KWin or Xwayland doesn't show anything of a new window, whatever it draws.
        # That's tried again. Without them it's never the reason, so it counts.
        for attempts in range(2 if gpu else 0, -1, -1):
            self.server = XServer(os.path.join(folder, f"server-{attempts}"), gpu)
            try:
                self.start()
                break
            except BaseException as e:
                self.close()
                if not attempts or not isinstance(e, Failed):
                    raise

    # ------------------------------------------------------------ running it

    def path(self, name):
        return os.path.join(self.data, name)

    def start(self, *arguments):
        environment = {k: v for k, v in os.environ.items()
                       if k not in ("WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS")}
        environment.update(
            DISPLAY=self.server.name, SDL_VIDEODRIVER="x11",
            XDG_DATA_HOME=os.path.join(self.folder, "data"),
            XDG_RUNTIME_DIR=os.path.join(self.folder, "runtime"),
            LP_NUM_THREADS="1",       # several tests share the processor
            PATH="/nonexistent",      # so that no system file dialog is found
            ASAN_OPTIONS="detect_leaks=0")
        if self.inject:
            fifo = os.path.join(self.folder, "input")
            if not os.path.exists(fifo):
                os.mkfifo(fifo)
            # The address sanitizer insists on being loaded first.
            libraries = subprocess.run(["ldd", self.binary], capture_output=True, text=True).stdout
            sanitizer = re.search(r"=> (\S*lib[at]san\S*)", libraries)
            environment.update(DESMIC_TEST_INPUT=fifo, LD_PRELOAD=":".join(
                ([sanitizer[1]] if sanitizer else []) + [self.inject]))
        self.log = os.path.join(self.folder, "output.txt")
        with open(self.log, "a") as log:
            self.process = subprocess.Popen([self.binary, *arguments], env=environment, cwd=self.folder,
                                            stdout=log, stderr=log)
        self.wait(lambda: self.pixel(WIDTH // 2, HEIGHT // 2) != (0, 0, 0), "the window")
        self.server.focus(self.server.windows()[-1])
        self.wait(lambda: self.pixel(5, HEIGHT - 5) != (0, 0, 0) and
                  self.pixel(WIDTH - 5, HEIGHT - 5) != (0, 0, 0), "the first frame", 4 if self.server.compositor else 12)
        if self.inject:
            self.pipe = open(fifo, "w", buffering=1)
        time.sleep(0.3)

    def kill(self):
        """Ends it without a chance to save anything."""
        self.close_pipe()
        self.process.send_signal(signal.SIGKILL)
        self.process.wait()

    def close_pipe(self):
        # Otherwise the thread in inject.c would keep the pipe locked, and exit() waits for that.
        if self.pipe:
            self.pipe.close()
            self.pipe = None

    def quit(self):
        self.close_pipe()
        self.process.terminate()
        try:
            code = self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.kill()
            raise Failed("It didn't quit") from None
        if code:
            raise Failed(f"Exit code {code}")

    def close(self):
        if self.process.poll() is None:
            self.kill()
        self.close_pipe()
        self.server.close()

    def problems(self):
        """What sanitizers have reported."""
        with open(self.log) as f:
            return [line for line in f if "Sanitizer" in line or "runtime error" in line]

    def cpu(self, seconds):
        """Processor time used from now on, in hundredths of a second."""
        def used():
            with open(f"/proc/{self.process.pid}/stat") as f:
                fields = f.read().rsplit(")", 1)[1].split()
            return int(fields[11]) + int(fields[12])
        before = used()
        time.sleep(seconds)
        return used() - before

    def resize(self, width, height):
        self.server.resize(self.server.windows()[-1], width, height)

    # ------------------------------------------------------------ input

    def press(self, name, down):
        special = {"Shift": "Shift_L", "Ctrl": "Control_L"}.get(name, name)
        symbol = ord(name) if len(name) == 1 else self.server.x.XStringToKeysym(special.encode())
        mask = {"Shift_L": 1, "Control_L": 4}.get(special) if self.server.compositor else None
        # Not after the key is up, or it would seem to be locked.
        if mask and not down:
            self.server.modify(mask, False)
        self.server.send("Key", self.server.keycode(symbol), down)
        if mask and down:
            self.server.modify(mask, True)

    @contextlib.contextmanager
    def holding(self, name):
        self.press(name, True)
        time.sleep(0.05)
        yield
        self.press(name, False)
        time.sleep(0.05)

    def key(self, *names, pause=0.02):
        for name in names:
            self.press(name, True)
            time.sleep(pause)
            self.press(name, False)
            time.sleep(pause)

    def type(self, text, pause=0.02):
        for character in text:
            server = self.server
            code = server.keycode(ord(character))
            shift = server.x.XkbKeycodeToKeysym(server.display, code, 0, 0) != ord(character)
            if shift:
                self.press("Shift", True)
            self.key(character, pause=pause)
            if shift:
                self.press("Shift", False)

    def ctrl(self, character, shift=False):
        with self.holding("Ctrl"), self.holding("Shift") if shift else contextlib.nullcontext():
            self.key(character)

    def replace(self, text):
        self.ctrl("a")
        self.type(text)

    def move(self, x, y):
        self.server.send("Motion", -1, round(x), round(y))
        time.sleep(0.04)

    def button(self, down, which=1):
        self.server.send("Button", which, down)
        time.sleep(0.04)

    def click(self, x, y, which=1):
        self.move(x, y)
        self.button(True, which)
        self.button(False, which)
        time.sleep(0.25)

    def drag(self, start, end, steps=12):
        self.move(*start)
        self.button(True)
        for i in range(1, steps + 1):
            self.move(*(a + (b - a) * i / steps for a, b in zip(start, end)))
        time.sleep(0.1)
        self.button(False)

    def scroll(self, amount):
        """Up if positive, which zooms in."""
        for _ in range(abs(amount)):
            self.server.send("Button", 4 if amount > 0 else 5, True)
            self.server.send("Button", 4 if amount > 0 else 5, False)
            time.sleep(0.03)

    def clipboard(self, text):
        self.pipe.write("clipboard " + text.replace("\t", "\\t").replace("\n", "\\n") + "\n")
        time.sleep(0.3)

    def finger(self, action, number, x=0, y=0):
        self.pipe.write(f"{action} {number} {x} {y}\n")

    def fingers(self, starts, ends, steps=10, lift=True):
        """Puts down a finger at each start, and moves all of them together."""
        for i, at in enumerate(starts):
            self.finger("down", i, *at)
            time.sleep(0.15)
        for step in range(1, steps + 1):
            for i, (a, b) in enumerate(zip(starts, ends)):
                self.finger("move", i, *(p + (q - p) * step / steps for p, q in zip(a, b)))
            time.sleep(0.03)
        time.sleep(0.1)
        for i, at in enumerate(ends if lift else []):
            self.finger("up", i, *at)
            time.sleep(0.05)

    def tap(self, x, y):
        self.fingers([(x, y)], [(x, y)], steps=1)
        time.sleep(0.25)

    # ------------------------------------------------------------ results

    def shot(self, name=None):
        self.shots += 1
        write_png(os.path.join(self.folder, f"{name or self.shots}.png"), self.server.pixels())

    def pixel(self, x, y):
        blue, green, red = self.server.pixels()[(round(y) * WIDTH + round(x)) * 4:][:3]
        return red, green, blue

    def title(self):
        """The name of the file, with an asterisk if there's something to save."""
        return self.server.title(self.server.windows()[-1]).removesuffix(" - desmic")

    def expect_title(self, expected):
        self.expect("the title", self.title, expected)

    def in_3d(self):
        """Whether that's the present mode, which the app keeps in its preferences."""
        try:
            with open(self.path("preferences")) as f:
                return "3d\n" in f
        except FileNotFoundError:
            return False

    def session(self):
        """What the app saves by itself, a moment after the last change, for the present mode."""
        try:
            with open(self.path("session.desmic3d" if self.in_3d() else "session.desmic")) as f:
                return [line.strip() for line in f]
        except FileNotFoundError:
            return []

    def lines(self, *keys):
        return [line for line in self.session() if line.split(" ")[0] in keys]

    def rows(self):
        return [line[4:] for line in self.lines("row")]

    def view(self):
        """Center and size of a pixel, for x and y."""
        line = self.lines("view")
        return tuple(float(v) for v in line[0].split()[1:]) if line else (0, 0, 0, 0)

    def at(self, x, y, view=(0, 0, 20 / 940, 20 / 940)):
        """Where a point of the graph is on the screen. The default is after Reset."""
        return ((PANEL + WIDTH) / 2 + (x - view[0]) / view[2], HEIGHT / 2 - (y - view[1]) / view[3])

    def space_view(self):
        """In 3D: center, size of a pixel for x, y and z, and the two angles."""
        line = self.lines("view-3d")
        return [round(float(v), 4) for v in line[0].split()[1:]] if line else []

    def in_space(self, x, y, z, turn=30, tilt=22):
        """Where a point is on the screen in 3D, if x, y and z go from -5 to 5."""
        turn, tilt = math.radians(turn), math.radians(tilt)
        x, y, z = x * 80, y * 80, z * 80
        across = y * math.cos(turn) - x * math.sin(turn)
        away = x * math.cos(turn) + y * math.sin(turn)
        up = z * math.cos(tilt) - away * math.sin(tilt)
        near = z * math.sin(tilt) + away * math.cos(tilt)
        scale = HEIGHT / 1428 / (1 - near / 3200)
        return (PANEL + WIDTH) / 2 + across * scale, HEIGHT / 2 - up * scale

    def wait(self, condition, what, seconds=12):
        end = time.time() + seconds
        while not condition():
            if hasattr(self, "process") and self.process.poll() is not None:
                raise Failed(f"It ended while waiting for {what}, "
                             f"with code {self.process.returncode}")
            if time.time() > end:
                raise Failed(f"Waited too long for {what}")
            time.sleep(0.1)

    def expect(self, what, get, expected):
        """Waits until the result is as expected."""
        try:
            self.wait(lambda: get() == expected, what)
        except Failed as e:
            raise Failed(f"{e}\n    expected {expected}\n    got      {get()}") from None

    def expect_rows(self, *expected):
        self.expect("the rows", self.rows, list(expected))

    def expect_view(self, *expected):
        """With some tolerance; None for values that don't matter."""
        def right():
            view = self.view()
            return all(e is None or abs(v - e) <= 0.03 * view[2 + i % 2] * (1 if i > 1 else 50)
                       for i, (v, e) in enumerate(zip(view, expected)))
        try:
            self.wait(right, "the view")
        except Failed as e:
            raise Failed(f"{e}\n    expected {expected}\n    got      {self.view()}") from None

    def settle(self):
        """Lets the session be saved, for checking that something did not change."""
        time.sleep(1.6)
