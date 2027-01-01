# Record format

A record holds everything one run did. It is a text file in
[JSON Lines](https://jsonlines.org): one JSON object per line, UTF-8, lines end
with `\n`. Examples are in [`tests/fixtures`](../tests/fixtures).

The first line is the header, the last line is the end. Between them are the events in time
order, and after those what the files were like.

```json
{"type":"header","format":2,"tool":"0.0.1","os":"linux","arch":"x86_64","started":"2026-12-25T09:00:00Z","cwd":"$PROJECT","argv":["npm","test"],"watched":["files","net","env","children"]}
{"type":"process","proc":1,"t":0,"parent":0,"path":"/usr/bin/node","argv":["node","/usr/bin/npm","test"]}
{"type":"file","proc":1,"t":2100,"op":"read","result":"ok","path":"~/.npmrc"}
{"type":"exit","proc":1,"t":97000,"code":0}
{"type":"end","events":3,"code":0}
```

## Header

| Field | Meaning |
| --- | --- |
| `format` | Format version, now 2 |
| `tool` | Version of Runtell that made the record |
| `os` | `macos`, `linux` or `windows` |
| `arch` | `arm64` or `x86_64` |
| `started` | Start time, UTC, ISO 8601 |
| `cwd` | Directory the command ran in |
| `argv` | The command and its arguments |
| `watched` | What Runtell can report as missing: `files`, `net`, `env`, `children`, `arguments` |

## Events

Every event has `proc`, the process it belongs to, and `t`, microseconds since the
start. Processes are numbered from 1 in the order they appeared, so the numbers can
be compared between runs. System process ids are not stored.

**`process`**: a program started.
`parent` is the process that started it, 0 for the command itself. `path` is the
program that runs, `argv` the arguments it got (optional). If the system was asked to run a
script, `path` is the interpreter and `script` the script. A second `process` event for a
process that has not exited means it replaced itself with another program (exec).

`env` lists the environment variables the program was started with, sorted. They are only
names, except for those in [Secrets](#secrets) that have their value: `"NODE_ENV=test"`.
Instead of the same list again there is `"same_env":true`. It means the list of the program
before this one in the same process, or else that of the parent. If neither is there, the
variables are unknown.

**`exit`**: a process ended.
`code` is the exit code. `signal` is present if a signal killed it: `"SIGKILL"`. It is a name
because the numbers differ between systems. `SIGRT` is any of those without a name.

**`file`**: a file was used.
`op` is one of `read`, `write`, `list` (reading a directory), `probe` (only checking
that it exists or what it is), `load` (a shared library), `mkdir`, `delete`,
`rename`. `path` is the file, `to` the new path for `rename`. Opening a file for
reading and writing gives two events with the same `t`, `write` before `read`. What is
written to an open file is not seen, so such a file may or may not have changed.
`existed` is present for a successful `write` or `rename` if it is known whether there
was already something at `path`, or at `to` for `rename`. Two files that change places in one
step are a `write` of each.

**`net`**: the network was used.
`op` is one of:

- `resolve`: the address of a `host` was looked up. `addrs` lists what was found.
- `connect`: the program contacted `addr` and `port`. For `udp` it is enough that it sent
  something there or chose it as the only address to talk to.
- `listen`: the program waited for others at `addr` and `port`, or tried to.

`proto`, for the last two, is `tcp`, `udp`, `unix` or `other`. `addr` is an IP address, the path
of a socket, or `@name` for a socket of Linux that has no file. `host` is only present for
`connect` if the program gave the name itself. Otherwise look for the last `resolve` that
found this address.

`result` can also be `refused` (nobody listens there), `timeout` (no answer), `unreachable` (no
way to get there, or no name server that answers), `in-use` (another program has this address)
or `pending`. A connection that takes a while is `pending` first, and there is a second event
with the outcome as soon as the program asks for it. If it never asks, the outcome is unknown.
`missing` means that there is no such host, or no such socket.

What is sent and received is not recorded, and neither are the connections that others make to
the program.

**`env`**: a program looked up an environment variable.
`name` is the variable, `set` says whether it existed. `value` is present only for those in
[Secrets](#secrets). A program is reported once per name and
answer. Many programs read all variables at
once, so if a lookup is not here, the program may still have used the variable. On Windows,
where `Path` and `PATH` are the same, all names are in upper case.

**`gap`**: something could not be seen.
`lost` lists what is missing from the record: `files`, `net`, `env`, `children`, `arguments`.
A gap for `arguments` means the program's argument list could not be read in full. Records
without `arguments` in `watched` can still contain `argv` but do not report its loss.
`what` is the program concerned, if known. `reason` is one of:

| Reason | Meaning |
| --- | --- |
| `protected` | The system does not allow observing this program |
| `static` | The program is statically linked, so library calls are invisible |
| `arch` | The program is built for an architecture we have no library for |
| `inject` | Our library should have loaded but did not |
| `trace` | System call tracing is not available |
| `dropped` | Events were lost on the way |
| `running` | The program was still running when the command had ended |
| `other` | Another reason |

`result`, used by `file` and `net`, is `ok`, `missing`, `denied` or `error`. `net` has more, see
there.

## Contents

```json
{"type":"content","path":"$PROJECT/package.json","size":412,"hash":"cfba"}
```

After the last event there can be a line for each program, library and settings file that was
used, and for the files of the project that were read. It tells whether a file with the same path
was the same file in another run. `size` is in bytes. `hash` is a fingerprint of the contents:
the first 16 bits of SHA-256 as hexadecimal digits. Before, each `\r\n` becomes `\n`, so that a
text file is the same on Windows. Of programs and libraries above 64 kB and of other files above
16 MB only 8 parts of 8 kB are read, spread evenly from the start to the end, and nothing is
replaced.

One change in 65,536 goes unnoticed that way if the size stays the same. In return a fingerprint
says little about a file: whoever guesses at its contents finds that many wrong guesses fit, too.

Both describe the file right after the command had ended. Files that the command itself has
changed are left out. There is no `hash` for files that keep passwords or keys, such as `.env` and
`.npmrc`, and if there was too much to read.

## End

`events` is the number of lines between the header and this one. `code` and `signal` tell how the
command ended. A record without this line, or with a different number of events, was
cut short. It can still be read, but tools must say that it is incomplete.

## Compressed records

A record can be compressed with gzip. Runtell does that itself if the name of the file ends in
`.gz`, and it is the same as `gzip local.rec`: `gunzip` gives back the text described here. Whether
a file is compressed shows in its first two bytes, `1f 8b`, and not in its name.

If the end of a compressed file is missing, the rest can be read and counts as cut short. If its
checksum is wrong, it is refused. So is a file that gets more than 256 MiB large and more than 500
times larger when it is unpacked: real records get 10 to 40 times larger, and a small file must
not fill the memory. `gunzip` helps if such a record is real after all.

## Paths

Paths are absolute and use `/` on every system; Windows drive letters are upper case
(`C:/Windows`). Three directories are replaced so that runs on different machines can
be compared:

| In the record | Meaning |
| --- | --- |
| `~` | Home directory |
| `$PROJECT` | Directory the command ran in |
| `$TMP` | Temporary directory: `TMPDIR` if it is set, otherwise `/tmp`; on Windows `%TEMP%` |

The same names replace these directories inside `argv`. `.` and `..` are resolved without
looking at the disk, so a path through a symlink followed by `..` can come out wrong.

Unix file names can contain any bytes. A byte that is not valid UTF-8 is written as
`\udc80` to `\udcff`, where the last two digits are the byte. Python reads this with
the `surrogateescape` error handler. Control characters and those that are invisible or
change the direction of the text are written as `\u` escapes, so a record is safe to look at.
Only the characters that join others, as in emoji and some scripts, are left as they are.

## Secrets

The values of environment variables are not stored, with four exceptions that hold no secrets
and often explain why two runs differ: `NODE_ENV`, `CI`, `LANG` and `TZ`. Secrets in `argv`,
paths and all other strings are masked before the record is written. File
contents and network traffic are never recorded.

## Fields that are always there

| Line | Always | Sometimes |
| --- | --- | --- |
| `header` | `format`, `tool`, `os`, `arch`, `started`, `cwd`, `argv` with at least one string, `watched` | |
| every event | `proc`, `t` | |
| `process` | `parent`, `path` | `argv`, `script`, `env`, `same_env` |
| `exit` | `code` | `signal` |
| `file` | `op`, `result`, `path`, for `rename` also `to` | `existed` |
| `net` | `op`, `result`, for `resolve` also `host`, for all others `proto` | `host`, `addr`, `addrs`, `port` |
| `env` | `name`, `set` | `value` |
| `gap` | `reason`, `lost` with at least one string | `what` |
| `content` | `path`, `size` | `hash` |
| `end` | `events`, `code` | `signal` |

`argv`, `watched`, `env`, `addrs` and `lost` are lists of strings, `set`, `same_env` and `existed`
are `true` or `false`. `format`, `proc`, `t`, `parent`, `code`, `port`, `size` and `events` are
whole numbers that fit into 64 bits with a sign. All others are strings.

## Limits

- A line is at most 64 MiB long and has at most 32 fields, none of them twice.
- Values are nested at most 32 deep. The value of a field is the first level.
- No string contains `\u0000`, or half of a surrogate pair other than the bytes described in
  [Paths](#paths).
- There are no empty lines, there is nothing after the end line, and there is no byte order mark at
  the start. Lines may also end with `\r\n`.

Runtell refuses a record that breaks one of these rules. Only a last line without `\n` may be
anything: it was cut off, and the record counts as cut short.

## Compatibility

Format 2 is final. Every later version 1.x of Runtell reads it. The other way round, version 1.0
reads every record with `"format":2`, also from later versions, and says what it had to skip. For
that:

- What is described here keeps its name, its type and its meaning, and the fields that are always
  there stay.
- Readers ignore fields they do not know.
- Readers skip events whose `type`, `op`, `proto` or `result` they do not know, and tell the user
  how many were skipped. Such an event may lack any of the other fields.
- `os`, `arch` and `signal` can have new values, too, and `watched` new parts.
- A `gap` is never skipped because of its `reason`: one that a reader does not know is `other`. It
  is skipped only if the reader knows nothing of what it has in `lost`.
- New fields and new names can therefore appear without changing `format`. The number
  grows only when old readers would misunderstand a record. They must refuse such a
  record.

[`format2.rec`](../tests/fixtures/format2.rec) covers the original fields and names of format 2,
[`newer.rec`](../tests/fixtures/newer.rec) shows what later ones may add.
