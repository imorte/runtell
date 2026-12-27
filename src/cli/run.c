#include "run.h"

#include "clean.h"
#include "diff.h"
#include "platform.h"
#include "report.h"
#include "secrets.h"
#include "summary.h"
#include "text.h"

#include "runtell/observer.h"
#include "runtell/record.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* What we print can end up in the log of a build server, like everything else. */
static int complain(const char *message) {
    rt_text masked = {0};
    rt_mask_string(message, &masked);
    fprintf(stderr, "runtell: %s\n", masked.failed ? "out of memory" : rt_text_string(&masked));
    rt_text_free(&masked);
    return RT_EXIT_FAILED;
}

/*
 * A message can quote what it is about. In `mysql -px: command not found` nothing tells the
 * command from the rest, so it is masked before it is put back.
 */
static int complain_about_command(const rt_error *err, const char *const *argv) {
    const char *message = err->message[0] ? err->message : "cannot run the command";
    const char *command = argv[0];
    size_t length = strlen(command);
    const char *quoted = length ? strstr(message, command) : NULL;
    /* A long message is cut off, perhaps in the middle of the command. */
    if (!quoted && strlen(message) == sizeof err->message - 1) {
        quoted = strchr(message, command[0]);
        while (quoted && strncmp(quoted, command, strlen(quoted)) != 0) {
            quoted = strchr(quoted + 1, command[0]);
        }
    }
    if (!quoted) return complain(message);
    rt_mask_state state = {0};
    rt_text text = {0};
    size_t rest = strlen(quoted);
    rt_text_add(&text, message, (size_t)(quoted - message));
    rt_mask_argument(&state, command, &text);
    if (rest > length) rt_text_put(&text, quoted + length);
    complain(text.failed ? "cannot run the command" : rt_text_string(&text));
    rt_text_free(&text);
    return RT_EXIT_FAILED;
}

static int complain_about_file(const char *file, const char *message) {
    rt_text text = {0};
    rt_text_format(&text, "%s: %s", file, message);
    complain(text.failed ? message : rt_text_string(&text));
    rt_text_free(&text);
    return RT_EXIT_FAILED;
}

static rt_status show_summary(const rt_record *record, bool all, const rt_run_result *result,
                              FILE *out, rt_error *err) {
    rt_summary_options options = {all, rt_terminal_begin(out), result, 0};
    rt_status status = rt_summary_print(record, &options, out, err);
    rt_terminal_end();
    return status;
}

/* ---- Running ---- */

static bool ends_with_gz(const char *path) {
    const size_t length = strlen(path);
    const char *end = path + length - (length > 3 ? 3 : 0);
    return end[0] == '.' && (end[1] == 'g' || end[1] == 'G') && (end[2] == 'z' || end[2] == 'Z');
}

static rt_status write_record(FILE *out, bool compressed, const rt_record *record,
                              rt_error *err) {
    rt_writer writer;
    rt_status status = rt_writer_begin(&writer, out, compressed, &record->header, err);
    for (size_t i = 0; status == RT_OK && i < record->count; i++) {
        status = rt_writer_event(&writer, &record->events[i], err);
    }
    for (size_t i = 0; status == RT_OK && i < record->content_count; i++) {
        status = rt_writer_content(&writer, &record->contents[i], err);
    }
    /* Without the last line the record says itself that it was cut short. */
    if (status == RT_OK && record->complete) {
        status = rt_writer_end(&writer, record->code, record->signal, err);
    }
    const rt_status closed = rt_writer_close(&writer, status == RT_OK ? err : NULL);
    return status == RT_OK ? closed : status;
}

static rt_status save(rt_output *output, const char *path, const rt_record *record,
                      rt_error *err) {
    rt_status status = rt_output_open(output, err);
    if (status == RT_OK) status = write_record(output->file, ends_with_gz(path), record, err);
    if (status == RT_OK) return rt_output_close(output, true, err);
    rt_output_close(output, false, NULL);
    return status;
}

/* All of them together must not take longer than people are willing to wait. */
#define MOST_TO_READ ((uint64_t)1024 * 1024 * 1024)
#define MOST_SECONDS 10
#define SMALL_FILE ((uint64_t)1024 * 1024)

/*
 * What the files were like that the command has used, for comparing this run with another. The
 * small ones come first: settings and sources tell more than large files with data. What is too
 * much gets no hash, only its size.
 */
