#include "internal.h"
#include <stdlib.h>

/* All external buffers and executable pages share the same quota. An
 * unsuccessful growth leaves the caller's old allocation intact. */
bool rn_reserve(rn_State *L, size_t bytes)
{
    if (bytes > L->config.memory_limit - L->stats.memory_used && L->spare_arrays)
        rn_release_spares(L);
    if (bytes > L->config.memory_limit - L->stats.memory_used && L->shapes)
        rn_shapes_free(L);
    if (bytes > L->config.memory_limit - L->stats.memory_used)
        return rn_fail(L, RN_MEMORY, "memory limit exceeded");
    L->stats.memory_used += bytes;
    if (L->stats.peak_memory < L->stats.memory_used)
        L->stats.peak_memory = L->stats.memory_used;
    return true;
}

void rn_release(rn_State *L, size_t bytes)
{
    if (bytes > L->stats.memory_used) {
        rn_fail(L, RN_API, "invalid memory accounting");
        return;
    }
    L->stats.memory_used -= bytes;
}

void *rn_resize(rn_State *L, void *ptr, size_t old_size, size_t new_size)
{
    if (!new_size) {
        free(ptr);
        rn_release(L, old_size);
        return NULL;
    }
    if (new_size > old_size && !rn_reserve(L, new_size - old_size)) return NULL;
    void *p = realloc(ptr, new_size);
    if (!p) {
        if (new_size > old_size) rn_release(L, new_size - old_size);
        rn_fail(L, RN_MEMORY, "allocation failed");
        return NULL;
    }
    if (new_size < old_size) rn_release(L, old_size - new_size);
    return p;
}

void *rn_alloc_obj(rn_State *L, rn_Type type, size_t size)
{
    if (size < sizeof(Obj) || size > UINT32_MAX) {
        rn_fail(L, RN_MEMORY, "invalid object size");
        return NULL;
    }
    Obj *obj;
    if (type == RN_ARRAY && L->spare_arrays && L->spare_arrays->size == size) {
        /* Retained cells are already charged to this state. Never expose
         * references or lengths left behind by an earlier array. */
        obj = L->spare_arrays;
        L->spare_arrays = obj->next;
        memset(obj, 0, size);
    } else {
        if (!rn_reserve(L, size)) return NULL;
        obj = calloc(1, size);
        if (!obj) {
            rn_release(L, size);
            rn_fail(L, RN_MEMORY, "allocation failed");
            return NULL;
        }
    }
    obj->size = (uint32_t)size;
    obj->type = (uint8_t)type;
    /* Objects allocated while marking survive this cycle. Sweep uses a
     * detached list, so allocations during sweep already belong to the next. */
    obj->marked = obj->scanned = L->gc_phase == RN_GC_MARK;
    obj->next = L->objects;
    L->objects = obj;
#ifdef RN_GC_STRESS
    /* Exercise the ownership of temporaries at the earliest safe point. */
    L->gc_threshold = 0;
#endif
    return obj;
}

String *rn_string_new(rn_State *L, size_t len)
{
    if (len > UINT32_MAX - sizeof(String) - 1) {
        rn_fail(L, RN_MEMORY, "invalid string length");
        return NULL;
    }
    String *s = rn_alloc_obj(L, RN_STRING, sizeof(String) + len + 1);
    if (!s) return NULL;
    s->data = s->bytes;
    s->len = len;
    return s;
}

uint64_t rn_string_hash(const char *data, size_t len)
{
    return rn_string_hash_extend(UINT64_C(14695981039346656037), data, len);
}

uint64_t rn_string_hash_extend(uint64_t h, const char *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        h ^= (unsigned char)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

void rn_string_seal(String *s)
{
    s->hash = rn_string_hash(s->data, s->len);
}

String *rn_string(rn_State *L, const char *data, size_t len)
{
    if (!data && len) {
        rn_fail(L, RN_API, "missing string data");
        return NULL;
    }
    String *s = rn_string_new(L, len);
    if (!s) return NULL;
    if (len) memcpy(s->data, data, len);
    rn_string_seal(s);
    return s;
}

Value rn_str(rn_State *L, const char *data, size_t len)
{
    return rn_obj(RN_STRING, rn_string(L, data, len));
}

Value rn_symbol(rn_State *L, const char *data, size_t len)
{
    String *s = rn_string(L, data, len);
    if (s) s->frozen = true;
    return rn_obj(RN_SYMBOL, s);
}
