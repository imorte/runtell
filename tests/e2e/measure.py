#!/usr/bin/env python3
"""Measures how much two runs differ (noise) and how much slower commands get.

usage: measure.py [--build DIR] [--runs N] [noise|slowdown]

Prints Markdown tables. For information only: exits with 0 even if something cannot be
measured. Needs a build; uses runtell, or the observe test tool if runtell cannot run
commands yet.
"""

import argparse
import collections
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

WINDOWS = os.name == "nt"
SUFFIX = ".exe" if WINDOWS else ""
TIME_LIMIT = 30  # seconds for each of the two measurements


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
            return run([self.runtell, "-o", record, "--", *command], cwd, environment)
        with tempfile.TemporaryDirectory() as session:
            return run([self.observe, self.library_dir, session, record, *command], cwd,
                       environment)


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
            del event["t"]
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


def measure_slowdown(watcher, build, runs):
    print(f"### Slowdown\n\nMedian of up to {runs} runs, milliseconds.\n")
    print("| Command | Alone | Watched | Times slower |\n| --- | ---: | ---: | ---: |")
    chosen = commands(build)
    for name, command, prepare in chosen:
        deadline = time.monotonic() + TIME_LIMIT / len(chosen)
        times = {"alone": [], "watched": []}
        with tempfile.TemporaryDirectory() as parent:
            parent = pathlib.Path(parent).resolve()
            prepare(parent)
            # Taking turns spreads whatever else the machine does over both.
            for _ in range(runs):
                start = time.perf_counter()
                run(command, parent)
                middle = time.perf_counter()
                watcher.run(command, str(parent / "x.rec"), parent)
                times["alone"].append(middle - start)
                times["watched"].append(time.perf_counter() - middle)
                if time.monotonic() > deadline:
                    break
        alone, watched = (statistics.median(times[key]) * 1000 for key in ("alone", "watched"))
        print(f"| {name} | {alone:.0f} | {watched:.0f} | {watched / alone:.1f} |")
    print()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("what", nargs="?", choices=["noise", "slowdown"])
    parser.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build"))
    parser.add_argument("--runs", type=int, default=9)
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
        measure_slowdown(watcher, build, arguments.runs)


main()
