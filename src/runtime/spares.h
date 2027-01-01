#ifndef RN_RUNTIME_SPARES_H
#define RN_RUNTIME_SPARES_H

#include "internal.h"

/* Each list contains one exact allocation size. A collision falls back to
 * normal allocation, so a short string never consumes a larger cell or
 * inherits a different capacity. Each inline array capacity has its own
 * list, including empty arrays that never allocated an external buffer. */
static inline Obj **spare_slot(rn_State *L, rn_Type type, size_t size)
{
    if (type == RN_ARRAY && size >= sizeof(Array)) {
        size_t payload = size - sizeof(Array);
        if (payload <= RN_ARRAY_INLINE * sizeof(Value) && payload % sizeof(Value) == 0)
            return &L->spare_arrays[payload / sizeof(Value)];
    }
    if (type == RN_STRING && size <= sizeof(String) + 32) {
        size_t count = sizeof L->spare_strings / sizeof L->spare_strings[0];
        return &L->spare_strings[size % count];
    }
    return NULL;
}

/* New objects allocated during marking survive this cycle. Sweep uses a
 * detached list, so allocations during sweep already belong to the next. */
static inline void link_cell(rn_State *L, Obj *obj, rn_Type type, size_t size)
{
    bool marking = L->gc_phase == RN_GC_MARK;
    *obj = (Obj){.next = L->objects, .size = (uint32_t)size, .type = (uint8_t)type,
                 .marked = marking, .scanned = marking};
    L->objects = obj;
#ifdef RN_GC_STRESS
    /* Exercise the ownership of temporaries at the earliest safe point. */
    L->gc_threshold = 0;
#endif
}

#endif
