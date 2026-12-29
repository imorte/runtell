#!/bin/sh
# Installs the archive of a release on Linux or macOS, uses it like a new user, and removes it as
# the README says. Needs only what every system has: no compiler and no Python.
# usage: unix.sh <archive> [untraced]
# "untraced" is for a system that does not allow tracing: then Runtell must say so.
# Prints "ok" and the name of the system, or what is wrong.
set -u

# On macOS it removes the copies of system tools that Runtell keeps for the user, so it must not run
# on a Mac that somebody uses.
if [ "$(uname -s)" = Darwin ] && [ "${GITHUB_ACTIONS:-}" != true ]; then
    echo "on macOS this is only for the machines of GitHub"
    exit 1
fi

case $1 in /*) archive=$1 ;; *) archive=$PWD/$1 ;; esac
mode=${2:-traced}
version=$(basename "$archive" | sed 's/^runtell-\([0-9.]*\)-.*/\1/')
case $(uname -s) in
    Darwin) system="macOS $(sw_vers -productVersion)" library=runtell-observe.dylib other= ;;
    *) system=$(. /etc/os-release && echo "$PRETTY_NAME") library=runtell-observe.so other=LICENSE.musl ;;
esac
system="$system, $(uname -m)"

top=$(mktemp -d "${TMPDIR:-/tmp}/new user.XXXXXX") || exit 1
said=$top/said
temporary=$(mktemp -d "${TMPDIR:-/tmp}/temporary.XXXXXX") || exit 1
trap 'rm -rf "$top" "$temporary"' EXIT
trap 'exit 1' HUP INT TERM

fail() {
    echo "FAILED on $system: $*"
    [ ! -f "$said" ] || sed 's/^/    /' "$said"
    exit 1
}
# usage: expect <exit code> <command>...
expect() {
    wanted=$1
    shift
    "$@" >"$said" 2>&1
    code=$?
    [ $code -eq "$wanted" ] || fail "exit code $code instead of $wanted from: $*"
}
says() {
    grep -q -e "$1" "$said" || fail "it does not say \"$1\""
}
complete() {
    ! grep -q -e '^Incomplete recording' -e '^Not recorded' "$said" || fail "something is not recorded"
}

# ---- Install ----

export HOME="$top/home" TMPDIR="$temporary"
mkdir "$HOME" "$HOME/.local" "$HOME/project" || exit 1
expect 0 tar -xzf "$archive" -C "$HOME/.local" --strip-components=1
for file in bin/runtell "lib/runtell/$library" share/man/man1/runtell.1 \
    share/doc/runtell/LICENSE share/doc/runtell/LICENSE.miniz ${other:+"share/doc/runtell/$other"}; do
    [ -s "$HOME/.local/$file" ] || { : >"$said"; fail "$file is missing"; }
done
PATH="$HOME/.local/bin:$PATH"

# ---- Use ----

cd "$HOME/project" || exit 1
echo one >config.txt
echo start >log.txt

expect 0 runtell --version
says "^runtell $version\$"

if [ "$mode" = untraced ]; then
    expect 3 runtell sh -c 'cat config.txt; exit 3'
    says '^one$'
    says '^exit code 3 after '
    says '^Incomplete recording'
    says '^  No system call tracing: '
    echo "ok: $system"
    exit
fi

work='cat config.txt && echo run >>log.txt && echo new >new.txt'
expect 0 runtell sh -c "$work"
complete
says '^one$'
says '^exit code 0 after '
says '^  changed  *\./log\.txt$'
says '^  wrote  *\./new\.txt$'
says '^  \./config\.txt$'
says '^    cat config\.txt$'

expect 0 runtell -o good.rec sh -c "$work"
complete
[ "$(head -c 1 good.rec)" = '{' ] || fail "good.rec is not JSON"
rm config.txt
expect 1 runtell -o bad.rec.gz sh -c "$work"
complete
[ "$(od -A n -t x1 -N 2 bad.rec.gz | tr -d ' ')" = 1f8b ] || fail "bad.rec.gz is not compressed"

expect 0 runtell show good.rec
says '^  changed  *\./log\.txt$'
expect 0 runtell show bad.rec.gz
says '^exit code 1 after '
says '^  \./config\.txt$'
expect 1 runtell diff good.rec bad.rec.gz
says '^  \./config\.txt  *read in A, not found in B$'
expect 1 runtell diff good.rec bad.rec.gz --html report.html
grep -q 'config\.txt' report.html && grep -q '</html>' report.html || fail "report.html is not complete"

expect 3 runtell sh -c 'exit 3'
says '^exit code 3 after '
expect 127 runtell no-such-program

# Only our library in the program can tell these.
expect 0 runtell --all ls
complete
says '^  not set  *[A-Z]'
if command -v getent >"$said"; then
    expect 0 runtell --all getent hosts localhost
    complete
    says '^  resolved  *localhost$'
fi

# ---- Remove: the same commands as in the README ----

cd ~/.local && rm -r bin/runtell lib/runtell share/doc/runtell share/man/man1/runtell.1 || fail "remove"
[ "$(uname -s)" != Darwin ] || rm -r "$(getconf DARWIN_USER_CACHE_DIR)/runtell" || fail "remove the copies"

rm -r "$HOME/project"
{
    find "$HOME" ! -type d
    find "$HOME" -name '*runtell*'
    ls -A "$TMPDIR"
    [ "$(uname -s)" != Darwin ] || ls -d "$(getconf DARWIN_USER_CACHE_DIR)"/*runtell* 2>/dev/null
} >"$said"
[ ! -s "$said" ] || fail "this is left after removing it:"
echo "ok: $system"
