#!/bin/sh
# usage: packages.sh <Linux archive beside its .deb and .rpm> [directory with 0.0.0 packages]
set -eu
directory=$(cd "$(dirname "$1")" && pwd)
name=$(basename "$1" .tar.gz)
version=${name#runtell-}
version=${version%-linux-*}
case $name in
    *-linux-x64) deb=amd64 rpm=x86_64 ;;
    *-linux-arm64) deb=arm64 rpm=aarch64 ;;
    *) echo "Unknown Linux archive $name" >&2; exit 1 ;;
esac
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar -xzf "$1" -C "$work" "$name/bin/runtell" "$name/lib/runtell/runtell-observe.so"
sums=$(cd "$work/$name" && shasum -a 256 bin/runtell lib/runtell/runtell-observe.so)

if [ "$#" -eq 2 ]; then
    previous=$(cd "$2" && pwd)
    set -- --volume "$previous:/previous:ro"
else
    set --
fi

for image in debian:latest ubuntu:latest fedora:latest almalinux:latest; do
    echo "Testing $name on $image"
    docker run --rm -i --platform "linux/$deb" --volume "$directory:/files:ro" "$@" \
        "$image" sh -seu -- "$version" "$deb" "$rpm" "$sums" <<'CONTAINER'
version=$1 deb=$2 rpm=$3 sums=$4
cd /tmp || exit 1
doc=/usr/share/doc/runtell
if command -v dpkg >/dev/null; then
    export DEBIAN_FRONTEND=noninteractive
    package() { echo "$1/runtell_$2-1_$deb.deb"; }
    installed() { dpkg-query -W -f='${Version}' runtell; }
    install_file() { apt install -y "$1" >install.log || { cat install.log; exit 1; }; }
    remove() { apt remove -y runtell >remove.log; }

    file=$(package /files "$version")
    deps=$(dpkg-deb -f "$file" Depends Pre-Depends)
    test -z "$deps"
    dpkg-deb -e "$file" control
    for script in preinst postinst prerm postrm triggers; do
        test ! -e "control/$script"
    done
else
    package() { echo "$1/runtell-$2-1.$rpm.rpm"; }
    installed() { rpm -q --qf '%{VERSION}-%{RELEASE}' runtell; }
    # With all repositories disabled, dnf can only use the local file.
    install_file() { dnf -y --disablerepo='*' install "$1" >install.log || { cat install.log; exit 1; }; }
    remove() { dnf -y --disablerepo='*' remove runtell >remove.log; }

    file=$(package /files "$version")
    for query in --scripts --triggers --filetriggers; do
        scripts=$(rpm -qp "$query" "$file")
        test -z "$scripts"
    done
    rpm -qp --requires "$file" >requires
    if grep -v '^rpmlib(' requires; then exit 1; fi
fi

if [ -d /previous ]; then
    install_file "$(package /previous 0.0.0)"
    test "$(installed)" = 0.0.0-1
    # Both packages came from one build. Mark the old files so the checksums
    # below also prove that the upgrade replaced them.
    for path in /usr/bin/runtell /usr/lib/runtell/runtell-observe.so; do
        test -s "$path"
        printf 'old' >>"$path"
    done
fi
install_file "$file"
test "$(installed)" = "$version-1"
test "$(runtell --version)" = "runtell $version"
(cd /usr && echo "$sums" | sha256sum -c -)
# Minimal images may skip docs during installation. Check the package manifest.
if command -v dpkg >/dev/null; then
    dpkg -L runtell >files
    for license in LICENSE LICENSE.miniz LICENSE.musl; do
        grep -Fxq "$license" "$doc/copyright"
    done
else
    rpm -ql runtell >files
    test -s /usr/lib64/runtell/runtell-observe.so
    for license in LICENSE LICENSE.miniz LICENSE.musl; do
        grep -Fxq "$doc/$license" files
    done
fi
grep -Fxq /usr/share/man/man1/runtell.1.gz files

code=0
runtell sh -c 'echo ok > made.txt; exit 23' >said 2>&1 || code=$?
if [ "$code" != 23 ] || ! grep -q '^  wrote .*made\.txt' said ||
    grep -Eq '^(Incomplete recording|Not recorded)' said; then
    cat said
    exit 1
fi

remove
if installed >/dev/null 2>&1; then exit 1; fi
# Check every packaged file, including links whose target has disappeared.
while IFS= read -r path; do
    case "$path" in
        /usr|/usr/bin|/usr/lib|/usr/lib64|/usr/share|/usr/share/doc|/usr/share/man|/usr/share/man/man1) continue ;;
    esac
    if [ -e "$path" ] || [ -L "$path" ]; then
        echo "Left after removal: $path"
        exit 1
    fi
done <files
echo "ok: $file"
CONTAINER
done
