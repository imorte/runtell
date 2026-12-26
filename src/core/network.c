#include "network.h"

#include "display.h"

#include <stdlib.h>
#include <string.h>

/* ---- Collecting ---- */

static uint64_t hash_text(uint64_t start, const char *s) {
    return rt_hash(start, s ? s : "", s ? strlen(s) + 1 : 1);
}

static uint64_t hash_number(uint64_t start, uint64_t number) {
    return rt_hash(start, &number, sizeof number);
}

/* The name with which this address was found, by the same process if possible. */
static const char *name_of(const rt_network *n, const rt_event *e) {
    if (e->u.net.host || !e->u.net.addr || e->u.net.proto == RT_PROTO_UNIX) return e->u.net.host;
    const size_t *found = rt_map_find(&n->names, hash_text(hash_number(0, e->proc), e->u.net.addr));
    if (!found) found = rt_map_find(&n->names, hash_text(hash_number(0, 0), e->u.net.addr));
    return found ? n->events[*found].u.net.host : NULL;
}

const char *rt_network_host(const rt_network *n, const rt_event *e) {
    return name_of(n, e);
}

/* The last lookup counts. */
static bool remember_name(rt_network *n, const rt_event *e, size_t index) {
    const uint64_t scopes[] = {e->proc, 0};
    for (size_t i = 0; e->u.net.addrs && e->u.net.addrs[i]; i++) {
        for (size_t k = 0; k < 2; k++) {
            uint64_t key = hash_text(hash_number(0, scopes[k]), e->u.net.addrs[i]);
            size_t *slot = rt_map_add(&n->names, key, index);
            if (!slot) return false;
            *slot = index;
        }
    }
    return true;
}

static uint64_t hash_peer(rt_net_op op, rt_net_proto proto, int port, const char *host,
                          const char *addr) {
    uint64_t key = hash_number(hash_number(0, op), (uint64_t)port);
    if (op != RT_NET_RESOLVE) key = hash_number(key, proto);
    return hash_text(hash_text(key, host), addr);
}

/* Makes room for one more. */
static bool reserve(void **list, size_t count, size_t *capacity, size_t size) {
    if (count < *capacity) return true;
    size_t bigger = *capacity ? *capacity * 2 : 32;
    void *new_list = realloc(*list, bigger * size);
    if (!new_list) return false;
    *list = new_list;
    *capacity = bigger;
    return true;
}

static rt_peer *peer_of(rt_network *n, const rt_event *e) {
    const char *host = name_of(n, e);
    bool one_line = host && !n->by_address;
    uint64_t key = hash_peer(e->u.net.op, e->u.net.proto, e->u.net.port, host,
                             one_line ? NULL : e->u.net.addr);
    size_t *slot = rt_map_add(&n->peers, key, n->count);
    if (!slot) return NULL;
    if (*slot < n->count) return &n->list[*slot];
    void *list = n->list;
    if (!reserve(&list, n->count, &n->capacity, sizeof *n->list)) return NULL;
    n->list = list;
    rt_peer *peer = &n->list[n->count++];
    memset(peer, 0, sizeof *peer);
    peer->op = e->u.net.op;
    peer->proto = e->u.net.proto;
    peer->host = host;
    peer->addr = e->u.net.addr;
    peer->port = e->u.net.port;
    return peer;
}

const rt_peer *rt_network_find(const rt_network *n, const rt_event *e) {
    const char *host = name_of(n, e);
    const bool one_line = host && !n->by_address;
    const size_t *index = rt_map_find(&n->peers, hash_peer(e->u.net.op, e->u.net.proto,
                                                           e->u.net.port, host,
                                                           one_line ? NULL : e->u.net.addr));
    return index ? &n->list[*index] : NULL;
}

/* A connection with no outcome yet. */
typedef struct rt_attempt {
    size_t peer;
    size_t before; /* the one before it to the same address: 1 + its index, or 0 */
} rt_attempt;

static uint64_t hash_attempt(const rt_event *e) {
    uint64_t key = hash_number(hash_number(e->proc, e->u.net.proto), (uint64_t)e->u.net.port);
    return hash_text(key, e->u.net.addr);
}

