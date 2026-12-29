# Watching a command on macOS

Works without special rights and with System Integrity Protection on. Built for macOS 11
and newer on Apple silicon, whatever version it is built on, unless the builder sets another
deployment target. So far tested with macOS 26 and 27.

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
and `touch`. When one of them is needed for the first time, Runtell makes a copy, gives it an
ad hoc signature and tries it out. The copy is the same program without the protection; it gets
exactly the arguments and the `argv[0]` that the original would have got, and events name the
original. If anything about this fails, the
original runs and a gap says so. The same happens if Runtell does not answer because it was
stopped or killed.

The tools of macOS are arm64e programs. Before macOS 26 the kernel starts those only
with Apple's signature ("not running binary built against preview arm64e ABI"), so the header of the
copy says arm64. The code is the same. What arm64e adds, signed pointers, is switched off for such a
process.

macOS examines every new program, which takes a moment, but it examines several at the same
time. So when a script needs the first file tool, Runtell tries all of them and waits for
that one only. The others are waited for when the command has ended: if a program is killed while
macOS examines it, no new program can start on the whole computer for about a minute.

A copy that works is kept in `$(getconf DARWIN_USER_CACHE_DIR)/runtell`, about 4 MB, and later
runs take it from there. Before that it is compared with what a new copy would be, byte for byte,
so it is made again after an update of macOS. A session has a symbolic link to it, not a second
name (hard link): macOS looks for a program under any of its names, and kills it if another
session has just deleted that one. If the directory cannot be used, the copy is made in the session
directory. A Runtell that is killed while it makes a copy leaves a file with its process id in the
name. Later runs ignore it and delete it after a day.

The directory belongs to one user. macOS or the user can empty it at any time: programs that run go
on, and the next one gets a new copy, see also below.

macOS prepares its libraries once more for programs with such a signature, when the first one
starts, and forgets that when the last one has ended. In a build, where they come one after the
other, each would have to wait for it: 5 ms on a fast Mac, 0.3 seconds in a virtual machine. So as
soon as a copy is needed, Runtell starts one of `bash` that waits for input until the run ends. It
also ends if Runtell is killed.

A tool gets onto this list only after its copy was compared with the original and did the
same. Tools with special rights are never copied.

`make`, `python3`, `cc`, `clang`, `git` and some seventy other names in `/usr/bin` are one and the
same small program. It looks up the name it was started under in Xcode or the command line tools,
sets variables such as `SDKROOT` and replaces itself with what it has found. There is one copy for
all of them, and a link for each name in the session. So they find the same program and set the
same variables as without Runtell, and if there are no developer tools, macOS offers to install
them as usual. The program that they find can be observed, except for `git`: Apple has signed it so
that it refuses libraries, and a gap says so.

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
| `library/` | The library: setup, files, processes, sockets, host names, variables, `syscall()` |

## What is reported

- Paths are absolute, but otherwise as the program wrote them: `..` and symbolic links
  stay. For a script the path is the interpreter, as it is written after `#!`.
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
- A connection that takes a while is `pending`. The outcome follows when the program asks for
  it with `getsockopt` or a second `connect`. If it does not ask, we look when it closes the
  socket or ends, but only whether there is a connection: the reason of a failure can be read
  just once, and that is up to the program. So `pending` can be the last word.
- If the program ends while it waits in `connect`, that is `pending` too. If it ends while it
  looks up a host name, or leaves the lookup with `longjmp`, a gap says so.
- Datagrams are a `connect`, once for each process, address and result. A socket for them is a
  `listen` if the program chose its port or path.
- What a lookup of a host name does by itself is left out, but only for the functions that
  give a `resolve`. Looking for the name of an address is not one of them: it shows up as a
  connection to `/var/run/mDNSResponder`.
- The variables of a program come from the program itself if our library is in it, else from
  its parent. Those that start with `DYLD_` are missing for programs of macOS and others that
  are protected, because these do not get them.
- What a forked process looks up before it starts another program counts for its parent.

## Processes that outlive the command

Runtell waits up to 0.2 seconds for them. Then it reports a `running` gap for each one
and returns. They keep running, without being recorded.

