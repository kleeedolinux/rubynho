#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static size_t retained(const rn_State *L)
{
    size_t bytes = 0;
    for (size_t i = 0; i <= RN_ARRAY_INLINE; ++i)
        for (Obj *o = L->spare_arrays[i]; o; o = o->next) {
            assert(o->type == RN_ARRAY && o->size == sizeof(Array) + i * sizeof(Value));
            bytes += o->size;
        }
    for (size_t i = 0; i < sizeof L->spare_strings / sizeof L->spare_strings[0]; ++i)
        for (Obj *o = L->spare_strings[i]; o; o = o->next) {
            assert(o->type == RN_STRING);
            bytes += o->size;
        }
    assert(bytes == L->spare_bytes && bytes <= 65536 && bytes <= L->config.memory_limit / 32);
    assert(bytes <= L->stats.memory_used && L->stats.peak_memory <= L->config.memory_limit);
    return bytes;
}

static void finish(rn_State *L)
{
    for (int i = 0; i < 10000; ++i)
        if (rn_gcstep(L, 1)) return;
    assert(0 && "incremental collection stalled");
}

static void during_sweep(rn_State *L)
{
    size_t base = L->stats.memory_used;
    Array *old = rn_array(L, 1);
    assert(old && rn_array_push(L, old, rn_obj(RN_ARRAY, old)));
    String *secret = rn_string(L, "secret", 6);
    assert(secret);
    secret->frozen = true;
    size_t live = L->stats.memory_used;
    while (!L->spare_arrays[1]) assert(!rn_gcstep(L, 1));
    assert(L->gc_phase == RN_GC_SWEEP && retained(L) == live - base);

    /* Between two sweep steps these cells leave the pool, with all old
     * metadata, data and self references overwritten. */
    String *s = rn_string_new(L, 6);
    assert(s == secret && !s->frozen && !s->storage && s->data == s->bytes);
    for (size_t i = 0; i <= s->len; ++i) assert(!s->data[i]);
    memcpy(s->data, "public", 6);
    rn_string_seal(s);
    Value item = rn_obj(RN_STRING, s);
    Array *a = rn_array_copy(L, &item, 1);
    assert(a == old && !a->obj.marked && !a->obj.scanned);
    assert(rn_push(L, rn_obj(RN_ARRAY, a)) && !retained(L));
    finish(L);
    finish(L);
    assert(L->stats.memory_used == live && a->items[0].as.str == s);
    assert(!memcmp(s->data, "public", 7));
    assert(rn_pop(L, 1));
    finish(L);
    assert(retained(L) == live - base);

    /* Reuse during the following mark must survive that cycle. */
    assert(!rn_gcstep(L, 1) && L->gc_phase == RN_GC_MARK);
    assert(retained(L) == live - base);
    a = rn_array(L, 1);
    assert(a == old && a->obj.marked && a->obj.scanned);
    assert(!a->len && a->items[0].type == RN_NIL);
    assert(rn_push(L, rn_obj(RN_ARRAY, a)));
    finish(L);
    assert(!retained(L) && L->stats.memory_used == base + a->obj.size);
    assert(!a->obj.marked && !a->obj.scanned && rn_pop(L, 1));
    rn_gc(L);
    assert(!retained(L) && L->stats.memory_used == base);
}

static void pressure(rn_State *L)
{
    size_t base = L->stats.memory_used;
    for (size_t i = 0; i < 100; ++i) {
        assert(rn_array(L, 2));
        assert(rn_string(L, "short", 5));
    }
    while (L->gc_phase != RN_GC_SWEEP || L->gc_pending) assert(!rn_gcstep(L, 1));
    size_t bytes = retained(L);
    assert(bytes && bytes == L->stats.memory_used - base);
    /* A one-byte shortfall releases one cell, even mid-sweep. */
    size_t request = L->config.memory_limit - L->stats.memory_used + 1;
    assert(rn_reserve(L, request));
    assert(retained(L) == bytes - sizeof(Array) - 2 * sizeof(Value));
    rn_release(L, request);
    request = L->config.memory_limit - base;
    assert(rn_reserve(L, request));
    assert(!retained(L) && L->stats.memory_used == L->config.memory_limit);
    assert(!rn_string_new(L, 0) && rn_status(L) == RN_MEMORY);
    rn_release(L, request);
    rn_clearerror(L);
    finish(L);
    assert(!retained(L) && L->stats.memory_used == base);
}

static void budgeted_trim(rn_State *L)
{
    size_t base = L->stats.memory_used;
    size_t cell = sizeof(Array) + 2 * sizeof(Value);
    for (size_t i = 0; i < 1000; ++i) assert(rn_array(L, 2));
    while (L->gc_phase != RN_GC_SWEEP || L->gc_pending) assert(!rn_gcstep(L, 1));
    size_t bytes = retained(L);
    size_t request = L->config.memory_limit - L->stats.memory_used;
    assert(bytes > 8192 && rn_reserve(L, request));

    /* A tight quota shrinks the growth allowance at the end of sweep.
     * Neither that trim nor aging out the remaining pool in the next
     * cycle may release more than one cell in a one-unit step. */
    size_t start = bytes;
    while (!rn_gcstep(L, 1)) {
        bytes -= cell;
        assert(retained(L) == bytes);
    }
    assert(bytes && bytes < start && retained(L) == bytes);
    rn_release(L, request);
    assert(bytes && !rn_gcstep(L, 1) && retained(L) == bytes);
    while (bytes) {
        bytes -= cell;
        assert(!rn_gcstep(L, 1) && retained(L) == bytes);
    }
    finish(L);
    assert(L->stats.memory_used == base && L->stats.gc_max_step == 1);
}

static void automatic(void)
{
    rn_Config c = rn_default_config();
    c.gc_step = 32;
    rn_State *L = rn_newstate(&c);
    assert(L);
    size_t base = L->stats.memory_used;
    size_t hits = 0;
    for (int i = 0; i < 10000; ++i) {
        size_t before = L->spare_bytes;
        Value pair[] = {rn_int(i), rn_int(i + 1)};
        Array *a = rn_array_copy(L, pair, 2);
        assert(a && a->len == 2 && a->items[1].as.i == i + 1);
        if (L->spare_bytes < before) ++hits;
        rn_safepoint(L);
    }
    assert(hits && L->stats.collections > 1 && L->stats.gc_max_step <= c.gc_step);
    rn_gc(L);
    assert(!retained(L) && L->stats.memory_used == base);
    rn_close(L);
}

int main(void)
{
    rn_Config c = rn_default_config();
    c.memory_limit = 1024 * 1024;
    c.gc_step = 1;
    rn_State *L = rn_newstate(&c);
    assert(L);
    during_sweep(L);
    pressure(L);
    budgeted_trim(L);
    rn_close(L);
    automatic();
    return 0;
}
