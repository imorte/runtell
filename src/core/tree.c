#include "tree.h"

#include "map.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void rt_tree_init(rt_tree *tree) {
    memset(tree, 0, sizeof *tree);
    tree->next_id = 1;
}

void rt_tree_free(rt_tree *tree) {
    rt_arena_free(&tree->arena);
    free(tree->buckets);
    memset(tree, 0, sizeof *tree);
}

static size_t hash(const rt_node *parent, const char *name, size_t length) {
    return (size_t)rt_hash(parent->id, name, length);
}

static rt_node **bucket_of(const rt_tree *tree, const rt_node *node) {
    return &tree->buckets[hash(node->parent, node->name, node->name_length) &
                          (tree->bucket_count - 1)];
}

static rt_node *find_child(const rt_tree *tree, const rt_node *parent, const char *name,
                           size_t length) {
    if (tree->bucket_count == 0) return NULL;
    rt_node *n = tree->buckets[hash(parent, name, length) & (tree->bucket_count - 1)];
    while (n && (n->parent != parent || n->name_length != length ||
                 memcmp(n->name, name, length) != 0)) {
        n = n->bucket;
    }
    return n;
}

static bool grow(rt_tree *tree) {
    size_t old_count = tree->bucket_count;
    rt_node **old = tree->buckets;
    size_t count = old_count ? old_count * 2 : 256;
    rt_node **buckets = calloc(count, sizeof *buckets);
    if (!buckets) return false;
    tree->buckets = buckets;
    tree->bucket_count = count;
    for (size_t i = 0; i < old_count; i++) {
        while (old[i]) {
            rt_node *n = old[i];
            old[i] = n->bucket;
            rt_node **bucket = bucket_of(tree, n);
            n->bucket = *bucket;
            *bucket = n;
        }
    }
    free(old);
    return true;
}

/* Makes `node` the last child of `parent` and findable by its name. */
static void attach(rt_tree *tree, rt_node *parent, rt_node *node) {
    node->parent = parent;
    node->next = NULL;
    node->previous = parent->last_child;
    if (parent->last_child) parent->last_child->next = node;
    else parent->first_child = node;
    parent->last_child = node;
    parent->children++;
    rt_node **bucket = bucket_of(tree, node);
    node->bucket = *bucket;
    *bucket = node;
    uint32_t height = node->height + 1;
    for (rt_node *n = parent; n && n->height < height; n = n->parent) n->height = height++;
}

static void detach(rt_tree *tree, rt_node *node) {
    rt_node **link = bucket_of(tree, node);
    while (*link != node) link = &(*link)->bucket;
    *link = node->bucket;
    if (node->previous) node->previous->next = node->next;
    else node->parent->first_child = node->next;
    if (node->next) node->next->previous = node->previous;
    else node->parent->last_child = node->previous;
    node->parent->children--;
}

static rt_node *new_child(rt_tree *tree, rt_node *parent, const char *name, size_t length) {
    if (tree->failed || length > UINT32_MAX || tree->next_id == UINT32_MAX ||
        (tree->count >= tree->bucket_count && !grow(tree))) {
        tree->failed = true;
        return NULL;
    }
    rt_node *node = rt_arena_alloc(&tree->arena, sizeof *node + length); /* and its name */
    if (!node) {
        tree->failed = true;
        return NULL;
    }
    memset(node, 0, sizeof *node);
    memcpy(node + 1, name, length);
    node->name = (const char *)(node + 1);
    node->name_length = (uint32_t)length;
    node->id = tree->next_id++;
    tree->count++;
    attach(tree, parent, node);
    return node;
}

/* Length of the first name in a path. At the deepest level the rest is one name. */
static size_t name_length(const char *path, size_t depth) {
    const char *slash = depth < RT_TREE_MAX_DEPTH ? strchr(path, '/') : NULL;
    return slash ? (size_t)(slash - path) : strlen(path);
}

rt_node *rt_tree_find(const rt_tree *tree, const char *path) {
    const rt_node *node = &tree->top;
    for (size_t depth = 1;; depth++) {
        size_t n = name_length(path, depth);
        rt_node *child = find_child(tree, node, path, n);
        if (!child || !path[n]) return child;
        node = child;
        path += n + 1;
    }
}

const rt_node *rt_tree_step(const rt_tree *tree, const rt_node *parent, const char **path,
                            size_t depth) {
    size_t n = name_length(*path, depth);
    const rt_node *child = find_child(tree, parent, *path, n);
    if (child) *path += n;
    return child;
}

rt_node *rt_tree_add(rt_tree *tree, const char *path) {
    rt_node *node = &tree->top;
    for (size_t depth = 1;; depth++) {
        size_t n = name_length(path, depth);
        rt_node *child = find_child(tree, node, path, n);
        if (!child) child = new_child(tree, node, path, n);
        if (!child || !path[n]) return child;
        node = child;
        path += n + 1;
    }
}

bool rt_tree_move(rt_tree *tree, rt_node *from, rt_node *to) {
    size_t depth = 0;
    if (from == to) return false;
    for (const rt_node *n = to; n; n = n->parent) {
        if (n == from) return false;
        depth++;
    }
    if (depth + from->height > RT_TREE_MAX_DEPTH) return false;
    rt_node *parent = to->parent;
    detach(tree, from); /* first, it may be inside `to` */
    detach(tree, to);
    from->name = to->name;
    from->name_length = to->name_length;
    attach(tree, parent, from);
    return true;
}

void rt_tree_path(const rt_node *node, rt_text *out) {
    const rt_node *names[RT_TREE_MAX_DEPTH + 1];
    size_t n = 0;
    for (; node->parent && n < RT_TREE_MAX_DEPTH + 1; node = node->parent) names[n++] = node;
    while (n > 0) {
        n--;
        rt_text_add(out, names[n]->name, names[n]->name_length);
        if (n > 0) rt_text_putc(out, '/');
    }
}

typedef struct walk {
    void (*visit)(void *context, rt_node *node, const char *path);
    void *context;
    rt_text path;
} walk;

static void walk_children(walk *w, const rt_node *parent) {
    size_t length = w->path.length;
    for (rt_node *child = parent->first_child; child && !w->path.failed; child = child->next) {
        rt_text_add(&w->path, child->name, child->name_length);
        if (!w->path.failed) w->visit(w->context, child, rt_text_string(&w->path));
        if (child->first_child) {
            rt_text_putc(&w->path, '/');
            walk_children(w, child);
        }
        w->path.length = length;
    }
}

void rt_tree_walk(rt_tree *tree, void (*visit)(void *context, rt_node *node, const char *path),
                  void *context) {
    walk w = {visit, context, {0}};
    walk_children(&w, &tree->top);
    if (w.path.failed) tree->failed = true;
    rt_text_free(&w.path);
}

static uint32_t count_leaves(rt_node *node, unsigned flags) {
    node->leaves = node->flags & flags ? 1 : 0;
    for (rt_node *child = node->first_child; child; child = child->next) {
        node->leaves += count_leaves(child, flags);
    }
    return node->leaves;
}

void rt_tree_count(rt_tree *tree, unsigned flags) {
    count_leaves(&tree->top, flags);
}

const char *rt_tree_keep(rt_tree *tree, const char *s) {
    size_t size = strlen(s) + 1;
    char *copy = tree->failed ? NULL : rt_arena_alloc(&tree->arena, size);
    if (!copy) {
        tree->failed = true;
        return NULL;
    }
    memcpy(copy, s, size);
    return copy;
}
