#include "internal.h"
#include <assert.h>

static unsigned finalized;
static void release(void *p, size_t n) {
    assert(n == sizeof(int) && *(int *)p == 42);
    ++finalized;
}
static const rn_UserType sprite = {"Sprite", release};
static const rn_UserType bag = {"Bag", NULL};

static void push_sprite(rn_State *L, unsigned slots) {
    int *p = rn_newuserdatauv(L, sizeof *p, &sprite, slots);
    assert(p && (uintptr_t)p % _Alignof(max_align_t) == 0);
    *p = 42;
}

static void finish(rn_State *L) {
    for (int i = 0; i < 10000; ++i)
        if (rn_gcstep(L, 1)) return;
    assert(0 && "collector stalled");
}

static void edges(void) {
    rn_Config cfg = rn_default_config();
    cfg.gc_step = 1;
    rn_State *L = rn_newstate(&cfg);
    assert(L);
    size_t base = rn_stats(L).memory_used;
    push_sprite(L, 37);
    assert(rn_uservaluecount(L, -1) == 37);
    assert(rn_getiuservalue(L, -1, 37) && rn_isnil(L, -1));
    assert(rn_pop(L, 1));
    push_sprite(L, 1);
    assert(rn_pushvalue(L, 1) && rn_setiuservalue(L, -2, 1));
    assert(rn_setiuservalue(L, -2, 37) && rn_gettop(L) == 1);
    rn_gc(L);
    assert(!finalized);
    Obj *parent = L->stack[0].as.obj;
    while (L->gc_scan != parent) assert(!rn_gcstep(L, 1));
    assert(L->gc_index == 16 && !parent->scanned);
    /* Move a reference from the unscanned tail to the scanned prefix. */
    assert(rn_getiuservalue(L, 1, 37) && rn_setiuservalue(L, 1, 1));
    assert(rn_pushnil(L) && rn_setiuservalue(L, 1, 37));
    finish(L);
    rn_gc(L);
    assert(!finalized && rn_getiuservalue(L, 1, 1));
    void *p;
    assert(rn_checkpayload(L, -1, &sprite, sizeof(int), &p) && *(int *)p == 42);
    assert(rn_getiuservalue(L, -1, 1) && L->stack[2].as.obj == parent);
    assert(rn_settop(L, 0));
    rn_gc(L);
    assert(finalized == 2 && rn_stats(L).memory_used == base);
    rn_close(L);
    assert(finalized == 2);
}

static void bounds(void) {
    rn_State *L = rn_open();
    assert(L);
    assert(!rn_newuserdatauv(L, SIZE_MAX, &bag, 4) && rn_status(L) == RN_MEMORY);
    rn_clearerror(L);
    assert(!rn_newuserdatauv(L, 0, &bag, UINT_MAX) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_newuserdata(L, 0, &bag) && !rn_uservaluecount(L, 1));
    assert(!rn_getiuservalue(L, 1, 1) && rn_status(L) == RN_INDEX);
    rn_clearerror(L);
    void *p = rn_newuserdatauv(L, 0, &bag, UINT16_MAX);
    assert(p && (uintptr_t)p % _Alignof(max_align_t) == 0);
    assert(rn_uservaluecount(L, 2) == UINT16_MAX);
    assert(rn_pushinteger(L, 123));
    assert(!rn_setiuservalue(L, -2, 0) && rn_status(L) == RN_INDEX);
    assert(rn_gettop(L) == 3 && rn_tointeger(L, -1) == 123);
    rn_clearerror(L);
    assert(!rn_setiuservalue(L, -1, 1) && rn_status(L) == RN_TYPE);
    rn_clearerror(L);
    assert(rn_setiuservalue(L, -2, UINT16_MAX));
    rn_gc(L);
    assert(rn_getiuservalue(L, -1, UINT16_MAX) && rn_tointeger(L, -1) == 123);
    assert(rn_settop(L, RN_STACK_MAX));
    assert(!rn_getiuservalue(L, 2, 1) && rn_status(L) == RN_LIMIT);
    assert(rn_gettop(L) == RN_STACK_MAX);
    rn_close(L);
    rn_Config cfg = rn_default_config();
    cfg.memory_limit = 128 * 1024;
    L = rn_newstate(&cfg);
    assert(L && !rn_newuserdatauv(L, 1, &bag, UINT16_MAX));
    assert(rn_status(L) == RN_MEMORY && rn_gettop(L) == 0);
    rn_close(L);
}

int main(void) {
    bounds();
    edges();
    return 0;
}
