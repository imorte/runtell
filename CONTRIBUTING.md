# Contributing

## Build and test

You need CMake 3.20 or newer and a C11 compiler. The [build instructions](docs/build.md) say how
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

CI tests the contents of the Linux x64 and arm64, macOS arm64 and Windows x64 archives.
It also builds a DEB and an RPM from each static Linux build. The `release-files`
artifact contains all eight downloads and their checksums.

`tests/release/` installs an archive like a new user, uses it, removes it as the README says and
checks that nothing is left. Every run does that where the archive was made. After a merge, "Clean
systems" does it on machines that have not built it: in containers of several Linux distributions,
on macOS, and on Windows with and without Visual Studio. To try a Linux archive
yourself: `sh tests/release/linux.sh <archive>`. It needs Docker.

Runtell loads a library into other programs, as malware does. So CI also scans the
Windows archive and the files in it with Microsoft Defender, and "Clean systems" scans
again what a draft release offers. `tests/release/defender.ps1 <archive>` updates
Defender first. It fails if Defender names a threat, or if Defender can't find the
harmless EICAR test file, because then its silence would mean nothing. The runners
keep real-time and cloud protection off, so this doesn't show what a home computer
does when the program runs.

`tests/release/windows-home.ps1 <archive>` uses the archive in the homes of invented
users with a space, umlauts and Cyrillic letters in their names. It prints a report
without names and paths, so that somebody with Windows 10 or 11 can run it and send
the text. [Runtell on ordinary Windows computers](docs/windows.md) has the whole list.

To make Linux packages on Debian or Ubuntu, install `rpm` for `rpmbuild` and
`musl-tools` for the static build. Run these commands on each target architecture.
The checks need Docker.

```sh
cmake -B build-static -DRUNTELL_STATIC=ON -DCMAKE_C_COMPILER=musl-gcc
cmake --build build-static
cmake --install build-static --strip --prefix installed
case $(uname -m) in x86_64) arch=x64 ;; aarch64) arch=arm64 ;; esac
python3 .github/pack.py installed "linux-$arch" packages
cpack --config build-static/CPackConfig.cmake -B packages
cpack --config build-static/CPackConfig.cmake -B previous -D CPACK_PACKAGE_VERSION=0.0.0
sh tests/release/lint-packages.sh packages
sh tests/release/packages.sh packages/*.tar.gz previous
```

The test upgrades a copy numbered `0.0.0`, compares the installed program and
observer with the archive, records a command and checks removal. Omit `previous`
to try a fresh install. Both linters allow the static executable. `rpmlint` also
allows an unsigned RPM because the release workflow attests each file on GitHub.

For a release, the tag, CMake version and first entry in the [changelog](CHANGELOG.md)
must agree. See [how to release](docs/releasing.md) for the checks, the draft and
what to do if a release goes wrong.

## Arch Linux package

The [PKGBUILD](packaging/arch/PKGBUILD) builds the x86_64 package from a pinned
source archive. On Arch Linux, install `base-devel` and `namcap`, then build as
an ordinary user. `makepkg` checks the archive's SHA-256, builds the program and
runs the local test suite. The tests that exercise optional development tools
run separately in CI.

```sh
arch_build=$(mktemp -d)
cp packaging/arch/PKGBUILD "$arch_build/"
cd "$arch_build"
namcap PKGBUILD
makepkg -si
namcap runtell-[0-9]*-x86_64.pkg.tar.zst
runtell --version
sudo pacman -R runtell
```

If `makepkg` also installed `runtell-debug`, remove it with
`sudo pacman -R runtell-debug`.

For the first tagged release, point the recipe at its source archive, update
`pkgver`, reset `pkgrel` to 1 and use the directory name in that archive in
`build()`. Run `updpkgsums` from `pacman-contrib` and repeat the checks above.
Generate `.SRCINFO` with `makepkg --printsrcinfo > .SRCINFO` for the AUR
submission after the owner approves it.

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
| `tests/study/` | Three reports with a known cause and a [guide](tests/study/README.md) for watching somebody new use Runtell |
| `tests/tools/observe.c` | Runs an observer on its own and saves the raw events |
| `packaging/arch/` | The recipe of the Arch Linux package |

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
