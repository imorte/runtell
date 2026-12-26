/* Environment variables and the network. */
#include "compare.h"

#include "display.h"

#include <stdlib.h>
#include <string.h>

/* ---- Variables ---- */

#define MOST_VALUES 3 /* to show */

/* What one run knows about a variable. */
typedef struct knowledge {
    bool given; /* to the command */
    bool set;   /* a program has asked and found it */
    bool missing;
    const char *given_value;
    /* The different ones that programs have seen. */
    const char *values[MOST_VALUES];
    size_t value_count;
    uint64_t all_values; /* a hash that does not depend on the order */
} knowledge;

typedef struct entry {
    const char *name;
    size_t length;
    knowledge runs[2];
} entry;

typedef struct entries {
    rt_map by_name;
    entry *list;
    size_t count;
    size_t capacity;
    bool failed;
} entries;

static knowledge *entry_of(entries *e, const char *name, size_t length, int side) {
    size_t *index = rt_map_add(&e->by_name, rt_hash(0, name, length), e->count);
    if (index && *index == e->count) {
        if (e->count == e->capacity) {
            size_t bigger = e->capacity ? e->capacity * 2 : 64;
            entry *list = realloc(e->list, bigger * sizeof *list);
            if (!list) {
                e->failed = true;
                return NULL;
            }
            e->list = list;
            e->capacity = bigger;
        }
        entry *new_one = &e->list[e->count++];
        memset(new_one, 0, sizeof *new_one);
        new_one->name = name;
        new_one->length = length;
    }
    if (!index) e->failed = true;
    return index ? &e->list[*index].runs[side] : NULL;
}

/* Each value only once, which is how the list of variables has them. */
static void add_value(knowledge *k, const char *value) {
    if (k->value_count < MOST_VALUES) k->values[k->value_count] = value;
    k->value_count++;
    k->all_values += rt_hash(1, value, strlen(value));
}

static void collect(entries *e, const rt_side *s, int side) {
    const char *const *given = s->variables.given;
    for (size_t i = 0; given && given[i]; i++) {
        size_t length = strcspn(given[i], "=");
        knowledge *k = entry_of(e, given[i], length, side);
        if (!k) return;
        k->given = true;
        if (given[i][length] && !k->given_value) {
            k->given_value = given[i] + length + 1;
            add_value(k, k->given_value);
        }
    }
    for (size_t i = 0; i < s->variables.count; i++) {
        const rt_variable *v = &s->variables.list[i];
        knowledge *k = entry_of(e, v->name, v->length, side);
        if (!k) return;
        k->set |= v->set;
        k->missing |= v->missing;
        if (v->set && v->value && !(k->given_value && strcmp(k->given_value, v->value) == 0)) {
            add_value(k, v->value);
        }
    }
}

/* `says_who`: it makes a difference that one of them came from outside. */
static void put_knowledge(rt_text *out, const knowledge *k, bool is_set, bool says_who) {
    if (!is_set) {
        rt_text_put(out, "not set");
    } else if (k->value_count) {
        for (size_t i = 0; i < k->value_count && i < MOST_VALUES; i++) {
            rt_text_put(out, i ? " and \"" : "\"");
            rt_show_shortened(out, k->values[i], 40);
            rt_text_putc(out, '"');
        }
        if (k->value_count > MOST_VALUES) rt_text_put(out, " and others");
    } else {
        rt_text_put(out, !says_who ? "set" : k->given ? "set from outside"
                                                      : "set by a program of the run itself");
    }
}

static void add_variable(rt_rows *rows, const entry *e, int rank, const bool is_set[2]) {
    rt_text raw = {0}, name = {0}, what = {0}, first = {0}, second = {0};
    const bool says_who = is_set[0] && is_set[1] && e->runs[0].given != e->runs[1].given;
    rt_text_add(&raw, e->name, e->length);
    rt_show_shortened(&name, rt_text_string(&raw), 60);
    put_knowledge(&first, &e->runs[0], is_set[0], says_who);
    put_knowledge(&second, &e->runs[1], is_set[1], says_who);
    rt_put_both(&what, rt_text_string(&first), rt_text_string(&second));
    if (raw.failed || first.failed || second.failed) what.failed = true;
    rt_text_free(&raw);
    rt_text_free(&first);
    rt_text_free(&second);
    rt_rows_add(rows, rank, &name, &what);
}

