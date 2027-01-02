# Watching a command on Windows

Works on x64 for 64-bit and 32-bit programs. It is tested on Windows Server 2025; Windows
10 and 11 should work too but have not been tried. On ARM64 the command runs as usual, and
one gap says that nothing was seen.

## How it works

The command is created suspended. Before it runs, Runtell adds a library of its own to the
list of libraries that the program needs, so Windows loads it first. The library hooks the
functions of `ntdll.dll` that open files and create processes, with the help of
[Detours](https://github.com/microsoft/Detours), and does the same to every process that
the program starts. If the program uses the network, the functions of `ws2_32.dll` are hooked,
too; Runtell does not load that library itself.

```
runtell ──── the command        with runtell64.dll
   │              └─── a child  with runtell64.dll or runtell32.dll
   └─ session directory ─┘      every process writes its events there
```

Each process writes to files of its own that are mapped into memory, called segments.
Runtell reads them when the command has ended. A segment is 1 MiB as long as the process
runs, then the unused part is given back.

All processes are in a job object. Through it Windows tells Runtell how each one ended,
even if it crashed or was killed.

A new process is suspended until the library is in it. If the program that started it ends
in that moment, Runtell does the rest and lets the process go. One that its program wanted to
be suspended stays so.

| File | What it does |
| --- | --- |
| `observer.c` | Runtell's side: starts the command, waits, puts the events together |
| `command.c` | Finds the command and passes on its command line |
| `shared/child.c`, `shared/environment.c` | What happens to every new process before it runs; its variables |
| `shared/log.c` | Writing to segments |
| `shared/nt.c`, `shared/text.c` | Functions of `ntdll.dll`; UTF-8 and command lines |
| `library/main.c` | Start of the library inside a program |
| `library/files.c`, `library/paths.c` | Hooks for files; from the names Windows uses to paths |
| `library/processes.c` | Hooks for the start and end of processes |
| `library/network.c`, `library/addresses.c` | Hooks for connections, open ports and datagrams |
| `library/lookups.c` | Hooks for looking up host names |
| `library/variables.c` | Hooks for looking up environment variables |
| `library/cygwin.c` | How programs of Cygwin and Git Bash give each other their variables |
| `library/seen.c` | Remembers what was reported already |
| `library/services.c` | Notices programs that are started by somebody else |
| `library/modules.c` | Reports libraries, and hooks those that are loaded later |
| `library/inject.c`, `library/import32.c` | Get the library into a new process |

## The command line

Every program on Windows gets its command line as one text and splits it itself. So the
command gets exactly what was typed after `runtell` and its options.

A batch file gets the same text, as long as it holds nothing but arguments for `cmd.exe`,
which reads it first. An argument in which `cmd.exe` would see the end of the command, for
example one with `&` outside of quotes, is put in quotes. `%NAME%` stays as it is. `%0` is the
full path of the batch file.

## What is reported

- Paths are absolute, but otherwise as the program wrote them: links and short names like
  `PROGRA~1` stay.
- Pipes, consoles and devices such as `NUL` are not files and are not reported.
- `CopyFile` is a `read` of one file and a `write` of the other.
- New permissions, another owner, other attributes and another short name are a `write`.
- A directory counts as listed when a program opens it to read it. Only `FindFirstFile` is
  different: it opens the directory even to look for a single file, so it counts when the first
  entries are read.
- A batch file is run by `cmd.exe`, so that is the program that is reported, with the batch file
  as `script`. With `cmd /c x.bat` or `call x.bat` nobody asks Windows to run a batch file, so there
  it is only a file that is read.

### The network

- The outcome of a connection that takes a while is known when the program learns it: from
  `getsockopt`, a second `connect`, `WSAEnumNetworkEvents`, or the result of an overlapped call. If
  it only uses the connection and closes it, Runtell looks then whether it was connected.
- `WSAConnectByName` is a single `connect` with the name in `host`.
- Windows has the same error for a unix socket that is missing and for one where nobody listens. So
  Runtell looks whether the file is there.

### Environment variables

- All names are in upper case, because Windows does not care.
- The variables at the start are read from the new process before it runs. Of the values only the
  few that are allowed are kept. Programs of Cygwin and Git Bash give each other their variables in
  a way of their own; Runtell knows it.
- Lookups are seen in `GetEnvironmentVariable`, `ExpandEnvironmentStrings`, and `getenv` and its
  relatives in `ucrtbase.dll` and `msvcrt.dll`. A process is reported once for each name and answer.

## Processes that outlive the command

Runtell waits up to 0.2 seconds for them. Then it reports a `running` gap for each one and
returns. They keep running with the library in them, but it takes no more disk space and
does not follow new processes once Runtell has gone.

The same happens if Runtell is killed. The session directory then stays behind and can be
deleted at once. Older versions of Windows may refuse that until the command has ended.
Until the next run deletes it, the files in it hold the arguments of all programs as they
were, with any secrets in them; only the user can read them.

## Gaps

| Reason | When |
| --- | --- |
| `protected` | The program lets in only libraries signed by Microsoft, as parts of browsers do; it may not read our library, or cannot find it, see [below](#where-the-library-is); it refuses libraries from other computers or with a low integrity level, and ours is one; or Windows does not let us into it |
| `protected`, only children lost | The program asked somebody else to start something, see below |
| `protected`, only variables lost | The variables of a new process could not be read, or it is a program of a Cygwin version that we do not know |
| `arch` | There is no library for this processor |
| `inject` | The library did not start for another reason, or could not hook everything |
| `running` | The process outlived the command |
| `dropped` | The disk or memory was full, a segment could not be read, or the command has deleted Runtell's files, for example all of `%TEMP%` |

A program that is started by a service is not a child of the one that asked for it, and
Runtell cannot follow it. It notices these requests and reports a gap for the program that
made them:

- `ShellExecute` when it did not create a process itself: "Run as administrator", apps such
  as Settings, documents that open in a program that is running already;
- starting a service, for example with `sc start`;
- calling a method of WMI, for example `Win32_Process.Create`;
- loading `taskschd.dll`, as `schtasks` and most programs that use the Task Scheduler do;
- starting `wsl.exe` or the `bash.exe` of WSL, or loading `wslapi.dll`.

The last two are reported even if the program only asks for information.

## Limits

These are not seen, and **no gap says so**:

- Programs started by a server that the command only talks to: other COM servers, such as
  Explorer or Office when a script controls them; a Docker daemon; build servers like those
  of MSBuild or Gradle if they were running before.
- What a program does with system calls of its own instead of the functions of `ntdll.dll`.
- Changes through a handle that is open already or came from another process.
- What a service does to files for the program. `cipher /e` is one: the file it encrypts is
  shown as checked only.
- What happens before the library starts: the program file and the libraries it needs are
  reported as loaded, but not in which places Windows looked for them.
- Lookups with a `getenv` that is a part of the program itself or belongs to another runtime, such
  as those of Cygwin and Git Bash.
- The network without `ws2_32.dll`: shared folders, named pipes, `ping`, servers that use
  `http.sys` such as IIS and `HttpListener`, and names that a program asks `dnsapi.dll` for. Also
  Registered I/O.
- A nested Runtell has not been tried.
- A 32-bit Runtell cannot look into 64-bit programs. If the parent of one ends just when it
  creates it, the new process stays suspended.

This leads to a gap that could be avoided:

- The other architecture (32-bit programs for a 64-bit Runtell) needs a build with Visual
  Studio.

## Where the library is

Windows takes the path of our library from a table in the program that has room only for
ASCII. Runtell can be in a folder with other letters, such as `C:\Users\Jörg\runtell`:

- Then the short name of the folder is used, like `C:\Users\JRG~1\runtell`.
- Many disks give folders no short names. There Runtell makes a name for the folder of the
  library: `runtell-` and 16 digits that follow from its path. It is a link among the names
  of devices, as `subst` makes one for a drive letter, and the path of the library becomes
  `\\.\runtell-…\runtell64.dll`. Nothing is written to a disk. Runtell does not remove the
  link, because a program that is about to start may need it; it is gone when the user logs
  off. Only programs of the same logon session know it. A program that the command starts
  for another user gets a `protected` gap instead of the library.
- A program that cannot load a library does not start. So before Runtell relies on the link,
  it starts itself once with the library loaded through it, which takes some milliseconds
  in every run. If that fails, or the link cannot be made, Runtell does not start the
  command. It says that its folder has letters outside ASCII and no short name, and that
  Runtell has to move to a folder with plain Latin letters.

A folder in ASCII or with a short name never gets a link. With `\\?\` in place of `\\.\` the
library can be opened and even loaded with `LoadLibrary`, but a program that has this path
in its table ends with the status `0xC000000D` before it runs.

## What is different for the command

- The library is in the list of modules of every process, and the first bytes of the hooked
  functions are changed. Programs that check themselves may object.
- The command is in a job object. It has no limits, and a process may leave it, but Windows
  tells a program that it is in one.
- Processes start more slowly, by about 15 to 20 ms each.
- A batch file is started without the AutoRun commands of the user.
- While it runs, a process takes at least 1 MiB in the temporary directory.

Ctrl+C and Ctrl+Break reach the command, and Runtell stays to report.
