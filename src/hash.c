#include "hash.h"

#include <stdio.h>

#define FNV_OFFSET_BASIS 2166136261u
#define FNV_PRIME        16777619u

uint32_t fnv1a32(const void *buf, size_t len)
{
    const unsigned char *p = buf;
    uint32_t h = FNV_OFFSET_BASIS;

    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= FNV_PRIME;
    }
    return h;
}

void checksum_hex(const char *text, size_t len, char out[CSUM_LEN + 1])
{
    snprintf(out, CSUM_LEN + 1, "%08X", (unsigned int)fnv1a32(text, len));
}