/* Language, time zone and where libraries are found: they change what other programs do. */
static bool has_influence(const char *name, size_t length) {
    static const char *const starts[] = {"LC_", "LANG", "TZ", "LD_", "DYLD_"};
    for (size_t i = 0; i < sizeof starts / sizeof *starts; i++) {
        const size_t n = strlen(starts[i]);
        if (length >= n && strncmp(name, starts[i], n) == 0) return true;
    }
    return false;
}

static void compare_variable(rt_comparison *c, const entry *e) {
    const knowledge *a = &e->runs[0], *b = &e->runs[1];
    const bool asked = a->set || a->missing || b->set || b->missing;
    const bool both_given = c->sides[0].variables.given && c->sides[1].variables.given;
    bool is_set[2];
    for (int side = 0; side < 2; side++) {
        const knowledge *k = &e->runs[side];
        is_set[side] = k->set || k->given;
        /* Nobody has asked, and what the command was given is unknown. */
        if (!is_set[side] && !k->missing && !c->sides[side].variables.given) return;
    }
    const bool other_value = is_set[0] && is_set[1] && a->value_count && b->value_count &&
                             (a->value_count != b->value_count || a->all_values != b->all_values);
    const bool given_differs = both_given && (a->given != b->given || other_value);
    const rt_variable_class class = rt_classify_variable(e->name, e->length);
    const bool own = class == RT_VARIABLE_OWN;
    const bool is_setting =
        (class == RT_VARIABLE_TOOL && asked) || has_influence(e->name, e->length);
    /* From `.env` in one run and from outside in the other: maybe not the same value. */
    if (is_set[0] == is_set[1] && !other_value && !(given_differs && own)) return;

    if (!asked && own) {
        /* Shells, Python and many others read all variables at once, and nobody sees which. */
        add_variable(&c->variables, e, 3, is_set);
    } else if (other_value || (own && asked) || (is_setting && given_differs)) {
        if (given_differs && (own || other_value)) c->variables_first = true;
        const bool has_value = a->value_count || b->value_count;
        add_variable(&c->variables, e, own ? 0 : has_value ? 1 : 2, is_set);
    } else {
        add_variable(&c->left_variables, e, 0, is_set);
    }
}

void rt_compare_variables(rt_comparison *c) {
    entries e;
    memset(&e, 0, sizeof e);
    collect(&e, &c->sides[0], 0);
    collect(&e, &c->sides[1], 1);
    for (size_t i = 0; i < e.count && !e.failed; i++) compare_variable(c, &e.list[i]);
    if (e.failed) c->out.failed = true;
    free(e.list);
    rt_map_free(&e.by_name);
}

/* ---- Network ---- */

/* Someone of a run, or of both. */
typedef struct contact {
    const rt_peer *peers[2];
    bool matters[2];
} contact;

/* From here on systems choose ports for programs that do not care, see made.c. */
#define FIRST_CHOSEN_PORT 32768

static bool is_local(const char *addr) {
    if (!addr) return false;
    if (strncmp(addr, "::ffff:", 7) == 0) addr += 7;
    return strncmp(addr, "127.", 4) == 0 || strcmp(addr, "::1") == 0;
}

static uint64_t hash_contact(rt_comparison *c, int side, const rt_peer *peer) {
    const rt_made *made = &c->sides[side].made;
    const char *place = peer->host ? peer->host : peer->addr ? peer->addr : "";
    int numbers[3] = {(int)peer->op, (int)peer->proto, peer->port};
    rt_text text = {0};
    if (peer->op == RT_NET_RESOLVE) numbers[1] = 0;
    if (rt_made_port(made, peer->port)) numbers[2] = -1;
    if (peer->proto == RT_PROTO_UNIX && !peer->host) {
        /* Binding a socket creates a file, too, but that is not always seen. */
        const char *name = rt_base_name(place);
        rt_text directory = {0}, pattern = {0};
        rt_text_add(&directory, place, (size_t)(name - place));
        rt_made_path(made, rt_text_string(&directory), &text);
        rt_made_pattern(name, strlen(name), false, &pattern);
        rt_text_put(&text, rt_text_string(&pattern));
        if (directory.failed || pattern.failed) text.failed = true;
        rt_text_free(&directory);
        rt_text_free(&pattern);
    } else {
        rt_text_put(&text, place);
    }
    uint64_t key = rt_hash(rt_hash(0, numbers, sizeof numbers), rt_text_string(&text), text.length);
    if (text.failed) c->out.failed = true;
    rt_text_free(&text);
    return key;
}

