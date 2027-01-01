#include "internal.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

static rn_State *program(bool uncached)
{
    rn_Config cfg = rn_default_config();
    cfg.jit = false;
    rn_State *L = rn_newstate(&cfg);
    assert(L && rn_eval(L,
        "class Gauge\n"
        "  attr_accessor :x, :y\n"
        "  def initialize; @x=0; @y=0; end\n"
        "  def shift(d)\n"
        "    @x += d\n"
        "    @x += @x\n"
        "    @y += @x\n"
        "  end\n"
        "  def read; @x; end\n"
        "end\n"
        "$g=Gauge.new") == RN_OK);
    if (uncached) {
        /* An empty singleton table leaves dispatch unchanged but excludes
         * this receiver from the ordinary instance fast paths. */
        Instance *g = L->stack[0].as.instance;
        g->singleton = rn_hash(L);
        assert(g->singleton);
    }
    assert(rn_loadstring(L,
        "p=$g; a=1; p.x=3; p.y=a; p.shift(4); total=1; "
        "total += p.x; total += p.read; p.x=p.y; total += p.x; total") == RN_OK);
    Function *fn = L->stack[1].as.fn;
    for (size_t i = 0; i < fn->count; ++i) fn->code[i].line = (uint32_t)(101 + i);
    rn_gc(L);
    return L;
}

typedef struct {
    rn_Status status;
    int64_t x, y;
    uint64_t cost, hits, inlined, probes;
    char message[512];
} Result;

static Result run(rn_State *L, size_t budget)
{
    Fields *h = L->stack[0].as.instance->ivars;
    assert(h && h->len == 2);
    h->entries[0].value = h->entries[1].value = rn_int(0);
    L->config.instruction_limit = budget;
    rn_Stats before = rn_stats(L);
    assert(rn_pushvalue(L, 2));
    Result r = {.status = rn_pcall(L, 0)};
    rn_Stats after = rn_stats(L);
    r.cost = after.instructions - before.instructions;
    r.hits = after.cache_hits - before.cache_hits;
    r.inlined = after.inlined_calls - before.inlined_calls;
    r.probes = after.shape_hits - before.shape_hits;
    r.x = h->entries[0].value.as.i;
    r.y = h->entries[1].value.as.i;
    if (r.status == RN_OK) {
        assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == 44 && rn_pop(L, 1));
        assert(r.x == 15 && r.y == 15);
    } else {
        assert(r.status == RN_LIMIT);
        snprintf(r.message, sizeof r.message, "%s", rn_lasterror(L));
        rn_clearerror(L);
    }
    return r;
}

static void boundaries(void)
{
    rn_State *slow = program(true), *fast = program(false);
    Result first = run(fast, 1000), warm = run(fast, 1000), ref = run(slow, 1000);
    assert(first.status == RN_OK && !first.hits && !ref.hits);
    assert(warm.hits == 8 && warm.inlined == 2);
    assert(warm.probes + 3 == ref.probes);
    assert(warm.cost == ref.cost && warm.cost == first.cost);
    for (size_t budget = 1; budget <= warm.cost; ++budget) {
        Result a = run(slow, budget), b = run(fast, budget);
        assert(a.status == b.status && a.cost == b.cost && b.cost == budget);
        assert(!strcmp(a.message, b.message) && a.x == b.x && a.y == b.y);
    }
    for (int left = 6; left <= 14; ++left) {
        assert(rn_settop(slow, RN_STACK_MAX - left) && rn_settop(fast, RN_STACK_MAX - left));
        Result a = run(slow, 1000), b = run(fast, 1000);
        assert(a.status == b.status && a.cost == b.cost);
        assert(!strcmp(a.message, b.message) && a.x == b.x && a.y == b.y);
    }
    assert(rn_settop(fast, 2));
    rn_gc(fast);
    assert(!run(fast, 1000).hits);
    assert(run(fast, 1000).hits == warm.hits);
    rn_close(fast);
    rn_close(slow);
}

static void changed_receivers(void)
{
    rn_State *L = program(false);
    assert(run(L, 1000).status == RN_OK && run(L, 1000).hits);
    /* Replace a generated reader by a method at an already warm site. */
    assert(rn_eval(L, "class Gauge; def x; @x; end; end") == RN_OK);
    assert(rn_pop(L, 1));
    assert(!run(L, 1000).hits && run(L, 1000).inlined == 4);
    assert(rn_eval(L, "def $g.read; 14; end") == RN_OK);
    assert(rn_pop(L, 1));
    assert(!run(L, 1000).hits);
    assert(rn_eval(L, "g=$g; g.y(1)") == RN_ARGUMENT);
    rn_clearerror(L);
    assert(rn_eval(L, "class Loose; attr_accessor :a,:b; end; "
                      "def put(o,v); o.a=v; o.a; end; "
                      "x=Loose.new; y=Loose.new; y.b=99; "
                      "put(x,1); put(y,2); put(x,3); put(y,4); x.a+y.a+y.b") == RN_OK);
    assert(rn_tointeger(L, -1) == 106);
    rn_close(L);
}

static void writer_during_mark(void)
{
    rn_State *L = program(false);
    assert(rn_eval(L, "def erase(o); o.x=0; end; "
                      "$other=Gauge.new; $other.x='before'; $other") == RN_OK);
    Fields *h = L->stack[2].as.instance->ivars;
    Value old = h->entries[0].value;
    assert(old.type == RN_STRING);
    assert(rn_loadstring(L, "erase($g); erase($other)") == RN_OK);
    rn_gc(L);
    assert(!rn_gcstep(L, 1));
    L->gc_threshold = SIZE_MAX;
    /* The first receiver warms the shared setter. The second drops
     * the only reference to a string the collector has yet to visit. */
    assert(L->gc_phase == RN_GC_MARK && !old.as.obj->marked);
    uint64_t hits = rn_stats(L).cache_hits;
    assert(rn_pcall(L, 0) == RN_OK && rn_stats(L).cache_hits == hits + 1);
    assert(h->entries[0].value.type == RN_INTEGER && old.as.obj->marked);
    rn_gc(L);
    rn_close(L);
}

int main(void)
{
    boundaries();
    changed_receivers();
    writer_during_mark();
    return 0;
}
