#include "made.h"

#include <stdlib.h>
#include <string.h>

/* ---- Patterns ---- */

typedef enum kind { KIND_OTHER, KIND_LOWER, KIND_UPPER, KIND_DIGIT } kind;

static kind kind_of(char c) {
    return c >= 'a' && c <= 'z'   ? KIND_LOWER
           : c >= 'A' && c <= 'Z' ? KIND_UPPER
           : c >= '0' && c <= '9' ? KIND_DIGIT
                                  : KIND_OTHER;
}

/* Like `MainActivity` or `CMakeFiles`: at least three small letters in a row, and no digits. */
static bool is_camel_case(const char *s, size_t length) {
    size_t small = 0;
    for (size_t i = 0; i < length; i++) {
        kind k = kind_of(s[i]);
        if (k == KIND_DIGIT) return false;
        if (k == KIND_LOWER) small++;
        else if (small && small < 3) return false;
        else small = 0;
    }
    return !small || small >= 3;
}

/* `s` consists of letters and digits. */
static bool looks_random(const char *s, size_t length, bool temporary) {
    size_t changes = 0;
    bool digits = false, letters = false;
    if (length < 6) return false;
    if (temporary) return true;
    for (size_t i = 0; i < length; i++) {
        kind k = kind_of(s[i]);
        if (k == KIND_DIGIT) digits = true;
        else letters = true;
        if (i && k != kind_of(s[i - 1])) changes++;
    }
    if (digits && letters) return changes >= 2;
    return changes >= 2 && !is_camel_case(s, length);
}

/* 7bb52497-3984-4af9-b376-66945e567222 */
#define UUID_LENGTH 36

static bool is_uuid(const char *s, size_t length) {
    if (length < UUID_LENGTH) return false;
    for (size_t i = 0; i < UUID_LENGTH; i++) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : !s[i] || !strchr("0123456789abcdefABCDEF", s[i])) return false;
    }
    return length == UUID_LENGTH || kind_of(s[UUID_LENGTH]) == KIND_OTHER;
}

/*
 * The numbers in a part with letters: `26T13` and `955Z` in a date, `1092ms`, `pid1234`. The one
 * in `utf8` says something.
 */
static bool put_numbers(const char *s, size_t length, rt_text *out) {
    bool replaced = false;
    for (size_t i = 0; i < length;) {
        size_t digits = 0, letters = 0;
        while (i + digits < length && kind_of(s[i + digits]) == KIND_DIGIT) digits++;
        const char *after = s + i + digits;
        while (i + digits + letters < length && kind_of(after[letters]) != KIND_DIGIT) letters++;
        const bool time = letters == 1 && (*after == 'T' || *after == 'Z' || *after == 's');
        const bool unit = time || (letters == 2 && strncmp(after, "ms", 2) == 0);
        const bool counts = i >= 3 && digits >= 2 && !letters;
        if (digits && (unit || counts || (i > 0 && s[i - 1] == 'T' && !letters))) {
            rt_text_putc(out, '#');
            replaced = true;
        } else {
            rt_text_add(out, s + i, digits);
        }
        rt_text_add(out, after, letters);
        i += digits + letters;
    }
    return replaced;
}

bool rt_made_pattern(const char *name, size_t length, bool temporary, rt_text *out) {
    bool replaced = false;
    for (size_t i = 0; i < length;) {
        size_t n = 0, digits = 0;
        if (is_uuid(name + i, length - i)) {
            rt_text_put(out, "*uuid");
            replaced = true;
            i += UUID_LENGTH;
            continue;
        }
        /* mkstemp of some systems also uses `_`. */
        while (i + n < length &&
               (kind_of(name[i + n]) != KIND_OTHER || (temporary && name[i + n] == '_'))) {
            digits += kind_of(name[i + n]) == KIND_DIGIT;
            n++;
        }
        if (n == 0) {
            rt_text_putc(out, name[i++]);
            continue;
        }
        if (digits == n) {
            rt_text_putc(out, '#');
            replaced = true;
        } else if (looks_random(name + i, n, temporary)) {
            rt_text_putc(out, '*');
            replaced = true;
        } else {
            replaced |= put_numbers(name + i, n, out);
        }
        i += n;
    }
    return replaced;
}

