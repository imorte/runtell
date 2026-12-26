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
  <img alt="A page about two runs of npm test. It says that .env was not found in ci, that node test.js failed 63 ms later, and shows both runs on one timeline" src="docs/report-light.png">
</picture>

The command runs as usual, with its own output and exit code. When it has ended, a
summary appears on stderr:

```
runtell: npm test
exit code 1 after 88 ms, 2 processes
Changed
  wrote    ~/.npm/_logs/2026-12-25T09_20_00_377Z-debug-0.log
  wrote and deleted again: 1 temporary file
Network
  refused by     localhost:5432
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
Looked for, but not found
  ./.env.local
Other files read
  ./test.js
Left out (--all shows everything): 1 system file
```

It fits on a screen even if the command touched thousands of files: they are grouped by
directory, and system files and caches are only counted. If something could not be
observed, the line below the exit code says "Incomplete", and "Not seen" gives the reasons.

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
  ./config.json  other contents: 2.1 kB in A, 2.4 kB in B
Environment variables
  DATABASE_URL  set in A, not set in B
Programs
  node  /usr/bin/node in A, /usr/local/bin/node in B
What programs did
  node test.js  exit code 0 in A, exit code 1 in B
Left out, because it hardly ever matters: 9 files only looked for in one run, 2 variables
```

What can be the reason comes first: settings, variables, programs, libraries, files that are
missing or have other contents, connections. What follows from it comes last. Two runs that did
the same give "No differences that matter", although temporary files, logs, ports and process
numbers are never the same: Runtell recognises names that a run has made up. Caches, the files of
tools and arguments that look random are only counted, `--all` names them.

The records can be from different systems. Then the programs, libraries and files that belong to
the systems are not compared.

The exit code is 0 if there is no difference that matters, 1 if there is one, and 125 if the records
cannot be compared.

### As a page

`--html` makes a page for a browser instead of text, from two records or, with `show`, from one:

```sh
runtell diff local.rec ci.rec --html report.html
runtell show local.rec --html report.html
```

The answer comes first. If one of the runs failed, it is the first difference in the program that
failed, and how long after it that happened. This is only the order of things: Runtell does not
know what caused what. Of a single run the page says what failed or where the time went.

Below that every program is a line on a timeline, under the one that has started it. The line is
thick while the program was on its own and thin while one that it has started was running. Programs
that ran many times, such as a compiler, share one row until you click it. Click a program for all
that it did, step by step, and a number for that difference. Drag along the time to look closer.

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

| System | Not seen from the inside |
| --- | --- |
| [macOS](src/observe/macos/README.md) | Most programs that come with macOS, among them `make`, `find`, `sed`, `curl`, `zsh` and Apple's own `git` and `python3`, and apps that are signed to refuse libraries. `sh`, `bash` and file tools such as `cp`, `mv`, `rm`, `mkdir` and `cat` are seen, and so are programs from Homebrew |
| [Linux](src/observe/linux/README.md) | 32-bit programs, and the names of hosts that static programs and those written in Go look up: their connections are shown by address. `sudo` inside a script fails, as it does under `strace` |
| [Windows](src/observe/windows/README.md) | Programs started by a service, for example with "Run as administrator". ARM64 is not supported yet |

So far it has been tested on macOS 26 and 27 with Apple Silicon, on Debian and Ubuntu, and
on Windows Server 2025, but not yet on Windows 10 or 11, in WSL or on Macs with Intel
processors.

Commands take longer under Runtell. `npm run` takes about one and a half times as long, and most
short commands a few hundredths of a second more. It is worst for builds that open files
hundreds of thousands of times: on Linux those take two to five times as long.

Runtell sees that a file was opened, not what was done with it afterwards. A file that was
opened for reading and writing, as databases do, is listed as "maybe changed".

Runtell is not a sandbox and does not protect you from malware: it forbids nothing, and
a program that wants to hide can.

## Install

There are no packages yet. You need CMake 3.20 or newer and a C compiler, on Windows
Visual Studio 2022 or newer.

```sh
git clone https://github.com/imorte/runtell.git
cd runtell
cmake -B build
cmake --build build --config Release
cmake --install build --config Release --prefix ~/.local
~/.local/bin/runtell --help
```

To run it as `runtell`, `~/.local/bin` must be in your `PATH`. If it is not, add this line
to `~/.zshrc` or `~/.bashrc` and open a new terminal:

```sh
export PATH="$HOME/.local/bin:$PATH"
```

To try it without installing, use `build/bin/runtell`. The program needs the files in
`lib/runtell` next to its `bin` directory, so do not copy it on its own.

## More

- [Record format](docs/format.md)
- [Contributing](CONTRIBUTING.md)

MIT licensed.
