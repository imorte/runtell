/*
 * Turns the raw events of an observer into a record: numbers the processes, cleans
 * the paths, hides secrets.
 */
#ifndef RUNTELL_CLEAN_H
#define RUNTELL_CLEAN_H

#include "arena.h"
#include "map.h"
#include "paths.h"
#include "text.h"

#include "runtell/observer.h"
#include "runtell/record.h"

typedef struct rt_cleaner {
    rt_record *record;
    const rt_paths *paths;
    rt_arena arena;
    rt_text scratch;
    rt_map processes; /* system process id -> index in `numbers` */
    struct rt_known_process *numbers;
    size_t process_count;
    size_t process_capacity;
    size_t event_capacity;
    struct rt_string_set *strings;
    const char *session_dir;
    const char *library_dir;
    bool failed;
} rt_cleaner;

/*
 * Starts filling `out`. `header` is raw as well: its cwd and argv are cleaned here.
 * Runtell's own files, those in `session_dir` and `library_dir`, are left out of the
 * record. Both may be NULL. `paths` must live until rt_cleaner_end.
 */
void rt_cleaner_begin(rt_cleaner *c, rt_record *out, const rt_header *header,
                      const rt_paths *paths, const char *session_dir, const char *library_dir);

/* Pass this to rt_observer.run. */
rt_sink rt_cleaner_sink(rt_cleaner *c);

/*
 * Must be called after rt_cleaner_begin, whatever happened in between. With RT_OK the
 * caller frees the record with rt_record_free, otherwise it is already empty.
 */
rt_status rt_cleaner_end(rt_cleaner *c, const rt_run_result *result, rt_error *err);

#endif
