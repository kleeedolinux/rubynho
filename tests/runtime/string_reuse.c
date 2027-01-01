#include "internal.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static void automatic(rn_State *L)
{
    L->gc_threshold = 0;
    rn_safepoint(L);
    assert(rn_status(L) == RN_OK);
}

static void empty_pool(rn_State *L)
{
    for (size_t i = 0; i <= RN_ARRAY_INLINE; ++i) assert(!L->spare_arrays[i]);
    for (size_t i = 0; i < sizeof L->spare_strings / sizeof L->spare_strings[0]; ++i)
        assert(!L->spare_strings[i]);
}

static void reuse(rn_State *L)
{
    size_t idle = rn_stats(L).memory_used;
    String *root = rn_string(L, "keep", 4);
    assert(root && rn_push(L, rn_obj(RN_STRING, root)));
    String *cell = rn_string(L, "drop", 4);
    assert(cell);
    cell->frozen = true;
    cell->ivar_hint = 10;
    cell->locks = 2;
    cell->chars = 4;
    cell->storage = root;
    cell->data = root->data;
    size_t used = rn_stats(L).memory_used;
    automatic(L);
    assert(rn_stats(L).memory_used == used);

    /* A collision must never reuse a differently sized allocation. */
    String *other = rn_string(L, "abcdefgh", 8);
    assert(other && other != cell);
    String *fresh = rn_string_new(L, 4);
    assert(fresh == cell && fresh->data == fresh->bytes && !fresh->storage);
    assert(!fresh->frozen && !fresh->ivar_hint && !fresh->locks && !fresh->hash);
    assert(!fresh->chars);
    for (size_t i = 0; i <= fresh->len; ++i) assert(!fresh->data[i]);
    assert(!memcmp(root->data, "keep", 5));
    assert(rn_stats(L).memory_used == used + other->obj.size);
    assert(rn_pop(L, 1));
    rn_gc(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);

    /* Large buffers bypass the cache. */
    assert(rn_string_new(L, 4096));
    automatic(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);
}

static void churn(rn_State *L)
{
    size_t idle = rn_stats(L).memory_used;
    size_t batch = 16 * (2 * sizeof(String) + 3 + 4 + 2);
    for (unsigned cycle = 0; cycle < 100; ++cycle) {
        for (unsigned n = 0; n < 16; ++n) {
            assert(rn_string(L, "x\0y", 3));
            assert(rn_string(L, "item", 4));
            assert(rn_stats(L).memory_used <= idle + batch);
        }
        automatic(L);
        assert(rn_stats(L).memory_used == idle + batch);
    }

    /* If the workload switches sizes, return idle cells before deciding
     * whether a fresh mark and sweep is necessary. */
    size_t cycles = rn_stats(L).collections;
    L->gc_threshold = idle + batch;
    rn_safepoint(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle && rn_stats(L).collections == cycles);
}

static void pressure(rn_State *L, size_t limit)
{
    size_t idle = rn_stats(L).memory_used;
    for (int i = 0; i < 256; ++i) assert(rn_string(L, "small", 5));
    automatic(L);
    size_t retained = rn_stats(L).memory_used - idle;
    assert(retained > 0 && retained <= limit / 32);

    /* The allocation fits only after dropping the pool, without tracing
     * live objects or running finalizers in the allocator. */
    size_t cycles = rn_stats(L).collections;
    size_t request = limit - idle;
    void *bytes = rn_resize(L, NULL, 0, request);
    assert(bytes && rn_stats(L).memory_used == limit);
    empty_pool(L);
    assert(!rn_string_new(L, 0) && rn_status(L) == RN_MEMORY);
    assert(rn_stats(L).collections == cycles);
    rn_clearerror(L);
    rn_resize(L, bytes, request, 0);
    assert(rn_stats(L).memory_used == idle && rn_stats(L).peak_memory == limit);
}

static void finalize(void *bytes, size_t size)
{
    assert(size == sizeof(unsigned *));
    unsigned **counter = bytes;
    ++**counter;
}

static void mixed(rn_State *L, size_t limit)
{
    static const rn_UserType type = {"probe", finalize};
    unsigned count = 0;
    size_t idle = rn_stats(L).memory_used;
    unsigned **probe = rn_newuserdata(L, sizeof *probe, &type);
    assert(probe);
    *probe = &count;
    assert(rn_pop(L, 1));
    for (int i = 0; i < 128; ++i) {
        assert(rn_array(L, 2));
        assert(rn_string(L, "value", 5));
    }
    automatic(L);
    assert(count == 1 && L->spare_arrays[2]);
    assert(rn_stats(L).memory_used - idle <= limit / 32);
    assert(!rn_gcstep(L, 1));
    empty_pool(L);
    String *s = rn_string(L, "late", 4);
    assert(s && rn_push(L, rn_obj(RN_STRING, s)));
    for (unsigned i = 0; !rn_gcstep(L, 4); ++i) assert(i < 10000);
    assert(!memcmp(s->data, "late", 5) && count == 1);
    assert(rn_pop(L, 1));
    rn_gc(L);
    empty_pool(L);
    assert(rn_stats(L).memory_used == idle);
}

int main(void)
{
    rn_Config config = rn_default_config();
    config.memory_limit = 128 * 1024;
    rn_State *L = rn_newstate(&config);
    assert(L);
    reuse(L);
    churn(L);
    pressure(L, config.memory_limit);
    mixed(L, config.memory_limit);
    assert(rn_string(L, "close", 5));
    automatic(L);
    rn_close(L);
    return 0;
}
