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

The goal is to work without root or administrator rights.

Runtell sees that a file was opened, not what was done with it afterwards. A file that was
opened for reading and writing, as databases do, is listed as "maybe changed".

Runtell is not a sandbox and does not protect you from malware: it forbids nothing, and
a program that wants to hide can.

## Build

```sh
cmake -B build
cmake --build build
./build/bin/runtell --help
```

## More

- [Record format](docs/format.md)
- [Contributing](CONTRIBUTING.md)

MIT licensed.