static void look_into_files(rt_cleaner *cleaner) {
    const time_t start = time(NULL);
    uint64_t total = 0;
    for (int large = 0; large < 2; large++) {
        for (size_t i = 0; i < cleaner->files.count; i++) {
            const rt_content_file *file = &cleaner->files.list[i];
            const bool whole = file->way == RT_CONTENT_WHOLE;
            char hash[RT_CONTENT_DIGITS + 1];
            uint64_t size;
            if (file->changed || !rt_measure_file(file->raw, false, &size, NULL)) continue;
            const uint64_t amount = rt_content_amount(size, whole);
            if ((amount > SMALL_FILE) != (large == 1)) continue;
            bool has_hash = file->way != RT_CONTENT_SIZE_ONLY && total + amount <= MOST_TO_READ &&
                            time(NULL) - start <= MOST_SECONDS;
            if (has_hash) {
                total += amount;
                has_hash = rt_measure_file(file->raw, whole, &size, hash);
            }
            rt_cleaner_add_content(cleaner, file->path, size, has_hash ? hash : NULL);
        }
    }
}

/*
 * Runs the command with everything it needs around it. An error means that the command was
 * not started; what goes wrong later is only reported.
 */
static rt_status record_command(const rt_observer *observer, const char *const *argv,
                                bool looks_into_files, rt_record *record, rt_run_result *result,
                                rt_error *err) {
    char started[32] = "";
    rt_session session = {NULL, NULL, 0};
    char *cwd = rt_current_directory();
    char *library = rt_library_directory();
    rt_paths paths;
    rt_cleaner cleaner;
    time_t now = time(NULL);
    const struct tm *utc = gmtime(&now);
    if (utc) strftime(started, sizeof started, "%Y-%m-%dT%H:%M:%SZ", utc);
    memset(&paths, 0, sizeof paths);
    rt_find_places(&paths);

    rt_status status = RT_OK;
    if (!library) status = rt_fail(err, RT_ERR_IO, 0, "cannot find Runtell's own directory");
    else status = rt_session_create(&session, err);
    bool has_session = status == RT_OK;
    if (status == RT_OK) {
        rt_header header = {RT_FORMAT_VERSION, RUNTELL_VERSION, rt_os_name(), rt_arch_name(),
                            started, observer->watches,
                            cwd ? cwd : ".", argv}; /* it may have been deleted */
        status = rt_cleaner_begin(&cleaner, record, &header, &paths, session.path, library, err);
    }
    if (status == RT_OK) {
        rt_run_options options = {argv, session.directory, library};
        rt_error late = {RT_OK, 0, ""};
        if (looks_into_files) rt_cleaner_keep_files(&cleaner);
        status = observer->run(&options, rt_cleaner_sink(&cleaner), result, err);
        if (status == RT_OK) rt_survive_write_errors();
        if (status == RT_OK && looks_into_files) look_into_files(&cleaner);
        if (rt_cleaner_end(&cleaner, result, &late) != RT_OK && status == RT_OK) {
            complain(late.message);
        }
        if (status != RT_OK) rt_record_free(record);
    }
    if (has_session && !rt_session_remove(&session)) {
        complain("cannot delete all temporary files, the next run will try again");
    }
    rt_paths_free(&paths);
    free(library);
    free(cwd);
    return status;
}

int rt_run(const char *const *argv, const char *output_path, bool all) {
    rt_error err = {RT_OK, 0, ""};
    rt_output output;
    rt_record record;
    rt_run_result result = {0, 0};
    const rt_observer *observer = rt_observer_native();
    if (!observer) return complain("running commands on this system does not work yet");
    /* A command can take an hour. Better to learn now that its record has nowhere to go. */
    if (output_path && rt_output_check(&output, output_path, &err) != RT_OK) {
        return complain_about_file(output_path, err.message);
    }

    rt_hold_signals();
    rt_status status = record_command(observer, argv, output_path != NULL, &record, &result, &err);
    if (status != RT_OK) {
        if (output_path) rt_output_close(&output, false, NULL);
        complain_about_command(&err, argv);
        return status == RT_ERR_NOT_FOUND      ? RT_EXIT_NOT_FOUND
               : status == RT_ERR_NOT_RUNNABLE ? RT_EXIT_NOT_RUNNABLE
                                               : RT_EXIT_FAILED;
    }

    /* The command has run. Whatever fails now, its exit code is what counts. */
    rt_status saved = output_path ? save(&output, output_path, &record, &err) : RT_OK;
    rt_error summary_err = {RT_OK, 0, ""};
    fputc('\n', stderr);
    status = show_summary(&record, all, &result, stderr, &summary_err);
    if (status != RT_OK) complain(summary_err.message);
    if (saved != RT_OK) complain_about_file(output_path, err.message);
    rt_record_free(&record);
    return result.signal ? RT_EXIT_SIGNAL + result.signal : (int)result.code;
}

