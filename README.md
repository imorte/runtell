# Runtell

Runtell runs a command and tells you what it did: which files it read and wrote, which
hosts it talked to, which environment variables it looked at and which programs it
started. Record two runs and compare them to find out why something works on one
machine and fails on another.

> **Early development.** Nothing useful works yet. The first version will show files and
> started programs on macOS, Linux and Windows.

What it is going to look like:

```sh
runtell npm install              # see what a command does
runtell -o local.rec npm test    # the same, and save a record
runtell diff local.rec ci.rec    # compare two records
```

The goal is to work without root or administrator rights.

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
