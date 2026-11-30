#ifndef HASH_H
#define HASH_H

#include <stddef.h>
#include <stdint.h>

#include "common.h"

uint32_t fnv1a32(const void *buf, size_t len);

void checksum_hex(const char *text, size_t len, char out[CSUM_LEN + 1]);

#endif