static bool begin_attempt(rt_network *n, const rt_event *e, const rt_peer *peer) {
    void *list = n->attempts;
    if (!reserve(&list, n->attempt_count, &n->attempt_capacity, sizeof *n->attempts)) return false;
    n->attempts = list;
    size_t *last = rt_map_add(&n->open, hash_attempt(e), 0);
    if (!last) return false;
    rt_attempt new_one = {(size_t)(peer - n->list), *last};
    n->attempts[n->attempt_count++] = new_one;
    *last = n->attempt_count;
    return true;
}

/*
 * The peer whose attempt this is the outcome of, or NULL if it did not take a while. Several
 * names can have the same address, and the event itself does not say which one was meant.
 */
static rt_peer *end_attempt(rt_network *n, const rt_event *e) {
    if (e->u.net.op != RT_NET_CONNECT || e->u.net.result == RT_RESULT_PENDING) return NULL;
    size_t *last = rt_map_find(&n->open, hash_attempt(e));
    if (!last || !*last) return NULL;
    const rt_attempt *attempt = &n->attempts[*last - 1];
    rt_peer *peer = &n->list[attempt->peer];
    *last = attempt->before;
    peer->results[RT_RESULT_PENDING]--;
    return peer;
}

/*
 * One success makes up for the attempts before it: programs wait for a server like that. It does
 * not make up for what comes later. With ports each process counts for itself: if one has the
 * port, that is just why another one cannot have it.
 */
enum { STATE_NEW, STATE_WORKED, STATE_BROKEN };

static bool remember_state(rt_network *n, const rt_event *e, rt_peer *peer) {
    const bool listens = e->u.net.op == RT_NET_LISTEN;
    /* The same result of datagrams is recorded only once, so the last one is not known. */
    if (e->u.net.op == RT_NET_RESOLVE || e->u.net.result == RT_RESULT_PENDING ||
        (!listens && e->u.net.proto == RT_PROTO_UDP)) {
        return true;
    }
    uint64_t key = hash_number(0, (uint64_t)(peer - n->list));
    key = listens ? hash_number(key, e->proc) : hash_text(key, e->u.net.addr);
    size_t *state = rt_map_add(&n->states, key, STATE_NEW);
    if (!state) return false;
    if (e->u.net.result == RT_RESULT_OK) {
        if (*state == STATE_BROKEN) peer->broken--;
        *state = STATE_WORKED;
    } else if (*state == STATE_WORKED || (listens && *state == STATE_NEW)) {
        peer->broken++;
        *state = STATE_BROKEN;
    }
    if (*state == STATE_BROKEN) peer->broken_result = e->u.net.result;
    return true;
}

static bool is_loopback(const rt_event *e) {
    const char *addr = e->u.net.addr;
    return e->u.net.proto == RT_PROTO_TCP && addr &&
           (strncmp(addr, "127.", 4) == 0 || strcmp(addr, "::1") == 0);
}

/*
 * Python on Windows has no other way to wake itself up than to connect to a port of its own.
 * Only for ports that the system has chosen: at one that somebody knows there is a server.
 */
#define FIRST_CHOSEN_PORT 32768

static uint64_t hash_own_port(const rt_event *e) {
    return hash_number(hash_number(0, e->proc), (uint64_t)e->u.net.port);
}

/*
 * Has a program connected to itself? Then it is counted at the port, and that is all. But if it
 * could not, it is a connection like any other.
 */
static bool is_to_itself(rt_network *n, const rt_event *e) {
    if (n->by_address || e->u.net.op != RT_NET_CONNECT || !is_loopback(e)) return false;
    if (e->u.net.result != RT_RESULT_OK && e->u.net.result != RT_RESULT_PENDING) return false;
    const size_t *port = rt_map_find(&n->own_ports, hash_own_port(e));
    if (port) n->list[*port].from_itself++;
    return port != NULL;
}

