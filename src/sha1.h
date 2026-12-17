#pragma once
// SHA-1 (FIPS 180-4), for SongCore-compatible level ids.

#include <stddef.h>
#include <stdint.h>

typedef struct Sha1 {
    uint32_t h[5];
    uint64_t length;
    uint8_t block[64];
    size_t used;
} Sha1;

void sha1_init(Sha1 *s);
void sha1_update(Sha1 *s, const void *data, size_t len);
// Writes 40 upper-case hex digits and a NUL to hex.
void sha1_final_hex(Sha1 *s, char hex[41]);
