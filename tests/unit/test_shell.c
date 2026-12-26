/* Splitting scripts into words. */
#include "check.h"
#include "shell.h"

#include <stdlib.h>

typedef struct output {
    const char *end;
    rt_text text;
    int depth;
} output;

/* Shows words as [word], with the script inside `$(...)` before the word it is a part of. */
static const char *split(void *context, const char *script, char stop) {
    static const char *const names[] = {"",      "",       "file:",   "input:",
                                        "text:", "note:",  "| ",      "; "};
    output *out = context;
    rt_shell s;
    rt_token token;
    if (out->depth == 4) return NULL;
    out->depth++;
    memset(&s, 0, sizeof s);
    s.p = script;
    s.end = out->end;
    s.stop = stop;
    s.inner = split;
    s.context = out;
    while ((token = rt_shell_next(&s)) != RT_TOKEN_END) {
        bool is_word = token == RT_TOKEN_WORD || token == RT_TOKEN_FILE || token == RT_TOKEN_INPUT;
        rt_text_put(&out->text, names[token]);
        if (token == RT_TOKEN_PIPE || token == RT_TOKEN_SEPARATOR) continue;
        rt_text_putc(&out->text, '[');
        if (is_word) rt_text_add(&out->text, s.word, (size_t)(s.word_end - s.word));
        else rt_text_add(&out->text, s.from, (size_t)(s.to - s.from));
        rt_text_put(&out->text, "] ");
    }
    CHECK(!s.failed);
    rt_shell_free(&s);
    out->depth--;
    return s.p;
}

static void expect(int line, const char *script, const char *expected) {
    output out = {script + strlen(script), {0}, 0};
    CHECK(split(&out, script, '\0') == out.end);
    if (out.text.length) out.text.data[--out.text.length] = '\0'; /* the last space */
    check_text(line, script, rt_text_string(&out.text), expected);
    rt_text_free(&out.text);
}

#define EXPECT(script, expected) expect(__LINE__, script, expected)

static void test_words(void) {
    EXPECT("", "");
    EXPECT("  a  b\tc ", "[a] [b] [c]");
    EXPECT("a 'b c' \"d e\" f'g'\"h\"i", "[a] [b c] [d e] [fghi]");
    EXPECT("a '' \"\"", "[a] [] []");
    EXPECT("a\\ b \\'c \"d\\\"e\" 'f\\'", "[a b] ['c] [d\"e] [f\\]");
    EXPECT("$'a\\'b\\n' $\"c d\"", "[a'b\\n] [c d]");
    EXPECT("a\\\nb \\\n c", "[ab] [c]");
    EXPECT("C:\\bin\\x.exe", "[C:\\bin\\x.exe]");
    EXPECT("${a:-b c}d $e", "[${a:-b c}d] [$e]");
    /* What is not closed goes on to the end. */
    EXPECT("a 'b c", "[a] [b c]");
    EXPECT("a \"b c", "[a] [b c]");
    EXPECT("a ${b c", "[a] [${b] [c]");
    EXPECT("a\\", "[a\\]");
}

static void test_commands(void) {
    EXPECT("a;b&&c||d&", "[a] ; [b] ; ; [c] ; [d] ;");
    EXPECT("a|b |& c |\nd", "[a] | [b] | [c] | | [d]");
    EXPECT("(a; b)\nc", "; [a] ; [b] ; ; [c]");
    EXPECT("a >f 2>&1 <g", "[a] file:[f] [2] file:[1] file:[g]");
    EXPECT("a <<<'b c' d", "[a] input:[b c] [d]");
    EXPECT("a # b 'c\nd#e", "[a] note:[b 'c] ; [d#e]");
    EXPECT("<<<<<< a", "input:[a]");
}

static void test_inner(void) {
    EXPECT("a $(b 'c d')e f", "[a] [b] [c d] [$e] [f]");
    EXPECT("\"a $(b \"c d\") e\" f", "[b] [c d] [a $ e] [f]");
    EXPECT("`a b` \"`c \"d e\"`\"", "[a] [b] [$] [c] [d e] [$]");
    EXPECT("$(a (b) c) d", "[a] ; [b] ; [c] [$] [d]");
    EXPECT("$(a", "[a] [$]");
    EXPECT("`(` a", "; [$] [a]"); /* what is not closed ends with the script around it */
    EXPECT("$(a <(b c))", "[a] ; [b] [c] ; [$]");
    /* Too deep: the caller did not want to look into it. */
    EXPECT("\"$($($($(a))))\"", "[$] ; [a] ; [$] [$] [$]");
}

static void test_documents(void) {
    EXPECT("a <<E b\nit's\nE\nc", "[a] file:[E] [b] text:[it's\n] ; [c]");
    EXPECT("a <<-'E'\n\t$(x\n\tE\nc", "[a] file:[E] text:[\t$(x\n] ; [c]");
    EXPECT("a <<A <<B\n1\nA\n2\nB\nc", "[a] file:[A] file:[B] text:[1\n] text:[2\n] ; [c]");
    EXPECT("a <<E\nb", "[a] file:[E] text:[b]");
    EXPECT("\"$(a <<E\n)\"'\nE\n)\" b", "[a] file:[E] text:[)\"'\n] ; [$] [b]");
}

static void test_strings(void) {
    static const char text[] = "a\\\"b\\n\\\\\" c";
    rt_shell s;
    memset(&s, 0, sizeof s);
    s.end = text + strlen(text);
    CHECK_TEXT(rt_shell_string(&s, text, '"'), " c");
    CHECK_TEXT(s.word, "a\"b\n\\");
    CHECK(s.piece_count == 5);
    CHECK(rt_shell_string(&s, s.end, '"') == s.end && s.word == s.word_end);
    rt_shell_free(&s);
}

int main(void) {
    test_words();
    test_commands();
    test_inner();
    test_documents();
    test_strings();
    return failures ? 1 : 0;
}
