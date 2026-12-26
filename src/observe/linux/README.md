# Watching a command on Linux

Works on x86_64 and arm64 with Linux 5.3 or newer. Older systems, and systems that do
not allow `ptrace`, run the command as usual and report one gap for everything.

## How it works

Before the command starts, it installs a seccomp filter. The filter stops the program
at the system calls listed in `calls.c` and lets all others run at full speed. At each
stop a tracer, attached with `ptrace`, reads the arguments and the result and reports
an event. Static programs and direct system calls are seen like all others.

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
| `follow.c` | Turns calls into events |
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
- `argv` is cut after 1 MiB.

## Processes that outlive the command

Runtell waits up to 0.2 seconds for them. Then it reports a `running` gap for each one
and returns. They keep running, with the tracer in the background.

## Gaps

| Reason | When |
| --- | --- |
| `trace` | `ptrace` or seccomp is not available; io_uring is used to open files; the program wanted to trace another one; it lets another program decide about its calls (seccomp user notification) |
| `arch` | A 32-bit program. Its files are not seen, the programs it starts are |
| `protected` | A program with special rights, see below, or one whose memory may not be read |
| `running` | The process outlived the command |
| `dropped` | Memory ran out; a path is longer than the system can tell (4096 bytes); a program with its own root or mounts used a file that is not the same one for us; a thread was killed and we cannot know what became of its last call; or a file was changed whose name is no longer known |

If Runtell itself was started under seccomp user notification, as some containers are, the
calls that are decided there are missing without a gap.

## What is different for the command

- **Special rights.** Linux does not give a traced program the rights of its file, so
  `sudo`, `su` or `ping` would fail. If the command itself is such a program, it runs
  without being observed. If it is started further down, it fails as it would under
  `strace`, and a gap says why. As root nothing changes.
- **Tracing.** A process can have only one tracer. `strace`, `gdb` and the leak check of
  AddressSanitizer get "Operation not permitted" when they try.
- **Visible traces.** `/proc/self/status` shows a tracer, a seccomp filter and, unless
  Runtell runs as root with all rights, `NoNewPrivs: 1`.
- **Signals.** The same ones arrive. But one that the program ignores can interrupt a
  waiting `epoll_wait` or `poll` with `EINTR`, as under `strace`.
- If the tracer itself is killed, file access in the observed programs fails with
  `ENOSYS`.
- A child started with `clone3` and `CLONE_UNTRACED` is not observed, and its file
  access fails the same way. With `clone` the flag is taken away.

## Signals to Runtell

Ctrl+C reaches the command and Runtell, which only takes note. The same goes for every
signal that is sent to the whole process group. A signal sent to Runtell alone is passed
on, except one that the command itself sends to its parent. Only `SIGKILL` and `SIGSTOP`
cannot be caught: after `SIGKILL` the command goes on, after `SIGSTOP` as well.

When the command is stopped, by Ctrl+Z for example, Runtell stops as well, so that the
shell notices. When either of them is continued, so is the other.
