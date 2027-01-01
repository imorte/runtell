/*
 * Puts a secret into every string of every kind of event and looks for it in the record,
 * in the summary and in the HTML reports.
 */
#include "check.h"
#include "clean.h"
#include "diff.h"
#include "report.h"
#include "secrets.h"
#include "summary.h"

#include <stdlib.h>

#define SECRET "S3CRETS3CRETS3CRETS3CRET"

static const char *const forms[] = {
    "https://user:" SECRET "@localhost:1/a/b.git",
    "/work/https://user:" SECRET "@localhost:1/a/b.git",
    "/work/https:/user:" SECRET "@localhost:1/a/b.git/HEAD",
    "/work/https:/user:" SECRET, /* cut off, or the directory of the path above */
    "\\work\\https:\\user:" SECRET "@localhost:1\\a",
    "/work/user:" SECRET "@localhost/a",
    "/work/https://" SECRET "@localhost/a",
    "/work/https:/host/?access_token=" SECRET "&a=b",
    "/work/ghp_" SECRET "/x",
    "ghp_" SECRET,
    "/work/bot123456:" SECRET "/sendMessage",
    "/bin/mysql -p" SECRET " db", /* a command that was taken for the name of a program */
    "/work/https:/host/?next=%3Ftoken%3D" SECRET,
    "dckr_pat_" SECRET, "ATATT3" SECRET, "GOCSPX-" SECRET, "sntrys_" SECRET, "gsk_" SECRET,
    "xai-" SECRET, "glrt-" SECRET, "tskey-" SECRET, "figd_" SECRET, "pul-" SECRET SECRET,
};

/* Given to `sh -c`, and to `ssh host`, which nobody but us knows to be a script. */
static const char *const scripts[] = {
    "mysql -p'" SECRET "' db",
    "mysql -p\"a\\\" " SECRET "\" db",
    "curl -ubob:'" SECRET "' h",
    "curl --user='bob:" SECRET "' h",
    "curl -sSfLubob:" SECRET " h",
    "vault kv put x foo='" SECRET "'",
    "kubectl create secret generic x --from-literal=foo='" SECRET "'",
    "PASSWORD=\"a\\\" " SECRET "\" x",
    "docker login -ubob -p" SECRET,
    "echo " SECRET " | docker login --password-stdin",
    "docker login --password-stdin <<< '" SECRET "'",
    "echo 'machine h login u password " SECRET "' > ~/.netrc",
    "zip -rP " SECRET " a.zip d",
    "unzip -oP " SECRET " a.zip",
    "x 'Server=h;Uid=bob;Pwd=" SECRET ";'",
    "curl -d 'user[password]=" SECRET "' h",
    "curl -d '{\"name\":\"DB_PASSWORD\",\"value\":\"" SECRET "\"}' h",
    "curl 'https://h/?next=%3Ftoken%3D" SECRET "'",
    "tailscale up --authkey " SECRET,
    "pulumi config set --secret k " SECRET,
    "mc alias set a http://u k " SECRET,
    "htpasswd -b f u " SECRET,
    "poetry publish -p " SECRET,
    "# it's\nmysql -p'" SECRET "'",
    "bash -c \"mysql -p'" SECRET "'\"",
    "x \"$(mysql -p\"" SECRET "\")\"",
};

/* Programs that are started directly. */
static const char *const commands[][8] = {
    {"docker", "login", "-ubob", "-p" SECRET},
    {"zip", "-rP", SECRET, "a.zip"},
    {"unzip", "-oP", SECRET, "a.zip"},
    {"curl", "-sSfLubob:" SECRET},
    {"x", "Server=h;Uid=bob;Pwd=" SECRET ";"},
    {"x", "user[password]=" SECRET},
    {"tailscale", "up", "--authkey", SECRET},
    {"pulumi", "config", "set", "--secret", "k", SECRET},
    {"mc", "alias", "set", "a", "http://u", "k", SECRET},
    {"htpasswd", "-b", "f", "u", SECRET},
    {"poetry", "publish", "-p", SECRET},
    {"x", "machine h login u password " SECRET},
    {"mysql -p" SECRET " db"},
};

