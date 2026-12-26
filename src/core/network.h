/*
 * Whom the programs of a record talked to, worked out from its network events.
 *
 * One connection can be many events: a name with several addresses that are tried one after
 * the other, each first pending and then refused or not. This keeps one line per name and
 * port, with the best that came of it.
 */
#ifndef RUNTELL_NETWORK_H
#define RUNTELL_NETWORK_H

#include "map.h"
#include "text.h"

#include "runtell/record.h"

#include <stdbool.h>

/* The other side of connections, a name that was looked up, or an address to listen at. */
typedef struct rt_peer {
    rt_net_op op;
    rt_net_proto proto;
    const char *host; /* NULL if nobody looked up a name with this address */
    const char *addr; /* one of them; NULL for a name and if it is unknown */
    int port;
    size_t results[RT_RESULT_PENDING + 1]; /* how often; PENDING: still open at the end */
    size_t used;                           /* of a name: connections to its addresses */
    size_t from_itself; /* of a port: connections that its own process has made to it */
} rt_peer;

typedef struct rt_network {
    rt_map peers; /* hash -> index in `list` */
    rt_map names; /* hash of an address -> index of the event that found it */
    rt_map open;  /* hash of a process and an address -> connections with no outcome yet */
    rt_map own_ports;    /* hash of a process and a port -> index of the listening peer */
    rt_map shared_ports; /* ports of this computer that others have connected to */
    rt_peer *list; /* in order of appearance */
    size_t count;
    size_t capacity;
    bool by_address; /* one line for each address, too */
} rt_network;

/* What was counted instead of shown. */
typedef struct rt_network_rest {
    size_t name_servers;
    size_t services; /* sockets of the system, such as the one for its log */
    size_t looked_up;
    size_t to_itself; /* ports a program has only used to talk to itself */
} rt_network_rest;

/* Free it even if this fails. With `by_address` addresses of one name are kept apart. */
rt_status rt_network_collect(rt_network *n, const rt_record *record, bool by_address,
                             rt_error *err);
void rt_network_free(rt_network *n);

/*
 * Shows one line per peer, at most `lines` for each kind, those that failed first if
 * `failed` says that the command did. With RT_NO_LIMIT nothing is left out. Appends nothing
 * if there is nothing to show.
 */
void rt_network_show(const rt_network *n, rt_text *out, bool failed, size_t lines,
                     rt_network_rest *rest);

#endif
