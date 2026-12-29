# Runtell

Runtell runs a command and tells you what it did: which files it read, changed or looked
for in vain, whom it talked to, which environment variables it asked for, and which programs
it started.

It can also compare two runs and show why something works on one machine and fails on another.

> **Early development.**

```sh
runtell npm install              # see what a command does
runtell -o local.rec npm test    # the same, and save a record
runtell show local.rec           # the summary of a saved record
runtell show local.rec --all     # every single file and program
runtell diff local.rec ci.rec    # what was different in another run
runtell diff local.rec ci.rec --html report.html   # the same as a page with a timeline
```

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/report-dark.png">
  <img alt="A report about two runs of npm test: node test.js has exit code 1 in ci, .env was not found there 63 ms before, and both runs are on one timeline" src="docs/report-light.png">
</picture>

The command runs as usual, with its own output and exit code. When it has ended, a
summary appears on stderr:

```
runtell: npm test
exit code 1 after 88 ms, 2 processes
Changed
  wrote    ~/.npm/_logs/2026-12-25T09_20_00_377Z-debug-0.log
  wrote and deleted: 1 temporary file
Network
  refused        localhost:5432
Configuration read
  ./.env
  ./package.json
  ~/.npmrc
Environment variables
  set            CI=true
  not set        DATABASE_URL
Programs started
  node /usr/bin/npm test  -> exit code 1
    node test.js  (via sh)  -> exit code 1
Not found
  ./.env.local
Other files read
  ./test.js
Hidden as noise (--all shows it): 1 system file
```

It fits on a screen even if the command touched thousands of files: they are grouped by
directory, and system files and caches are only counted. If something could not be
observed, the line below the exit code says "Incomplete recording", and "Not recorded" gives
the reasons.

A file that is listed as "wrote" is new, or Runtell cannot tell whether it was there
before. One that is listed as "changed" was there before, and maybe only its permissions
are different now.

The network section has one line for each host and port, with the best that came of all
attempts. There is a second one if it did not stay like that: a server that worked at first and
then refused, or a port that one program had and another one could not get. A host is shown by its name if Runtell saw the program look it up. What is sent and
received is not recorded.

The variables are those that a program asked for by name, and `NODE_ENV`, `CI` and `TZ`
whenever they are set. Many programs read all variables at once instead, and then nobody can tell
which ones they used, so a variable that is not listed may still have been used. What is asked for
out of habit is only counted: `HOME` by every program, `DEBUG` or `GIT_DIR` by well-known tools.
`--all` shows it, together with the names of all variables that the command was started with.

Put `--` before the command if its name is `show` or `diff` or starts with a dash.

## Comparing two runs

Save a record where it works and another one where it does not, and compare them:

```
$ runtell diff local.rec ci.rec
A  local.rec: npm test  -> exit code 0 after 812 ms
B  ci.rec: npm test  -> exit code 1 after 514 ms
Settings
  ./.env         read in A, not found in B
  ./config.json  content differs: 2.1 kB in A, 2.4 kB in B
Environment variables
  DATABASE_URL  set in A, not set in B
Programs
  node  /usr/bin/node in A, /usr/local/bin/node in B
Processes
  node test.js  exit code 0 in A, exit code 1 in B
Hidden as noise (--all shows it): 9 file lookups, 2 variables
```

What can be the reason comes first: settings, variables, programs, libraries, files that are
missing or whose content differs, connections. What follows from it comes last. Two runs that did
the same give "No differences", although temporary files, logs, ports and process
numbers are never the same: Runtell recognises names that a run has made up. Caches, the files of
tools and random arguments are only counted, `--all` names them.

The records can be from different systems. Then the programs, libraries and files that belong to
the systems are not compared.

The exit code is 0 if there are no differences besides noise, 1 if there are some, and 125 if the
records cannot be compared.

### As a page

`--html` makes a page for a browser instead of text, from two records or, with `show`, from one:

```sh
runtell diff local.rec ci.rec --html report.html
runtell show local.rec --html report.html
```

