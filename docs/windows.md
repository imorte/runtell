# Runtell on ordinary Windows computers

The automated tests run on Windows Server, on the machines of GitHub. A home computer
differs: Microsoft Defender has all its protections on, folders are in OneDrive, Windows
speaks another language, and user names have spaces or letters such as `ü` and `и`.

This page has the list that has to be gone through on such a computer, and what came
out so far. If you have Windows 10 or Windows 11 on x64, it takes about 20 minutes, and
you need no development tools.

## Go through the list

1. Download `runtell-*-windows-x64.zip` with Edge, as the [README](../README.md#install)
   says. Write down every warning of the browser or of Windows, and what you had to
   select to keep the file.
2. Save [windows-home.ps1](../tests/release/windows-home.ps1) into the same folder.
3. Open PowerShell in that folder and run the script.

   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\windows-home.ps1 .\runtell-*-windows-x64.zip
   ```

   It takes a few minutes and prints a report. Keep the text.
4. On Windows 11, run it once more in the old console. Press Win+R and enter
   `conhost powershell`. On Windows 10, run it once more in Windows Terminal if you
   have it.
5. Install Runtell as the README says and do its [first run](../README.md#first-run).
   Then try these by hand.
   - Run `runtell ping -n 30 127.0.0.1` and press Ctrl+C after a few seconds. `ping`
     must stop at once, and Runtell must still print its summary.
   - Run the comparison of the README with `--html report.html` and open the page.
   - Run a command of a project of your own.
6. [Remove Runtell](../README.md#remove-runtell) as the README says.

Then [open an issue](https://github.com/imorte/runtell/issues/new/choose) with the
reports of steps 3 and 4, the warnings of step 1, and everything that went wrong or
that you didn't understand in steps 5 and 6. Read the text before you send it.

### What the script does

It unpacks the archive into new folders in your folder for temporary files and uses
Runtell there the way the README describes. If the computer has a OneDrive folder, it
also makes one project in it. The names of the folders are those of invented users:
one plain, one with a space, one with `ö` and `ü`, and one in Cyrillic letters. At the
end it removes all of them. It changes no settings and needs no administrator.

| Check | What it runs |
| --- | --- |
| Unpack the archive and add it to `PATH` | `runtell --version` |
| The first run of the README | `runtell -o good.rec cmd /d /c type config.txt` |
| `diff` finds the missing file | the same without the file, then `runtell diff` |
| `--html` makes a whole page | `runtell diff good.rec bad.rec.gz --html report.html` |
| A batch file | `runtell .\task.cmd one "two words"` |
| PowerShell | `runtell powershell -NoProfile -Command "…"` |
| A 32-bit program | `runtell C:\Windows\SysWOW64\cmd.exe /d /c "…"` |
| A file name with letters of other languages | `runtell cmd /d /c copy config.txt "café да.txt"` |
| Exit codes | a command that returns 3, and one that doesn't exist |
| `git status`, `python`, `npm install` | only if they are installed |
| Remove it, and nothing is left | deletes the folders and looks for files of Runtell |

The report names the version and build of Windows, its language and code pages, the
console, whether the real-time protection of Defender and Smart App Control are on,
and whether Windows marked the archive as downloaded from the internet. It leaves out
the names of the computer and the user and all paths.

### Build from source

Once for each version of Windows, on a computer that has no development tools:
follow [the build instructions](build.md#windows) from the first line. Write down
where you had to guess, and how long the installation of Visual Studio took.

## Results

| Windows | Build | Runtell | Date | Result |
| --- | --- | --- | --- | --- |
| Windows 10 | | | | not tried yet |
| Windows 11 | | | | not tried yet |
| Windows Server 2025 | 10.0.26100.34034 | 0.4.0 | 2027-01-02 | The script passed all 52 checks on a runner of GitHub. Real-time protection was off, and there was no OneDrive. |
| Windows Server 2022 | 10.0.20348.6019 | 0.4.0 | 2027-01-02 | The same. |
| Windows 11 Pro with parts removed, in Russian | 10.0.26200.9974 | 0.4.0 | 2027-01-02 | 34 of 52 checks passed. Nothing was recorded where the folder of Runtell had letters outside ASCII, as on a disk that gives folders no short names. Since then Runtell names such a folder itself. Defender was not there, and the archive did not come through a browser. |

The runners repeat the script with every build, and once more after they have told
their disks to give new folders no short names. The rows for Windows 10 and 11 need a
person.
