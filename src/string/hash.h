#ifndef RN_STRING_HASH_H
#define RN_STRING_HASH_H
#include <stdint.h>

/* Use the same FNV-1a update for byte spans and streaming transforms. */
#define RN_STRING_HASH_INIT UINT64_C(14695981039346656037)
static inline uint64_t rn_string_hash_byte(uint64_t hash, unsigned char byte)
{
    return (hash ^ byte) * UINT64_C(1099511628211);
}

#endif
