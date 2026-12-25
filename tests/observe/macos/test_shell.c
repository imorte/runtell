/* What the analyser of shell commands understands, and what it refuses. */
#include "shell.h"

#include <stdio.h>
#include <string.h>

static int failures;

/* `want` lists the programs: "name@offset", "~" if a cd came first, "!" for single. */
static void check(const char *text, const char *want) {
    rt_scratch memory;
    static rt_shell_text parsed;
    char got[1000] = "";
    if (!rt_scratch_open(&memory)) {
        failures++;
        return;
    }
    if (!rt_shell_parse(text, &memory, &parsed)) {
        strcpy(got, "?");
    } else {
        size_t n = 0;
        for (size_t i = 0; i < parsed.count; i++) {
            const rt_shell_command *c = &parsed.commands[i];
            n += (size_t)snprintf(got + n, sizeof got - n, "%s%s@%zu%s", n ? " " : "", c->name,
                                  c->at, c->moved ? "~" : "");
        }
        if (parsed.single) strcat(got, "!");
    }
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "%s\n  expected %s\n  got      %s\n", text, want, got);
        failures++;
    }
    rt_scratch_close(&memory);
}

static void check_quote(const char *text, const char *want) {
    rt_scratch memory;
    if (!rt_scratch_open(&memory)) return;
    const char *got = rt_shell_quote(&memory, text);
    if (!got || strcmp(got, want) != 0) {
        fprintf(stderr, "quoting %s: got %s\n", text, got ? got : "nothing");
        failures++;
    }
    rt_scratch_close(&memory);
}

static void check_sourcing(const char *script, bool want) {
    if (rt_shell_minds_sourcing(script, strlen(script)) != want) {
        fprintf(stderr, "sourcing %s: expected %d\n", script, want);
        failures++;
    }
}

int main(void) {
    check("node x.js", "node@0!");
    check("  node x.js\n", "node@2!");
    check("", "");
    check("exit 3", "");
    check("rm -rf dist && tsc -p . && vite build", "rm@0 tsc@15 vite@27");
    check("cat a | grep b || echo c; ls", "cat@0 grep@8 ls@26");
    check("server & client", "server@0 client@9");
    check("node x;", "node@0");
    check("a\n\nb\n", "a@0 b@3");
    check("a &&\n b", "a@0 b@6");
    check("node x # && rm y", "node@0!");
    check("# only this", "");

    check("NODE_ENV=production node x", "node@20!");
    check("A=1 B=\"$C\" node", "node@11!");
    check("A=1", "");
    check("NODE_PATH=./src node x", "node@16!");
    check("1A=2 x", "1A=2@0!");

    check("node x > out 2>&1", "node@0!");
    check("node x 2>/dev/null >>log", "node@0!");
    check(">out node x", "node@5!");
    check("node x &> all", "node@0!");
    check("node 2 > out", "node@0!");
    check("cat <in", "cat@0!");

    check("'node' x", "node@0!");
    check("\"./my tool\" x", "./my tool@0!");
    check("n'od'e", "node@0!");
    check("node '$(rm x)' '&&' \"a;b\"", "node@0!");
    check("node \"$1\" $HOME ${X} ${Y:-z} a\\ b", "node@0!");
    check("ls *.c ~ [ab]?", "ls@0!");
    check("[ -f x ] && node y", "node@12");
    check("test -f x || node y", "node@13");
    check("echo '{\"a\":1}'", "");

    check("./a && cd dir && ./b", "./a@0 ./b@17~");

    /* Everything else is left alone. */
    check("node $(cat x)", "?");
    check("node `cat x`", "?");
    check("node \"$(cat x)\"", "?");
    check("node \"`cat x`\"", "?");
    check("(node x)", "?");
    check("{ node x; }", "?");
    check("if a; then b; fi", "?");
    check("for i in a; do b; done", "?");
    check("while a; do b; done", "?");
    check("case a in b) c;; esac", "?");
    check("f() { a; }; f", "?");
    check("! node x", "?");
    check("time node x", "?");
    check("cat <<END\nx\nEND", "?");
    check("cat <(ls)", "?");
    check("eval x", "?");
    check(". ./x", "?");
    check("exec node x", "?");
    check("command node", "?");
    check("trap x EXIT", "?");
    check("alias a=b", "?");
    check("$X y", "?");
    check("./*/x", "?");
    check("no\\de", "?");
    check("PATH=x node", "?");
    check("export PATH=x; node", "?");
    check("unset PATH; node", "?");
    check("node 'x", "?");
    check("node \"x", "?");
    check("a && ", "?");
    check("&& a", "?");
    check("a ;; b", "?");
    check("a | | b", "?");
    check("a |& b", "?");
    check("a >", "?");
    check("a \\\n b", "?");
    check("a $'x'", "?");
    check("a {b,c}", "?");

    check_quote("/a b/c", "'/a b/c'");
    check_quote("it's", "'it'\\''s'");

    check_sourcing("#!/bin/sh\necho hi\n", false);
    check_sourcing("set -e\nset -u\n", false);
    check_sourcing("set -eux\n", true);
    check_sourcing("set -o xtrace\n", true);
    check_sourcing("(return 0 2>/dev/null) && x=1", true);
    check_sourcing("[ \"${BASH_SOURCE[0]}\" = \"$0\" ]", false);
    check_sourcing("echo ${FUNCNAME[0]}", true);
    check_sourcing("f() {\n  return 1\n}\nf", false);
    check_sourcing("f() { return 1; }\nf || return 2\n", true);
    check_sourcing("echo returned", false);
    if (failures) fprintf(stderr, "%d failed\n", failures);
    return failures ? 1 : 0;
}
