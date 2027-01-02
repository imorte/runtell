# Reporting a security issue

Sign in to GitHub, open
[Runtell's security advisories](https://github.com/imorte/runtell/security/advisories)
and choose **Report a vulnerability**. Keep details of the vulnerability out of
public issues, comments and pull requests.

## What to report privately

- A password or token appears in a summary, saved record, comparison or HTML report.
- Reading a record or opening a report runs unexpected code or corrupts memory.
- Runtell exposes another user's files or lets someone change them without permission.

Include the output of `runtell --version`, your operating system and CPU architecture,
the steps to reproduce the problem and its impact. Use invented credentials and
paths. A small example is enough. Never send live secrets, even in a private report.

Runtell runs the command you give it with your permissions. Only run commands you
trust. For an ordinary bug, [open an issue](https://github.com/imorte/runtell/issues/new/choose)
after [checking the example for private data](README.md#records-and-secrets).

## Supported versions

Until the first stable release, security fixes go to `main`. After that, fixes target
the latest stable release. Older releases and individual CI builds do not receive
separate patches. Please report suspected vulnerabilities even if you found them
in an older build.
