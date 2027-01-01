# Watching a command on Linux

Works on x86_64 and arm64 with Linux 5.3 or newer, as in Ubuntu 20.04, Debian 11 and version 9 of
Red Hat Enterprise Linux and its relatives. Older systems, such as version 8 of those (Linux 4.18),
and systems that do not allow `ptrace`, run the command as usual and report one gap for everything.

## How it works

Before the command starts, it installs a seccomp filter. The filter stops the program
at the system calls listed in `calls.c` and lets all others run at full speed. At each
stop a tracer, attached with `ptrace`, reads the arguments and the result and reports
an event. Static programs and direct system calls are seen like all others.

Two things are no system calls: looking up the name of a host and looking up a variable. For
them there is a small library, `runtell-observe.so`, which is loaded into dynamic programs.
It stands in front of `getenv`, `getaddrinfo` and a few others, and reports to the tracer
with a `prctl` that means nothing to the system. It also stands in front of `longjmp`: some
programs leave a lookup from a signal handler when it takes too long.

There are four processes:

```
runtell ── tracer       reports events to runtell through a pipe
      ├─── witness      tells which signals went to the whole process group
      └─── the command
```

The tracer is separate because a filter can never be removed again, and without a
tracer the calls it stops at fail. The tracer therefore stays until the last observed
program has ended, even if Runtell is killed.

| File | What it does |
| --- | --- |
| `observer.c` | Runtell's side: starts the others, passes on events and signals |
| `command.c` | Finds the command and starts it |
| `calls.c` | The list of system calls and the filter |
| `signals.c` | Decides which signals to pass on to the command |
| `tracer.c` | Handles stops, processes, threads and signals |
| `follow.c` | Turns calls into events: files and programs |
| `net.c`, `sockets.c` | The same for the network; what can be found out about a socket |
| `stack.c` | What a program is started with, and how the library is added to that |
| `library.c` | Decides which programs get the library |
| `library/`, `reports.c` | The library itself; what it reports |
| `remote.c` | Reads memory and `/proc` of observed processes |
| `tasks.c`, `queue.c` | Known processes and threads; events on their way to Runtell |

## What is reported

- Paths are absolute, but otherwise as the program wrote them: `..` and symbolic links
  stay. The path of a program is the file that really runs: `/usr/bin/dash`, not
  `/bin/sh`. For a script it is the interpreter, and `argv` contains the script.
- A process that was forked is reported when it does something itself. Usually it starts
  another program right away, and only that one is reported.
- Opening a directory is `list`. Changing the rights, owner, times or attributes of a file
  is `write`, by its path or through a descriptor. So is a new link or a socket with a path.
- `existed` is looked up right before the call, unless its result tells it anyway. It is
  about the path itself: a link that leads nowhere is there. Left open if we may not look,
  or if the path leads each process to its own files, like `/dev/fd/3`.
- Two files that change places (`RENAME_EXCHANGE`) are a `write` of each: both are still
  there. A file without a name (`O_TMPFILE`) is a `probe` of its directory, and a `write`
  once it gets a name.
- `chdir` is reported only if it fails. A failed attempt to start a program is a `probe`.
- Writing to a file that is already open is not reported again. Mounting and the flags that
  `chattr` sets are not reported.
- A thread can be killed in the middle of a call. What the call has done is still reported.
- Runtell reads up to 6 MiB of arguments from `/proc/<pid>/cmdline`. If it cannot read the
  whole list, it leaves out `argv` and reports a `dropped` gap with `lost: ["arguments"]`
  for that program.

The network:

- The first datagram to an address counts as `connect`. It is reported once for each process,
  address and result.
- The outcome of a connection that takes a while is reported when the program asks for it with
  `getsockopt` or a second `connect`. If it never asks, but the connection is there when the
  thread or the process ends, it has worked. Runtell never asks for the error itself: the system
  tells it only once.
- The name of a socket without a file is `@name`. NULs at its end are left out, others are shown
  as `@`.
- Netlink, and other sockets that only talk to the system, are not reported.
- Sockets that `getaddrinfo` and the like use inside are part of the lookup. A lookup that the
  program leaves with `longjmp` is an `error`, and what comes after it is reported again.

Variables:

- The names come from the stack of the new program, before it runs. The tracer passes on nothing
  else, except for the values that `rt_env_value_is_harmless` allows.
- A lookup is reported once for each program, name and answer, and not more than about a
  thousand of them.

## The library

It must fit every program and not be noticed.

- **How it gets there.** When a program starts, the tracer adds an entry for `LD_PRELOAD` to its
  environment, after the libraries of the user if there are any. The library takes the entry
  away again before the program itself runs, so neither the program nor its children see it.
  `/proc/<pid>/environ` always shows what the program was started with.
- **Who does not get it.** Static programs and those of 32 bits; programs with special rights;
  those built with a shared AddressSanitizer, which insists on being the first library; those
  whose loader prints what it does, because `LD_DEBUG` or the like is set; and all that could
  fail to load it and then complain: another user who cannot read the file, a root directory
  without it, a file system without the right to run programs, a profile of AppArmor or SELinux,
  Landlock.
