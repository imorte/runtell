/* The trees behind the summary: files, and processes that started each other. */
#include "check.h"
#include "programs.h"
#include "tree.h"

#include <stdlib.h>

static void expect_path(int line, const rt_node *node, const char *expected) {
    rt_text path = {0};
    rt_tree_path(node, &path);
    check_text(line, "path", rt_text_string(&path), expected);
    rt_text_free(&path);
}

#define EXPECT_PATH(node, expected) expect_path(__LINE__, node, expected)

static void test_paths(void) {
    static const char *const paths[] = {"/", "", "/usr", "/usr/lib", "~", "~/x", "C:/x", "//a/b",
                                        "a/", "$PROJECT/a b/\xff"};
    rt_tree t;
    rt_tree_init(&t);
    for (int round = 0; round < 2; round++) {
        for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
            rt_node *node = rt_tree_add(&t, paths[i]);
            EXPECT_PATH(node, paths[i]);
            CHECK(rt_tree_find(&t, paths[i]) == node);
        }
    }
    CHECK(rt_tree_find(&t, "/usr/li") == NULL);
    CHECK(rt_tree_find(&t, "/usr/lib/x") == NULL);
    rt_tree_free(&t);
}

static void test_move(void) {
    rt_tree t;
    rt_tree_init(&t);
    rt_node *file = rt_tree_add(&t, "a/b/file");
    rt_node *old = rt_tree_add(&t, "x/y");
    rt_tree_add(&t, "x/y/old");
    CHECK(rt_tree_move(&t, rt_tree_add(&t, "a/b"), old));
    EXPECT_PATH(file, "x/y/file");
    CHECK(rt_tree_find(&t, "x/y/file") == file);
    CHECK(rt_tree_find(&t, "x/y/old") == NULL);
    CHECK(rt_tree_find(&t, "a/b") == NULL);
    CHECK(rt_tree_find(&t, "a") != NULL);

    /* Into itself, onto itself, onto what it is in. */
    rt_node *x = rt_tree_find(&t, "x");
    CHECK(!rt_tree_move(&t, x, rt_tree_add(&t, "x/y/z")));
    CHECK(!rt_tree_move(&t, x, x));
    EXPECT_PATH(file, "x/y/file");
    CHECK(rt_tree_move(&t, rt_tree_find(&t, "x/y"), x));
    EXPECT_PATH(file, "x/file");
    CHECK(rt_tree_find(&t, "x/y") == NULL);

    rt_tree_count(&t, 1);
    CHECK(t.top.leaves == 0);
    file->flags = 1;
    rt_tree_count(&t, 1);
    CHECK(t.top.leaves == 1 && rt_tree_find(&t, "x")->leaves == 1);
    rt_tree_free(&t);
}

static size_t depth_of(const rt_node *node) {
    size_t depth = 0;
    for (; node->parent; node = node->parent) depth++;
    return depth;
}

static void test_depth(void) {
    char path[2 * 1000 + 1];
    rt_tree t;
    rt_tree_init(&t);
    for (int i = 0; i < 1000; i++) memcpy(path + 2 * i, "d/", 3);
    rt_node *deep = rt_tree_add(&t, path);
    CHECK(depth_of(deep) == RT_TREE_MAX_DEPTH);
    EXPECT_PATH(deep, path);
    /* Renaming must not make it any deeper. */
    CHECK(!rt_tree_move(&t, rt_tree_find(&t, "d"), rt_tree_add(&t, "a/b")));
    CHECK(rt_tree_move(&t, rt_tree_add(&t, "e/f"), rt_tree_add(&t, "a/b")));
    rt_tree_free(&t);
}

/* Every process starts the next one. */
static void test_process_chain(void) {
    enum { COUNT = 1000 };
    rt_record r;
    rt_programs p;
    memset(&r, 0, sizeof r);
    r.count = COUNT;
    r.events = calloc(COUNT, sizeof *r.events);
    if (!r.events) abort();
    for (uint64_t i = 0; i < COUNT; i++) {
        r.events[i].type = RT_EVENT_PROCESS;
        r.events[i].proc = i + 1;
        r.events[i].u.process.parent = i;
        r.events[i].u.process.path = "/x";
    }
    CHECK(rt_programs_collect(&p, &r, NULL) == RT_OK);
    CHECK(p.count == COUNT && p.unseen == 0);
    CHECK(p.list[0].parent == RT_NO_PROCESS && p.list[5].parent == 4);
    for (size_t i = 0; i < p.count; i++) CHECK(p.list[i].depth == (i < 20 ? i : 20));
    rt_programs_free(&p);
    free(r.events);
}

int main(void) {
    test_paths();
    test_move();
    test_depth();
    test_process_chain();
    return failures ? 1 : 0;
}