/* ---- Showing ---- */

/* `command` is what the user has typed, in case they meant a program of that name. */
static bool read_file(const char *path, const char *command, rt_record *record) {
    rt_error err = {RT_OK, 0, ""};
    FILE *in = fopen(path, "rb");
    if (!in) {
        complain_about_file(path, strerror(errno));
        return false;
    }
    rt_status status = rt_record_read(in, record, &err);
    fclose(in);
    if (status == RT_OK) return true;
    if (!err.line) {
        complain_about_file(path, err.message);
        return false;
    }
    rt_text message = {0};
    if (err.line == 1 && status == RT_ERR_FORMAT) {
        rt_text_format(&message, "this is not a Runtell record (line 1: %s)", err.message);
        complain_about_file(path, message.failed ? err.message : rt_text_string(&message));
        fprintf(stderr,
                "To make one: runtell -o FILE <command>\n"
                "To run a command that is called %s: runtell -- %s ...\n", command, command);
    } else {
        rt_text_format(&message, "%s:%zu", path, err.line);
        complain_about_file(message.failed ? path : rt_text_string(&message), err.message);
    }
    rt_text_free(&message);
    return false;
}

/* `second` is NULL for a single run. */
static rt_status make_page(const rt_record *first, const rt_record *second,
                           const char *const names[2], const char *path, bool *differs,
                           rt_error *err) {
    const rt_report_options options = {{names[0], names[1]}, RUNTELL_VERSION};
    rt_output output;
    rt_text page = {0};
    for (int i = 0; i < 2; i++) {
        if (names[i] && rt_is_same_file(names[i], path)) {
            return rt_fail(err, RT_ERR_IO, 0, "this is the record, the page needs another name");
        }
    }
    rt_status status = rt_output_check(&output, path, err);
    if (status != RT_OK) return status;
    rt_survive_write_errors();
    status = second ? rt_report_diff(first, second, &options, &page, differs, err)
                    : rt_report_show(first, &options, &page, err);
    if (status == RT_OK) status = rt_output_open(&output, err);
    if (status == RT_OK && (fwrite(page.data, 1, page.length, output.file) != page.length ||
                            fflush(output.file) != 0)) {
        status = rt_fail(err, RT_ERR_IO, 0, "cannot write the page: %s", strerror(errno));
    }
    rt_text_free(&page);
    if (status == RT_OK) return rt_output_close(&output, true, err);
    rt_output_close(&output, false, NULL);
    return status;
}

int rt_show(const char *path, bool all, const char *html) {
    rt_error err = {RT_OK, 0, ""};
    rt_record record;
    const char *const names[2] = {path, NULL};
    if (!read_file(path, "show", &record)) return RT_EXIT_FAILED;
    rt_status status = html ? make_page(&record, NULL, names, html, NULL, &err)
                            : show_summary(&record, all, NULL, stdout, &err);
    rt_record_free(&record);
    if (status == RT_OK) return 0;
    return html ? complain_about_file(html, err.message) : complain(err.message);
}

int rt_diff(const char *a, const char *b, bool all, const char *html) {
    rt_error err = {RT_OK, 0, ""};
    rt_record first, second;
    bool differs = false;
    if (!read_file(a, "diff", &first)) return RT_EXIT_FAILED;
    if (!read_file(b, "diff", &second)) {
        rt_record_free(&first);
        return RT_EXIT_FAILED;
    }
    rt_status status;
    if (html) {
        const char *const names[2] = {a, b};
        status = make_page(&first, &second, names, html, &differs, &err);
    } else {
        rt_diff_options options = {all, rt_terminal_begin(stdout), {a, b}};
        status = rt_diff_print(&first, &second, &options, stdout, &differs, &err);
        rt_terminal_end();
    }
    rt_record_free(&first);
    rt_record_free(&second);
    if (status == RT_OK) return differs ? 1 : 0;
    return html ? complain_about_file(html, err.message) : complain(err.message);
}
