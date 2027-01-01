#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

typedef struct {
    rn_State *state;
    unsigned *count;
} Probe;

static void finalize(void *payload, size_t size)
{
    assert(size == sizeof(Probe));
    Probe *probe = payload;
    assert(++*probe->count == 1);
    rn_State *L = probe->state;
    rn_Stats before = rn_stats(L);
    assert(!rn_gcstep(L, SIZE_MAX));
    rn_Stats after = rn_stats(L);
    assert(after.gc_steps == before.gc_steps && after.collections == before.collections);
}

static const rn_UserType probe_type = {"Probe", finalize};

static Probe *push_probe(rn_State *L, unsigned *count)
{
    Probe *p = rn_newuserdata(L, sizeof(Probe), &probe_type);
    assert(p);
    *p = (Probe){L, count};
    return p;
}

static void finish_cycle(rn_State *L, size_t work)
{
    rn_Stats before = rn_stats(L);
    for (unsigned i = 1; i <= 100000; ++i) {
        bool done = rn_gcstep(L, work);
        rn_Stats after = rn_stats(L);
        assert(after.gc_steps == before.gc_steps + i);
        assert(after.collections == before.collections + (size_t)done);
        if (done) return;
    }
    assert(0 && "collector made no progress");
}

static void host_steps(void)
{
    rn_Config config = rn_default_config();
    assert(config.gc_step == 0);
    config.gc_step = 1;
    rn_State *L = rn_newstate(&config);
    assert(L);
    unsigned dead = 0, live = 0;
    assert(rn_newarray(L));
    assert(rn_newhash(L));
    assert(rn_pushvalue(L, 2) && rn_setfield(L, 2, "self"));
    push_probe(L, &dead);
    assert(rn_setfield(L, 2, "payload"));
    rn_gc(L);
    assert(!dead && rn_pop(L, 1));

    /* Attach a new allocation to an older root after the cycle starts. */
    assert(!rn_gcstep(L, 1));
    Probe *p = push_probe(L, &live);
    assert(rn_seti(L, 1, 0));
    finish_cycle(L, 1);
    assert(dead == 1 && !live && rn_stats(L).gc_max_step == 1);
    assert(rn_geti(L, 1, 0) && rn_touserdata(L, -1, &probe_type) == p);
    rn_Ref ref = rn_ref(L, -1);
    assert(ref != RN_NOREF && rn_pop(L, 2));
    rn_gc(L);

    /* Transfer the only reference to the stack after scanning the roots. */
    assert(!rn_gcstep(L, 1));
    assert(rn_getref(L, ref) && rn_unref(L, ref));
    finish_cycle(L, 1);
    assert(!live && rn_touserdata(L, 1, &probe_type) == p);

    /* A full collection must also reclaim roots dropped since the snapshot. */
    assert(!rn_gcstep(L, 1));
    assert(rn_pop(L, 1));
    size_t before = rn_stats(L).collections;
    rn_gc(L);
    assert(rn_stats(L).collections > before && live == 1);
    rn_gc(L);
    assert(dead == 1 && live == 1 && rn_status(L) == RN_OK);
    rn_close(L);
}

static void close_during_sweep(void)
{
    enum { N = 8 };
    unsigned counts[N + 1] = {0};
    rn_Config config = rn_default_config();
    config.gc_step = 1;
    rn_State *L = rn_newstate(&config);
    assert(L);
    for (int i = 0; i < N; ++i) push_probe(L, &counts[i]);
    rn_gc(L);
    assert(rn_settop(L, 0));
    for (unsigned step = 0;; ++step) {
        assert(step < 100000 && !rn_gcstep(L, 1));
        unsigned total = 0;
        for (int i = 0; i < N; ++i) total += counts[i];
        assert(total <= 1);
        if (total) break;
    }
    /* Close must release both outstanding sweep work and subsequent roots. */
    Probe *late = push_probe(L, &counts[N]);
    assert(!counts[N] && rn_touserdata(L, 1, &probe_type) == late);
    rn_interrupt(L, true);
    rn_close(L);
    for (int i = 0; i <= N; ++i) assert(counts[i] == 1);
}

/* The GC marks an opaque payload as a leaf. Giving each object a single
 * Ruby slot adds exactly one unit of tracing. Both variants still sweep
 * every userdata and invoke each destructor exactly once. */
enum { PAYLOAD_COUNT = 32 };
static size_t payload_steps(unsigned slots)
{
    unsigned counts[PAYLOAD_COUNT] = {0};
    rn_State *L = rn_open();
    assert(L);
    for (int i = 0; i < PAYLOAD_COUNT; ++i) {
        Probe *p = rn_newuserdatauv(L, sizeof *p, &probe_type, slots);
        assert(p);
        *p = (Probe){L, &counts[i]};
    }
    rn_gc(L);
    uint64_t before = rn_stats(L).gc_steps;
    finish_cycle(L, 1);
    size_t steps = (size_t)(rn_stats(L).gc_steps - before);
    for (int i = 0; i < PAYLOAD_COUNT; ++i) assert(!counts[i]);
    assert(rn_settop(L, 0));
    unsigned total = 0;
    for (size_t i = 0; ; ++i) {
        assert(i < 100000);
        bool done = rn_gcstep(L, 7);
        unsigned prev = total;
        total = 0;
        for (int j = 0; j < PAYLOAD_COUNT; ++j) total += counts[j];
        assert(total - prev <= 7);
        if (done) break;
    }
    assert(total == PAYLOAD_COUNT);
    rn_close(L);
    return steps;
}

static void automatic_steps(void)
{
    rn_Config config = rn_default_config();
    config.gc_step = 3;
    rn_State *L = rn_newstate(&config);
    assert(L);
    rn_Stats before = rn_stats(L);
    for (unsigned i = 0; i < 65536 && rn_stats(L).collections == before.collections; ++i) {
        assert(rn_pushstring(L, "short lived") && rn_pop(L, 1));
    }
    rn_Stats after = rn_stats(L);
    assert(after.gc_steps > before.gc_steps && after.collections > before.collections);
    assert(after.gc_max_step > 0 && after.gc_max_step <= config.gc_step);

    /* Keep more than one default batch alive, independent of GC stress mode. */
    assert(rn_newarray(L));
    for (int i = 0; i < 128; ++i)
        assert(rn_pushstring(L, "retained") && rn_seti(L, 1, i));
    rn_gc(L);
    assert(!rn_gcstep(L, 0));
    assert(rn_stats(L).gc_max_step == 64);
    finish_cycle(L, 0);
    assert(rn_geti(L, 1, 127) && rn_len(L, -1) == 8);
    rn_close(L);
}

int main(void)
{
    host_steps();
    close_during_sweep();
    assert(payload_steps(1) == payload_steps(0) + PAYLOAD_COUNT);
    automatic_steps();
    return 0;
}
