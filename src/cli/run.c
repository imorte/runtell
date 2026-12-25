#include "run.h"

#include "clean.h"
#include "platform.h"
#include "summary.h"

#include "runtell/observer.h"
#include "runtell/record.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int complain(const char *message) {
    fprintf(stderr, "runtell: %s\n", message);
    return RT_EXIT_FAILED;
}

static int complain_about_file(const char *file, const char *message) {
    fprintf(stderr, "runtell: %s: %s\n", file, message);
    return RT_EXIT_FAILED;
}

static rt_status show_summary(const rt_record *record, bool all, FILE *out, rt_error *err) {
    rt_summary_options options = {all, rt_terminal_begin(out)};
    rt_status status = rt_summary_print(record, &options, out, err);
    rt_terminal_end();
    return status;
}

/* ---- Running ---- */

static rt_status write_record(FILE *out, const rt_record *record, rt_error *err) {
    rt_writer writer;
    rt_status status = rt_writer_begin(&writer, out, &record->header, err);
    for (size_t i = 0; status == RT_OK && i < record->count; i++) {
        status = rt_writer_event(&writer, &record->events[i], err);
    }
    if (status == RT_OK) status = rt_writer_end(&writer, record->code, record->signal, err);
    return status;
}

static rt_status save(const char *path, const rt_record *record, rt_error *err) {
    rt_private_file file;
    rt_status status = rt_private_file_open(&file, path, err);
    if (status != RT_OK) return status;
    status = write_record(file.file, record, err);
    if (status != RT_OK) {
        rt_private_file_close(&file, false, NULL);
        return status;
    }
    return rt_private_file_close(&file, true, err);
}

/* A command can take an hour. Better to learn now that its record has nowhere to go. */
static rt_status check_output(const char *path, rt_error *err) {
    rt_private_file file;
    rt_status status = rt_private_file_open(&file, path, err);
    return status == RT_OK ? rt_private_file_close(&file, false, err) : status;
}

/* Runs the command with everything it needs around it. */
static rt_status record_command(const rt_observer *observer, const char *const *argv,
                                const rt_paths *paths, rt_record *record, rt_error *err) {
    char started[32] = "";
    char *session = NULL;
    char *cwd = rt_current_directory();
    char *library = rt_library_directory();
    time_t now = time(NULL);
    const struct tm *utc = gmtime(&now);
    if (utc) strftime(started, sizeof started, "%Y-%m-%dT%H:%M:%SZ", utc);

    rt_status status = RT_OK;
    if (!cwd) status = rt_fail(err, RT_ERR_IO, 0, "cannot tell the current directory");
    else if (!library) status = rt_fail(err, RT_ERR_IO, 0, "cannot find Runtell's own directory");
    else status = rt_session_create(&session, err);

    if (status == RT_OK) {
        rt_header header = {RT_FORMAT_VERSION, RUNTELL_VERSION, rt_os_name(), rt_arch_name(),
                            started, cwd, argv};
        rt_run_options options = {argv, session, library, false};
        rt_run_result result = {0, 0};
        rt_cleaner cleaner;
        rt_cleaner_begin(&cleaner, record, &header, paths, session, library);
        status = observer->run(&options, rt_cleaner_sink(&cleaner), &result, err);
        rt_status cleaned = rt_cleaner_end(&cleaner, &result, status == RT_OK ? err : NULL);
        if (status != RT_OK && cleaned == RT_OK) rt_record_free(record);
        if (status == RT_OK) status = cleaned;
        if (!rt_session_remove(session)) {
            fprintf(stderr, "runtell: cannot delete the temporary directory %s\n", session);
        }
    }
    free(session);
    free(library);
    free(cwd);
    return status;
}

int rt_run(const char *const *argv, const char *output, bool all) {
    rt_error err = {RT_OK, 0, ""};
    rt_record record;
    rt_paths paths;
    const rt_observer *observer = rt_observer_native();
    if (!observer) return complain("running commands on this system does not work yet");
    if (output && check_output(output, &err) != RT_OK) {
        return complain_about_file(output, err.message);
    }

    rt_hold_signals();
    memset(&paths, 0, sizeof paths);
    rt_find_places(&paths);
    rt_status status = record_command(observer, argv, &paths, &record, &err);
    rt_paths_free(&paths);
    if (status != RT_OK) {
        complain(err.message[0] ? err.message : "cannot run the command");
        return status == RT_ERR_NOT_FOUND      ? RT_EXIT_NOT_FOUND
               : status == RT_ERR_NOT_RUNNABLE ? RT_EXIT_NOT_RUNNABLE
                                               : RT_EXIT_FAILED;
    }

    int code = record.signal ? RT_EXIT_SIGNAL + record.signal : (int)record.code;
    rt_status saved = output ? save(output, &record, &err) : RT_OK;
    fputc('\n', stderr);
    rt_error summary_err = {RT_OK, 0, ""};
    status = show_summary(&record, all, stderr, &summary_err);
    /* If stderr is gone there is nobody to tell, and the command is not to blame. */
    if (status != RT_OK && status != RT_ERR_IO) code = complain(summary_err.message);
    if (saved != RT_OK) code = complain_about_file(output, err.message);
    rt_record_free(&record);
    return code;
}

/* ---- Showing ---- */

int rt_show(const char *path, bool all) {
    rt_error err = {RT_OK, 0, ""};
    rt_record record;
    FILE *in = fopen(path, "rb");
    if (!in) return complain_about_file(path, strerror(errno));
    rt_status status = rt_record_read(in, &record, &err);
    fclose(in);
    if (status != RT_OK) {
        if (!err.line) return complain_about_file(path, err.message);
        fprintf(stderr, "runtell: %s:%zu: %s\n", path, err.line, err.message);
        return RT_EXIT_FAILED;
    }
    status = show_summary(&record, all, stdout, &err);
    rt_record_free(&record);
    return status == RT_OK ? 0 : complain(err.message);
}