- **If its path cannot be used,** because there is white space, a colon or a dollar sign in it, or
  because its file system has no right to run programs, the session directory gets a copy. Programs
  of other users cannot read that one. At the end Runtell waits up to a second longer for programs
  that are about to load it. If a copy does not help, one gap says so, for the command.
- **If the file is missing,** Runtell is not installed completely. It says so and does not run the
  command.
- **What it needs.** No C library and no memory but its own. The same file works with glibc and
  musl. It finds the functions that it stands in front of when the program starts, in the list of
  libraries that the loader keeps for debuggers. Asking the loader could wait for ever in a child
  after `fork`, and sanitizers are in front of it.
- **It starts first.** glibc starts it before all other libraries, so that none of them can make a
  copy of the environment with our entry. If another library insists on being the first one, as
  the one for threads did before glibc 2.34, the entry is taken out of the copy.
- **Programs that restrict themselves** with seccomp could be ended for a call that they do not
  expect. The tracer sees the filter coming and tells the library to be quiet, and the library
  asks right before every report. A child has the memory of its parent after `vfork`: the parent
  may talk again when the child starts its program or ends.

## Processes that outlive the command

Runtell waits up to 0.2 seconds for them. Then it reports a `running` gap for each one
and returns. They keep running, with the tracer in the background.

## Gaps

| Reason | When |
| --- | --- |
| `trace` | `ptrace` or seccomp is not available; io_uring is used to open files; the program wanted to trace another one; it lets another program decide about its calls (seccomp user notification) |
| `arch` | A 32-bit program. Its files and its network are not seen, the programs it starts are |
| `protected` | A program with special rights, see below, or one whose memory may not be read |
| `inject` | No program can load our library, see above |
| `running` | The process outlived the command |
| `dropped` | Memory ran out; the argument list could not be read in full; a path is longer than the system can tell (4096 bytes); a program with its own root or mounts used a file that is not the same one for us; a thread was killed and we cannot know what became of its last call; or a file was changed whose name is no longer known |

## Limits

These are missing without a gap:

- Host names in programs without the library, see above, and in those that ask a name server
  themselves, as Go programs do. Their connection to the name server is reported. So are the
  sockets that a static program uses inside `getaddrinfo`.
- Lookups of variables in the same programs, in those with a `getenv` of their own, such as
  bash, and in those that go through all variables.
- The outcome of a connection if the program closes it without having asked. Before Linux 5.6 also
  if it never asks: the connection stays `pending`.
- The addresses of a host if a filter was installed while the program was looking it up.
- An address that is given to io_uring together with data.
- If Runtell itself was started under seccomp user notification, as some containers are, the
  calls that are decided there.

## What is different for the command

- **Special rights.** Linux does not give a traced program the rights of its file, so
  `sudo`, `su` or `ping` would fail. If the command itself is such a program, it runs
  without being observed. If it is started further down, it fails as it would under
  `strace`, and a gap says why. As root nothing changes.
- **Tracing.** A process can have only one tracer. `strace`, `gdb` and the leak check of
  AddressSanitizer get "Operation not permitted" when they try.
- **Visible traces.** `/proc/self/status` shows a tracer, a seccomp filter and, unless
  Runtell runs as root with all rights, `NoNewPrivs: 1`.
- **Datagrams.** Every `sendmsg`, and every `sendto` with an address, stops the program for a few
  microseconds. A program that sends a lot gets slower.
- **The library** is in `/proc/<pid>/maps`.
- **Filters for all threads.** If a thread installs a seccomp filter for all of them that ends the
  program for a `prctl`, and another one is within the few instructions between the question of
  our library and its report, the program ends.
- **Signals.** The same ones arrive. But one that the program ignores can interrupt a
  waiting `epoll_wait` or `poll` with `EINTR`, as under `strace`.
- If the tracer itself is killed, file access in the observed programs fails with
  `ENOSYS`.
- A child started with `clone3` and `CLONE_UNTRACED` is not observed, and its file
  access fails the same way. With `clone` the flag is taken away.

## One program for all distributions

An ordinary build needs the C library of the system it was built on, or a newer one. A static build
needs none. The library that is loaded into other programs never does, so the same files work on
Debian, Ubuntu, Fedora, AlmaLinux, Arch and Alpine. On Debian or Ubuntu it takes `musl-gcc`:

```sh
sudo apt install musl-tools
cmake -B build-static -DRUNTELL_STATIC=ON -DCMAKE_C_COMPILER=musl-gcc
cmake --build build-static
```

On Alpine the compiler of the system does it, without the last option. With `gcc` on other systems
the program becomes static as well, but musl is what we test. It is as fast as the ordinary build
and needs as much memory. One thing is different: if `HOME` is not set, a home directory is only
found in `/etc/passwd` and not in LDAP, for example.

## Signals to Runtell

Ctrl+C reaches the command and Runtell, which only takes note. The same goes for every
signal that is sent to the whole process group. A signal sent to Runtell alone is passed
on, except one that the command itself sends to its parent. Only `SIGKILL` and `SIGSTOP`
cannot be caught: after `SIGKILL` the command goes on, after `SIGSTOP` as well.

When the command is stopped, by Ctrl+Z for example, Runtell stops as well, so that the
shell notices. When either of them is continued, so is the other.
