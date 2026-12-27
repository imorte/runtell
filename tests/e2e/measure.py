#!/usr/bin/env python3
"""Measures how much two runs differ (noise) and how much slower commands get.

usage: measure.py [--build DIR] [--runs N] [--seconds N] [noise|slowdown]

Prints Markdown tables. For information only: exits with 0 even if something cannot be
measured. Needs a build; uses runtell, or the observe test tool if runtell cannot run
commands yet.

The numbers in the README come from `measure.py slowdown --runs 20 --seconds 900`. A run of CI that
is started by hand with the option "measure" does the same.
"""

import argparse
import collections
import json
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

WINDOWS = os.name == "nt"
SUFFIX = ".exe" if WINDOWS else ""
SOURCE = pathlib.Path(__file__).resolve().parents[2]
TIME_LIMIT = 30  # seconds for measuring noise
JOBS = (1, 4)

# Runtell without -o makes a command that much slower before there is a warning: by so many
# milliseconds and so many times. Generous, because shared machines are noisy.
MOST_ADDED = 150
MOST_TIMES = {"7500 file events": 15}  # 5 to 8 on Linux, where each one stops the program
MOST_TIMES_ELSE = 3


def find(build, name):
    """A program in the build. Where it is depends on the generator."""
    return next((str(p) for p in sorted(build.rglob(name + SUFFIX)) if p.is_file()), None)


def run(command, cwd, environment=None):
    return subprocess.run(command, cwd=cwd, env=environment, stdin=subprocess.DEVNULL,
                          capture_output=True)


class Watcher:
    """Runs commands under runtell or observe."""

    def __init__(self, build):
        self.library_dir = str((build / "lib" / "runtell").resolve())
        self.runtell = find(build, "runtell")
        self.observe = find(build, "observe")
        self.problems = []
        for name in ("runtell", "observe"):
            self.name = name
            with tempfile.TemporaryDirectory() as directory:
                record = os.path.join(directory, "check.rec")
                result = self.run([sys.executable, "-c", ""], record, directory)
                if result.returncode == 0 and os.path.exists(record):
                    return
                self.problems.append(result.stderr.decode(errors="replace").strip())
        self.name = None

    def run(self, command, record, cwd, environment=None):
        if self.name == "runtell":
            options = ["-o", record] if record else []
            return run([self.runtell, *options, "--", *command], cwd, environment)
        with tempfile.TemporaryDirectory() as session:
            return run([self.observe, self.library_dir, session, record or os.devnull, *command],
                       cwd, environment)


def commands(build):
    """(name, command, function that prepares the directory)"""
    probes = build / "tests" / "probes" / "bin"
    many = "a-directory-with-a-rather-long-name-so-that-the-events-take-more-room"

    def nothing(_):
        pass

    def package(directory):
        text = json.dumps({"name": "x", "version": "1.0.0", "scripts": {"hi": "node -v"}})
        (directory / "package.json").write_text(text)

    def repository(directory):
        subprocess.run(["git", "init", "-q", str(directory)], check=True)
        (directory / "a.txt").write_text("a")

    npm = shutil.which("npm")
    result = [
        ("does nothing", [str(probes / f"child{SUFFIX}")], nothing),
        ("7500 file events", [str(probes / f"many-files{SUFFIX}")],
         lambda directory: (directory / many).mkdir()),
        ("3 programs", [str(probes / f"take-turns{SUFFIX}")], nothing),
        ("python3 -c pass", [sys.executable, "-c", "pass"], nothing),
        ("git status", ["git", "status"], repository),
        ("node -v", ["node", "-v"], nothing),
        ("npm run", [npm or "npm", "run", "hi"], package),
    ]
    return [c for c in result if shutil.which(c[1][0])]


def read_events(path):
    """The events as text, without time and with processes numbered as they appear."""
    numbers = {0: 0}
    events = []
    with open(path, encoding="utf-8") as record:
        for line in record:
            event = json.loads(line)
            if event["type"] in ("header", "end"):
                continue
            event.pop("t", None)  # the lines about contents, after the last event, have none
            for key in ("proc", "parent"):
                if key in event:
                    event[key] = numbers.setdefault(event[key], len(numbers))
            events.append(event)
    return events


def measure_noise(watcher, build):
    print("### Noise\n\nThe same command twice: events that are only in one of the records.\n")
    print("| Command | Events | Differ | Examples |\n| --- | ---: | ---: | --- |")
    deadline = time.monotonic() + TIME_LIMIT
    for name, command, prepare in commands(build):
        if time.monotonic() > deadline:
            print(f"| {name} | out of time | | |")
            continue
        runs = []
        with tempfile.TemporaryDirectory() as parent:
            parent = pathlib.Path(parent).resolve()
            for number in range(2):
                # The same directories both times, because raw records have full paths, but
                # empty again, because programs keep caches.
                for part in ("work", "home", "tmp"):
                    shutil.rmtree(parent / part, ignore_errors=True)
                    (parent / part).mkdir()
                environment = dict(os.environ)
                for variable in ("HOME", "USERPROFILE"):
                    environment[variable] = str(parent / "home")
                for variable in ("TMPDIR", "TMP", "TEMP"):
                    environment[variable] = str(parent / "tmp")
                prepare(parent / "work")
                record = str(parent / f"{number}.rec")
                watcher.run(command, record, parent / "work", environment)
                try:
                    runs.append(read_events(record))
                except (OSError, ValueError) as error:
                    print(f"| {name} | failed | | {error} |")
                    break
        if len(runs) < 2:
            continue
        first, second = (collections.Counter(json.dumps(e, sort_keys=True) for e in r)
                         for r in runs)
        only = list(((first - second) + (second - first)).elements())
        examples = [json.loads(text) for text in only[:3]]
        shown = "<br>".join(
            f"`{e['type']} {e.get('op', '')} {e.get('path', e.get('name', ''))}`" for e in examples)
        print(f"| {name} | {len(runs[0])} | {len(only)} | {shown} |")
    print()