/* ---- Collecting ---- */

/* Days since some day long ago, or -1. `s` starts like 2026-12-26 or 2026_12_26. */
static long day_of(const char *s) {
    static const char form[] = "dddd-dd-dd";
    long numbers[3] = {0, 0, 0};
    int field = 0;
    for (size_t n = 0; form[n]; n++) {
        if (form[n] != 'd') {
            if (!s[n] || !strchr("-_/.", s[n])) return -1;
            field++;
        } else if (kind_of(s[n]) == KIND_DIGIT) {
            numbers[field] = numbers[field] * 10 + (s[n] - '0');
        } else {
            return -1;
        }
    }
    /* Every month has 31 days here, which is good enough for "the day before". */
    return (numbers[0] * 12 + numbers[1]) * 31 + numbers[2];
}

static bool is_temporary_place(const char *path, size_t length) {
    static const char *const places[] = {"$TMP", "/tmp", "/var/tmp"};
    for (size_t i = 0; i < sizeof places / sizeof *places; i++) {
        if (length == strlen(places[i]) && strncmp(path, places[i], length) == 0) return true;
    }
    return false;
}

static uint64_t hash_name(const char *name, size_t length) {
    return rt_hash(0, name, length);
}

static void add_pattern(rt_made *made, const char *name, size_t length, const char *pattern) {
    if (made->pattern_count == made->pattern_capacity) {
        size_t bigger = made->pattern_capacity ? made->pattern_capacity * 2 : 64;
        const char **patterns = realloc((void *)made->patterns, bigger * sizeof *patterns);
        if (!patterns) {
            made->failed = true;
            return;
        }
        made->patterns = patterns;
        made->pattern_capacity = bigger;
    }
    size_t *index = rt_map_add(&made->names, hash_name(name, length), made->pattern_count);
    if (!index) {
        made->failed = true;
    } else {
        *index = made->pattern_count;
        made->patterns[made->pattern_count++] = pattern;
    }
}

/* Where the extensions begin, but not the dot at the start of a hidden file. */
static size_t length_of_stem(const char *name, size_t length) {
    for (size_t i = 1; i < length; i++) {
        if (name[i] == '.') return i;
    }
    return length;
}

/* In an argument `1` or `page-2` can be anything, and not the file of that name. */
static bool is_unmistakable(const char *name, size_t length, const char *pattern) {
    size_t digits = 0;
    if (strchr(pattern, '*')) return true;
    for (size_t i = 0; i < length && digits < 3; i++) {
        digits = kind_of(name[i]) == KIND_DIGIT ? digits + 1 : 0;
    }
    return digits == 3;
}

/*
 * Programs also use the name without `.dir` or `.log`. If the pattern has the same end, what is
 * before that belongs together, too.
 */
static void set_pattern(rt_made *made, rt_node *node, const char *pattern) {
    size_t stem = length_of_stem(node->name, node->name_length);
    size_t rest = node->name_length - stem, length = strlen(pattern);
    node->origin = rt_tree_keep(&made->tree, pattern);
    if (!node->origin || !is_unmistakable(node->name, node->name_length, pattern)) return;
    add_pattern(made, node->name, node->name_length, node->origin);
    if (!rest || length <= rest) return;
    if (memcmp(pattern + length - rest, node->name + stem, rest) != 0) return;
    rt_text shorter = {0};
    rt_text_add(&shorter, pattern, length - rest);
    const char *kept = rt_tree_keep(&made->tree, rt_text_string(&shorter));
    if (shorter.failed) made->failed = true;
    rt_text_free(&shorter);
    if (kept) add_pattern(made, node->name, stem, kept);
}

