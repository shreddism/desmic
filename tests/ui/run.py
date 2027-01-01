#!/usr/bin/env python3
"""Tests the interface with simulated keyboard, mouse and touch input.

    tests/ui/run.py                 all of them
    tests/ui/run.py undo tables     just these
    tests/ui/run.py --list

Needs Linux with Xvfb, libXtst, a C compiler and SDL's development files.
"""
import argparse
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback

sys.dont_write_bytecode = True  # keeps the source folder clean

import scenarios
from driver import App, Failed

HERE = os.path.dirname(os.path.abspath(__file__))
ALL = scenarios.ALL


def run(name, binary, folder, inject):
    """Returns what went wrong, or None, and how long it took."""
    start = time.time()
    function, document, preferences = ALL[name]
    os.makedirs(folder)
    app = error = None
    try:
        app = App(binary, folder, document, inject, preferences)
        function(app)
        if app.process.poll() is None:
            app.quit()
        elif app.process.returncode:
            raise Failed(f"It ended with code {app.process.returncode}")
    except Failed as e:
        line = traceback.extract_tb(e.__traceback__)
        where = [f.lineno for f in line if f.filename.endswith("scenarios.py")]
        error = (f"line {where[0]}: " if where else "") + str(e)
    except Exception:
        error = traceback.format_exc()
    finally:
        if app:
            if error and app.process.poll() is None:
                app.shot("failed")
            app.close()
            if problems := app.problems():
                error = (error + "\n" if error else "") + "".join(problems[:5])
    return error, time.time() - start


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("names", nargs="*", metavar="name", help="which ones to run")
    parser.add_argument("--app", default=os.path.join(HERE, "../../build/desmic"),
                        help="another build, such as one with sanitizers")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) * 3 // 4),
                        help="how many to run at the same time")
    parser.add_argument("--keep", metavar="FOLDER", help="keep screenshots and sessions there")
    parser.add_argument("--list", action="store_true")
    options = parser.parse_args()
    if options.list:
        print("\n".join(f"{name:14} {f.__doc__}" for name, (f, *_) in ALL.items()))
        return 0
    if unknown := set(options.names) - set(ALL):
        parser.error("unknown: " + ", ".join(sorted(unknown)))
    if not os.path.exists(options.app):
        parser.error(f"{options.app} doesn't exist; build it first")
    if not shutil.which("Xvfb"):
        parser.error("Xvfb isn't installed")

    folder = tempfile.mkdtemp(prefix="desmic-ui-")
    if options.keep:
        os.makedirs(options.keep, exist_ok=True)
    inject = os.path.join(folder, "inject.so")
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "sdl3"], text=True).split()
    subprocess.run(["cc", "-shared", "-fPIC", "-o", inject, os.path.join(HERE, "inject.c"), *flags],
                   check=True)

    names = options.names or list(ALL)
    failed = 0
    # Each gets a process of its own, because of the connection to its X server.
    with concurrent.futures.ProcessPoolExecutor(options.jobs, max_tasks_per_child=1) as pool:
        tasks = {pool.submit(run, n, options.app, os.path.join(folder, n), inject): n for n in names}
        for task in concurrent.futures.as_completed(tasks):
            error, seconds = task.result()
            failed += error is not None
            print(f"{'FAIL' if error else 'ok  '} {tasks[task]} ({seconds:.0f} s)", flush=True)
            if error:
                print("  " + error.rstrip().replace("\n", "\n  "), flush=True)
    os.remove(inject)
    if options.keep:
        for name in names:
            target = os.path.join(options.keep, name)
            shutil.rmtree(target, ignore_errors=True)
            shutil.copytree(os.path.join(folder, name), target,
                            ignore=shutil.ignore_patterns("input", "runtime"))
    if failed and not options.keep:
        print(f"\n{failed} failed. Screenshots and sessions are in {folder}")
    else:
        shutil.rmtree(folder)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
