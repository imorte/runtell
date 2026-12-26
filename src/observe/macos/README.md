# Watching a command on macOS

Works without special rights and with System Integrity Protection on. Built for macOS 11
and newer on Apple silicon and Intel, whatever version it is built on, unless the builder
sets another deployment target. So far tested on Apple silicon with macOS 26 and 27, Intel
programs only under Rosetta.

## How it works

Runtell starts the command with `DYLD_INSERT_LIBRARIES`, so that dyld loads
`runtell-observe.dylib` into it. The library replaces the functions of libc that take a
path or start a program with ones that call the original and then report. It passes
itself on to every program that is started from there.

Events go to memory-mapped files in the session directory, see `../common/segment.h`.
When the command has ended, Runtell reads them, sorts them and works out which reports
belong together: a start, for one, is reported by the parent and by the new program.

macOS does not load libraries into its own programs. The ones that matter most are shells,
because they start other programs, `env`, and the tools that scripts use to change files:
`cat`, `chmod`, `cp`, `install`, `ln`, `ls`, `mkdir`, `mktemp`, `mv`, `rm`, `rmdir`, `tee`
and `touch`. When one of them is needed for the first time in a run, Runtell copies it into
the session directory, gives the copy an ad hoc signature and tries it out. The copy is the
same program without the protection; it gets exactly the arguments and the `argv[0]` that
the original would have got, and events name the original. If anything about this fails, the
original runs and a gap says so. The same happens if Runtell does not answer because it was
stopped or killed.

macOS examines every new program, which takes a moment, but it examines several at the same
time. So when a script needs the first file tool, Runtell tries all of them and waits for
that one only. What is still being tried when the command ends is stopped.

A tool gets onto this list only after its copy was compared with the original and did the
same. Tools with special rights are never copied. `make`, `git`, `python3` and `clang` in
`/usr/bin` only look for the real program, so a copy of them would not help.

| File | What it does |
| --- | --- |
| `observe.c` | Runtell's side: starts the command, waits, reports |
| `requests.c` | Waits for signals, ends of processes and requests from observed programs |
| `signals.c` | Decides which signals to pass on |
| `timeline.c` | Makes one series of events out of all reports |
| `plan.c` | Decides how to start a program so that it can be observed |
| `program.c` | Reads from a file whether our library can be loaded into it |
| `copy.c`, `copy_make.c` | Copies of system tools |
| `support.c`, `channel.h` | Used by Runtell and the library |
| `library/` | The library: setup, files, processes, `syscall()` |

## What is reported

- Paths are absolute, but otherwise as the program wrote them: `..` and symbolic links
  stay. For a script the path is the script, not the interpreter.
- A fork that does nothing but start another program is not reported by itself. Any other
  fork is a process with the path and the arguments of its parent.
- Opening for reading and writing is a `write` and a `read`. Changing what is known about a
  file (`chmod`, `chown`, `utimes`, extended attributes) is `write`, and so is a new link,
  clone, pipe or socket with a name.
- A file that was opened for writing is not reported again when it is changed through the
  same descriptor. One that is only open for reading is, if its permissions, owner, times or
  attributes change.
- Whether a file was there before is looked up just before a call that may create or replace
  it. A link that leads nowhere counts as no file when it is opened, because the file it
  leads to is new.
- Files that `posix_spawn` opens for a new program belong to that program, or to the one that
  tried to start it.
- `chdir` is reported only if it fails. A failed attempt to start a program is a `probe`, a
  failed `dlopen` a `load`.
- Libraries of macOS itself come out of a shared cache, not out of files, and are left out.

## Processes that outlive the command

Runtell waits up to 0.2 seconds for them. Then it reports a `running` gap for each one
and returns. They keep running, without being recorded.

## Gaps

| Reason | When |
| --- | --- |
| `protected` | A program of macOS other than those above, one with the hardened runtime or library validation and without an exception for it, or one with special rights |
| `arch` | A program for an architecture that the library was not built for |
| `static` | A program that does not use dyld |
| `inject` | The library should have loaded but did not report, for example because a sandbox keeps the program away from the session directory |
| `dropped` | An event could not be written or read, for one because `ulimit -f` does not allow files of 1 MB; the program is in a directory whose path is longer than 1024 bytes; it used a rare call through `syscall()`; it was in the middle of a call that changes files when it ended; it could not load a library whose name starts with `@`; it was killed and nobody was there to see it |
| `running` | The process outlived the command |

## Limits

- A system call that a program makes with its own machine code, not through libc, is
  missed **without a gap**. Apple does not support this and hardly anything does it; Go
  has used libc since 1.12.
- Other programs of macOS such as `make`, `xargs`, `find`, `sed` or `curl` are reported, but
  neither their files nor what they start. A gap says so every time.
- `zsh` belongs to them on systems where it takes part in the policy for scripts. Before
  it runs a file without `#!`, it asks macOS for permission, and macOS refuses that to a
  copy. So the original runs. `sh`, `bash`, `dash`, `ksh`, `csh` and `tcsh` do not ask.
- `env` is not copied if the program it starts can be observed: `#!/usr/bin/env node` is
  too common to wait for a copy. It gets two more variables to pass on, and a gap for its
  own search in `PATH`.
- What a program does before its libraries are set up is not recorded, except for the
  libraries themselves.

## What is different for the command

- **Time.** The first use of each shell in a run takes about 0.05 seconds longer, because
  macOS examines the new copy, and so does the first use of a file tool. A script with ten
  different ones takes about 0.1 seconds longer. If a Mac has never seen the copy of a tool
  before, it needs about 0.1 seconds more, once. After that, every start costs about 3
  milliseconds: a `configure` script of 7.5 seconds that starts file tools 480 times takes 1
  to 2 seconds longer.
- **Visible traces.** Our variables are taken out of the environment before the program
  begins, but `ps -E` still shows them, and tools that look up the file of a running shell,
  like `lsof`, find the copy.
- **Identity.** A copy is not a part of macOS any more. Whatever asks for that, as the
  policy for scripts does, gets a different answer. A tool that is known to ask is not
  copied. Not compared so far: folders that macOS guards with a question, such as Documents.
- There is one more process in the group of the command, see below, and for a moment one for
  each tool that is tried.

## Signals

Ctrl+C, or a signal to the whole process group, reaches the command without our help. A
signal sent to Runtell alone is passed on. To tell the two apart, a small process in the
same group counts the signals that it gets: if it got the same one, so did the command.
When the command is stopped with Ctrl+Z, Runtell stops as well, so that the shell notices.

The small process ends with Runtell, even if that is killed. There is one exception: if the
whole group gets `SIGSTOP` and then Runtell alone `SIGKILL`, it stays, stopped like the
command, until the group is continued or killed. No program can do anything about `SIGSTOP`.
