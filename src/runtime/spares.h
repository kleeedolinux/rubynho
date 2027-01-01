#ifndef RN_RUNTIME_SPARES_H
#define RN_RUNTIME_SPARES_H

#include "internal.h"

/* Each list contains one exact allocation size. A collision falls back to
 * normal allocation, so a short string never consumes a larger cell or
 * inherits a different capacity. Arrays must also pass the inline check
 * before being retained. */
static inline Obj **spare_slot(rn_State *L, rn_Type type, size_t size)
{
    if (type == RN_ARRAY) return &L->spare_arrays;
    if (type == RN_STRING && size <= sizeof(String) + 32) {
        size_t count = sizeof L->spare_strings / sizeof L->spare_strings[0];
        return &L->spare_strings[size % count];
    }
    return NULL;
}

#endif
