/*
 * dlsym would do the same, but on many systems it is in a library of its own, and a program
 * that does not use that one does not have it. dl_iterate_phdr takes a lock, and sanitizers put
 * a function in front of it that does not work before they have started. So this calls nobody,
 * and reads the list that the loader keeps for debuggers.
 */
#include "symbols.h"

#include <elf.h>
#include <link.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The first one is from glibc, the other one from musl. */
extern struct r_debug _r_debug __attribute__((weak));
extern struct r_debug *_dl_debug_addr __attribute__((weak));

/* That of our own library. */
extern ElfW(Dyn) _DYNAMIC[] __attribute__((visibility("hidden")));

/* What there is to know about the symbols of a library. */
typedef struct symbols {
    const ElfW(Sym) *list;
    const char *strings;
    const ElfW(Half) *versions; /* or NULL */
    const uint32_t *hash;       /* one of these two */
    const uint32_t *old_hash;
} symbols;

static bool is_same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static uint32_t hash_of(const char *name) {
    uint32_t hash = 5381;
    for (; *name; name++) hash = hash * 33 + (unsigned char)*name;
    return hash;
}

static uint32_t old_hash_of(const char *name) {
    uint32_t hash = 0;
    for (; *name; name++) {
        hash = (hash << 4) + (unsigned char)*name;
        hash = (hash ^ (hash >> 28 << 4)) & 0x0fffffffu;
    }
    return hash;
}

/* The number of the symbol, or 0. */
static uint32_t find(const symbols *s, const char *name) {
    if (!s->hash) {
        uint32_t buckets = s->old_hash[0];
        const uint32_t *bucket = s->old_hash + 2, *chain = bucket + buckets;
        uint32_t i = buckets ? bucket[old_hash_of(name) % buckets] : 0;
        while (i && !is_same(s->strings + s->list[i].st_name, name)) i = chain[i];
        return i;
    }
    uint32_t buckets = s->hash[0], first = s->hash[1], filter = s->hash[2], hash = hash_of(name);
    const uint32_t *bucket = s->hash + 4 + filter * (sizeof(ElfW(Addr)) / sizeof *bucket);
    const uint32_t *chain = bucket + buckets;
    uint32_t i = buckets ? bucket[hash % buckets] : 0;
    if (i < first || !i) return 0;
    for (;; i++) {
        uint32_t other = chain[i - first]; /* the lowest bit marks the last one */
        if ((other | 1) == (hash | 1) && is_same(s->strings + s->list[i].st_name, name)) return i;
        if (other & 1) return 0;
    }
}

static void *find_function(const symbols *s, ElfW(Addr) base, const char *name) {
    uint32_t i = find(s, name);
    const ElfW(Sym) *symbol = &s->list[i];
    if (!i || !symbol->st_shndx || (symbol->st_info & 0xf) != STT_FUNC) return NULL;
    if (s->versions && s->versions[i] & 0x8000) return NULL; /* kept for old programs */
    return (void *)(base + symbol->st_value);
}

/* False if the library has no symbols. */
static bool find_symbols(const struct link_map *library, symbols *s) {
    ElfW(Addr) base = library->l_addr;
    *s = (symbols){0};
    for (const ElfW(Dyn) *d = library->l_ld; d && d->d_tag != DT_NULL; d++) {
        /* Some loaders have already added the start of the library. */
        ElfW(Addr) value = d->d_un.d_ptr;
        const void *place = (const void *)(value < base ? value + base : value);
        if (d->d_tag == DT_SYMTAB) s->list = place;
        if (d->d_tag == DT_STRTAB) s->strings = place;
        if (d->d_tag == DT_VERSYM) s->versions = place;
        if (d->d_tag == DT_GNU_HASH) s->hash = place;
        if (d->d_tag == DT_HASH) s->old_hash = place;
    }
    return s->list && s->strings && (s->hash || s->old_hash);
}

bool rt_find_symbols(rt_symbol *wanted, size_t count) {
    const struct r_debug *loader = &_dl_debug_addr ? _dl_debug_addr : &_r_debug;
    const struct link_map *library = loader ? loader->r_map : NULL;
    size_t missing = count;
    symbols s;
    /* What comes before us is not called by us. */
    while (library && library->l_ld != _DYNAMIC) library = library->l_next;
    if (!library) return false;
    while (missing && (library = library->l_next)) {
        if (!find_symbols(library, &s)) continue;
        for (size_t i = 0; i < count; i++) {
            if (wanted[i].function) continue;
            void *function = find_function(&s, library->l_addr, wanted[i].name);
            __atomic_store_n(&wanted[i].function, function, __ATOMIC_RELAXED);
            if (function) missing--;
        }
    }
    return true;
}
