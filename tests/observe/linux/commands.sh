#!/bin/sh
# Runs real commands with and without the observer and compares what they print and
# how they end. usage: commands.sh <observe> <case>
set -u
observe=$1
case=$2
work=$(mktemp -d /tmp/runtell-test-XXXXXX)
trap 'rm -rf "$work"' EXIT
mkdir "$work/session" "$work/project"
cd "$work/project" || exit 1
export HOME="$work" LC_ALL=C

need() {
    command -v "$1" >/dev/null || { echo "skipped: no $1"; exit 77; }
}

fail() {
    echo "FAILED: $*"
    exit 1
}

# Both runs must look the same from outside.
compare() {
    "$@" >"$work/plain.out" 2>"$work/plain.err" </dev/null
    code=$?
    run "$@"
    cmp "$work/plain.out" "$work/out" || fail "different output"
    cmp "$work/plain.err" "$work/err" || fail "different errors"
    has "^{\"type\":\"end\",.*\"code\":$code}"
    hasnot '"type":"gap"'
}

run() {
    rm -f "$work/out.rec"
    "$observe" /nonexistent "$work/session" "$work/out.rec" "$@" \
        >"$work/out" 2>"$work/err" </dev/null || fail "observe: $? $(cat "$work/err")"
}

has() {
    grep -q -- "$1" "$work/out.rec" || fail "no $1 in $(tail -n 100 "$work/out.rec")"
}

hasnot() {
    grep -- "$1" "$work/out.rec" && fail "should not be there: $1"
}

# started <path pattern> <arguments pattern>
started() {
    has "\"type\":\"process\",.*\"path\":\"$1\",\"argv\":\[$2"
}

case $case in
shell)
    printf '#!/bin/sh\necho "$1" >new\ncat <new | wc -c\ncat missing\nexit 5\n' >script
    chmod +x script
    compare ./script 'two words'
    started '[^"]*' '"/bin/sh","./script","two words"'
    started '[^"]*' '"cat"'
    started '[^"]*' '"wc","-c"'
    has '"op":"write","result":"ok","path":"[^"]*/project/new"'
    has '"op":"[a-z]*","result":"missing","path":"[^"]*/project/missing"'
    ;;
npm)
    need npm
    compare npm --version
    started '[^"]*/node' '"node","[^"]*npm","--version"'
    echo '{"name":"x","version":"1.0.0","scripts":{"hi":"node hi.js a"}}' >package.json
    echo 'console.log(process.argv.length); require("fs").writeFileSync("out", "x");
          process.exitCode = 3' >hi.js
    compare npm run --silent hi
    started '[^"]*/node' '"node","hi.js","a"\]'
    has '"op":"read","result":"ok","path":"[^"]*/project/package.json"'
    has '"op":"write","result":"ok","path":"[^"]*/project/out"'
    ;;
git)
    need git
    git init -q . || fail "git init"
    echo a >a
    git add a || fail "git add"
    compare git status
    started '[^"]*/git' '"git","status"\]'
    has '"op":"list","result":"ok","path":"[^"]*/project/\{0,1\}"'
    has '"op":"probe","result":"ok","path":"[^"]*/project/a"'
    ;;
python)
    need python3
    compare python3 -c 'import json, os, subprocess, sys
print(json.dumps(sorted(os.listdir("/"))))
subprocess.run(["ls", "/"])
sys.exit(7)'
    started '[^"]*/python3[^"]*' '"python3","-c"'
    started '[^"]*' '"ls","/"\]'
    has '"op":"list","result":"ok","path":"/"'
    has '"op":"read","result":"ok","path":"[^"]*/json/.*__init__'
    ;;
go)
    need go
    export GOFLAGS=-buildvcs=false GOCACHE="$work/cache" GOTOOLCHAIN=local
    echo 'module x' >go.mod
    cat >main.go <<'END'
package main

func main() {
	defer println("deferred")
	c := make(chan int)
	go func() { c <- 1 }()
	println(<-c)
}
END
    run go build -o prog .
    started '[^"]*/compile' ''
    started '[^"]*/link' ''
    has '"op":"rename",.*"to":"[^"]*/project/prog"\|"op":"write","result":"ok","path":"prog"\|"op":"write","result":"ok","path":"[^"]*/project/prog"'
    hasnot '"type":"gap"'
    # The program has no C library.
    compare ./prog
    started '[^"]*/project/prog' '"./prog"\]'
    ;;
busybox)
    need busybox
    compare busybox ls /etc
    started '[^"]*/busybox' '"busybox","ls","/etc"\]'
    has '"op":"list","result":"ok","path":"/etc"'
    ;;
strace)
    need strace
    # Only one can trace. It says so, ends, and we say it too.
    run strace -f true
    grep -q 'Operation not permitted' "$work/err" || fail "$(cat "$work/err")"
    has '"type":"gap",.*"reason":"trace","lost":\["children"\],"what":"[^"]*/strace"'
    ;;
gdb)
    need gdb
    run gdb -nx -batch -ex run -ex bt true
    grep -q 'Operation not permitted' "$work/err" || fail "$(cat "$work/err")"
    has '"type":"gap",.*"reason":"trace","lost":\["children"\],"what":"[^"]*/gdb"'
    ;;
sudo)
    need sudo
    sudo -n true 2>/dev/null || { echo "skipped: sudo needs a password"; exit 77; }
    [ "$(id -u)" -ne 0 ] || { echo "skipped: already root"; exit 77; }
    # By itself it works and is not observed.
    run sudo -n id -u
    [ "$(cat "$work/out")" = 0 ] || fail "$(cat "$work/err")"
    has '"type":"gap",.*"reason":"protected",.*"what":"[^"]*sudo[^"]*"'
    # Below another program it cannot get its rights, and we say so.
    run sh -c 'sudo -n id -u; exit 0'
    [ -s "$work/err" ] || fail "sudo worked"
    has '"type":"gap",.*"reason":"protected",.*"what":"[^"]*sudo[^"]*"'
    ;;
*)
    fail "no case $case"
    ;;
esac
