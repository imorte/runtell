#!/bin/sh
# Tries the archive of a release on several distributions, each in fresh containers with the default
# settings of Docker: as root, as another user, and without the right to trace.
# usage: linux.sh <archive> [image]...
# Prints a line for each distribution.
set -u
here=$(cd "$(dirname "$0")" && pwd)
directory=$(cd "$(dirname "$1")" && pwd) || exit 1
archive=$(basename "$1")
shift
if [ $# -eq 0 ]; then
    set -- debian:latest debian:11 ubuntu:latest ubuntu:20.04 fedora:latest almalinux:latest \
        almalinux:8 alpine:latest
    # Arch Linux itself is only for x64.
    [ "$(uname -m)" != x86_64 ] || set -- "$@" archlinux:latest
fi

work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
echo '{"defaultAction": "SCMP_ACT_ALLOW",
  "syscalls": [{"names": ["ptrace"], "action": "SCMP_ACT_ERRNO"}]}' >"$work/no-ptrace.json"

# Prints what is in the container and not in its image.
added() {
    docker diff "$1" | grep -v '^C' | sort
}

# usage: try <how it is called> <"traced" or "untraced"> <options of docker>...
# Nothing may be left in the container, except for what is in every container of this Docker.
try() {
    how=$1 mode=$2
    shift 2
    container=$(docker create --interactive --volume "$directory:/mnt:ro" "$@" "$image" \
        sh -s -- "/mnt/$archive" "$mode") || return 1
    docker start --attach --interactive "$container" <"$here/unix.sh" >"$out.said" 2>&1
    code=$?
    left=$(added "$container" | comm -13 "$out.usual" -)
    docker rm --force "$container" >/dev/null
    if [ $code -ne 0 ]; then
        echo "$image, $how: $(cat "$out.said")"
    elif [ -n "$left" ]; then
        echo "$image, $how: FAILED, this is left: $left"
    else
        return 0
    fi
    return 1
}

try_all() {
    for attempt in 1 2 3; do
        docker pull --quiet "$image" >/dev/null && break
        sleep $((attempt * 5))
    done
    container=$(docker create "$image" true) && docker start --attach "$container" || return 1
    added "$container" >"$out.usual"
    docker rm "$container" >/dev/null
    try "as root" traced && try "as another user" traced --user 1234:1234 &&
        try "without tracing" untraced --security-opt "seccomp=$work/no-ptrace.json" &&
        echo "$(cat "$out.said"), as root, as another user and without tracing"
}

number=0
for image; do
    number=$((number + 1))
    out=$work/$number
    (try_all >"$out" 2>&1 || touch "$out.failed") &
done
wait
i=0
while [ $i -lt $number ]; do
    i=$((i + 1))
    cat "$work/$i"
done
! ls "$work"/*.failed >/dev/null 2>&1
