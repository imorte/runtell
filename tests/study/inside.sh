#!/bin/sh
# The part of record.sh that runs in the container, as root.
# usage: inside.sh <archive>
set -eu
archive=$1

tar -xzf "$archive" -C /usr/local --strip-components=1
useradd --create-home --shell /bin/sh sam
echo '127.0.0.1 registry.internal' >>/etc/hosts
cp -R /study/projects /home/sam/work
chown -R sam /home/sam/work

# A run as the developer in one project, with the variables of an ordinary terminal.
# usage: as_sam <project> <command>...
as_sam() {
    project=$1
    shift
    setpriv --reuid sam --regid sam --init-groups env -i HOME=/home/sam USER=sam LOGNAME=sam \
        SHELL=/bin/sh LANG=C.UTF-8 TERM=xterm-256color PATH=/usr/local/bin:/usr/bin:/bin \
        sh -c 'cd "/home/sam/work/$1" && shift && exec "$@"' sh "$project" "$@"
}

# Records a run that must end with the given exit code.
# usage: record <project> <record> <exit code> <command>...
record() {
    project=$1 record=$2 wanted=$3
    shift 3
    code=0
    as_sam "$project" runtell -o "$record" "$@" >"/tmp/$project.said" 2>&1 || code=$?
    if [ "$code" -ne "$wanted" ]; then
        cat "/tmp/$project.said"
        echo "FAILED: $project, $record: exit code $code instead of $wanted"
        exit 1
    fi
    if grep -E '^(Incomplete recording|Not recorded)' "/tmp/$project.said"; then
        echo "FAILED: $project, $record: something is not recorded"
        exit 1
    fi
}

# The developer has run the command before, so caches and checks for updates are not news.
# usage: warm <project> <command>...
warm() {
    as_sam "$@" >/dev/null 2>&1 || true
}

# Both comparisons return 1, because the records differ.
# usage: compare <project> [--html <page>]
compare() {
    project=$1
    shift
    code=0
    as_sam "$project" runtell diff works.rec fails.rec "$@" >>"/tmp/$project.diff" 2>&1 || code=$?
    if [ "$code" -ne 1 ]; then
        cat "/tmp/$project.diff"
        echo "FAILED: $project: runtell diff returned $code"
        exit 1
    fi
}

# The page that the participants get, and the text for whoever watches them.
# usage: report <project> <number>
report() {
    compare "$1"
    compare "$1" --html report.html
    cp "/home/sam/work/$1/report.html" "/out/report-$2.html"
    cp "/tmp/$1.diff" "/out/answers/report-$2.txt"
    mkdir -p "/out/answers/records-$2"
    cp "/home/sam/work/$1/works.rec" "/home/sam/work/$1/fails.rec" "/out/answers/records-$2/"
}

mkdir -p /out/answers

# ---- Report 1: a server that cannot be reached ----

python3 /study/registry.py 5000 &
server=$!
until curl -fsS -o /dev/null http://registry.internal:5000/ 2>/dev/null; do sleep 0.2; done
warm site ./deploy.sh staging
record site works.rec 0 ./deploy.sh staging
kill "$server"
wait "$server" 2>/dev/null || true
record site fails.rec 7 ./deploy.sh staging
report site 1

# ---- Report 2: a different version of a library ----

# package.json allows every version from 3 on, as after "npm install" without a lock file.
install() {
    as_sam labels npm install --no-save --no-audit --no-fund --loglevel=error "$1" >/tmp/npm.said 2>&1 || {
        cat /tmp/npm.said
        echo "FAILED: npm install $1"
        exit 1
    }
}
install uuid@3.4.0
warm labels npm test
record labels works.rec 0 npm test
install uuid@9.0.1
record labels fails.rec 1 npm test
report labels 2

# ---- Report 3: a missing .env ----

as_sam invoices sh -c 'printf "SMTP_HOST=mail.example.com\nSMTP_USER=invoices\nSMTP_PASSWORD=invented-for-the-study\n" >.env'
warm invoices make test
record invoices works.rec 0 make test
as_sam invoices rm .env
record invoices fails.rec 2 make test
report invoices 3

chmod -R a+rX /out
runtell --version
