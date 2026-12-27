/*
 * Runs a command under this system's observer and saves the events exactly as
 * they were reported: system process ids, full paths, nothing hidden. For testing
 * observers without the rest of Runtell.
 *
 * usage: observe <library dir> <empty session dir> <output.rec> <command> [arguments]
 *
 * Exits with 0 if the command was started, whatever its own exit code: that one is
 * in the last line of the record.
 */
#include "runtell/observer.h"
#include "runtell/record.h"

#include <stdio.h>
#ifndef _WIN32
#include <fcntl.h>
#endif

typedef struct output {
    rt_writer writer;
    rt_status status;
    rt_error err;
} output;

static void save(void *context, const rt_event *event) {
    output *o = context;
    if (o->status == RT_OK) o->status = rt_writer_event(&o->writer, event, &o->err);
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: observe <library dir> <session dir> <output.rec> <command>...\n");
        return 125;
    }
    const rt_observer *observer = rt_observer_native();
    if (!observer) {
        fprintf(stderr, "observe: no observer for this system\n");
        return 125;
    }
    FILE *f = fopen(argv[3], "wb");
    if (!f) {
        perror(argv[3]);
        return 125;
    }
#ifndef _WIN32
    fcntl(fileno(f), F_SETFD, FD_CLOEXEC); /* some programs show which numbers are taken */
#endif
    const char *const *command = (const char *const *)(argv + 4);
    rt_header header = {RT_FORMAT_VERSION, "test", "raw", "raw", "raw", observer->watches, ".",
                        command};
    rt_run_options options = {command, argv[2], argv[1]};
    rt_run_result result = {0, 0};
    output o = {{NULL, 0}, RT_OK, {RT_OK, 0, ""}};
    rt_sink sink = {save, &o};

    o.status = rt_writer_begin(&o.writer, f, false, &header, &o.err);
    if (o.status == RT_OK) {
        rt_error err = {RT_OK, 0, ""};
        rt_status status = observer->run(&options, sink, &result, &err);
        if (status != RT_OK) {
            fprintf(stderr, "observe: %s\n", err.message);
            rt_writer_close(&o.writer, NULL);
            fclose(f);
            return status == RT_ERR_NOT_FOUND ? 127 : status == RT_ERR_NOT_RUNNABLE ? 126 : 125;
        }
    }
    if (o.status == RT_OK) {
        o.status = rt_writer_end(&o.writer, result.code, rt_signal_name(result.signal), &o.err);
    }
    if (rt_writer_close(&o.writer, o.status == RT_OK ? &o.err : NULL) != RT_OK) {
        o.status = RT_ERR_IO;
    }
    fclose(f);
    if (o.status != RT_OK) fprintf(stderr, "observe: %s\n", o.err.message);
    return o.status == RT_OK ? 0 : 125;
}
