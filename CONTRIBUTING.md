# Contributing

## Build and test

You need CMake 3.20 or newer and a C11 compiler. The [README](README.md#build-and-install) says how
to get them on each system.

```sh
cmake -B build -DRUNTELL_WERROR=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

On Windows, add `--config RelWithDebInfo` to the second command and `-C RelWithDebInfo` to the
third.

Before sending a change, run the tests with sanitizers too (not available with MSVC):

```sh
cmake -B build-asan -DRUNTELL_WERROR=ON -DRUNTELL_SANITIZE=ON
cmake --build build-asan
ctest --test-dir build-asan --output-on-failure
```

On Linux there is also a [static build](src/observe/linux/README.md#one-program-for-all-distributions).
To run all tests with the programs of another build, name its directory:

```sh
cmake -B build -DRUNTELL_TESTED_BUILD=build-static
```

`-DRUNTELL_TESTED_FILES=<directory>` takes `runtell` and its library from an unpacked archive.

Every pull request is tested on Linux, macOS and Windows.

## Release files

CI makes four archives: Linux x64 and arm64, macOS for both processors, Windows x64. It unpacks
them and runs the tests with what was in them. If everything passes, the run has them with their
checksums as `release-files`.

`tests/release/` installs an archive like a new user, uses it, removes it as the README says and
checks that nothing is left. Every run does that where the archive was made. After a merge, "Clean
systems" does it on machines that have not built it: in containers of several Linux distributions,
on macOS with both processors, and on Windows with and without Visual Studio. To try a Linux archive
yourself: `sh tests/release/linux.sh <archive>`. It needs Docker.

A tag like `v1.0.0`, which must be the version in `CMakeLists.txt`, does the same, attests which
commit and run the files come from, puts them into a draft of a release, and tries the files of the
draft on the clean systems. Only the owner can publish it, once all of that is green. To check a file: `gh attestation verify <file> --repo imorte/runtell`.

## Where things are

| Directory | What is there |
| --- | --- |
| `include/runtell/` | The contract between the parts: events, records, observers |
| `src/core/` | Reading and writing records, cleaning paths, the summary |
| `src/observe/<system>/` | Watching a command on one system |
| `src/observe/common/` | How a library inside an observed program passes events on |
| `src/diff/` | Comparing two records |
| `src/report/` | The page with a timeline. `report.html`, `.css` and `.js` become part of the program |
| `src/cli/` | Commands and options |
| `tests/fixtures/` | Example records |
| `tests/unit/` | Tests of the core |
| `tests/observe/<system>/` | Tests of one observer |
| `tests/probes/`, `tests/e2e/` | Programs with known behaviour, and tests of the whole |
| `tests/release/` | Trying the archives of a release |
| `tests/tools/observe.c` | Runs an observer on its own and saves the raw events |

Observers only report events. The summary and the comparison only read records. Neither side knows about the other, so they can be worked on separately.
Changes in `include/runtell/` affect everyone: make them in a pull request of their own.

Each `src/observe/<system>/` has a `CMakeLists.txt` that defines the `runtell_observe`
library with `rt_observer_native()`. Until it exists, the build uses
`src/observe/unsupported.c`. Libraries that are loaded into other programs are built
into `RUNTELL_LIBRARY_DIR` and installed to `lib/runtell`.

## Rules

1. **Do not disturb the command.** Its output and exit code stay as they are. Runtell
   prints to stderr.
2. **Admit what was not seen.** Report it as a `gap` event. A silent gap is a bug.
3. **Do not leak secrets.** Values of environment variables stay inside the observed process,
   except for the few that `rt_env_value_is_harmless` allows. They must not even be in a
   temporary file.
4. **One format everywhere.** The core never checks which system a record came from.

## Code

- C11, no compiler extensions outside `src/observe/`.
- Four spaces, lines up to 100 characters.
- Public names start with `rt_`, macros and enum values with `RT_`. Everything else is
  `static`.
- Functions that can fail return `rt_status` and explain themselves through `rt_error`.
- Check every allocation. Treat records as untrusted input.
- Comments explain why, not what.

## The page of a report

`src/report/trace.c` finds out who did what and when, `report.c` writes that as JSON into the page,
and `report.js` draws it. Everything from a record reaches the page as text: use `el()` and never
`innerHTML`, inline styles or inline handlers. The page forbids those itself, and loading anything.

`tests/unit/report` has the JSON that is expected for each record in the unit tests. If a change
in it is right, `test_report` writes the new one with `--update`. To test the page in a browser,
configure with `-DRUNTELL_BROWSER=<path of Chrome or a relative>`. That needs Node.js 22 or newer.

## Exit codes

Runtell exits with the command's own code. Its own failures use 125, a command that
cannot be started 126, a command that does not exist 127.