/* Remembers who listens at this port, or that somebody else has connected to it. */
static bool remember_port(rt_network *n, const rt_event *e, const rt_peer *peer) {
    if (!is_loopback(e) || e->u.net.port < FIRST_CHOSEN_PORT) return true;
    if (e->u.net.op == RT_NET_CONNECT) {
        return rt_map_add(&n->shared_ports, (uint64_t)e->u.net.port, 0) != NULL;
    }
    return e->u.net.op != RT_NET_LISTEN || e->u.net.result != RT_RESULT_OK ||
           rt_map_add(&n->own_ports, hash_own_port(e), (size_t)(peer - n->list)) != NULL;
}

rt_status rt_network_collect(rt_network *n, const rt_record *record, bool by_address,
                             rt_error *err) {
    memset(n, 0, sizeof *n);
    n->events = record->events;
    n->by_address = by_address;
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_NET || is_to_itself(n, e)) continue;
        rt_peer *peer = end_attempt(n, e);
        if (!peer) peer = peer_of(n, e);
        bool ok = peer != NULL;
        if (ok) {
            peer->results[e->u.net.result]++;
            ok = remember_state(n, e, peer) && remember_port(n, e, peer);
        }
        if (ok && e->u.net.result == RT_RESULT_PENDING && e->u.net.op == RT_NET_CONNECT) {
            ok = begin_attempt(n, e, peer);
        }
        if (ok && e->u.net.op == RT_NET_RESOLVE) ok = remember_name(n, e, i);
        if (!ok) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    /* A name that was used is not worth a line of its own. */
    for (size_t i = 0; i < n->count; i++) {
        const rt_peer *peer = &n->list[i];
        if (peer->op != RT_NET_CONNECT || !peer->host) continue;
        uint64_t key = hash_peer(RT_NET_RESOLVE, peer->proto, 0, peer->host, NULL);
        const size_t *name = rt_map_find(&n->peers, key);
        if (name) n->list[*name].used++;
    }
    return RT_OK;
}

void rt_network_free(rt_network *n) {
    rt_map_free(&n->peers);
    rt_map_free(&n->names);
    rt_map_free(&n->open);
    rt_map_free(&n->states);
    rt_map_free(&n->own_ports);
    rt_map_free(&n->shared_ports);
    free(n->attempts);
    free(n->list);
    memset(n, 0, sizeof *n);
}

/* ---- Lines ---- */

typedef enum kind {
    KIND_CONNECTED,
    KIND_NO_PORT, /* a server that cannot start: better not to hide it among other failures */
    KIND_FAILED,
    KIND_LISTENED,
    KIND_COUNT
} kind;

/* One result of a peer, and how often there was it. */
typedef struct line {
    const rt_peer *peer;
    rt_result result;
    size_t times;
    kind kind;
    bool after; /* it had worked before */
} line;

typedef struct line_list {
    line *lines;
    size_t count;
    size_t capacity;
} line_list;

static bool starts_with(const char *s, const char *start) {
    return strncmp(s, start, strlen(start)) == 0;
}

/* What every program talks to without its author knowing: name lookups, logs, accounts. */
static bool is_service(const char *path) {
    static const char *const services[] = {
        "/var/run/mDNSResponder", "/var/run/syslog",  "/var/run/nscd/",
        "/run/nscd/",             "/dev/log",         "/run/systemd/",
        "/var/run/usbmuxd",       "/run/dbus/system", "/var/run/dbus/system",
        "/private/var/run/mDNS",  "/private/var/run/syslog", "/var/lib/sss/pipes/",
        "/run/user/",
    };
    for (size_t i = 0; path && i < sizeof services / sizeof *services; i++) {
        if (starts_with(path, services[i])) return true;
    }
    return false;
}

static bool is_name_server(const rt_peer *peer) {
    return (peer->port == 53 || peer->port == 5353) &&
           (peer->proto == RT_PROTO_UDP || peer->proto == RT_PROTO_TCP);
}

static const rt_result best_first[] = {
    RT_RESULT_OK,      RT_RESULT_PENDING, RT_RESULT_REFUSED,     RT_RESULT_IN_USE, RT_RESULT_DENIED,
    RT_RESULT_TIMEOUT, RT_RESULT_MISSING, RT_RESULT_UNREACHABLE, RT_RESULT_ERROR,
};
#define RESULTS (sizeof best_first / sizeof *best_first)

