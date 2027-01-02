#!/usr/bin/env python3
"""Measure large runs on macOS. See docs/large-records.md for the workload and space needed."""

import gzip
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def now():
    return time.clock_gettime(time.CLOCK_MONOTONIC)  # same clock as large.c


def space(directory):
    # Segments live until the second replay. A very short run may already be gone.
    try:
        total = sum(f.stat().st_size for f in directory.glob("runtell-*/*/*.ev"))
    except FileNotFoundError:
        total = 0
    return f"{total / 2**20:.0f} MiB" if total else "unavailable"


def measure(directory, command, running=False):
    with tempfile.TemporaryFile() as errors:
        start = now()
        with subprocess.Popen(command, cwd=directory, env=dict(os.environ, TMPDIR=str(directory)),
                              stdout=subprocess.PIPE if running else subprocess.DEVNULL,
                              stderr=errors) as child:
            stamp = child.stdout.readline() if running else None
            segments = f"{space(directory)} segments  " if running else ""
            _, status, usage = os.wait4(child.pid, 0)
            end = now()
            child.returncode = os.waitstatus_to_exitcode(status)
        errors.seek(0)
        message = errors.read().decode(errors="replace")
        failed = running and (not stamp or "Not recorded" in message or "out of memory" in message)
        if failed or child.returncode != (23 if running else 0):
            raise RuntimeError(f"{command} exited with {child.returncode}: {message}")
        elapsed = end - (float(stamp) if running else start)
        print(f"{elapsed:7.3f} s  {usage.ru_maxrss / 2**20:7.1f} MiB RSS  "
              f"{segments}{' '.join(command[1:])}", flush=True)


def check_record(path, count):
    # Read the trailer without holding the record in memory.
    if path.suffix == ".gz":
        with gzip.open(path) as stream:
            tail = b""
            while block := stream.read(1024 * 1024):
                tail = (tail + block[-256:])[-256:]
    else:
        with path.open("rb") as stream:
            stream.seek(-256, os.SEEK_END)
            tail = stream.read()
    end = json.loads(tail.splitlines()[-1])
    if end != {"type": "end", "events": count, "code": 23}:
        raise RuntimeError(f"Unexpected end of {path}: {end}")
    print(f"{path.name}: {path.stat().st_size / 2**20:.1f} MiB", flush=True)


def run(runtell, count):
    if count < 3:
        sys.exit("Need at least three events")
    print(f"\n{count} events", flush=True)
    with tempfile.TemporaryDirectory() as name:
        directory = Path(name).resolve()
        source = Path(__file__).with_suffix(".c")
        subprocess.run(["cc", "-O2", source, "-o", directory / "events"], check=True)
        # One process and its exit. With -o there is also a content line for the executable.
        measure(directory, [runtell, "./events", str(count - 2)], True)
        for record in ("run.rec", "run.rec.gz"):
            measure(directory, [runtell, "-o", record, "./events", str(count - 3)], True)
            check_record(directory / record, count)
        measure(directory, [runtell, "show", "run.rec"])
        measure(directory, [runtell, "diff", "run.rec", "run.rec"])
        measure(directory, [runtell, "show", "run.rec", "--html", "run.html"])


if __name__ == "__main__":
    if sys.platform != "darwin" or len(sys.argv) < 2:
        sys.exit("usage on macOS: python3 large.py path/to/runtell [event counts...]")
    for size in list(map(int, sys.argv[2:])) or [300_000, 3_000_000, 10_000_000]:
        run(str(Path(sys.argv[1]).resolve()), size)
