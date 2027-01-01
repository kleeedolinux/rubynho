#include "internal.h"
#include "collections/local.h"
#include <assert.h>

static void finish(rn_State *L)
{
    for (size_t n = 0; n < 100000; ++n)
        if (rn_gcstep(L, 1)) return;
    assert(0 && "incremental collection stalled");
}

static void check(Value v, const char *expected)
{
    assert(v.type == RN_STRING && v.as.str->len == strlen(expected));
    assert(!memcmp(v.as.str->data, expected, v.as.str->len));
}

static void scan_to(rn_State *L, Obj *obj, size_t cursor)
{
    while (L->gc_scan != obj) assert(!rn_gcstep(L, 1));
    assert(L->gc_index == cursor);
}

/* Move a value from beyond the scan cursor into a previously visited
 * slot. Exercise growth and bulk movement in the middle of the scan. */
static void moving_array(void)
{
    rn_State *L = rn_open();
    assert(L);
    size_t base = rn_stats(L).memory_used;
    Array *a = rn_array(L, 64);
    assert(a && rn_push(L, rn_obj(RN_ARRAY, a)));
    for (int i = 0; i < 64; ++i) assert(rn_array_push(L, a, rn_str(L, "live", 4)));
    assert(rn_array_set(L, a, 31, rn_str(L, "moved", 5)));
    assert(rn_array_set(L, a, 63, rn_str(L, "last", 4)));
    scan_to(L, &a->obj, 16);
    assert(!a->items[31].as.obj->marked);
    assert(rn_array_set(L, a, 0, a->items[31]));
    assert(rn_array_set(L, a, 31, rn_nil()));
    assert(rn_array_push(L, a, rn_str(L, "late", 4)));
    assert(!rn_gcstep(L, 1) && L->gc_index == 32);
    Value out;
    String *reverse = rn_string(L, "reverse!", 8);
    assert(reverse && rn_send(L, L->stack[0], reverse, 0, NULL, rn_nil(), &out));
    finish(L);
    check(a->items[0], "late");
    check(a->items[1], "last");
    check(a->items[64], "moved");
    assert(rn_pop(L, 1));
    finish(L);
    assert(rn_stats(L).memory_used == base);
    rn_close(L);
}

static void moving_hash(void)
{
    rn_State *L = rn_open();
    assert(L);
    Hash *h = rn_hash(L);
    assert(h && rn_push(L, rn_obj(RN_HASH, h)));
    for (int i = 0; i < 40; ++i)
        assert(rn_hash_set(L, h, rn_int(i), rn_str(L, "val", 3)));
    assert(rn_hash_set(L, h, rn_int(33), rn_str(L, "saved", 5)));
    scan_to(L, &h->obj, 8);
    assert(!rn_hash_get(h, rn_int(33)).as.obj->marked);
    assert(rn_hash_set(L, h, rn_int(3), rn_hash_get(h, rn_int(33))));
    assert(rn_hash_set(L, h, rn_int(33), rn_nil()));
    assert(col_remove(L, h, 0)); /* Entry 8 moves to a scanned index. */
    finish(L);
    check(rn_hash_get(h, rn_int(3)), "saved");
    check(rn_hash_get(h, rn_int(8)), "val");
    assert(rn_stats(L).gc_max_step == 1);
    rn_close(L);
}

/* A large row of instances should not build up a whole-array worklist
 * before tracing its first fields. Count the visits instead of timing
 * machine-dependent pauses. Keep an old edge alive across a suspended
 * scan and resize the parent without invalidating its cursor. */
static void sprite_batches(void)
{
    rn_State *L = rn_open();
    assert(L);
    Array *a = rn_array(L, 64);
    assert(a && rn_push(L, rn_obj(RN_ARRAY, a)));
    String *key = rn_symbol(L, "@tag", 4).as.str;
    assert(key);
    for (int i = 0; i < 64; ++i) {
        Instance *obj = rn_alloc_obj(L, RN_OBJECT, sizeof *obj);
        assert(obj);
        obj->klass = L->object_class;
        Value v = rn_obj(RN_OBJECT, obj);
        assert(rn_array_push(L, a, v));
        assert(rn_set_ivar(L, v, key, rn_str(L, "sprite", 6)));
    }
    scan_to(L, &a->obj, 16);
    assert(!rn_gcstep(L, 7));
    size_t visited = 0;
    for (int i = 0; i < 16; ++i) visited += a->items[i].as.obj->scanned;
    assert(visited == 7 && L->gc_scan == &a->obj && L->gc_index == 16);
    assert(!a->items[16].as.obj->marked);
    assert(!rn_gcstep(L, 9));
    for (int i = 0; i < 16; ++i) assert(a->items[i].as.obj->scanned);
    assert(L->gc_index == 16);
    assert(rn_array_push(L, a, a->items[63]));
    assert(rn_array_set(L, a, 63, rn_nil()));
    assert(!rn_gcstep(L, 32));
    assert(L->gc_scan == &a->obj && L->gc_index == 48 && L->gc_end == 64);
    assert(!a->items[48].as.obj->marked);
    finish(L);
    Value tag;
    assert(rn_get_ivar(L, a->items[64], key, &tag));
    check(tag, "sprite");
    assert(rn_stats(L).gc_max_step == 32 && rn_pop(L, 1));
    assert(rn_gcstep(L, SIZE_MAX));
    rn_close(L);
}

static int snapshot(rn_State *L)
{
    rn_gc(L);
    assert(!rn_gcstep(L, 1));
    L->gc_threshold = SIZE_MAX;
    return 0;
}

static int collect(rn_State *L)
{
    if (L->gc_phase != RN_GC_IDLE) finish(L);
    return 0;
}

static void script_edges(void)
{
    rn_Config c = rn_default_config();
    c.gc_step = 1;
    rn_State *L = rn_newstate(&c);
    assert(L && rn_register(L, "snapshot", snapshot) && rn_register(L, "collect_now", collect));
    assert(rn_eval(L,
        "class Box; def take; @one = 'field'; value = 'captured'; i = 8; "
        "reader = -> { value }; snapshot; result = [@one, reader.call]; "
        "@one = nil; value = i + 1; collect_now; result.join; end; end; Box.new.take") == RN_OK);
    check(L->stack[0], "fieldcaptured");
    assert(rn_pop(L, 1));
    assert(rn_eval(L, "module Inner; def number = 42; end; module Outer; end; "
                      "class Host; include Outer; end; nil") == RN_OK);
    rn_gc(L);
    while (L->gc_phase != RN_GC_SWEEP) assert(!rn_gcstep(L, 1));
    assert(L->gc_pending && !L->objects);
    assert(rn_eval(L, "module Outer; include Inner; end; Host.new.number") == RN_OK);
    assert(rn_tointeger(L, -1) == 42);
    if (L->gc_phase != RN_GC_IDLE) finish(L);
    assert(rn_eval(L, "Host.new.number") == RN_OK && rn_tointeger(L, -1) == 42);
    rn_close(L);
}

int main(void)
{
    moving_array();
    moving_hash();
    sprite_batches();
    script_edges();
    return 0;
}
