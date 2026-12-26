/*
 * A tree of directories and files, built from the paths in a record.
 *
 * Paths come from records and can be anything, so the depth is limited: whatever is
 * below RT_TREE_MAX_DEPTH levels counts as one long name. This makes recursion over
 * a tree safe.
 */
#ifndef RUNTELL_TREE_H
#define RUNTELL_TREE_H

#include "arena.h"
#include "text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RT_TREE_MAX_DEPTH 256

typedef struct rt_node {
    struct rt_node *parent; /* NULL for the top of the tree */
    struct rt_node *first_child;
    struct rt_node *last_child;
    struct rt_node *next; /* children of one parent, in order of appearance */
    struct rt_node *previous;
    struct rt_node *bucket; /* next in the hash table */
    const char *name;
    const char *origin;  /* for the user of the tree, starts as NULL */
    unsigned flags;      /* the same, starts as 0 */
    unsigned state;      /* the same */
    uint32_t name_length; /* small numbers: there can be millions of nodes */
    uint32_t id;
    uint32_t height;     /* no child is more levels below than this */
    uint32_t children;
    uint32_t leaves;     /* see rt_tree_count */
} rt_node;

typedef struct rt_tree {
    rt_arena arena;
    rt_node top; /* its children are "~", "$PROJECT", "" for the root directory, ... */
    rt_node **buckets;
    size_t bucket_count;
    size_t count;
    uint32_t next_id;
    bool failed; /* out of memory */
} rt_tree;

void rt_tree_init(rt_tree *tree);
void rt_tree_free(rt_tree *tree);

/* Finds or creates the node of a path. Returns NULL only when out of memory. */
rt_node *rt_tree_add(rt_tree *tree, const char *path);
rt_node *rt_tree_find(const rt_tree *tree, const char *path);

/*
 * The child of `parent` that has the first name of `path`, which then starts behind that name.
 * `depth` is 1 for the first name of a path. NULL if there is none.
 */
const rt_node *rt_tree_step(const rt_tree *tree, const rt_node *parent, const char **path,
                            size_t depth);

/*
 * Puts `from` with everything below it in the place of `to`, whose old contents are
 * forgotten. Returns false and changes nothing if that is impossible, because `to` is
 * inside `from` or the result would be too deep.
 */
bool rt_tree_move(rt_tree *tree, rt_node *from, rt_node *to);

/* Appends the path, which is exactly what was passed to rt_tree_add. */
void rt_tree_path(const rt_node *node, rt_text *out);

/* Calls `visit` for every node, parents first, in order of appearance. */
void rt_tree_walk(rt_tree *tree, void (*visit)(void *context, rt_node *node, const char *path),
                  void *context);

/* Sets `leaves` everywhere to the number of nodes with any of these flags in and below. */
void rt_tree_count(rt_tree *tree, unsigned flags);

/* Copies a string into the memory of the tree. */
const char *rt_tree_keep(rt_tree *tree, const char *s);

#endif
