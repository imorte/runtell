/* Environment variables and the network. */
#include "compare.h"

#include "display.h"

#include <stdlib.h>
#include <string.h>

/* ---- Variables ---- */

/* What one run knows about a variable. */
typedef struct knowledge {
    bool given; /* to the command */
    bool set;   /* a program has asked and found it */
    bool missing;
    const char *value;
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

static void collect(entries *e, const rt_side *s, int side) {
    const char *const *given = s->variables.given;
    for (size_t i = 0; given && given[i]; i++) {
        size_t length = strcspn(given[i], "=");
        knowledge *k = entry_of(e, given[i], length, side);
        if (!k) return;
        k->given = true;
        if (given[i][length]) k->value = given[i] + length + 1;
    }
    for (size_t i = 0; i < s->variables.count; i++) {
        const rt_variable *v = &s->variables.list[i];
        knowledge *k = entry_of(e, v->name, v->length, side);
        if (!k) return;
        k->set |= v->set;
        k->missing |= v->missing;
        if (v->set && v->value) k->value = v->value;
    }
}

/* `says_who`: it makes a difference that one of them came from outside. */
static void put_knowledge(rt_text *out, const knowledge *k, bool is_set, bool says_who) {
    if (is_set && !k->given && says_who) {
        rt_text_put(out, "set by a program of the run itself");
    } else if (is_set && k->value) {
        rt_text_putc(out, '"');
        rt_show_shortened(out, k->value, 40);
        rt_text_putc(out, '"');
    } else {
        rt_text_put(out, !is_set ? "not set" : says_who ? "set from outside" : "set");
    }
}

static void add_variable(rt_comparison *c, const entry *e, int rank, const bool is_set[2],
                         bool asked) {
    rt_text raw = {0}, name = {0}, what = {0}, first = {0}, second = {0};
    const bool says_who = is_set[0] && is_set[1] && e->runs[0].given != e->runs[1].given;
    rt_text_add(&raw, e->name, e->length);
    rt_show_shortened(&name, rt_text_string(&raw), 60);
    put_knowledge(&first, &e->runs[0], is_set[0], says_who);
    put_knowledge(&second, &e->runs[1], is_set[1], says_who);
    rt_put_both(&what, rt_text_string(&first), rt_text_string(&second));
    if (!asked) rt_text_put(&what, "  (nobody was seen asking for it)");
    if (raw.failed || first.failed || second.failed) what.failed = true;
    rt_text_free(&raw);
    rt_text_free(&first);
    rt_text_free(&second);
    rt_rows_add(&c->variables, rank, &name, &what);
}

void rt_compare_variables(rt_comparison *c) {
    entries e;
    memset(&e, 0, sizeof e);
    collect(&e, &c->sides[0], 0);
    collect(&e, &c->sides[1], 1);
    bool both_given = c->sides[0].variables.given && c->sides[1].variables.given;
    bool blind = c->sides[0].blind || c->sides[1].blind;
    for (size_t i = 0; i < e.count && !e.failed; i++) {
        const entry *one = &e.list[i];
        const knowledge *a = &one->runs[0], *b = &one->runs[1];
        const bool asked = a->set || a->missing || b->set || b->missing;
        /* One that nobody asked for is known only if what was given is. */
        bool is_set[2], known = true;
        for (int side = 0; side < 2; side++) {
            const knowledge *k = &one->runs[side];
            is_set[side] = k->set || k->given;
            if (!k->set && !k->missing && !c->sides[side].variables.given) known = false;
        }
        if (!known) continue;
        const bool other_value = is_set[0] && is_set[1] && a->value && b->value &&
                                 strcmp(a->value, b->value) != 0;
        const bool given_differs = both_given && (a->given != b->given || other_value);
        const rt_variable_class class = rt_classify_variable(one->name, one->length);
        /* From `.env` in one run and from outside in the other: maybe not the same value. */
        const bool other_origin = given_differs && class == RT_VARIABLE_OWN;
        if (is_set[0] == is_set[1] && !other_value && !other_origin) continue;
        const bool matters = other_value || class == RT_VARIABLE_OWN ||
                             (class == RT_VARIABLE_TOOL && given_differs);
        if (matters && (asked || (blind && class == RT_VARIABLE_OWN))) {
            int rank = !asked ? 2 : class == RT_VARIABLE_OWN ? 0 : 1;
            if (given_differs && asked && class == RT_VARIABLE_OWN) c->variables_first = true;
            if (given_differs && other_value) c->variables_first = true;
            add_variable(c, one, rank, is_set, asked);
        } else {
            c->left_variables++;
        }
    }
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
    return addr && (strncmp(addr, "127.", 4) == 0 || strcmp(addr, "::1") == 0);
}

static uint64_t hash_contact(rt_comparison *c, int side, const rt_peer *peer) {
    const rt_made *made = &c->sides[side].made;
    const char *place = peer->host ? peer->host : peer->addr ? peer->addr : "";
    int numbers[3] = {(int)peer->op, (int)peer->proto, peer->port};
    rt_text text = {0};
    if (peer->op == RT_NET_RESOLVE) numbers[1] = 0;
    if (rt_made_port(made, peer->port) ||
        (is_local(peer->addr) && peer->port >= FIRST_CHOSEN_PORT)) {
        numbers[2] = -1;
    }
    if (peer->proto == RT_PROTO_UNIX && !peer->host) rt_made_path(made, place, &text);
    else rt_text_put(&text, place);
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

static void add_contact(rt_comparison *c, const contact *one) {
    const rt_peer *a = one->peers[0], *b = one->peers[1];
    rt_text name = {0}, what = {0};
    if (!(a && one->matters[0]) && !(b && one->matters[1])) {
        c->left_network += !a || !b || result_of(a) != result_of(b);
        return;
    }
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
    rt_rows_add(&c->network, rank, &name, &what);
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
    for (size_t i = 0; i < count && ok; i++) add_contact(c, &list[i]);
    if (!ok) c->out.failed = true;
    free(list);
    rt_map_free(&known);
}
