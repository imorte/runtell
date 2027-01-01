# Review since 0.4.0

First pass on `3628ec8..e9ad9a7` for HEAP-44. The reproductions below describe the
behaviour before the fixes. All example credentials are invented.

## Findings

| Severity | Reproduction | Effect before the fix |
| --- | --- | --- |
| High | Compare an empty run with a foreign record that ran `/work/https:/user:S3CRETS3CRETS3CRETS3CRET` only in B. Check the Processes section in text and HTML. | Shortening the path first lost the context needed to mask the password. Both outputs included it. |
| Medium | Run the CI checksum step in Bash with only the three Unix archives. Then check the resulting manifest. | Both commands succeeded. The pipeline returned the status of `tee`, so the missing Windows archive went unnoticed at this stage. |
| Medium | Append byte `0x1f` to a complete gzip record, as if the next member stopped after one byte. Run `runtell show`. | The reader discarded the usable first member. It should report a truncated record, as it does with two bytes. |
| Medium | Use a gzip header with FHCRC and change one byte in its comment. Leave both checksums alone. | The reader accepted the damaged header. |
| Medium | Pad a valid second line with spaces to 64 MiB plus one byte. Read the same record from memory and a file. | Only the file reader enforced the format limit. |
| Low | Write a content entry with a 512 KiB path and fail the allocation that grows the text buffer. | The write returned success and only close reported the allocation failure. The CLI already checked close. |
| Low | Write an end event with code `INT64_MIN` and read it back. | The reader refused a valid signed integer written by the writer. |
| Low | Add `"env":[],"same_env":1` to a process. | The reader skipped the boolean type check when the list was present. |

## Checks

Run the `record` and `leaks` tests in both builds described in [CONTRIBUTING](../CONTRIBUTING.md).
The sanitizer build splits compressed input into three-byte pieces. The writer test sets the
same failure flag as a failed allocation. The leak test covers cleaned and foreign records,
including processes that appear in only one run.

To repeat the archive check, run the **Write the checksums** block from
[ci.yml](../.github/workflows/ci.yml) with `bash -eo pipefail` in a temporary directory.
Use empty files named `runtell-1.0.0-` followed by each of `linux-x64.tar.gz`,
`linux-arm64.tar.gz`, `macos-arm64.tar.gz` and `windows-x64.zip`. Only the full set should pass.
Try removing the zip, adding a fifth file called `runtell-other`, and replacing the zip
with that file or with a second Linux x64 archive. Each should fail.

The macOS arm64 archive was packed twice from the same installation. It was byte-identical.
The five files had the expected modes. The unpacked program recorded a successful file read
and a missing file and compared the plain and compressed records in text and HTML.

## Remaining checks

Exercise a stalled macOS trial and cache cleanup after a day in isolation. Finish reviewing
the report changes and the platform-specific observer changes. Check Linux and Windows
packages on their target systems and the full workflow on GitHub Actions.