static void add_made(rt_made *made, const char *path) {
    rt_text pattern = {0};
    rt_node *node = rt_tree_find(&made->tree, path);
    if (node && node->flags) return;
    node = rt_tree_add(&made->tree, path);
    if (!node) return;
    node->flags = 1;
    size_t before = strlen(path) - node->name_length;
    bool temporary = before && is_temporary_place(path, before - 1);
    if (rt_made_pattern(node->name, node->name_length, temporary, &pattern)) {
        set_pattern(made, node, rt_text_string(&pattern));
    }
    if (pattern.failed) made->failed = true;
    rt_text_free(&pattern);
}

/*
 * The first thing that happens to a path decides: one that is written or made before anything
 * else was found there is new. `seen` has all others.
 */
static void on_file(rt_made *made, rt_tree *seen, const rt_event *e) {
    const char *path = e->u.file.path;
    const rt_result result = e->u.file.result;
    /* `mkdir -p` tries all directories above, and an error says that one was there already. */
    const bool makes = e->u.file.op == RT_FILE_MKDIR
                           ? result == RT_RESULT_OK || result == RT_RESULT_MISSING
                           : e->u.file.op == RT_FILE_WRITE && e->u.file.existed != RT_EXISTED_YES;
    if (e->u.file.op == RT_FILE_RENAME && result == RT_RESULT_OK &&
        e->u.file.existed != RT_EXISTED_YES) {
        const rt_node *target = rt_tree_find(seen, e->u.file.to);
        if (!target || !target->flags) add_made(made, e->u.file.to);
    }
    if (makes) {
        const rt_node *node = rt_tree_find(seen, path);
        if (!node || !node->flags) add_made(made, path);
    } else if (result != RT_RESULT_MISSING) {
        const rt_node *own = rt_tree_find(&made->tree, path);
        if (own && own->flags) return;
        rt_node *node = rt_tree_add(seen, path);
        if (node) node->flags = 1;
    }
}

/* Systems choose ports from here on for programs that do not care. */
#define FIRST_CHOSEN_PORT 32768

rt_status rt_made_collect(rt_made *made, const rt_record *record, rt_error *err) {
    rt_tree seen;
    memset(made, 0, sizeof *made);
    made->day = day_of(record->header.started);
    rt_tree_init(&made->tree);
    rt_tree_init(&seen);
    for (size_t i = 0; i < record->count && !made->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type == RT_EVENT_FILE) {
            on_file(made, &seen, e);
        } else if (e->type == RT_EVENT_NET && e->u.net.op == RT_NET_LISTEN &&
                   e->u.net.port >= FIRST_CHOSEN_PORT) {
            if (!rt_map_add(&made->ports, (uint64_t)e->u.net.port, 0)) made->failed = true;
        }
    }
    if (seen.failed || made->tree.failed) made->failed = true;
    rt_tree_free(&seen);
    return made->failed ? rt_fail(err, RT_ERR_NOMEM, 0, "out of memory") : RT_OK;
}

void rt_made_free(rt_made *made) {
    rt_tree_free(&made->tree);
    rt_map_free(&made->names);
    rt_map_free(&made->ports);
    free((void *)made->patterns);
    memset(made, 0, sizeof *made);
}

/* ---- Two runs next to each other ---- */

#define SHORTEST_PART 5

typedef struct place {
    rt_node *node;
    uint32_t depth;
} place;

typedef struct places {
    rt_made *made;
    place *list; /* all nodes, those nearest to the top first */
    size_t count;
    size_t next;
    uint64_t *keys; /* by id of a node: hash of its path with patterns */
    rt_map present; /* keys of this level */
    rt_map parts;   /* names with one part taken out -> does that part look made up? */
} places;

static void add_place(void *context, rt_node *node, const char *path) {
    places *p = context;
    place new_one = {node, 1};
    (void)path;
    for (const rt_node *up = node->parent; up && up->parent; up = up->parent) new_one.depth++;
    p->list[p->count++] = new_one;
}

