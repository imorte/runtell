#ifndef RUNTELL_SHA256_H
#define RUNTELL_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define RT_SHA256_SIZE 32

typedef struct rt_sha256 {
    uint32_t state[8];
    uint64_t length;
    unsigned char block[64];
} rt_sha256;

void rt_sha256_begin(rt_sha256 *s);
void rt_sha256_add(rt_sha256 *s, const void *data, size_t size);
void rt_sha256_end(rt_sha256 *s, unsigned char digest[RT_SHA256_SIZE]);

#endif
