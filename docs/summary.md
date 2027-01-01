# Reading a Runtell report

The [first run](../README.md#first-run) shows how to save a record. Use
`runtell show good.rec` to read it again. The command itself won't run again.
For a command named `show` or `diff`, or one whose name starts with a dash,
put `--` between Runtell's options and the command.

## What the summary leaves out

Runtell groups files by directory. It counts system files, caches and common
variable lookups at the bottom of the summary. Use `runtell show good.rec --all`
to see the individual entries and the names of the variables the command started with.

**Incomplete recording** means Runtell knows it missed something.
**Not recorded** lists the reasons. Some activity can go unnoticed without a
warning. See [limits by system](../README.md#limits).

## Files

- **wrote** means the file was new or Runtell couldn't tell whether it existed.
- **changed** means the file existed. A change to permissions alone can count.
- **Opened for writing** includes files opened for both reading and writing,
  as databases often do. Opening a file doesn't prove that its contents changed.
- **Not found** includes ordinary searches. A program can try several directories
  before finding the file it needs.

## Network

For each host and port, the summary shows the best result across all attempts.
A second line can show that a connection worked at first and was later refused,
or that a program tried to use a port another program already held.
A name appears when Runtell sees the lookup. Otherwise you may see only an address.
Runtell doesn't record the data sent or received.

## Environment variables

The summary shows variables that a program requested by name. It also shows
`NODE_ENV`, `CI` and `TZ` when set. A program can read the entire environment
at once. In that case Runtell can't tell which variables it used.
Common lookups such as `HOME` are usually counted as noise.
See [records and secrets](../README.md#records-and-secrets) before sharing.

## Differences between runs

In `runtell diff good.rec bad.rec.gz`, A is the first record and B is the second.
Look first at settings, variables, programs and libraries. A missing file or a
different program can explain many later differences.

Runtell accounts for generated names such as temporary paths, ports and process
numbers. Add `--all` to see entries it counted as noise. Across operating systems,
it skips comparisons of system programs, libraries and files.

**No differences** can still mean that something changed. For example, a new value
of the same length in `.env` leaves its recorded size unchanged. Runtell can also
miss changes to the code of a package whose version stayed the same.

## Timeline

Use `runtell show good.rec --html single.html` for one run or
`runtell diff good.rec bad.rec.gz --html report.html` for two. Open the file in
a browser. Everything the page needs is in the file.

When a run fails, start with the failed process. The page shows its first difference
and how long before the failure it happened. The timing is a clue. Check the events
before deciding what caused the failure.

Each row represents a process. Repeated commands such as compiler invocations can
share a row. A thick bar shows when the process itself ran. A thin bar shows time
spent in a child process. Click a row to see its events in order. Drag across the
timeline to zoom in and press Escape to zoom back out.