def first_line(*command):
    """What a program says about its version."""
    found = shutil.which(command[0])
    if not found:
        return f"no {command[0]}"
    result = subprocess.run([found, *command[1:]], capture_output=True, text=True)
    return ((result.stdout or result.stderr).strip().splitlines() or ["?"])[0]


def describe_machine():
    name = platform.processor() or platform.machine()
    if platform.system() == "Darwin":
        name = first_line("sysctl", "-n", "machdep.cpu.brand_string")
    elif platform.system() == "Linux":
        lines = pathlib.Path("/proc/cpuinfo").read_text().splitlines()
        name = next((line.split(": ")[1] for line in lines if line.startswith("model name")), name)
    print(f"{platform.platform()}, {name}, {os.cpu_count()} processors<br>")
    print(", ".join([first_line("git", "--version"), f"Python {platform.python_version()}",
                     "node " + first_line("node", "-v"), "npm " + first_line("npm", "-v"),
                     first_line("cmake", "--version")]) + "\n")


def builds(directory):
    """The core of Runtell is a small project with a compiler for each of its 40 files."""
    options = ["-DBUILD_TESTING=OFF", *(["-DCMAKE_C_FLAGS=/DWIN32 /MP"] if WINDOWS else [])]
    result = run(["cmake", "-S", str(SOURCE), "-B", str(directory / "project"), *options], directory)
    if result.returncode != 0:
        print(result.stderr.decode(errors="replace"))
        return []

    def clean(_):
        for path in (directory / "project").rglob("*"):
            if path.suffix in (".o", ".obj", ".a", ".lib"):
                path.unlink()

    return [(f"build, {jobs} job{'s' if jobs > 1 else ''}",
             ["cmake", "--build", str(directory / "project"), "--target", "runtell_core",
              "--config", "RelWithDebInfo", "--parallel", str(jobs),
              *(["--", f"/p:CL_MPCount={jobs}"] if WINDOWS else [])], clean) for jobs in JOBS]


def measure_command(watcher, command, before, directory, runs, deadline):
    """The seconds of each run: alone, under Runtell, and with a record."""
    record = str(directory / "x.rec")
    ways = [lambda: run(command, directory),
            lambda: watcher.run(command, None, directory),
            lambda: watcher.run(command, record, directory)]
    times = [[], [], []]
    before(directory)
    ways[2]()  # fills caches, so it does not count
    # Taking turns spreads whatever else the machine does over all.
    for _ in range(runs):
        for way, taken in zip(ways, times):
            before(directory)
            start = time.perf_counter()
            result = way()
            taken.append(time.perf_counter() - start)
            if result.returncode != 0:
                raise RuntimeError(result.stderr.decode(errors="replace")[-400:])
        if time.monotonic() > deadline:
            break
    return times


def measure_slowdown(watcher, build, runs, seconds):
    print(f"### Slowdown\n\nMilliseconds, the best of up to {runs} runs and in brackets the median. "
          "The factors compare the best ones.\n")
    describe_machine()
    print("| Command | Runs | Alone | Runtell | With `-o` | Runtell | With `-o` |\n"
          "| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
    warnings = []
    nothing = lambda _: None
    with tempfile.TemporaryDirectory() as parent:
        parent = pathlib.Path(parent).resolve()
        chosen = [(name, command, prepare, nothing) for name, command, prepare in commands(build)
                  if name not in ("3 programs", "node -v")]
        chosen += [(name, command, nothing, clean) for name, command, clean in builds(parent)]
        start = time.monotonic()
        for number, (name, command, prepare, before) in enumerate(chosen):
            directory = parent / str(number)
            directory.mkdir()
            prepare(directory)
            # What one command does not need is left for the others.
            left = max(0, start + seconds - time.monotonic())
            deadline = time.monotonic() + left / (len(chosen) - number)
            try:
                times = measure_command(watcher, command, before, directory, runs, deadline)
            except RuntimeError as error:
                print(f"| {name} | failed: {error} |")
                continue
            best = [min(taken) * 1000 for taken in times]
            cells = [f"{low:.0f} ({statistics.median(taken) * 1000:.0f})"
                     for low, taken in zip(best, times)]
            print(f"| {name} | {len(times[0])} | {' | '.join(cells)} | {best[1] / best[0]:.2f} "
                  f"| {best[2] / best[0]:.2f} |", flush=True)
            most = MOST_TIMES.get(name, MOST_TIMES_ELSE)
            if best[1] - best[0] > MOST_ADDED and best[1] / best[0] > most:
                warnings.append(f"{name} takes {best[1] / best[0]:.1f} times as long under Runtell")
    print()
    for warning in warnings:
        print(f"::warning title=Slowdown::{warning}", file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("what", nargs="?", choices=["noise", "slowdown"])
    parser.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build"))
    parser.add_argument("--runs", type=int, default=9)
    parser.add_argument("--seconds", type=int, default=60, help="about how long slowdown may take")
    arguments = parser.parse_args()
    build = arguments.build.resolve()
    if not find(build, "observe") or not find(build, "runtell"):
        print(f"Nothing to measure: no build in {build}")
        return
    watcher = Watcher(build)
    if not watcher.name:
        print("Nothing to measure yet:\n")
        for problem in watcher.problems:
            print(f"- {problem}")
        return
    print(f"Measured with {watcher.name}.\n")
    if arguments.what != "slowdown":
        measure_noise(watcher, build)
    if arguments.what != "noise":
        measure_slowdown(watcher, build, arguments.runs, arguments.seconds)


main()