rt_result rt_network_outcome(const rt_peer *peer) {
    for (size_t i = 0; i < RESULTS; i++) {
        if (peer->results[best_first[i]]) return best_first[i];
    }
    return RT_RESULT_ERROR;
}

/* A name with a real connection. Then datagrams to it were only a way to choose an address. */
static bool has_connection(const rt_network *n, const rt_peer *peer) {
    if (!peer->host || n->by_address) return false;
    return rt_map_find(&n->peers, hash_peer(RT_NET_CONNECT, RT_PROTO_TCP, peer->port, peer->host,
                                            NULL)) != NULL;
}

/* True if this peer is only counted, in `rest`. */
static bool is_hidden(const rt_network *n, const rt_peer *peer, rt_network_rest *rest) {
    if (peer->from_itself && !rt_map_find(&n->shared_ports, (uint64_t)peer->port)) {
        rest->to_itself++;
        return true;
    }
    if (peer->op == RT_NET_LISTEN) return false;
    if (peer->op == RT_NET_RESOLVE) {
        if (rt_network_outcome(peer) != RT_RESULT_OK) return false;
        rest->looked_up += !peer->used;
        return true;
    }
    if (is_name_server(peer)) {
        rest->name_servers++;
        return true;
    }
    if (peer->proto == RT_PROTO_UNIX && is_service(peer->addr)) {
        rest->services++;
        return true;
    }
    return peer->proto == RT_PROTO_UDP && has_connection(n, peer);
}

static bool add_line(line_list *l, const rt_peer *peer, rt_result result, size_t times,
                     bool after) {
    const bool ok = result == RT_RESULT_OK;
    kind place = ok || result == RT_RESULT_PENDING ? KIND_CONNECTED : KIND_FAILED;
    if (peer->op == RT_NET_LISTEN) place = ok ? KIND_LISTENED : KIND_NO_PORT;
    void *lines = l->lines;
    if (!reserve(&lines, l->count, &l->capacity, sizeof *l->lines)) return false;
    l->lines = lines;
    line new_one = {peer, result, times, place, after};
    l->lines[l->count++] = new_one;
    return true;
}

static bool add_lines(line_list *l, const rt_network *n, const rt_peer *peer, bool all,
                      rt_network_rest *rest) {
    bool ok = true;
    if (all) {
        for (size_t i = 0; i < RESULTS && ok; i++) {
            size_t times = peer->results[best_first[i]];
            if (times) ok = add_line(l, peer, best_first[i], times, false);
        }
        return ok;
    }
    rt_result best = rt_network_outcome(peer);
    const bool hidden = is_hidden(n, peer, rest);
    if (!hidden) ok = add_line(l, peer, best, peer->results[best], false);
    /* That a port is taken matters even if the rest is of no interest. */
    if (ok && peer->broken && best == RT_RESULT_OK && (!hidden || peer->op == RT_NET_LISTEN)) {
        ok = add_line(l, peer, peer->broken_result, peer->broken, peer->op == RT_NET_CONNECT);
    }
    return ok;
}

/* ---- Showing ---- */

const char *rt_network_verb(const rt_peer *peer, rt_result result) {
    if (peer->op == RT_NET_RESOLVE) {
        return result == RT_RESULT_OK        ? "looked up"
               : result == RT_RESULT_MISSING ? "no such host"
                                             : "lookup failed";
    }
    switch (result) {
    case RT_RESULT_OK:
        return peer->op == RT_NET_LISTEN      ? "listened on"
               : peer->proto == RT_PROTO_UDP ? "sent to"
                                              : "connected to";
    case RT_RESULT_MISSING: return "no such socket";
    case RT_RESULT_DENIED: return "not allowed";
    case RT_RESULT_REFUSED: return "refused by";
    case RT_RESULT_TIMEOUT: return "no answer from";
    case RT_RESULT_UNREACHABLE: return "no way to";
    case RT_RESULT_IN_USE: return "already in use";
    case RT_RESULT_PENDING: return "tried";
    default: return peer->op == RT_NET_LISTEN ? "cannot listen" : "failed";
    }
}

static void show_port(rt_text *out, const char *place, int port) {
    bool brackets = strchr(place, ':') != NULL; /* an IPv6 address */
    if (brackets) rt_text_putc(out, '[');
    rt_show_string(out, place);
    if (brackets) rt_text_putc(out, ']');
    if (port) rt_text_format(out, ":%d", port);
}

