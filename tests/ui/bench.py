#!/usr/bin/env python3
"""Measures how long frames take, for the interface's thread and for the graphics card.

    tests/ui/bench.py                       about 40 seconds
    tests/ui/bench.py see-through many      only graphs with these words in their name
    tests/ui/bench.py --app old/desmic --app build/desmic

With several builds, they take turns, so that they can be compared. Small differences mean nothing:
a graphics card that has little to do runs slower to save power. Nothing is shown on the screen.
Needs the same as run.py --gpu. For plotting, there's desmic_tests --bench.
"""
import argparse
import math
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True  # keeps the source folder clean

import driver

HERE = os.path.dirname(os.path.abspath(__file__))
WAVES, SPACE = "row z=sin(x)cos(y)\n", "3d\n"
# What moves: the graph, a slider on the first line, or just the mouse, so that the graph stays the same
GRAPHS = [
    ("2D, empty", "", "graph"),
    ("2D, a curve", "row y=sin(x)\n", "graph"),
    ("2D, many curves", "".join(f"row y=sin(x+{i}/5)+{i}/5-4\n" for i in range(40)), "graph"),
    ("2D, regions", "row sin(x y)>0.2\nrow y<x^2-5\nrow x^2+y^2<30\n", "graph"),
    ("2D, regions, hovering", "row sin(x y)>0.2\nrow y<x^2-5\nrow x^2+y^2<30\n", "mouse"),
    ("2D, curves with a slider", "row a=1\nrow y=[1...20]sin(a x)\n", "slider"),
    ("2D, region with a slider", "row a=1\nrow sin(x y)>a/20\n", "slider"),
    ("3D, empty", SPACE, "graph"),
    ("3D, surface", SPACE + WAVES, "graph"),
    ("3D, detailed surface", SPACE + "row z=sin(9x)sin(9y)\n", "graph"),
    ("3D, detailed surface, hovering", SPACE + "row z=sin(9x)sin(9y)\n", "mouse"),
    ("3D, see-through", SPACE + WAVES + "  opacity 0.5\n", "graph"),
    ("3D, many see-through", SPACE + "row z=[-4...4]+sin(x)cos(y)/3\n  opacity 0.3\n", "graph"),
    ("3D, many see-through, hovering", SPACE + "row z=[-4...4]+sin(x)cos(y)/3\n  opacity 0.3\n", "mouse"),
    ("3D, surface with a slider", SPACE + "row a=1\nrow z=sin(a x)cos(y)\n", "slider"),
]


def measure(binary, folder, document, moves, seconds):
    """The times of each frame, and the name of the graphics card."""
    os.environ["DESMIC_MEASURE"] = record = folder + ".txt"
    app = driver.App(binary, folder, document, gpu=True)
    try:
        middle = (driver.PANEL + driver.WIDTH) / 2, driver.HEIGHT / 2

        def place(t):
            turn = 2 * math.pi * t / 1.5
            return middle[0] + 300 * math.sin(turn), middle[1] + 200 * math.sin(2 * turn)
        app.move(*place(0))
        if moves == "slider":
            app.click(54, 97)  # plays it
        elif moves == "graph":
            app.button(True)
        start = time.monotonic()
        steps = 0
        while (now := time.monotonic() - start) < seconds + 0.5:
            if moves != "slider":
                app.server.send("Motion", -1, *map(round, place(now)))
            steps += 1
            time.sleep(max(0, start + steps / 500 - time.monotonic()))  # as often as a good mouse
        end = time.monotonic()
        if moves == "graph":
            app.button(False)
        app.quit()
    finally:
        app.close()
    with open(record) as f:
        card, *lines = f.read().splitlines()
    frames = [tuple(map(float, line.split())) for line in lines]
    return [f for f in frames if (start + 0.5) * 1e3 < f[0] < end * 1e3], card


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("words", nargs="*", metavar="word", help="which graphs")
    parser.add_argument("--app", action="append", help="another build; can be there several times")
    parser.add_argument("--size", default="2560x1440", help="of the window")
    parser.add_argument("--rate", default="240", help="frames per second that it aims for")
    parser.add_argument("--seconds", type=float, default=1.5, help="for each graph")
    options = parser.parse_args()
    apps = options.app or [os.path.join(HERE, "../../build/desmic")]
    driver.WIDTH, driver.HEIGHT = map(int, options.size.split("x"))

    folder = tempfile.mkdtemp(prefix="desmic-bench-")
    library = os.path.join(folder, "measure.so")
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "sdl3"], text=True).split()
    subprocess.run(["cc", "-shared", "-fPIC", "-o", library, os.path.join(HERE, "measure.c"), *flags], check=True)
    os.environ.update(LD_PRELOAD=library, DESMIC_RATE=options.rate, vblank_mode="0")
    try:
        print(f"{f'{options.size}, milliseconds per frame':34} {'':14} {'interface thread':^17} {'graphics card':^17}")
        print(f"{'':34} {'frames':>7} {'late':>6} {'median':>8} {'99%':>8} {'median':>8} {'99%':>8}")
        card = ""
        for i, (name, document, moves) in enumerate(GRAPHS):
            if options.words and not any(word in name for word in options.words):
                continue
            for k, binary in enumerate(apps):
                frames, card = measure(binary, os.path.join(folder, f"{i}-{k}"), document, moves, options.seconds)
                if len(frames) < 10:
                    print(f"{name:34} {len(frames):7} too few")
                    continue
                # Those that the display had to wait for
                late = sum(b[0] - a[0] > 1.5e3 / float(options.rate) for a, b in zip(frames, frames[1:]))
                times = f" {late:6}"
                for values in list(zip(*frames))[1:]:
                    times += f" {statistics.median(values):8.3f} {sorted(values)[int(len(values) * 0.99)]:8.3f}"
                print(f"{'' if k else name:34} {len(frames):7}{times}" + (f"  {binary}" if len(apps) > 1 else ""), flush=True)
        print(card)
    finally:
        shutil.rmtree(folder)


if __name__ == "__main__":
    main()
