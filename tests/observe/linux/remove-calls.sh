#!/bin/sh
# Checks the tests: every system call in the table of calls.c is removed once, and then a
# test must fail. Without that a call can get lost and no one will notice.
# usage: remove-calls.sh <empty directory for a copy and its build>
# Run it as root, or the calls that change what a program sees cannot be tested.
set -eu
source=$(cd "$(dirname "$0")/../../.." && pwd)
mkdir -p "$1"
work=$(cd "$1" && pwd)
tests='^linux-(files|descriptors|every-call|own-view|library|traces|untraced|listener|ring|executes'
tests="$tests"'|net-tcp|net-datagrams|net-pending|env-asks|env-filters|env-restricted)$'

mkdir "$work/source"
tar -C "$source" --exclude=./.git --exclude='./build*' -cf - . | tar -C "$work/source" -xf -
table=$work/source/src/observe/linux/calls.c
cmake -S "$work/source" -B "$work/build" >"$work/log"

run_tests() {
    cmake --build "$work/build" --parallel 4 --target observe actor plugin net_actor net_actor_plain \
        env_actor test_observer test_net test_env \
        >"$work/log" 2>&1 || { tail -n 50 "$work/log"; exit 1; }
    ctest --test-dir "$work/build" -R "$tests" --parallel 8 --verbose >"$work/log" 2>&1
}

run_tests || { tail -n 50 "$work/log"; echo "the tests fail even with all calls"; exit 1; }
grep '(Skipped)' "$work/log" || true
grep -o 'cannot be tested here: .*' "$work/log" | sort -u >"$work/impossible" || true

cp "$table" "$work/calls.c"
# The lines of the table, without those for another processor.
awk -v x86="$(uname -m | grep -c x86_64 || true)" '
    /^static const rt_call calls/ { inside = 1; next }
    /^};/ { inside = 0 }
    /^#ifdef __x86_64__/ { other = !x86 }
    /^#endif/ { other = 0 }
    inside && !other && /^    [{A-Z]/ { print NR }' "$work/calls.c" >"$work/lines"

all=0 unnoticed=0 impossible=0
while read -r line; do
    all=$((all + 1))
    sed "${line}d" "$work/calls.c" >"$table"
    run_tests || continue # a test has failed, as it should
    name=$(sed -n "${line}p" "$work/calls.c" | sed -E 's/^ *(\{SYS_|[A-Z]+\()([a-z0-9_]+),.*/\2/')
    if grep -qx "cannot be tested here: $name" "$work/impossible"; then
        impossible=$((impossible + 1))
        echo "cannot be tested here: $name"
    else
        unnoticed=$((unnoticed + 1))
        echo "NOT NOTICED: $name"
    fi
done <"$work/lines"
echo "$all calls removed one by one: $unnoticed not noticed, $impossible cannot be tested here"
[ "$all" -gt 0 ] && [ "$unnoticed" -eq 0 ]