If one of the runs failed, the page begins with the process that failed and the first difference in
it, with the time from there to the exit. That is the order of events, not a proven cause. Below is
a table of all differences or, for a single run, of what it did.

The timeline has a row for each process. A thick bar is the process itself, a thin one means that a
child process was running. Processes that ran many times, such as a compiler, share a row. Click a
row for its events in the order of time. Drag along the time to zoom in.

The page is a single file. It needs no network and loads nothing, so you can send it to somebody
or keep it with a failed build. It says as much about you as the records do, see
[below](#records-and-secrets), and like them it can be read only by you until you change that.

### What it cannot tell you

Which value a variable had, except for the four named below, and what is
different in a file. If a file with secrets such as `.env` still has the same size, a change in it
goes unnoticed. So does a change in the code of a package if its version is the same.

## Records and secrets

A record says which files a person has and which programs they run, so only you can read
the file that `-o` creates. Passwords and tokens in command lines and paths are replaced by
`***`, the home, project and temporary directories by `~`, `$PROJECT` and `$TMP`.

A record of a large build can have many megabytes. If its name ends in `.gz`, as in
`runtell -o build.rec.gz make`, it is compressed and 10 to 20 times smaller. `show` and `diff`
read both kinds.

File contents are never recorded. Of programs, libraries, settings and the files of the project
the record has the size and a [fingerprint](docs/format.md#contents), to notice that two files
with the same path are not the same. The fingerprint is so short that many contents share it: it
cannot confirm for certain what is in a file. Of files that keep passwords or keys, such as `.env`
and `.npmrc`, there is only the size.

Of environment variables only the names are recorded. Four have their value, too, because it
is harmless and often explains a difference: `NODE_ENV`, `CI`, `LANG` and `TZ`.

Look through a record, or a page made from it, before you give it to somebody. Recognising a secret is guesswork,
and these stay in it as they are:

- the hosts and addresses that programs talked to, and `user@host` in arguments;
- the names of your environment variables;
- the names of your other projects and of everything else in the home directory;
- paths outside the home directory.

## Exit codes

Runtell exits with the code of the command, or 128 plus the signal that killed it. If the
command could not be run, the code is 126 if it cannot be started, 127 if it does not exist
and 125 for any other reason.

Once the command has run, its code is what counts. If its record cannot be saved or is
incomplete, Runtell says so on stderr and still exits with the code of the command.

## Limits

No root or administrator rights are needed. What cannot be seen differs between systems:

| System | Not recorded |
| --- | --- |
| [macOS](src/observe/macos/README.md) | Most programs that come with macOS, among them `find`, `sed`, `curl`, `zsh` and Apple's own `git`, apps that are signed to refuse libraries, and programs for Intel processors. `sh`, `bash`, file tools such as `cp`, `mv`, `rm`, `mkdir` and `cat`, and `make`, `python3` and `cc` from Xcode or the command line tools are seen, and so are programs from Homebrew |
| [Linux](src/observe/linux/README.md) | 32-bit programs, and the names of hosts that static programs and those written in Go look up: their connections are shown by address. `sudo` inside a script fails, as it does under `strace` |
| [Windows](src/observe/windows/README.md) | Programs started by a service, for example with "Run as administrator". ARM64 is not supported yet |

In a container, Linux must allow tracing, as it does with the default settings of Docker. If it does
not, the command runs as usual and the summary says "No system call tracing".

So far it has been tested on macOS 15, 26 and 27 with Apple Silicon, on Debian and Ubuntu, and
on Windows Server 2025. On Fedora, AlmaLinux, Arch Linux, Alpine and Windows Server 2022 only the
main functions have been tried, and nothing yet on Windows 10 or 11 or in WSL.

Commands take longer under Runtell:

| Command | macOS | Linux | Windows |
| --- | ---: | ---: | ---: |
| `git status` | 13 → 22 ms | 2 → 11 ms | 27 → 45 ms |
| `python3 -c pass` | 20 → 33 ms | 13 → 22 ms | 24 → 41 ms |
| `npm run`, a script that starts `node` | 179 → 207 ms | 110 → 175 ms | 387 → 453 ms |
| Building 40 C files, one at a time | 4.6 → 5.5 s | 8.8 → 12.7 s | 4.8 → 5.0 s |
| Building 40 C files, four at a time | 1.7 → 2.2 s | 3.8 → 5.3 s | 3.5 → 3.7 s |

That is the best of up to 20 runs in December 2026, on a MacBook with an M1 Pro and on GitHub's
machines with Ubuntu x64 and Windows Server 2025. `-o` adds about 20 ms at most to a short command and 25
to 50 ms to `npm run`, on Linux next to nothing. On macOS and Windows starting a program costs most, 10
to 20 ms each. On Linux it is opening files, about 0.05 ms each: a program that opens thousands of
them and does nothing else can take five to eight times as long.
[`tests/e2e/measure.py`](tests/e2e/measure.py) repeats the measurements.

Runtell sees that a file was opened, not what was done with it afterwards. A file that was
opened for reading and writing, as databases do, is listed under "Opened for writing".

Runtell is not a sandbox and does not protect you from malware: it forbids nothing, and
a program that wants to hide can.

## Build and install

There are no packages yet, so you build Runtell yourself. It needs CMake 3.20 or newer and a C
compiler, and no other libraries.

### macOS

macOS 11 or newer on Apple Silicon. Macs with Intel processors are not supported. The first two
commands install the compiler, Git and CMake, skip what you have:

```sh
xcode-select --install
brew install cmake

git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build
cmake --install build --prefix ~/.local
~/.local/bin/runtell --help
```

### Linux

x64 or arm64. Install the compiler, Git and CMake first:

| Distribution | Command |
| --- | --- |
| Debian, Ubuntu | `sudo apt install git cmake build-essential` |
| Fedora | `sudo dnf install git cmake gcc make` |
| Alpine | `sudo apk add git cmake build-base linux-headers` |

```sh
git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build
cmake --install build --prefix ~/.local
~/.local/bin/runtell --help
```

### Windows

x64. Install [Git](https://git-scm.com/downloads/win) and
[Visual Studio](https://visualstudio.microsoft.com/downloads/) 2022 or newer with the workload
"Desktop development with C++", which includes CMake. The Build Tools for Visual Studio with the
same workload are enough. Then open "Developer PowerShell for VS" from the Start menu:

```powershell
git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build --config Release
cmake --install build --config Release --prefix "$HOME\runtell"
& "$HOME\runtell\bin\runtell.exe" --help
```

The first command of CMake should print "Building for: Visual Studio". With another generator, such
as Ninja, Runtell cannot see what 32-bit programs do.

### Run it as `runtell`

The directory with the program must be in your `PATH`. On macOS and Linux, add this line to
`~/.zshrc` or `~/.bashrc`:

```sh
export PATH="$HOME/.local/bin:$PATH"
```

On Windows, run this once:

```powershell
$path = [Environment]::GetEnvironmentVariable("Path", "User")
[Environment]::SetEnvironmentVariable("Path", "$path;$HOME\runtell\bin", "User")
```

Then open a new terminal.

To try Runtell without installing it, use `build/bin/runtell`. The program needs the files in
`lib/runtell` next to its `bin` directory, so do not copy it on its own.

### Remove it

On macOS and Linux:

```sh
cd ~/.local
rm -r bin/runtell lib/runtell share/doc/runtell share/man/man1/runtell.1
```

On macOS Runtell also keeps [copies of system tools](src/observe/macos/README.md), about 4 MB.
Delete them only while no command runs under Runtell:

```sh
rm -r "$(getconf DARWIN_USER_CACHE_DIR)/runtell"
```

On Windows, delete the directory and take it out of your `Path` again:

```powershell
Remove-Item -Recurse "$HOME\runtell"
$path = [Environment]::GetEnvironmentVariable("Path", "User").Replace(";$HOME\runtell\bin", "")
[Environment]::SetEnvironmentVariable("Path", $path, "User")
```

## More

- [Record format](docs/format.md)
- [Contributing](CONTRIBUTING.md)

MIT licensed.