## Gaps

| Reason | When |
| --- | --- |
| `protected` | A program of macOS other than those above, one with the hardened runtime or library validation and without an exception for it, or one with special rights |
| `arch` | A program for another architecture, such as those for Intel processors |
| `static` | A program that does not use dyld |
| `inject` | The library should have loaded but did not report, for example because a sandbox keeps the program away from the session directory, or because the part of a universal program for Intel processors runs |
| `dropped` | An event could not be written or read, for one because `ulimit -f` does not allow files of 1 MB; the program is in a directory whose path is longer than 1024 bytes; it used a rare call through `syscall()`; it was in the middle of a call that changes files, or of looking up a host name, when it ended; a framework of Apple used the network without sockets or looked up a name in its own way; a program sent datagrams to more than about 2500 addresses; it could not load a library whose name starts with `@`; it was killed and nobody was there to see it |
| `running` | The process outlived the command |

## Limits

- A system call that a program makes with its own machine code, not through libc, is
  missed **without a gap**. Apple does not support this and hardly anything does it; Go
  has used libc since 1.12.
- Other programs of macOS such as `xargs`, `find`, `sed`, `curl` or `xcrun` are reported, but
  neither their files nor what they start. A gap says so every time.
- `zsh` belongs to them on systems where it takes part in the policy for scripts. Before
  it runs a file without `#!`, it asks macOS for permission, and macOS refuses that to a
  copy. So the original runs. `sh`, `bash`, `dash`, `ksh`, `csh` and `tcsh` do not ask.
- `env` is not copied if the program it starts can be observed: `#!/usr/bin/env node` is
  too common to wait for a copy. It gets two more variables to pass on, and a gap for its
  own search in `PATH`.
- What a program does before its libraries are set up is not recorded, except for the
  libraries themselves.
- Without a name server macOS says that a host does not exist, so the result is `missing` and
  not `unreachable`.
- Network.framework and URLSession can use the network without sockets. If they do, there is a
  gap for the network and nothing else. Not tried so far: it does not happen on the same
  computer, where these connections are recorded like any other.
- If a program copies the descriptor of a connection that is `pending` with `dup`, closes the first
  one and asks the copy for the outcome, the connection stays `pending`.
- If a program cannot be observed but passes our variables on, we see that it started an
  interpreter, but not that it was for a script.
- Of a relative path of a unix socket we assume that the program has not changed its directory
  between `bind` and `listen`.

## What is different for the command

- **Time.** The first use of a shell takes about 0.1 seconds longer, because macOS examines the
  new copy, and so does the first use of a file tool. That happens once, later runs use the same
  copies. After that, every start costs about 3 milliseconds: a `configure` script of 7.5 seconds
  that starts file tools 480 times takes 1 to 2 seconds longer. `cc` starts three programs for each
  file and takes 25 milliseconds longer: a build of 60 small files with four jobs took 1.2 seconds
  instead of 0.8. Looking up a variable takes 0.00002 milliseconds longer, a `connect` that waits
  0.005.
- **Visible traces.** Our variables are taken out of the environment before the program
  begins, but `ps -E` still shows them, and tools that look up the file of a running shell,
  like `lsof`, find the copy.
- **Identity.** A copy is not a part of macOS any more. Whatever asks for that, as the
  policy for scripts does, gets a different answer. A tool that is known to ask is not
  copied. Not compared so far: folders that macOS guards with a question, such as Documents.
- **Rosetta.** Programs for Intel processors run as usual, but are not observed. A terminal under
  Rosetta prefers the part of a universal program that is for Intel, and dyld ends a program if our
  library has nothing for that processor. So the library has an empty part for x86_64. The copies
  are arm64 only: in such a terminal `bash` says `arm64` in `$HOSTTYPE`.
- **Emptied directory.** If somebody deletes the kept copies, see above, at the moment when one of
  them starts, macOS does not find the program that it wants to examine and kills it. With four
  commands that started tools all the time, that happened three times when the directory was emptied
  twelve times. So delete it only while no command runs under Runtell.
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
