/*
 * dlsym would do the same, but on many systems it is in a library of its own, and a program
 * that does not use that one does not have it.
 */
#include "symbols.h"

#include <elf.h>
#include <link.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *, size_t, void *), void *)
    __attribute__((weak));

/* What there is to know about the symbols of a library. */
typedef struct symbols {
    const ElfW(Sym) *list;
    const char *strings;
    const ElfW(Half) *versions; /* or NULL */
    const uint32_t *hash;       /* one of these two */
    const uint32_t *old_hash;
} symbols;

typedef struct search {
    const char *name;
    bool passed; /* the libraries from here on come after us */
    void *found;
} search;

static bool is_same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

/* The number of the symbol, or 0. */
static uint32_t find(const symbols *s, const char *name) {
    if (!s->hash) {
        for (uint32_t i = 1; i < s->old_hash[1]; i++) {
            if (is_same(s->strings + s->list[i].st_name, name)) return i;
        }
        return 0;
    }
    uint32_t buckets = s->hash[0], first = s->hash[1], filter = s->hash[2], hash = 5381;
    const uint32_t *bucket = s->hash + 4 + filter * (sizeof(ElfW(Addr)) / sizeof *bucket);
    const uint32_t *chain = bucket + buckets;
    for (const char *p = name; *p; p++) hash = hash * 33 + (unsigned char)*p;
    uint32_t i = buckets ? bucket[hash % buckets] : 0;
    if (i < first || !i) return 0;
    for (;; i++) {
        uint32_t other = chain[i - first]; /* the lowest bit marks the last one */
        if ((other | 1) == (hash | 1) && is_same(s->strings + s->list[i].st_name, name)) return i;
        if (other & 1) return 0;
    }
}

static int look_into(struct dl_phdr_info *info, size_t size, void *context) {
    search *s = context;
    symbols known = {0};
    const ElfW(Dyn) *dynamic = NULL;
    ElfW(Addr) base = info->dlpi_addr;
    (void)size;
    for (size_t i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *part = &info->dlpi_phdr[i];
        ElfW(Addr) start = base + part->p_vaddr;
        if (part->p_type == PT_DYNAMIC) dynamic = (const ElfW(Dyn) *)start;
        if (part->p_type == PT_LOAD && (ElfW(Addr))&look_into - start < part->p_memsz) {
            s->passed = true;
            return 0;
        }
    }
    if (!s->passed || !dynamic) return 0;
    for (; dynamic->d_tag != DT_NULL; dynamic++) {
        /* Some loaders have already added the start of the library. */
        ElfW(Addr) value = dynamic->d_un.d_ptr;
        const void *place = (const void *)(value < base ? value + base : value);
        if (dynamic->d_tag == DT_SYMTAB) known.list = place;
        if (dynamic->d_tag == DT_STRTAB) known.strings = place;
        if (dynamic->d_tag == DT_VERSYM) known.versions = place;
        if (dynamic->d_tag == DT_GNU_HASH) known.hash = place;
        if (dynamic->d_tag == DT_HASH) known.old_hash = place;
    }
    if (!known.list || !known.strings || (!known.hash && !known.old_hash)) return 0;
    uint32_t i = find(&known, s->name);
    const ElfW(Sym) *symbol = &known.list[i];
    if (!i || !symbol->st_shndx || (symbol->st_info & 0xf) != STT_FUNC) return 0;
    if (known.versions && known.versions[i] & 0x8000) return 0; /* kept for old programs */
    s->found = (void *)(base + symbol->st_value);
    return 1;
}

void *rt_next_symbol(void **known, const char *name) {
    void *function = __atomic_load_n(known, __ATOMIC_RELAXED);
    if (function || !dl_iterate_phdr) return function;
    search s = {name, false, NULL};
    dl_iterate_phdr(look_into, &s);
    __atomic_store_n(known, s.found, __ATOMIC_RELAXED);
    return s.found;
}
