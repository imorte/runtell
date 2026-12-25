# Runtell

Runtell runs a command and tells you what it did: which files it read and wrote, which
hosts it talked to, which environment variables it looked at and which programs it
started. Record two runs and compare them to find out why something works on one
machine and fails on another.

> **Early development.** This version shows files and started programs. Network,
> environment variables and comparing records are still to come.

```sh
runtell npm install              # see what a command does
runtell -o local.rec npm test    # the same, and save a record
runtell show local.rec           # the summary of a saved record
runtell show local.rec --all     # every single file and program
```

The command runs as usual, with its own output and exit code. When it has ended, a
summary appears on stderr:

```
runtell: npm test
exit code 1 after 88 ms, 2 processes
Changed
  wrote    ~/.npm/_logs/2026-12-25T09_20_00_377Z-debug-0.log
  wrote and deleted again: 1 temporary file
Configuration read
  ./.env
  ./package.json
  ~/.npmrc
Programs started
  node /usr/bin/npm test  -> exit code 1
    node test.js  (via sh)  -> exit code 1
Looked for, but not found
  ./.env.local
Other files read
  ./test.js
Left out (--all shows everything)
  1 system file
```

It fits on a screen even if the command touched thousands of files: they are grouped by
directory, and system files and caches are only counted. If something could not be
observed, the summary says so under "Not seen".

Put `--` before the command if its name is `show` or starts with a dash.

## Records and secrets

A record says which files a person has and which programs they run, so only you can read
the file that `-o` creates. Passwords and tokens in command lines and paths are replaced by
`***`, the home, project and temporary directories by `~`, `$PROJECT` and `$TMP`.
Recognising a secret is guesswork, though: look through a record before you give it to
somebody. File contents are never recorded.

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
| [macOS](src/observe/macos/README.md) | Programs that come with macOS, such as `cat` or `zsh`, and apps that are signed to refuse libraries. `sh` and `bash` are seen |
| [Linux](src/observe/linux/README.md) | 32-bit programs. `sudo` inside a script fails, as it does under `strace` |
| [Windows](src/observe/windows/README.md) | Programs started by a service, for example with "Run as administrator". ARM64 is not supported yet |

So far it has been tested on macOS 26 and 27 with Apple Silicon, on Debian and Ubuntu, and
on Windows Server 2025, but not yet on Windows 10 or 11, in WSL or on Macs with Intel
processors.

Runtell sees that a file was opened, not what was done with it afterwards. A file that was
opened for reading and writing, as databases do, is listed as "maybe changed".

Runtell is not a sandbox and does not protect you from malware: it forbids nothing, and
a program that wants to hide can.

## Install

There are no packages yet. You need CMake 3.20 or newer and a C compiler, on Windows
Visual Studio 2022 or newer.

```sh
cmake -B build
cmake --build build --config Release
cmake --install build --config Release --prefix ~/.local
~/.local/bin/runtell --help
```

To try it without installing, use `build/bin/runtell`. The program needs the files in
`lib/runtell` next to its `bin` directory, so do not copy it on its own.

## More

- [Record format](docs/format.md)
- [Contributing](CONTRIBUTING.md)

MIT licensed.