static int by_depth(const void *a, const void *b) {
    const place *x = a, *y = b;
    if (x->depth != y->depth) return x->depth < y->depth ? -1 : 1;
    return x->node->id < y->node->id ? -1 : x->node->id > y->node->id;
}

static bool begin_places(places *p, rt_made *made) {
    memset(p, 0, sizeof *p);
    p->made = made;
    p->list = malloc((made->tree.count + 1) * sizeof *p->list);
    p->keys = calloc((size_t)made->tree.next_id + 1, sizeof *p->keys);
    if (!p->list || !p->keys) return false;
    rt_tree_walk(&made->tree, add_place, p);
    if (p->count) qsort(p->list, p->count, sizeof *p->list, by_depth);
    return !made->tree.failed;
}

static void free_places(places *p) {
    free(p->list);
    free(p->keys);
    rt_map_free(&p->present);
    rt_map_free(&p->parts);
}

static const char *shown_name(const rt_node *node) {
    return node->origin ? node->origin : node->name;
}

static size_t shown_length(const rt_node *node) {
    return node->origin ? strlen(node->origin) : node->name_length;
}

static uint64_t key_of(const places *p, const rt_node *node) {
    uint64_t parent = node->parent ? p->keys[node->parent->id] : 0;
    return rt_hash(rt_hash(0, &parent, sizeof parent), shown_name(node), shown_length(node));
}

/* No file system has longer names, and no real one has more parts. */
#define LONGEST_NAME 255
#define MOST_PARTS 16

/* The next part of letters and digits that is long enough. */
static bool next_part(const rt_node *node, size_t *start, size_t *size) {
    size_t i = *start + *size;
    while (i < node->name_length) {
        size_t n = 0;
        while (i + n < node->name_length && kind_of(node->name[i + n]) != KIND_OTHER) n++;
        *start = i;
        *size = n;
        if (n >= SHORTEST_PART) return true;
        i += n + 1;
    }
    return false;
}

/* It has a digit, or a capital letter after a small one. */
static bool looks_odd(const char *part, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (kind_of(part[i]) == KIND_DIGIT) return true;
        if (i && kind_of(part[i]) == KIND_UPPER && kind_of(part[i - 1]) == KIND_LOWER) return true;
    }
    return false;
}

/*
 * The pattern of a name if one part of it is made up, whatever it looks like. To be compared with
 * others the part must have the same length.
 */
static void put_with_part(const rt_node *node, size_t start, size_t size, bool to_compare,
                          rt_text *out) {
    rt_made_pattern(node->name, start, false, out);
    if (to_compare) rt_text_format(out, "*%zu", size);
    else rt_text_putc(out, '*');
    rt_made_pattern(node->name + start + size, node->name_length - start - size, false, out);
}

/* What to do with the parts of the names on one level. */
typedef enum pass {
    PASS_COLLECT, /* those of names that only one run has, or that look made up */
    PASS_CONFIRM, /* which of them the other run has as well */
    PASS_REPLACE, /* in all names, or some would get another pattern */
    PASS_COUNT
} pass;

