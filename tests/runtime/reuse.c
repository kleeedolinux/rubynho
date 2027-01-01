#include "internal.h"
#include <assert.h>

/* Force an automatic collection at a safe point without relying on a
 * particular adaptive growth threshold or platform object size. */
static void automatic(rn_State *L)
{
    L->gc_threshold = 0;
    rn_safepoint(L);
}

static void empty_pool(rn_State *L)
{
    for (size_t n = 0; n <= RN_ARRAY_INLINE; ++n) assert(!L->spare_arrays[n]);
}

static void mixed_arrays(rn_State *L)
{
    size_t idle = rn_stats(L).memory_used;
    Array *old[RN_ARRAY_INLINE + 1];
    Value values[RN_ARRAY_INLINE];
    for (size_t n = 0; n <= RN_ARRAY_INLINE; ++n) {
        old[n] = rn_array(L, n);
        assert(old[n]);
        for (size_t i = 0; i < n; ++i)
            assert(rn_array_push(L, old[n], rn_obj(RN_ARRAY, old[n])));
        if (n) values[n - 1] = rn_int((int64_t)n);
    }
    size_t used = rn_stats(L).memory_used;
    automatic(L);
    assert(rn_stats(L).memory_used == used);
    for (size_t n = 0; n <= RN_ARRAY_INLINE; ++n) {
        assert(L->spare_arrays[n] == &old[n]->obj);
        Array *fresh = rn_array_copy(L, n ? values : NULL, n);
        assert(fresh == old[n] && !L->spare_arrays[n]);
        assert(fresh->len == n && fresh->cap == n);
        assert(fresh->items == (n ? fresh->initial : NULL));
        assert(!fresh->obj.marked && !fresh->obj.scanned && !fresh->obj.gray);
        for (size_t i = 0; i < n; ++i)
            assert(fresh->items[i].type == RN_INTEGER && fresh->items[i].as.i == (int64_t)i + 1);
    }
    assert(rn_stats(L).memory_used == used);
    automatic(L);
    assert(rn_stats(L).memory_used == used);
    assert(!rn_gcstep(L, 1));
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);
    rn_gc(L);

    /* An empty array that grew a buffer must release it, even if cleared. */
    Array *grown = rn_array(L, 0);
    assert(grown && rn_array_push(L, grown, rn_int(1)));
    grown->len = 0;
    assert(rn_array(L, RN_ARRAY_INLINE + 1));
    automatic(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);

    /* All capacities share one quota. A large unrelated allocation can
     * reclaim the whole pool without tracing or starting a new cycle. */
    for (size_t i = 0; i < 16; ++i)
        for (size_t n = 0; n <= RN_ARRAY_INLINE; ++n) assert(rn_array(L, n));
    automatic(L);
    size_t retained = rn_stats(L).memory_used - idle;
    assert(retained && retained <= L->config.memory_limit / 32);
    for (size_t n = 0; n <= RN_ARRAY_INLINE; ++n) assert(L->spare_arrays[n]);
    size_t cycles = rn_stats(L).collections;
    size_t request = L->config.memory_limit - idle;
    void *buffer = rn_resize(L, NULL, 0, request);
    assert(buffer && rn_stats(L).memory_used == L->config.memory_limit);
    assert(rn_stats(L).collections == cycles);
    empty_pool(L);
    rn_resize(L, buffer, request, 0);
    assert(rn_stats(L).memory_used == idle);
}

int main(void)
{
    rn_Config c = rn_default_config();
    c.memory_limit = 128 * 1024;
    rn_State *L = rn_newstate(&c);
    assert(L);
    mixed_arrays(L);
    size_t idle = rn_stats(L).memory_used;
    Array *root = rn_array(L, 2);
    assert(root && rn_push(L, rn_obj(RN_ARRAY, root)));
    assert(rn_array_push(L, root, rn_int(123)));
    size_t live = rn_stats(L).memory_used;
    for (size_t i = 0; i < 160; ++i) {
        Array *dead = rn_array(L, 2);
        assert(dead && rn_array_push(L, dead, rn_obj(RN_ARRAY, dead)));
        assert(rn_array_push(L, dead, rn_int(42)));
    }
    automatic(L);
    size_t retained = rn_stats(L).memory_used - live;
    assert(retained && retained <= c.memory_limit / 32);
    assert(L->spare_arrays[2] && L->spare_arrays[2] != &root->obj);
    Obj *first = L->spare_arrays[2];
    Array *fresh = rn_array(L, 2);
    assert(fresh && &fresh->obj == first && fresh->len == 0 && fresh->cap == 2);
    assert(fresh->items[0].type == RN_NIL && fresh->items[1].type == RN_NIL);
    assert(rn_stats(L).memory_used == live + retained);
    assert(root->len == 1 && root->items[0].as.i == 123);

    /* A different capacity cannot reuse the retained storage. */
    first = L->spare_arrays[2];
    Array *other = rn_array(L, 3);
    assert(first && other && first == L->spare_arrays[2]);
    assert(other->cap == 3 && other->len == 0);

    /* The list is reclaimable under pressure, even inside an allocation
     * where collecting the rest of the heap would be unsafe. */
    size_t request = c.memory_limit - rn_stats(L).memory_used + 1;
    void *bytes = rn_resize(L, NULL, 0, request);
    assert(bytes && rn_stats(L).peak_memory <= c.memory_limit);
    empty_pool(L);
    rn_resize(L, bytes, request, 0);
    rn_gc(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == live);

    /* A spilled array owns an external buffer and must be destroyed. */
    Array *spilled = rn_array(L, 1);
    assert(spilled && rn_array_push(L, spilled, rn_int(1)));
    assert(rn_array_push(L, spilled, rn_int(2)) && !rn_array_embedded(spilled));
    automatic(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == live);
    assert(rn_pop(L, 1));
    automatic(L);
    assert(L->spare_arrays[2]);
    rn_gc(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);
    assert(rn_array(L, 2));
    automatic(L);
    assert(L->spare_arrays[2]);
    rn_close(L);
}
