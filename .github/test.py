"""Runs ctest and fails if a test was skipped that is not expected to be.

usage: test.py <build directory> [options for ctest]

For ctest a skipped test is as good as a passed one, so a whole part could stay untested
without anybody noticing.
"""
import os
import platform
import re
import subprocess
import sys
import xml.etree.ElementTree as ElementTree

build = os.path.abspath(sys.argv[1])
report = os.path.join(build, "tests.xml")

system = platform.system()
arm = platform.machine().lower() in ("arm64", "aarch64")
root = hasattr(os, "geteuid") and os.geteuid() == 0
with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8") as cache:
    settings = cache.read()
sanitize = "RUNTELL_SANITIZE:BOOL=ON" in settings
static = "RUNTELL_STATIC:BOOL=ON" in settings

# Where it is expected, which tests, and why. Keep it short.
EXPECTED = [
    (system == "Linux" and not root,
     "linux-(own-root|own-view|other-user|unreadable|privileges|env-private|env-mounts)",
     "needs root, see ci.yml"),
    (system == "Linux" and arm, "linux-raw-32", "the processor has no 32-bit mode"),
    (system == "Linux" and sanitize, "linux-low-memory", "the sanitizer needs memory itself"),
    (system == "Linux" and static, "linux-env-sanitizer", "musl has no AddressSanitizer"),
    (system == "Linux" and static, "linux-raw-32", "musl-gcc cannot build 32-bit programs"),
    (system == "Linux", "linux-command-gdb", "gdb is not installed"),
    (system == "Darwin", "(observe|runtell).real.go-program", "go is not installed"),
]


def reason(name):
    for here, pattern, why in EXPECTED:
        if here and re.fullmatch(pattern, name):
            return why
    return None


if os.path.exists(report):
    os.remove(report)
code = subprocess.call(
    ["ctest", "--test-dir", build, "--output-junit", report, *sys.argv[2:]])

skipped, failed, passed = [], [], 0
for case in ElementTree.parse(report).getroot().iter("testcase"):
    if case.find("skipped") is not None:
        skipped.append(case.get("name"))
    elif case.get("status") == "run":
        passed += 1
    else:
        failed.append(case.get("name"))
    for line in re.findall("cannot be tested here: .*", case.findtext("system-out") or ""):
        print(f"{case.get('name')}: {line}")

print(f"\n{passed} passed, {len(skipped)} skipped, {len(failed)} failed")
for name in failed:
    print(f"  failed:  {name}")
unexpected = 0
for name in skipped:
    why = reason(name)
    unexpected += why is None
    print(f"  skipped: {name}: {why or 'NOT EXPECTED, see EXPECTED in .github/test.py'}")
if passed == 0:
    print("  no test has passed")
sys.exit(code or (1 if unexpected or failed or not passed else 0))