/* What came of it. Another process could not have the port, or in the end nobody answered. */
static rt_result result_of(const rt_peer *peer) {
    rt_result best = rt_network_outcome(peer);
    return best == RT_RESULT_OK && peer->broken ? peer->broken_result : best;
}

/*
 * A port that the system has chosen for a server which nobody saw starting. Only if the other run
 * has one just like it.
 */
static bool is_chosen(const contact *one, int side) {
    const rt_peer *peer = one->peers[side];
    return peer && !one->peers[!side] && is_local(peer->addr) && peer->port >= FIRST_CHOSEN_PORT;
}

static void add_contact(rt_comparison *c, const contact *one, bool has_twin) {
    const rt_peer *a = one->peers[0], *b = one->peers[1];
    const bool matters = (a && one->matters[0]) || (b && one->matters[1]);
    rt_text name = {0}, what = {0};
    const rt_peer *any = b ? b : a;
    int rank = 2;
    if (a && b) {
        if (result_of(a) == result_of(b)) return;
        rt_put_both(&what, rt_network_verb(a, result_of(a)), rt_network_verb(b, result_of(b)));
        rank = 0;
    } else {
        rt_result result = result_of(any);
        rt_text_format(&what, "%s%s", rt_network_verb(any, result), rt_only_in(a == NULL));
        if (result != RT_RESULT_OK && result != RT_RESULT_PENDING) rank = 1;
    }
    rt_network_show_place(&name, any);
    rt_rows_add(matters && !has_twin ? &c->network : &c->left_network, rank, &name, &what);
}

/* Shows them, but as many of each result as both runs have are twins. */
static void add_contacts(rt_comparison *c, const contact *list, size_t count) {
    size_t twins[2][RT_RESULT_PENDING + 1] = {{0}, {0}};
    for (size_t i = 0; i < count; i++) {
        for (int side = 0; side < 2; side++) {
            if (is_chosen(&list[i], side)) twins[side][result_of(list[i].peers[side])]++;
        }
    }
    for (int k = 0; k <= RT_RESULT_PENDING; k++) {
        const size_t both = twins[0][k] < twins[1][k] ? twins[0][k] : twins[1][k];
        twins[0][k] = twins[1][k] = both;
    }
    for (size_t i = 0; i < count; i++) {
        bool has_twin = false;
        for (int side = 0; side < 2; side++) {
            if (!is_chosen(&list[i], side)) continue;
            size_t *left = &twins[side][result_of(list[i].peers[side])];
            has_twin = *left > 0;
            *left -= has_twin;
        }
        add_contact(c, &list[i], has_twin);
    }
}

void rt_compare_network(rt_comparison *c) {
    rt_map known = {NULL, 0, 0};
    size_t count = 0, most = c->sides[0].network.count + c->sides[1].network.count;
    contact *list = calloc(most + 1, sizeof *list);
    bool ok = list != NULL;
    for (int side = 0; side < 2 && ok; side++) {
        const rt_network *n = &c->sides[side].network;
        for (size_t i = 0; i < n->count && ok; i++) {
            const rt_peer *peer = &n->list[i];
            size_t *index = rt_map_add(&known, hash_contact(c, side, peer), count);
            ok = index != NULL;
            if (!ok) break;
            contact *one = &list[*index];
            count += *index == count;
            /* Of several with the same pattern the best one counts. */
            if (!one->peers[side] || result_of(peer) == RT_RESULT_OK) one->peers[side] = peer;
            one->matters[side] |= rt_network_matters(n, peer);
        }
    }
    if (ok) add_contacts(c, list, count);
    else c->out.failed = true;
    free(list);
    rt_map_free(&known);
}
