# Watching somebody new use Runtell

Two goals of Runtell can only be checked with a person who has never seen it.

- They open a report about a failed run and find the cause alone.
- They install Runtell with the README and get a first summary of their own command.

This folder has what the watcher needs: three reports with a known cause, what to say,
and what to write down. Ask at least two developers. Each session takes about 40 minutes.

## Before the session

Make the three reports. You need Docker, access to the npm registry and the Linux
archive of the build you want to test. Use `linux-arm64` on a Mac with Apple Silicon
and `linux-x64` on an Intel machine.

```sh
sh tests/study/record.sh runtell-*-linux-arm64.tar.gz study
```

The script records two real runs of each project in `projects/`, one that works and
one that fails, and compares them. It stops if a run ends differently than expected.
`study/report-1.html`, `report-2.html` and `report-3.html` are for the participant.
`study/answers/` has the same comparisons as text and the records. Keep it to yourself.

Open the three pages once and compare them with [the answers](#answers). Make the
reports again after every change to the page, so that the next person sees the new one.

Ask the participant to bring a computer with a project of their own that has a command
they run often, such as its tests. Tell them nothing else about Runtell.

## Part 1: three reports

Send the three pages, or open them on your computer and let the participant use it.
Share the screen if you are not in the same room. Say this and nothing more:

> Each page compares two runs of the same command in a small project. The first run
> worked, the second failed. Tell me why the second run failed. Think aloud. I won't
> answer questions until we're done with all three.

Go through the pages in order, with at most five minutes for each. Start the clock
when the page is open. Stop it when the participant names a cause and says that they
are sure enough to act on it. Don't say whether the cause is right before part 2 is over.

Don't help and don't explain the page. If they ask, say "What would you try?".
After five minutes, say "Let's go to the next one".

Write down for each page:

- the time until the cause, or "not found";
- the cause in their words;
- what they read and clicked first, and where they stopped or went back;
- every word on the page that they asked about or read wrongly;
- everything they looked for and didn't find.

## Part 2: their own project

Give them the address of the repository and say:

> Install Runtell on your computer and run it with a command of your project.
> Use only what you find there.

Write down:

- the system and how they installed it, without the name of the computer or its user;
- every step where they stopped, went back or got an error, and the text of the error;
- whether they got a summary, and how long it took from opening the repository;
- what they said about the summary: what surprised them and what they missed;
- whether the summary said **Incomplete recording**, and the reasons under **Not recorded**.

Their records and reports stay on their computer. They can contain paths, host names
and names of variables. Don't ask for them and don't copy text from them into the notes.

Then tell them the three causes and ask what would have made each page easier.

## The notes

Put the notes into the issue, one block for each person. Call them P1, P2 and so on.
Leave out names, employers, project names, paths and host names.

```text
P1, 2027-01-15, Runtell 0.4.0, Firefox on Linux, knows Node and Python
Report 1: 1:40, "the registry was down". First read the headline, then row 1.
  Asked what "Before exit" means.
Report 2: not found. Opened the timeline, searched for "error".
  Looked for the output of the test.
Report 3: 0:50, ".env is missing".
Install: Ubuntu 24.04, the .deb. 4 minutes to the first summary.
  Stopped at "Sign in to GitHub". Expected a download link.
Summary: complete. Asked why so many files are "Not found".
```

## When it is enough

- Both people find the cause in at least two of the three reports within five minutes.
  If not, change the page, make the reports again and ask somebody new.
- Every problem that both had is fixed before 1.0. A problem of one person gets an
  issue if you can repeat it.

People who have seen the pages or this folder can't take part again.

## Answers

Not for participants. A cause counts if it names the thing that differs. They need
not know why it differs.

| Report | Command | Cause | What the page shows |
| --- | --- | --- | --- |
| 1 | `./deploy.sh staging` | The server can't be reached. Nothing listens at `registry.internal:5000` in the second run. | Network: `registry.internal:5000` connected in A, refused in B |
| 2 | `npm test` | A different version of a library. `uuid` is 3.4.0 in the first run and 9.0.1 in the second, which has no `uuid/v4`. | File: `./node_modules/uuid/package.json` content differs, 1.1 kB in A, 4.5 kB in B |
| 3 | `make test` | `.env` is missing in the second run. | Config: `./.env` read in A, not found in B |

For report 2, "the uuid package is not the same" is enough. The page can't show
version numbers. Note whether the participant concluded that the version changed.
