# Example records

Hand-written records for working on the summary and the diff without an observer.

| File | What it shows |
| --- | --- |
| `ok.rec` | `npm test` that passes |
| `fail.rec` | The same command on another machine, where it fails |
| `gaps.rec` | A macOS run where parts could not be seen, plus awkward file names |
| `newer.rec` | A newer Runtell with the same format number: unknown events, fields and reasons |

A good diff of `ok.rec` and `fail.rec` reports:

- `DATABASE_URL` was set, now it is not
- `.env.local` is missing, `.env` was read instead
- `libssl.so.3` became `libssl.so.1.1`
- the connection went to `localhost` instead of `db.internal`, and failed
- the exit code is 1 instead of 0

It treats as noise the timing, the order in which `HOME` and `PATH` were read, the
date in the npm log name and the random part of the temporary file name.