static bool visit_parts(places sides[2], int side, rt_node *node, pass what, rt_map *confirmed) {
    places *p = &sides[side];
    const uint64_t parent = node->parent ? p->keys[node->parent->id] : 0;
    size_t start = 0, size = 0;
    rt_text pattern = {0};
    bool ok = true, done = false;
    if (!node->flags || node->name_length > LONGEST_NAME) return true;
    /* What looks made up by itself can explain something in the other run that does not. */
    if (what != PASS_REPLACE && !node->origin &&
        rt_map_find(&sides[!side].present, p->keys[node->id])) {
        return true;
    }
    for (int i = 0; i < MOST_PARTS && ok && !done && next_part(node, &start, &size); i++) {
        const bool odd = looks_odd(node->name + start, size);
        rt_text_clear(&pattern);
        put_with_part(node, start, size, true, &pattern);
        const uint64_t key = rt_hash(rt_hash(0, &parent, sizeof parent), rt_text_string(&pattern),
                                     pattern.length);
        if (what == PASS_COLLECT) {
            size_t *known = rt_map_add(&p->parts, key, odd);
            if (known) *known |= odd;
            ok = known != NULL;
        } else if (what == PASS_CONFIRM) {
            const size_t *other = rt_map_find(&sides[!side].parts, key);
            if (other && (*other || odd)) ok = rt_map_add(confirmed, key, 1) != NULL;
        } else if (rt_map_find(confirmed, key)) {
            rt_text_clear(&pattern);
            put_with_part(node, start, size, false, &pattern);
            set_pattern(p->made, node, rt_text_string(&pattern));
            p->keys[node->id] = key_of(p, node);
            done = true;
        }
    }
    ok = ok && !pattern.failed;
    rt_text_free(&pattern);
    return ok;
}

static bool match_level(places sides[2], uint32_t depth) {
    size_t ends[2];
    rt_map confirmed = {NULL, 0, 0};
    bool ok = true;
    for (int i = 0; i < 2; i++) {
        places *p = &sides[i];
        rt_map_free(&p->present);
        rt_map_free(&p->parts);
        for (ends[i] = p->next; ends[i] < p->count && p->list[ends[i]].depth == depth; ends[i]++) {
            const rt_node *node = p->list[ends[i]].node;
            p->keys[node->id] = key_of(p, node);
            if (!rt_map_add(&p->present, p->keys[node->id], 0)) return false;
        }
    }
    for (int what = 0; what < PASS_COUNT && ok; what++) {
        for (int i = 0; i < 2 && ok; i++) {
            for (size_t k = sides[i].next; k < ends[i] && ok; k++) {
                ok = visit_parts(sides, i, sides[i].list[k].node, (pass)what, &confirmed);
            }
        }
    }
    rt_map_free(&confirmed);
    sides[0].next = ends[0];
    sides[1].next = ends[1];
    return ok;
}

rt_status rt_made_match(rt_made *a, rt_made *b, rt_error *err) {
    places sides[2];
    memset(sides, 0, sizeof sides);
    bool ok = begin_places(&sides[0], a) && begin_places(&sides[1], b);
    for (uint32_t depth = 1; ok; depth++) {
        if (sides[0].next == sides[0].count || sides[1].next == sides[1].count) break;
        ok = match_level(sides, depth);
    }
    free_places(&sides[0]);
    free_places(&sides[1]);
    if (ok && !a->failed && !b->failed && !a->tree.failed && !b->tree.failed) return RT_OK;
    return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
}

/* ---- Asking ---- */

bool rt_is_temporary_place(const char *path) {
    if (!path[0]) return false;
    for (size_t i = 1; path[i]; i++) {
        if (path[i] == '/' && is_temporary_place(path, i)) return true;
    }
    return is_temporary_place(path, strlen(path));
}

bool rt_made_by_run(const rt_made *made, const char *path) {
    const rt_node *node = &made->tree.top;
    for (size_t depth = 1; (node = rt_tree_step(&made->tree, node, &path, depth)); depth++) {
        if (node->flags) return true;
        if (!*path) break;
        path++;
    }
    return false;
}

bool rt_made_path(const rt_made *made, const char *path, rt_text *out) {
    const rt_node *node = &made->tree.top;
    bool replaced = false;
    for (size_t depth = 1; *path; depth++) {
        const char *name = path;
        node = rt_tree_step(&made->tree, node, &path, depth);
        if (!node) {
            rt_text_put(out, path);
            break;
        }
        if (node->origin) {
            rt_text_put(out, node->origin);
            replaced = true;
        } else {
            rt_text_add(out, name, node->name_length);
        }
        if (*path == '/') rt_text_putc(out, *path++);
    }
    return replaced;
}

static bool is_name_character(char c) {
    return kind_of(c) != KIND_OTHER || c == '_' || c == '-' || c == '.' || c == '+';
}

