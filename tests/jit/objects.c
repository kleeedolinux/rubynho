#include "internal.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "object trace line %d: %s\n", __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

static void expect(rn_State *L, const char *program, int64_t result)
{
    if (rn_eval(L, program) != RN_OK) {
        fprintf(stderr, "%s\n", rn_lasterror(L));
        exit(EXIT_FAILURE);
    }
    CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == result);
    CHECK(rn_pop(L, 1));
}

/* Compile once and call with a different field order, different class,
 * replaced method and singleton. No instance address may survive a batch. */
static void rebind(void)
{
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L,
        "class Sum; attr_accessor :x,:y; def add(a,b); @x+=a; @y+=@x; end; end;"
        "class Diff < Sum; def add(a,b); @x-=b; @y+=@x; end; end;"
        "def step(obj); i=0; while i<128; obj.add(1,2); i+=1; end; obj.y; end"
    ) == RN_OK);
    expect(L, "s=Sum.new; s.x=0; s.y=0; step(s)", 8256);
    CHECK(rn_stats(L).jit_entries && rn_stats(L).inlined_calls >= 120);
    rn_gc(L);
    expect(L, "s=Sum.new; s.y=0; s.x=1; step(s)", 8384);
    expect(L, "s=Diff.new; s.x=0; s.y=0; step(s)", -16512);
    expect(L, "class Sum; def add(a,b); @y+=b; end; end;"
              "s=Sum.new; s.y=0; step(s)", 256);
    expect(L, "s=Sum.new; s.y=0; def s.add(a,b); @y+=7; end; step(s)", 896);
    expect(L, "class Sum; def add(a,b); @y+=1; @y+=1; @y+=1; end; end;"
              "s=Sum.new; s.y=0; step(s)", 384);
    rn_close(L);
}

typedef struct {
    int64_t a, b;
    uint64_t work;
    rn_Status status;
    char error[512];
} Run;

static Run run(int mode, size_t budget, const char *code)
{
    rn_Config config = rn_default_config();
    config.jit = mode != 0;
    config.native_jit = mode == 2;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_eval(L, "class Counter; def initialize; @a=0; @b=9600; end;"
                       "def advance(delta); @a+=1; @b/=delta; end; end;"
                       "$counter=Counter.new") == RN_OK);
    CHECK(rn_loadstring(L, code) == RN_OK);
    rn_gc(L);
    L->config.instruction_limit = budget;
    uint64_t before = rn_stats(L).instructions;
    Run r = {.status = rn_pcall(L, 0)};
    rn_Stats stats = rn_stats(L);
    CHECK((stats.jit_entries != 0) == (mode != 0));
    CHECK(!stats.jit_native_entries);
    r.work = stats.instructions - before;
    if (r.status != RN_OK) snprintf(r.error, sizeof r.error, "%s", rn_lasterror(L));
    Fields *fields = L->stack[0].as.instance->ivars;
    CHECK(fields && fields->len == 2);
    r.a = fields->entries[0].value.as.i;
    r.b = fields->entries[1].value.as.i;
    rn_close(L);
    return r;
}

static void cutoffs(void)
{
    const char *code = "i=0; c=$counter; while i<150; c.advance(120-i); i+=1; end";
    Run full = run(0, 10000, code);
    CHECK(full.status == RN_ZERO_DIVISION && full.a == 121 && full.b == 0);
    for (size_t budget = full.work - 64; budget <= full.work + 2; ++budget) {
        Run vm = run(0, budget, code);
        CHECK(vm.status == (budget < full.work ? RN_LIMIT : RN_ZERO_DIVISION));
        for (int mode = 1; mode <= 2; ++mode) {
            Run jit = run(mode, budget, code);
            CHECK(vm.status == jit.status && vm.work == jit.work);
            CHECK(vm.a == jit.a && vm.b == jit.b && !strcmp(vm.error, jit.error));
        }
    }
}

int main(void)
{
    rebind();
    cutoffs();
    rn_State *L = rn_open();
    CHECK(L);
    expect(L, "class Acc; def initialize; @n=9223372036854775700; end;"
              "def inc; @n+=1; end; end; x=Acc.new; i=0; n=0;"
              "while i<150; n=x.inc; i+=1; end; n-9223372036854775808", 42);
    CHECK(rn_stats(L).jit_entries && rn_stats(L).jit_exits);
    /* A discarded first statement and a return value feed the same lap. */
    expect(L, "class Count; def initialize; @n=0; end;"
              "def next_val; @n+=1; @n+=1; end; end; c=Count.new; s=0; i=0;"
              "while i<200; s+=c.next_val; i+=1; end; s", 40200);
    rn_close(L);
    return EXIT_SUCCESS;
}
