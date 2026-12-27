"""Makes the archive of a release from installed files.

usage: pack.py <directory with installed files> <system, as in linux-x64> <output directory>

Fails if a file is missing or there is one too many. The same files always give the same archive:
neither the time nor the user who makes it matters.
"""
import gzip
import io
import os
import subprocess
import sys
import tarfile
import time
import zipfile

installed, system, output = sys.argv[1:]
kind = system.split("-")[0]

expected = {"share/man/man1/runtell.1",
            "share/doc/runtell/LICENSE", "share/doc/runtell/LICENSE.miniz"}
expected |= {
    "linux": {"bin/runtell", "lib/runtell/runtell-observe.so", "share/doc/runtell/LICENSE.musl"},
    "macos": {"bin/runtell", "lib/runtell/runtell-observe.dylib"},
    "windows": {"bin/runtell.exe", "lib/runtell/runtell32.dll", "lib/runtell/runtell64.dll",
                "share/doc/runtell/LICENSE.detours"},
}[kind]
found = {os.path.relpath(os.path.join(directory, name), installed).replace(os.sep, "/")
         for directory, _, names in os.walk(installed) for name in names}
if found != expected:
    sys.exit(f"missing: {sorted(expected - found)}, not expected: {sorted(found - expected)}")

said = subprocess.check_output([os.path.join(installed, "bin", "runtell"), "--version"], text=True)
name = f"runtell-{said.split()[1]}-{system}"
when = int(subprocess.check_output(["git", "log", "-1", "--format=%ct"], text=True))


def contents():
    """Yields the name in the archive, the rights and the bytes of each file."""
    for path in sorted(expected):
        with open(os.path.join(installed, path), "rb") as file:
            data = file.read()
        print(f"{len(data):9} {name}/{path}")
        yield f"{name}/{path}", 0o755 if path.startswith("bin/") else 0o644, data


os.makedirs(output, exist_ok=True)
if kind == "windows":
    archive = os.path.join(output, name + ".zip")
    with zipfile.ZipFile(archive, "w") as out:
        for path, rights, data in contents():
            entry = zipfile.ZipInfo(path, time.gmtime(when)[:6])
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.external_attr = (0o100000 | rights) << 16
            out.writestr(entry, data)
else:
    archive = os.path.join(output, name + ".tar.gz")
    with open(archive, "wb") as file, \
            gzip.GzipFile("", "wb", 9, file, when) as packed, \
            tarfile.open(fileobj=packed, mode="w", format=tarfile.USTAR_FORMAT) as out:
        for path, rights, data in contents():
            entry = tarfile.TarInfo(path)
            entry.size, entry.mode, entry.mtime = len(data), rights, when
            out.addfile(entry, io.BytesIO(data))
print(f"{os.path.getsize(archive):9} {archive}")
