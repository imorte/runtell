#!/bin/sh
# Tries the same files on several Linux distributions, each in a container with its default rights.
# usage: systems.sh <directory with bin/runtell and lib/runtell> <image>...
set -u
directory=$(cd "$1" && pwd) || exit 1
shift
failed=0

for image; do
    for attempt in 1 2 3; do
        docker pull --quiet "$image" >/dev/null && break
        sleep $((attempt * 5))
    done
    if docker run --rm --interactive --volume "$directory:/any place:ro" "$image" sh -s <<'END'; then
set -u
export PATH="/any place/bin:$PATH"
cd /tmp || exit 1
. /etc/os-release
echo "$PRETTY_NAME, $(ldd --version 2>&1 | head -n 1)"

fail() {
    echo "FAILED: $*"
    cat said
    exit 1
}
has() {
    grep -q -- "$1" said || fail "no $1"
}

runtell -o a.rec.gz sh -c 'cat /etc/os-release > copy; ls /missing; exit 3' >said 2>&1
[ $? -eq 3 ] || fail "another exit code"
has '^exit code 3 '
has '^  wrote .*copy$'
has '^    cat /etc/os-release$'
has '^    ls /missing  -> exit code'
grep -q 'Not recorded' said && fail "something is not recorded"
runtell show a.rec.gz >said 2>&1 || fail "show"
has '^  wrote .*copy$'

# Only our library in the program can tell these.
runtell --all ls >said 2>&1 || fail "ls"
has '^  not set  *[A-Z]'
runtell --all getent hosts localhost >said 2>&1 || fail "getent"
has '^  resolved  *localhost$'
END
        echo "  ok"
    else
        failed=1
    fi
done
exit $failed
