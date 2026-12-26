/*
 * What the timeline makes of reports that no real run would leave: a program can write
 * anything into its segments.
 */
#include "channel.h"
#include "segment.h"
#include "timeline.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void *segment;
static rt_timeline *timeline;

static void add(rt_event *e, uint64_t proc, uint64_t time_us) {
    e->proc = proc;
    e->time_us = time_us;
    if (!rt_segment_append(segment, e)) abort();
    rt_timeline_add(timeline, e);
}

static void add_start(rt_start_kind kind, uint64_t proc, uint64_t parent, uint64_t time_us) {
    rt_start start = {kind, false, parent, 0};
    rt_event e = {.type = RT_EVENT_PROCESS};
    e.u.process.parent = rt_start_encode(start);
    e.u.process.path = "/program";
    add(&e, proc, time_us);
}

static void count(void *context, const rt_event *event) {
    if (event->type == RT_EVENT_ENV) ++*(int *)context;
}

int main(int argc, char **argv) {
    char directory[PATH_MAX], path[PATH_MAX + 20];
    int seen = 0;
    if (argc != 2) return 2;
    snprintf(directory, sizeof directory, "%s/timeline.XXXXXX", argv[1]);
    segment = calloc(1, RT_SEGMENT_SIZE);
    timeline = rt_timeline_new();
    if (!segment || !timeline || !mkdtemp(directory)) return 2;
    rt_timeline_clear(timeline, 1);

    /* 2 is a fork of 3 and 3 one of 2, and both become other programs. */
    add_start(RT_START_SPAWN, 1, 0, 1);
    add_start(RT_START_SPAWN, 3, 1, 1);
    add_start(RT_START_FORK, 2, 3, 2);
    add_start(RT_START_FORK, 3, 2, 3);
    rt_event lookup = {.type = RT_EVENT_ENV, .u.env.name = "NAME"};
    add(&lookup, 2, 4);
    add_start(RT_START_EXEC, 2, 3, 5);
    add_start(RT_START_EXEC, 3, 2, 5);

    snprintf(path, sizeof path, "%s/x" RT_SEGMENT_SUFFIX, directory);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(segment, 1, RT_SEGMENT_SIZE, f) != RT_SEGMENT_SIZE || fclose(f) != 0) return 2;
    rt_sink sink = {count, &seen};
    rt_timeline_finish(timeline, 10);
    rt_timeline_replay(timeline, directory, 0, sink);
    unlink(path);
    rmdir(directory);
    rt_timeline_free(timeline);
    free(segment);
    printf("%d lookups\n", seen);
    return seen != 1;
}
