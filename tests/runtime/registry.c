#include "internal.h"
#include "collections/local.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

typedef struct { int id; unsigned *calls; } Sprite;

static void finalize(void *data, size_t size)
{
    Sprite *sprite = data;
    assert(size == sizeof *sprite && ++*sprite->calls == 1);
}

static const rn_UserType sprite_type = {"Sprite", finalize};

static void finish(rn_State *L)
{
    for (unsigned i = 0; i < 100000; ++i)
        if (rn_gcstep(L, 1)) return;
    assert(0 && "registry scan stalled");
}

/* Move a live tail value behind the scanner, then transfer a second,
 * still unscanned value onto the host stack. The collector saw neither
 * of these edges at the start of marking. */
static void move_roots(void)
{
    enum { COUNT = 256 };
    rn_Config c = rn_default_config();
    c.gc_step = 1;
    rn_State *L = rn_newstate(&c);
    assert(L);
    unsigned calls[COUNT] = {0};
    rn_Ref refs[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        Sprite *p = rn_newuserdata(L, sizeof *p, &sprite_type);
        assert(p);
        *p = (Sprite){i, &calls[i]};
        refs[i] = rn_ref(L, -1);
        assert(refs[i] != RN_NOREF && rn_pop(L, 1));
    }
    rn_gc(L);
    Hash *h = L->registry;
    while (L->gc_scan != &h->obj) assert(!rn_gcstep(L, 1));
    assert(L->gc_index == 16 && !h->obj.scanned);
    assert(!h->entries[COUNT - 1].value.as.obj->marked);
    assert(!h->entries[80].value.as.obj->marked);
    assert(rn_getref(L, refs[80]));
    size_t used = L->stats.memory_used;
    uint64_t work = L->stats.instructions;
    L->config.memory_limit = used;
    assert(rn_unref(L, refs[2]) && rn_unref(L, refs[80]));
    assert(h->entries[2].key.as.i == refs[COUNT - 1]);
    assert(h->entries[2].value.as.obj->marked && L->stack[0].as.obj->marked);
    assert(!h->entries[90].value.as.obj->marked && !h->obj.scanned);
    assert(L->stats.memory_used == used && L->stats.instructions == work);
    assert(!rn_gcstep(L, 1) && L->gc_index == 32);
    finish(L);
    for (int i = 0; i < COUNT; ++i) assert(!calls[i]);
    Sprite *saved = rn_touserdata(L, 1, &sprite_type);
    assert(saved && saved->id == 80 && rn_pop(L, 1));
    assert(rn_getref(L, refs[COUNT - 1]));
    Sprite *moved = rn_touserdata(L, 1, &sprite_type);
    assert(moved && moved->id == COUNT - 1 && rn_pop(L, 1));
    rn_gc(L);
    for (int i = 0; i < COUNT; ++i) assert(calls[i] == (unsigned)(i == 2 || i == 80));
    assert(!rn_getref(L, refs[2]) && rn_status(L) == RN_API);
    /* Releasing a live reference must not clear a pending host error. */
    assert(rn_unref(L, refs[3]) && rn_status(L) == RN_API);
    rn_clearerror(L);
    while (L->gc_phase != RN_GC_SWEEP) assert(!rn_gcstep(L, 1));
    assert(rn_unref(L, refs[4]));
    finish(L);
    assert(calls[3] == 1 && !calls[4]);
    rn_close(L);
    for (int i = 0; i < COUNT; ++i) assert(calls[i] == 1);
}

/* Force wraparound in the actual open-addressed registry. Remove in a
 * permutation so both nonterminal probes and the final dense entry move. */
static void collisions(void)
{
    enum { COUNT = 64 };
    rn_State *L = rn_open();
    assert(L);
    rn_Ref refs[COUNT];
    bool alive[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        rn_Ref next = L->next_ref + 1;
        size_t desired = i % 5 ? COUNT * 2 - 2 : 0;
        while ((col_hash(rn_int(next)) & (COUNT * 2 - 1)) != desired) ++next;
        L->next_ref = next - 1;
        assert(rn_pushinteger(L, i));
        refs[i] = rn_ref(L, -1);
        assert(refs[i] == next && rn_pop(L, 1));
        alive[i] = true;
    }
    assert(L->registry->cap == COUNT && L->registry->slots[0]);
    for (int step = 0; step < COUNT; ++step) {
        int i = (step * 23) % COUNT;
        assert(rn_unref(L, refs[i]));
        alive[i] = false;
        assert(!rn_unref(L, refs[i]));
        rn_clearerror(L);
        for (int j = 0; j < COUNT; ++j) {
            if (alive[j]) {
                assert(rn_getref(L, refs[j]) && rn_tointeger(L, -1) == j);
                assert(rn_pop(L, 1));
            } else {
                assert(!rn_getref(L, refs[j]) && rn_status(L) == RN_API);
                rn_clearerror(L);
            }
        }
    }
    for (int i = 0; i < COUNT * 2; ++i) assert(!L->registry->slots[i]);
    assert(rn_pushnil(L) && rn_ref(L, -1) > refs[COUNT - 1]);
    rn_close(L);
}

/* Interleave growth, replacement and stale handles. Rehashing after an
 * earlier tail swap must still resolve every active reference. */
static void churn(void)
{
    enum { SLOTS = 1024 };
    rn_Ref refs[SLOTS] = {0};
    int values[SLOTS] = {0};
    rn_State *L = rn_open();
    assert(L);
    uint32_t seed = 144;
    for (int i = 0; i < 50000; ++i) {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        unsigned slot = (seed >> 12) % SLOTS;
        if (refs[slot]) {
            assert(rn_getref(L, refs[slot]) && rn_tointeger(L, -1) == values[slot]);
            assert(rn_pop(L, 1) && rn_unref(L, refs[slot]));
            assert(!rn_getref(L, refs[slot]) && rn_status(L) == RN_API);
            rn_clearerror(L);
            refs[slot] = RN_NOREF;
        } else {
            values[slot] = i;
            assert(rn_pushinteger(L, i));
            refs[slot] = rn_ref(L, -1);
            assert(refs[slot] != RN_NOREF && rn_pop(L, 1));
        }
        if (i % 13 == 0) rn_gcstep(L, 1);
    }
    for (int i = 0; i < SLOTS; ++i) {
        if (!refs[i]) continue;
        assert(rn_getref(L, refs[i]) && rn_tointeger(L, -1) == values[i]);
        assert(rn_pop(L, 1) && rn_unref(L, refs[i]));
    }
    assert(L->registry->len == 0);
    rn_close(L);
}

int main(void)
{
    move_roots();
    collisions();
    churn();
    return 0;
}