static bool is_port(const rt_made *made, const char *s, size_t length) {
    int port = 0;
    if (length != 5) return false;
    for (size_t i = 0; i < length; i++) {
        if (kind_of(s[i]) != KIND_DIGIT) return false;
        port = port * 10 + (s[i] - '0');
    }
    return rt_made_port(made, port);
}

/* A name can be anywhere: `-o$TMP/ccX.o`, `open("$TMP/app-x/child")`. */
bool rt_made_argument(const rt_made *made, const char *argument, rt_text *out) {
    bool replaced = false;
    while (*argument) {
        size_t n = 0;
        while (is_name_character(argument[n])) n++;
        if (n == 0) {
            rt_text_putc(out, *argument++);
            continue;
        }
        const size_t *index = rt_map_find(&made->names, hash_name(argument, n));
        if (is_port(made, argument, n)) {
            rt_text_put(out, "#port");
            replaced = true;
        } else if (index) {
            rt_text_put(out, made->patterns[*index]);
            replaced = true;
        } else {
            rt_text_add(out, argument, n);
        }
        argument += n;
    }
    return replaced;
}

/*
 * The length of the date and the time after it if that is about when the run was. The record has
 * the time of Greenwich, so it can be the day before or after. Otherwise 0: somebody has chosen
 * that date.
 */
static size_t length_of_today(const rt_made *made, const char *s) {
    long day = day_of(s);
    size_t n = 10;
    if (day < 0 || made->day < 0 || day < made->day - 4 || day > made->day + 4) return 0;
    while (s[n] && (kind_of(s[n]) == KIND_DIGIT || strchr("TZ:-_.,+", s[n]))) n++;
    return n;
}

#define LONG_NUMBER 5

/* 16384, 50000: people like round numbers, and those of processes are hardly ever round. */
static bool is_round(const char *s, size_t length) {
    unsigned long long number = 0;
    if (length > 15) return false;
    for (size_t i = 0; i < length; i++) number = number * 10 + (unsigned)(s[i] - '0');
    return number % 100 == 0 || number % 1024 == 0;
}

/* Stricter than looks_random, which knows that a run has made up the name. */
static bool is_random_argument(const char *s, size_t length) {
    size_t changes = 0, digits = 0, hex = 0;
    for (size_t i = 0; i < length; i++) {
        digits += kind_of(s[i]) == KIND_DIGIT;
        hex += strchr("0123456789abcdefABCDEF", s[i]) != NULL;
        changes += i && kind_of(s[i]) != kind_of(s[i - 1]);
    }
    if (hex == length && length >= 16) return digits > 0;
    if (digits) return length >= 8 && changes >= 3;
    return length >= 6 && changes >= 3 && !is_camel_case(s, length);
}

void rt_made_loosely(const rt_made *made, const char *argument, bool numbers, rt_text *out) {
    while (*argument) {
        size_t n = 0, digits = 0, date = length_of_today(made, argument);
        if (date) {
            rt_text_put(out, "#date");
            argument += date;
            continue;
        }
        if (is_uuid(argument, SIZE_MAX)) { /* it stops at the end of the string */
            rt_text_put(out, "*uuid");
            argument += UUID_LENGTH;
            continue;
        }
        while (kind_of(argument[n]) != KIND_OTHER) digits += kind_of(argument[n++]) == KIND_DIGIT;
        if (n == 0) {
            rt_text_putc(out, *argument++);
            continue;
        }
        if (digits == n && (numbers || (n >= LONG_NUMBER && !is_round(argument, n)))) {
            rt_text_putc(out, '#');
        } else if (digits < n && is_random_argument(argument, n)) {
            rt_text_putc(out, '*');
        } else {
            rt_text_add(out, argument, n);
        }
        argument += n;
    }
}

bool rt_made_port(const rt_made *made, int port) {
    return rt_map_find(&made->ports, (uint64_t)port) != NULL;
}
