# Runtell

Run a command and see which files it read, changed or couldn't find, which hosts it
contacted, which environment variables it looked up and which programs it started.
Compare a working run with a failing one, even across machines.

## Install

Sign in to GitHub and open the latest successful
[build of `main`](https://github.com/imorte/runtell/actions/workflows/ci.yml?query=branch%3Amain+event%3Apush).
Under **Artifacts**, download **release-files** and unzip it into an empty folder.
These test builds expire after seven days. If the download has expired, check
[Releases](https://github.com/imorte/runtell/releases) or [build from source](docs/build.md).

Open a terminal in the folder with the downloads. Choose one installation method.
The archives install Runtell for your user and set `PATH` for this terminal.
[Make the PATH change permanent](#keep-runtell-on-your-path) if you like.

**macOS 11 or later, Apple Silicon**

```sh
mkdir -p "$HOME/.local" &&
    tar -xzf runtell-*-macos-arm64.tar.gz -C "$HOME/.local" --strip-components=1 &&
    export PATH="$HOME/.local/bin:$PATH"
```

The Mac build isn't notarized. If macOS blocks the download,
[build from source](docs/build.md#macos).

**Linux 5.3 or later, x64 or arm64**

To install or upgrade for all users on Debian or Ubuntu, run

```sh
sudo apt install ./runtell_*_"$(dpkg --print-architecture)".deb
```

On Fedora or AlmaLinux, run

```sh
sudo dnf install ./runtell-*."$(uname -m)".rpm
```

For a single user on any distribution, unpack the archive. Use `linux-arm64`
in place of `linux-x64` if `uname -m` prints `aarch64`.

```sh
mkdir -p "$HOME/.local" &&
    tar -xzf runtell-*-linux-x64.tar.gz -C "$HOME/.local" --strip-components=1 &&
    export PATH="$HOME/.local/bin:$PATH"
```

**Windows x64, PowerShell**

The Windows build is unsigned. Each build is scanned with Microsoft Defender before
it's offered here. To check that your download is intact, compare it with `SHA256SUMS`.

```powershell
$sum = (Select-String -Path .\SHA256SUMS -Pattern 'windows-x64\.zip$').Line.Split(' ')[0]
if ((Get-FileHash .\runtell-*-windows-x64.zip).Hash -ne $sum) { throw 'The checksum does not match' }
```

The install command stops if the installation folder already exists.

```powershell
& {
    $ErrorActionPreference = 'Stop'
    if (Test-Path "$HOME\runtell") { throw "$HOME\runtell already exists" }
    Expand-Archive .\runtell-*-windows-x64.zip .\unpacked
    Move-Item .\unpacked\runtell-* "$HOME\runtell"
    $env:Path = "$HOME\runtell\bin;$env:Path"
}
```

## First run

In a new empty folder, write a file and watch a command read it.

**macOS and Linux**

```sh
echo hello > config.txt
runtell -o good.rec cat config.txt
```

**Windows PowerShell**

```powershell
Set-Content config.txt hello
runtell -o good.rec cmd /d /c type config.txt
```

Here's the output on macOS. The first line comes from `cat`. Runtell writes the
summary to stderr and returns the command's exit code.

```text
hello

runtell: cat config.txt
exit code 0 after 5 ms, 1 process
Changed
  nothing
Other files read
  ./config.txt
```

Put `runtell` before your own command for a summary. Add `-o` and a filename to
save a record. Use `runtell show good.rec` to read it again or `runtell show good.rec --all`
to see the files and programs grouped or hidden in the summary.
If you see **Incomplete recording**, check **Not recorded** for the reason.

## Comparing two runs

Rename the file and repeat the command. This time it should fail. The `.gz` suffix
compresses the second record.

**macOS and Linux**

```sh
mv config.txt config.bak
runtell -o bad.rec.gz cat config.txt
```

**Windows PowerShell**

```powershell
Rename-Item config.txt config.bak
runtell -o bad.rec.gz cmd /d /c type config.txt
```

Compare the two records on any system with `runtell diff good.rec bad.rec.gz`.
On the same Mac, the comparison points to the missing file.

```text
A  good.rec: cat config.txt  -> exit code 0 after 5 ms
B  bad.rec.gz: cat config.txt  -> exit code 1 after 4 ms
Files
  ./config.txt  read in A, not found in B
```

To explore the timeline, run the following command and open `report.html` in a browser.
Both comparisons return 1 because the records differ.

```sh
runtell diff good.rec bad.rec.gz --html report.html
```

The page works offline. Here are two runs of `npm test` where the failing run couldn't find `.env`.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/report-dark.png">
  <img alt="A report about two runs of npm test: node test.js has exit code 1 in ci, .env was not found there 63 ms before, and both runs are on one timeline" src="docs/report-light.png">
</picture>

[Reading the summary and timeline](docs/summary.md) explains the sections, hidden
noise and what a comparison can tell you.

## Records and secrets

**Check records and HTML reports before sharing them.** They can reveal hosts, addresses,
variable names, paths and command arguments. Runtell masks recognized passwords and
tokens with `***`, but it can miss secrets. It abbreviates the home, project and temporary
directories as `~`, `$PROJECT` and `$TMP`.

Saved records omit file contents and network traffic. They can include file sizes and
[short fingerprints](docs/format.md#contents). For sensitive files such as `.env` and
`.npmrc`, only the size is recorded. Four environment variables can appear with their
values — `NODE_ENV`, `CI`, `LANG` and `TZ`.
Runtell creates records and reports with access restricted to your user.

If you find a secret in the output or suspect another security problem,
[report it privately](SECURITY.md). For other problems,
[choose an issue form](https://github.com/imorte/runtell/issues/new/choose).

## Exit codes

Runtell returns the command's exit code, even when it can't save the record.
On Unix, a signal gives 128 plus its number. If the command never starts, 127 means
it wasn't found, 126 means it couldn't start and 125 means Runtell itself failed.

`runtell diff` returns 0 for no differences besides noise, 1 for differences and 125
if it can't compare the records. The same codes apply with `--html`.

## Compatibility in 1.x

Throughout 1.x, existing commands and options keep their meaning, as do the
[exit codes](#exit-codes). All 1.x versions read [record format 2](docs/format.md#compatibility).
Later versions can add fields and events. Older readers ignore unknown fields and
report how many events they skipped.

For scripts, use exit codes and saved records. The wording and layout of summaries
and `diff`, the HTML page and the rules for filtering noise can change. A change to
those rules can affect whether `diff` finds a difference.

## Limits

Runtell needs no administrator rights. It observes commands and places no restrictions on
what they can do. Only run commands you trust. It sees how a file was opened. It can't
tell which bytes the program read or wrote.

| System | What Runtell can miss |
| --- | --- |
| [macOS](src/observe/macos/README.md#limits) | Intel programs, apps that reject the observer library and many Apple tools, including `find`, `sed`, `curl`, Apple's `git` and some versions of `zsh`. Runtell can follow `sh`, `bash`, common file tools such as `cat` and `cp`, and the developer tools `make`, `python3` and `cc`. |
| [Linux](src/observe/linux/README.md#limits) | File and network activity of 32-bit programs. Static and Go programs can connect by address without a visible host name or look up variables unseen. Inside a traced script, `sudo` can fail as it does under `strace`. |
| [Windows](src/observe/windows/README.md#limits) | Programs launched by services, including “Run as administrator”, work done by existing build servers, and programs that block the observer library. Windows on ARM64 is unsupported. |

Linux needs `ptrace` and seccomp. This includes containers. On older kernels or when
tracing is disabled, the command still runs and Runtell reports “No system call tracing”.
Runtell reads up to 6 MiB of arguments per Linux process. If it can't read the whole
list, it omits the arguments for that process and reports **Incomplete recording**.

Tests cover macOS 15, 26 and 27 on Apple Silicon, Debian, Ubuntu and Windows Server 2025.
Only basic operations have been tested on Fedora, AlmaLinux, Arch Linux, Alpine and
Windows Server 2022. Windows 10, Windows 11 and WSL are untested. If you have Windows 10
or 11, [a 20-minute check](docs/windows.md) tells us how Runtell does there.

### Slowdown

Each pair shows the time without Runtell and then with it.

| Command | macOS | Linux | Windows |
| --- | ---: | ---: | ---: |
| `git status` | 13 → 22 ms | 2 → 11 ms | 27 → 45 ms |
| `python3 -c pass` | 20 → 33 ms | 13 → 22 ms | 24 → 41 ms |
| `npm run`, a script that starts `node` | 179 → 207 ms | 110 → 175 ms | 387 → 453 ms |
| Building 40 C files, one at a time | 4.6 → 5.5 s | 8.8 → 12.7 s | 4.8 → 5.0 s |
| Building 40 C files, four at a time | 1.7 → 2.2 s | 3.8 → 5.3 s | 3.5 → 3.7 s |

These are the fastest of up to 20 runs in December 2026 on a MacBook with an M1 Pro
and GitHub runners with Ubuntu x64 and Windows Server 2025. Saving a record added up
to 20 ms for short commands and 25–50 ms for `npm run` on macOS and Windows. On Linux
the extra cost of saving was small. Starting a program cost 10–20 ms on macOS and
Windows. On Linux, opening each file cost about 0.05 ms. A command that does little
except open thousands of files can take five to eight times as long.
See [the measurement script](tests/e2e/measure.py).

See [time, memory and temporary space](docs/large-records.md) for measurements
from a CPython build and runs with up to 10 million events.

## Keep Runtell on your PATH

For a macOS or Linux archive, add this line to `~/.zshrc` or `~/.bashrc` if needed.

```sh
export PATH="$HOME/.local/bin:$PATH"
```

On Windows, add `%USERPROFILE%\runtell\bin` to your user's `Path` in
**Environment Variables**. Open a new terminal.

## Remove Runtell

Stop any commands running under Runtell first. For a Linux package, use
`sudo apt remove runtell` or `sudo dnf remove runtell`.

For a macOS or Linux archive, remove only the installed files.

```sh
cd "$HOME/.local" && rm -r bin/runtell lib/runtell share/doc/runtell share/man/man1/runtell.1
```

On macOS, also remove the [cached copies of system tools](src/observe/macos/README.md)
in `$(getconf DARWIN_USER_CACHE_DIR)/runtell` if present. They take about 4 MB.

```sh
cache=$(getconf DARWIN_USER_CACHE_DIR) && [ -n "$cache" ] && rm -r "$cache/runtell"
```

On Windows, check that `$HOME\runtell` contains only the installation.
The PowerShell command deletes the entire folder.

```powershell
Remove-Item -Recurse "$HOME\runtell"
```

Remove any `PATH` entry you added just for Runtell. Keep `~/.local/bin` if other
tools use it. Downloads, saved records, HTML reports and the example files stay where
you put them.

## More

- [Changelog](CHANGELOG.md)
- [Build from source](docs/build.md)
- [Record format](docs/format.md)
- [Contributing](CONTRIBUTING.md)

MIT licensed.
