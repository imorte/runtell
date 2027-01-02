# Releasing Runtell

The [Release workflow](../.github/workflows/release.yml) starts when a tag beginning
with `v` reaches GitHub. It creates a draft. The owner approves the tag in advance
and publishes the draft after the checks pass. Each package update needs separate
approval.

The examples use a POSIX shell in the repository root, Git, CMake, a C compiler and
the GitHub CLI signed in to an account with release access. Substitute the version
you intend to ship.

## 1. Prepare a pull request

1. Check the [1.x compatibility promise](../README.md#compatibility-in-1x). Review
   open release blockers and update the [limits](../README.md#limits) and install
   instructions for the systems you tested. For 1.0, point the README at the
   public release archives so users won't need a GitHub Actions artifact.
2. Edit the `project(runtell VERSION ...)` line in [CMakeLists.txt](../CMakeLists.txt).
   Use three numbers without a leading `v`, for example `1.0.0`.
3. Put the user-visible changes at the top of [CHANGELOG.md](../CHANGELOG.md).
   Replace `Unreleased` with the release date. The first level-two heading must
   look like `## 1.0.0 - 2027-02-01`. Keep older releases below it.
4. Run the same version check as the workflow, then the
   [build and tests](../CONTRIBUTING.md#build-and-test).

```sh
tag=v1.0.0
cmake -S . -B build-version -DBUILD_TESTING=OFF -DRUNTELL_RELEASE_TAG:STRING="$tag"
```

Use a separate build directory for the check. CMake remembers the tag in that
directory. A mismatch or an undated entry must stop the release.

## 2. Tag the tested commit

Merge the pull request. Wait for **CI** on the merge commit, including **Clean
systems**, and check the commit ID on GitHub. Fetch and inspect that exact commit.

```sh
git fetch origin main --tags
commit=$(git rev-parse origin/main)
git show --no-patch --oneline "$commit"
git tag --list "$tag"
```

Stop if the commit differs from the one that passed CI or the tag already exists.
Have the owner confirm both the tag and the commit. Push just that tag.

```sh
git tag -a "$tag" "$commit" -m "Runtell ${tag#v}" &&
    git push origin "refs/tags/$tag"
```

## 3. Check the draft

Open **Actions → Release** for the tag. The workflow checks the three versions,
runs CI and attests the archives and Linux packages. It creates the draft, downloads the assets
again, verifies their checksums and runs **Clean systems** on those downloads.
Both CI and **Clean systems** scan the Windows archive with Microsoft Defender.
A draft can appear while tests are still running. Wait for every job to pass.

In **Releases**, open the draft for the tag. Check the target commit, title and
generated notes. Use the changelog entry to explain the changes to users. Expect
`SHA256SUMS` and exactly these eight files, with the chosen version in each name.

- `runtell-1.0.0-linux-x64.tar.gz`
- `runtell-1.0.0-linux-arm64.tar.gz`
- `runtell-1.0.0-macos-arm64.tar.gz`
- `runtell-1.0.0-windows-x64.zip`
- `runtell_1.0.0-1_amd64.deb`
- `runtell_1.0.0-1_arm64.deb`
- `runtell-1.0.0-1.x86_64.rpm`
- `runtell-1.0.0-1.aarch64.rpm`

Download the draft into a fresh directory. On Linux, run the following check.
On macOS, use `shasum -a 256 -c SHA256SUMS` in place of `sha256sum --check --strict SHA256SUMS`.

```sh
(
    set -eu
    files=$(mktemp -d)
    gh release download "$tag" --repo imorte/runtell --dir "$files"
    cd "$files"
    sha256sum --check --strict SHA256SUMS
    for file in runtell-* runtell_*.deb; do
        gh attestation verify "$file" --repo imorte/runtell \
            --signer-workflow imorte/runtell/.github/workflows/release.yml \
            --source-ref "refs/tags/$tag" --source-digest "$commit"
    done
)
```

Check that all eight files pass both checks. The attestation must match the
release workflow, tag and tested commit. Stop on any discrepancy.

## 4. Publish and update packages

1. The owner opens the checked draft and selects **Publish release**. Verify that
   the public page offers the same nine files. Try the [install and first run](../README.md#install)
   from the public download. Check that `runtell --version` prints the expected version.
2. For each maintained package, update its version, public archive URL and checksum
   from the published release. Test a clean install, an upgrade and removal. Get
   the owner's approval for that package before publishing it.
3. For 1.0, save a small record from the published program with invented data.
   Check it for private information and add it to [the fixtures](../tests/fixtures/)
   with a read test to keep later versions compatible.
4. Start the next changelog entry as `## X.Y.Z - Unreleased` once the next version
   is known. Add new changes there.

## If something goes wrong

- **Before publication**, leave the draft unpublished. For a transient runner
  failure, retry the failed job on the same commit. If the draft already exists,
  check it before retrying a job that creates it. If files or code need changes,
  discard the bad draft, fix the problem in a pull request and use a fresh version
  and tag. Never move a pushed tag.
- **If Microsoft Defender objects** to the Windows archive, don't publish. The job
  prints the name of the detection. Report the file to Microsoft as a
  [false positive](https://www.microsoft.com/wdsi/filesubmission) with the owner's
  approval, and wait for the answer. Don't upload unpublished files to other
  scanners without asking the owner. Retry the job after Defender's next
  update, or change the code and use a fresh version and tag.
- **After publication**, pause package updates. Put a warning and the last working
  version in the release notes. Tell users how to reinstall it, or how to remove
  Runtell if there is no earlier release. For a security problem, coordinate the
  fix privately with the owner. Ship a new patch release through the same checks.
  Keep published files and checksums intact. Link the fixed release from the
  warning and update affected packages.
