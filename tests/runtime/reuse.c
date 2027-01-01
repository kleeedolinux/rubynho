#include "internal.h"
#include <assert.h>

/* Force an automatic collection at a safe point without relying on a
 * particular adaptive growth threshold or platform object size. */
static void automatic(rn_State *L)
{
    L->gc_threshold = 0;
    rn_safepoint(L);
}

int main(void)
{
    rn_Config c = rn_default_config();
    c.memory_limit = 128 * 1024;
    rn_State *L = rn_newstate(&c);
    assert(L);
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
    assert(L->spare_arrays && L->spare_arrays != &root->obj);
    Obj *first = L->spare_arrays;
    Array *fresh = rn_array(L, 2);
    assert(fresh && &fresh->obj == first && fresh->len == 0 && fresh->cap == 2);
    assert(fresh->items[0].type == RN_NIL && fresh->items[1].type == RN_NIL);
    assert(rn_stats(L).memory_used == live + retained);
    assert(root->len == 1 && root->items[0].as.i == 123);

    /* A different capacity cannot reuse the retained storage. */
    first = L->spare_arrays;
    Array *other = rn_array(L, 3);
    assert(first && other && first == L->spare_arrays);
    assert(other->cap == 3 && other->len == 0);

    /* The list is reclaimable under pressure, even inside an allocation
     * where collecting the rest of the heap would be unsafe. */
    size_t request = c.memory_limit - rn_stats(L).memory_used + 1;
    void *bytes = rn_resize(L, NULL, 0, request);
    assert(bytes && !L->spare_arrays && rn_stats(L).peak_memory <= c.memory_limit);
    rn_resize(L, bytes, request, 0);
    rn_gc(L);
    assert(!L->spare_arrays && rn_stats(L).memory_used == live);

    /* A spilled array owns an external buffer and must be destroyed. */
    Array *spilled = rn_array(L, 1);
    assert(spilled && rn_array_push(L, spilled, rn_int(1)));
    assert(rn_array_push(L, spilled, rn_int(2)) && !rn_array_embedded(spilled));
    automatic(L);
    assert(!L->spare_arrays && rn_stats(L).memory_used == live);
    assert(rn_pop(L, 1));
    automatic(L);
    assert(L->spare_arrays);
    rn_gc(L);
    assert(!L->spare_arrays && rn_stats(L).memory_used == idle);
    assert(rn_array(L, 2));
    automatic(L);
    assert(L->spare_arrays);
    rn_close(L);
}
