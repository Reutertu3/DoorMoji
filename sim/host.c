// dm_inflate for the computer: zlib. The firmware uses the inflater in the ESP32-S3 ROM.
#include <zlib.h>

#include "proto.h"

long dm_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    uLongf out = cap;
    return uncompress(dst, &out, src, n) == Z_OK ? (long)out : -1;
}

void dm_pace(void) {}