static void read_stream(FILE *f, rt_text *out) {
    char buffer[4096];
    size_t n;
    rewind(f);
    while ((n = fread(buffer, 1, sizeof buffer, f)) > 0) rt_text_add(out, buffer, n);
    fclose(f);
}

static void look_for_secret(const char *where, const char *form, const rt_text *text) {
    CHECK(text->length > 0);
    const char *begin = rt_text_string(text);
    const char *found = strstr(begin, "S3CRET");
    if (!found) return;
    while (found > begin && found[-1] != '\n') found--;
    fprintf(stderr, "%s: the secret of %s got into\n%.*s\n", where, form,
            (int)strcspn(found, "\n"), found);
    failures++;
}

/* One event of every type, and every string in it is `form`. */
static size_t make_events(const char *form, const char *const *argv, const char *const *list,
                          const char *const *other_list, rt_event *out) {
    static const rt_file_op ops[] = {RT_FILE_READ, RT_FILE_WRITE,  RT_FILE_LIST,   RT_FILE_PROBE,
                                     RT_FILE_LOAD, RT_FILE_DELETE, RT_FILE_RENAME, RT_FILE_MKDIR};
    size_t n = 0;
    out[n].type = RT_EVENT_PROCESS;
    out[n].u.process.path = form;
    out[n].u.process.script = form;
    out[n].u.process.env = list;
    out[n++].u.process.argv = argv;
    out[n].type = RT_EVENT_PROCESS; /* another program in the same process */
    out[n].u.process.env = other_list;
    out[n++].u.process.path = form;
    for (int result = RT_RESULT_OK; result <= RT_RESULT_ERROR; result++) {
        for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) {
            out[n].type = RT_EVENT_FILE;
            out[n].u.file.op = ops[i];
            out[n].u.file.result = (rt_result)result;
            out[n].u.file.path = form;
            out[n++].u.file.to = ops[i] == RT_FILE_RENAME ? form : NULL;
        }
    }
    for (int op = RT_NET_RESOLVE; op <= RT_NET_LISTEN; op++) {
        for (int proto = RT_PROTO_TCP; proto <= RT_PROTO_OTHER; proto++) {
            for (int named = 0; named < 2; named++) {
                out[n].type = RT_EVENT_NET;
                out[n].u.net.op = (rt_net_op)op;
                out[n].u.net.proto = (rt_net_proto)proto;
                out[n].u.net.result = (rt_result)(proto * 2); /* some good, some bad */
                out[n].u.net.host = named || op == RT_NET_RESOLVE ? form : NULL;
                out[n].u.net.addrs = op == RT_NET_RESOLVE ? list : NULL;
                out[n++].u.net.addr = form;
            }
        }
    }
    out[n].type = RT_EVENT_ENV;
    out[n].u.env.name = form;
    out[n].u.env.is_set = true;
    out[n++].u.env.value = form;
    for (int reason = RT_GAP_PROTECTED; reason <= RT_GAP_OTHER; reason++) {
        out[n].type = RT_EVENT_GAP;
        out[n].u.gap.reason = (rt_gap_reason)reason;
        out[n].u.gap.lost = RT_LOST_FILES;
        out[n++].u.gap.what = form;
    }
    out[n].type = RT_EVENT_EXIT;
    out[n].u.exit.signal = form;
    out[n++].u.exit.code = 1;
    for (size_t i = 0; i < n; i++) {
        out[i].proc = 7;
        out[i].time_us = i;
    }
    return n;
}

static void check_summary(const char *where, const char *form, const rt_record *record) {
    for (int all = 0; all < 2; all++) {
        rt_text text = {0};
        rt_summary_options options = {all, false, NULL, 0};
        FILE *f = tmpfile();
        if (!f) abort();
        CHECK(rt_summary_print(record, &options, f, NULL) == RT_OK);
        read_stream(f, &text);
        look_for_secret(where, form, &text);
        rt_text_free(&text);
    }
}

