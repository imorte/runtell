# Changelog

## 1.0.0 - 2027-01-02

- Run a command under Runtell to see files it read, changed or couldn't find, network
  connections, environment variable lookups and child programs. The command keeps its
  output and exit code. The summary on stderr flags known gaps in the recording.
- Save a run with `-o` and inspect it later with `runtell show`. A filename ending in
  `.gz` gives you a compressed record.
- Compare two runs with `runtell diff`, even across machines. Look for missing settings,
  different programs or failed connections. Use `--all` to see what the summary hides.
- Add `--html` to `show` or `diff` for an offline timeline. Select a process to see
  its events leading up to a failure.
- Use the same commands on Apple Silicon Macs, Linux x64 and arm64, and Windows x64.
  See [platform limits](README.md#limits) and the [1.x compatibility promise](README.md#compatibility-in-1x).
- Install and upgrade on Linux x64 and arm64 with a local `.deb` or `.rpm` package.
- On Windows, install Runtell in any folder, including one whose name has letters
  outside ASCII.