static void show_place(rt_text *out, const rt_peer *peer, rt_result result, bool all) {
    if (peer->proto == RT_PROTO_UNIX && peer->op != RT_NET_RESOLVE) {
        if (!peer->addr) rt_text_put(out, "a socket without a name");
        else if (peer->addr[0] == '@') rt_show_string(out, peer->addr);
        else rt_show_path(out, peer->addr, false);
        return;
    }
    const char *addr = peer->addr;
    if (peer->op == RT_NET_LISTEN && addr && peer->port &&
        (strcmp(addr, "0.0.0.0") == 0 || strcmp(addr, "::") == 0)) {
        rt_text_format(out, "port %d", peer->port);
        if (all) rt_text_format(out, " of %s", addr); /* one of the two above */
        else if (result == RT_RESULT_OK) rt_text_put(out, ", open to other computers");
        return;
    }
    if (peer->host) {
        show_port(out, peer->host, peer->port);
        if (all && addr) {
            rt_text_put(out, "  [");
            rt_show_string(out, addr);
            rt_text_putc(out, ']');
        }
    } else {
        show_port(out, addr ? addr : "an unknown address", peer->port);
    }
}

void rt_network_show_place(rt_text *out, const rt_peer *peer) {
    show_place(out, peer, RT_RESULT_ERROR, false);
}

bool rt_network_matters(const rt_network *n, const rt_peer *peer) {
    rt_network_rest rest = {0, 0, 0, 0};
    return !is_hidden(n, peer, &rest);
}

static void show_line(rt_text *out, const line *l, bool all) {
    const rt_peer *peer = l->peer;
    const rt_result result = l->result;
    rt_text_format(out, "  %-15s", rt_network_verb(peer, result));
    show_place(out, peer, result, all);
    if (peer->proto == RT_PROTO_UDP && peer->op == RT_NET_LISTEN) rt_text_put(out, " (udp)");
    if (result == RT_RESULT_PENDING) rt_text_put(out, "  (nobody asked for the outcome)");
    if (result == RT_RESULT_UNREACHABLE && peer->op == RT_NET_RESOLVE) {
        rt_text_put(out, "  (no name server answered)");
    }
    if (l->after) rt_text_put(out, "  (after it had worked)");
    else if (l->times > 1) rt_text_format(out, "  (%zu times)", l->times);
    rt_text_putc(out, '\n');
}

static const char *const more[KIND_COUNT] = {"more", "more that failed", "more that failed",
                                             "more to listen on"};

static void show_kind(const line_list *l, kind wanted, rt_text *out, size_t lines) {
    size_t total = 0, shown = 0;
    bool all = lines == RT_NO_LIMIT;
    for (size_t i = 0; i < l->count; i++) total += l->lines[i].kind == wanted;
    /* "and 1 more" is as long as what it hides. */
    size_t limit = total > lines ? lines - 1 : total;
    for (size_t i = 0; i < l->count && shown < limit; i++) {
        if (l->lines[i].kind != wanted) continue;
        show_line(out, &l->lines[i], all);
        shown++;
    }
    if (shown < total) rt_text_format(out, "  and %zu %s\n", total - shown, more[wanted]);
}

void rt_network_show(const rt_network *n, rt_text *out, bool failed, size_t lines,
                     rt_network_rest *rest) {
    static const kind calm[] = {KIND_CONNECTED, KIND_LISTENED, KIND_NO_PORT, KIND_FAILED};
    static const kind worried[] = {KIND_NO_PORT, KIND_FAILED, KIND_CONNECTED, KIND_LISTENED};
    memset(rest, 0, sizeof *rest);
    line_list l = {NULL, 0, 0};
    for (size_t i = 0; i < n->count; i++) {
        if (!add_lines(&l, n, &n->list[i], lines == RT_NO_LIMIT, rest)) out->failed = true;
    }
    for (size_t i = 0; i < KIND_COUNT; i++) {
        show_kind(&l, failed ? worried[i] : calm[i], out, lines);
    }
    free(l.lines);
}