static void check_reports(const char *form, const rt_record *record) {
    const rt_report_options options = {{"a.rec", "b.rec"}, "test"};
    rt_text page = {0};
    bool differs;
    CHECK(rt_report_show(record, &options, &page, NULL) == RT_OK);
    look_for_secret("report", form, &page);
    rt_text_clear(&page);
    rt_record other = {0};
    other.header = record->header;
    other.complete = true;
    CHECK(rt_report_diff(&other, record, &options, &page, &differs, NULL) == RT_OK);
    look_for_secret("comparison", form, &page);
    rt_text_free(&page);

    const rt_diff_options diff = {true, false, {"a.rec", "b.rec"}};
    FILE *f = tmpfile();
    if (!f) abort();
    rt_text text = {0};
    CHECK(rt_diff_print(&other, record, &diff, f, &differs, NULL) == RT_OK);
    read_stream(f, &text);
    look_for_secret("text comparison", form, &text);
    rt_text_free(&text);
}

static void test_events(const char *form, const char *const *argv) {
    const char *const list[] = {form, NULL};
    const char *const other_list[] = {form, "CI", NULL};
    rt_event events[96];
    rt_header header = {RT_FORMAT_VERSION, "t", "linux", "arm64", "now", RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV,
                        form, argv};
    memset(events, 0, sizeof events);
    size_t count = make_events(form, argv, list, other_list, events);

    /* Through the cleaner into a file. */
    rt_cleaner c;
    rt_record record;
    rt_paths paths;
    rt_run_result result = {1, 0};
    memset(&paths, 0, sizeof paths);
    if (strchr(form, '\\')) paths.style = RT_PATHS_WINDOWS;
    rt_paths_add(&paths, RT_PLACE_HOME, "/home/me");
    CHECK(rt_cleaner_begin(&c, &record, &header, &paths, NULL, NULL, NULL) == RT_OK);
    rt_sink sink = rt_cleaner_sink(&c);
    for (size_t i = 0; i < count; i++) sink.event(sink.context, &events[i]);
    CHECK(rt_cleaner_end(&c, &result, NULL) == RT_OK);
    /* A variable with such a name does not exist, so its event is left out. */
    CHECK(record.count == count - (strchr(form, '=') ? 1 : 0));
    rt_writer writer;
    rt_text text = {0};
    FILE *f = tmpfile();
    if (!f) abort();
    CHECK(rt_writer_begin(&writer, f, false, &record.header, NULL) == RT_OK);
    for (size_t i = 0; i < record.count; i++) {
        CHECK(rt_writer_event(&writer, &record.events[i], NULL) == RT_OK);
    }
    CHECK(rt_writer_end(&writer, 1, 0, NULL) == RT_OK);
    CHECK(rt_writer_close(&writer, NULL) == RT_OK);
    read_stream(f, &text);
    look_for_secret("record", form, &text);
    check_summary("summary", form, &record);
    check_reports(form, &record);
    rt_text_free(&text);
    rt_record_free(&record);
    rt_paths_free(&paths);

    /* A record from somewhere else that is not masked. */
    rt_record raw;
    memset(&raw, 0, sizeof raw);
    raw.header = header;
    raw.header.cwd = "/";
    raw.events = events;
    raw.count = count;
    raw.complete = true;
    check_summary("summary of a foreign record", form, &raw);
    check_reports(form, &raw);
}

int main(void) {
    for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
        const char *const argv[] = {forms[i], forms[i], "x", forms[i], NULL};
        test_events(forms[i], argv);
    }
    for (size_t i = 0; i < sizeof scripts / sizeof *scripts; i++) {
        const char *const shell[] = {"sh", "-c", scripts[i], NULL};
        const char *const remote[] = {"ssh", "host", scripts[i], NULL};
        test_events("x", shell);
        test_events("x", remote);
    }
    for (size_t i = 0; i < sizeof commands / sizeof *commands; i++) test_events("x", commands[i]);
    return failures ? 1 : 0;
}
