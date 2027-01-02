# Large builds and records

A run with ten million file checks took about 12 seconds to summarize **after the
command ended** on a MacBook with an M1 Pro. Saving a compressed record took another
16 seconds. Allow several GiB of free memory at that size, especially for a comparison.
Many short programs can need more temporary space than a single program with the same
number of events.

## What to do if a run is too large

- Record one target or one build step at a time. An incremental build can help narrow
  down which step to record. Runtell keeps events in memory even without `-o`.
- On macOS, set `TMPDIR` to a private directory on a volume with enough space. Saving
  the record elsewhere only moves the output file. On Linux the tracer sends events
  through a pipe and does not use these segment files.
- Use `-o run.rec.gz` to save disk space. Reading it still needs memory for the
  unpacked events. `show` reads one run, while `diff` holds both. A different computer
  with more memory can read the same records.
- To estimate the cost on your build, start with a smaller target and check the
  `events` count in the [last line](format.md) of its record. Repeated paths are
  relatively cheap. Distinct paths, long arguments and large environments cost more.

## A repeatable workload

These are single runs on macOS 27.3, Apple M1 Pro, 16 GiB RAM, January 2027, with
Runtell built using `RelWithDebInfo` (`-O2`). Each cell gives **seconds / peak resident
memory in MiB**. For the first three rows the time starts just before the command
exits and includes the summary, saving where requested and cleanup. The remaining
rows time the entire invocation with the uncompressed record. The comparison reads
the file twice and must find no differences.

| Operation | 300,000 events | 3,000,000 events | 10,000,000 events |
| --- | ---: | ---: | ---: |
| Summary | 0.33 / 69 | 3.22 / 740 | 11.78 / 1,940 |
| Summary and `-o run.rec` | 0.58 / 70 | 5.79 / 778 | 22.56 / 2,118 |
| Summary and `-o run.rec.gz` | 0.78 / 70 | 8.02 / 726 | 27.96 / 1,676 |
| `show` | 0.22 / 38 | 2.14 / 352 | 8.21 / 1,257 |
| `diff` | 0.42 / 81 | 4.16 / 772 | 18.20 / 1,490 |
| `show --html` | 0.27 / 51 | 2.56 / 447 | 9.15 / 1,627 |

At three million events this works out to about **259 bytes per event** for the
summary, 123 for `show`, 156 for the page and 270 for `diff` per pair of input events.
Peak RSS (`wait4`, `ru_maxrss`) is measured over the whole invocation. It does not
count pages compressed or swapped out by macOS. Memory pressure affected the largest
runs, so the smaller RSS per event at ten million is a poor guide to how much RAM to
reserve. Comparing ten million events per side took 15–18 seconds across two runs.

| Space in MiB | 300,000 | 3,000,000 | 10,000,000 |
| --- | ---: | ---: | ---: |
| Temporary segments at command exit | 26 | 252 | 840 |
| Saved record | 33.0 | 333.1 | 1,114.1 |
| Saved with gzip | 1.3 | 13.1 | 44.3 |

Run [large.py](../tests/e2e/large.py) on macOS with Python 3.9 or newer, `cc` and
several GiB free in the temporary directory. Pass individual event counts after
the executable to run a subset. This is a manual measurement, outside the test suite.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
python3 tests/e2e/large.py build/bin/runtell
```

The [command](../tests/e2e/large.c) cycles through 4,096 missing header names with
`stat`. It prints a monotonic timestamp after the last call and returns 23. The script
checks the exit status, the count and exit code in both saved records, and the status
of each reader. The count includes the process and its exit, plus one content line
when saving. These runs exercise repeated lookups, with very little output to render.
They do not model millions of distinct files or processes.

## Building CPython

Three clean builds of CPython 3.13.5 on the same Mac ran `make -j8` with Homebrew
Clang 23.1.8 and OpenSSL 3 after `./configure --without-ensurepip --disable-test-modules`.
All three exited with 0. Each run saw 646 processes and reported two protected
invocations of `/usr/bin/sed` under **Not recorded**. The plain record held 311,580
events in 39.3 MiB. The other saved run held 311,620 in 2.7 MiB compressed.

| Run | Wall time | Wait after make | Peak RSS from `wait4` | Sampled Runtell RSS |
| --- | ---: | ---: | ---: | ---: |
| Summary | 27.5 s | about 0.8 s | 301 MiB | 92 MiB |
| With plain record | 29.8 s | about 1.7 s | 299 MiB | 100 MiB |
| With gzip | 31.3 s | about 1.8 s | 302 MiB | 112 MiB |

Wait is wall time less the recorded command duration, so it includes startup and
up to a tenth of a second of sampling delay. The last column is the highest RSS
seen by sampling the Runtell process with `ps` every 0.1 seconds. Short peaks can
fall between samples. The `wait4` column gives the highest
individual peak among Runtell and the build tools. It does not sum concurrent processes.

The temporary directory reached **1,025 MiB** of `.ev` files in each build, compared
with 26 MiB for one process doing 300,000 checks. On macOS each program that starts
writing events gets a 1 MiB segment, even if it uses very little of it. One process
can run several programs. The segments stay until Runtell has read them after the
command ends. The space above is the sum of their file sizes in a dedicated `TMPDIR`.

Reading the plain record took 0.32 s and 59 MiB for `show`, 0.68 s and 108 MiB
to compare it with itself, 0.65 s and 193 MiB for `show --html`, and 1.21 s and
250 MiB for `diff --html`. These measurements include writing the pages to disk.
The browser's memory use is separate.

## Where the time goes

The macOS and Windows observers replay events from segments in timestamp order.
[Segment replay](../src/observe/common/segment_read.c) grows the list of buffers
geometrically. It keeps runs already in order and partitions the rest by timestamp,
one byte at a time. At most eight splits per event suffice, with no second array of
events. Equal timestamps keep their original order. On the ten-million-event run
the wait for the summary went from 13.9 seconds on `ecfd0ee` to 11.8 seconds.
The other operations include formatting, compression or reading the record. Their
cost also depends on how many different names, processes and report rows there are.

## When resources run out

- On Linux, saving 25,000 probes to a 64 KiB temporary filesystem failed with
  `No space left on device` for both plain and compressed output. In each case the
  previous file survived. With that filesystem full as `TMPDIR` and the output
  elsewhere, the Linux run still recorded all 2,500 probes.
- Limiting the Linux Runtell process to 16 MiB of address space after the command
  started produced `out of memory, the record is incomplete` and a truncated
  record. A limit that also affects the tracer can instead result in **Events lost**.
- On macOS a 64 KiB file size limit prevented the first 1 MiB segment from being
  created. The summary said **Incomplete recording** and **Events lost**. Check
  free space and file size limits if you see this. This test simulates a failed
  segment allocation without filling the machine's disk.

The test command reached its final timestamp and Runtell returned 23 in every case.
These checks cover errors reported to the program. They cannot guarantee an exit
status if the operating system kills Runtell. If the output cannot be opened
before the command starts, Runtell exits with 125 and the command does not run.
