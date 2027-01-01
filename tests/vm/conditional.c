#include "internal.h"
#include "object/cache.h"
#include "vm/vm.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "conditional.c:%d: %s\n", __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

typedef struct {
    rn_Status status;
    uint64_t cost, calls;
    char error[512];
} Result;

static Result run(rn_State *L, uint64_t limit, int64_t expected)
{
    L->config.instruction_limit = limit;
    rn_Stats before = rn_stats(L);
    size_t top = L->top;
    CHECK(rn_pushvalue(L, 1));
    Result r = {.status = rn_pcall(L, 0)};
    rn_Stats after = rn_stats(L);
    r.cost = after.instructions - before.instructions;
    r.calls = after.inlined_calls - before.inlined_calls;
    if (r.status == RN_OK) {
        CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
        CHECK(rn_pop(L, 1));
    } else {
        CHECK(r.status == RN_LIMIT);
        snprintf(r.error, sizeof r.error, "%s", rn_lasterror(L));
        rn_clearerror(L);
    }
    CHECK(L->top == top);
    return r;
}

static void compare(rn_State *cold, rn_State *warm, uint64_t limit, int64_t expected)
{
    rn_invalidate_dispatch(cold);
    Result a = run(cold, limit, expected);
    Result b = run(warm, limit, expected);
    CHECK(a.status == b.status && a.cost == b.cost && !a.calls);
    CHECK(!strcmp(a.error, b.error));
}

static rn_State *setup(const char *definition, const char *call)
{
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L, definition) == RN_OK && rn_pop(L, 1));
    CHECK(rn_loadbuffer(L, call, strlen(call), "caller.rb") == RN_OK);
    rn_gc(L);
    return L;
}

/* Both paths must stop on exactly the same source line at every cutoff.
 * Use two states to keep the compiled scripts and the warm site alive. */
static void guarded(const char *definition, const char *call, int64_t expected, bool fast)
{
    rn_State *cold = setup(definition, call);
    rn_State *warm = setup(definition, call);
    Result first = run(warm, 1000, expected);
    CHECK(first.status == RN_OK && !first.calls);
    Result second = run(warm, 1000, expected);
    CHECK(second.cost == first.cost && second.calls == (uint64_t)fast);
    for (uint64_t limit = 1; limit <= first.cost + 1; ++limit)
        compare(cold, warm, limit, expected);
    cold->config.call_limit = warm->config.call_limit = 1;
    compare(cold, warm, 1000, expected);
    CHECK(run(warm, 1000, expected).status == RN_LIMIT);
    cold->config.call_limit = warm->config.call_limit = 12;
    for (int left = 3; left < 10; ++left) {
        CHECK(rn_settop(cold, RN_STACK_MAX - left) && rn_settop(warm, RN_STACK_MAX - left));
        compare(cold, warm, 1000, expected);
    }
    rn_close(cold);
    rn_close(warm);
}

static void interrupted(void)
{
    rn_State *L = setup("def short(x)\n if x<3\n  x\n else\n  42\n end\nend", "short(2)");
    CHECK(run(L, 1000, 2).status == RN_OK);
    const CallSite *site = NULL;
    for (size_t i = 0; i < sizeof L->sites / sizeof *L->sites; ++i)
        if (L->sites[i].plan & RN_CONDITIONAL) site = &L->sites[i];
    CHECK(site);
    Value args[] = {L->main, rn_int(2)}, result = rn_nil();
    rn_interrupt(L, true);
    uint64_t before = rn_stats(L).instructions;
    CHECK(!rn_vm_leaf(L, site, args, &result));
    CHECK(rn_status(L) == RN_LIMIT && strstr(rn_lasterror(L), ":2: execution interrupted"));
    CHECK(rn_stats(L).instructions == before && !L->frame);
    rn_interrupt(L, false);
    rn_clearerror(L);
    CHECK(run(L, 1000, 2).calls == 1);
    rn_close(L);
}

int main(void)
{
    const char *smaller = "def pick(x,y)\n if x<y\n x\n else\n y\n end\nend";
    guarded(smaller, "pick(42,50)", 42, true);
    guarded(smaller, "pick(50,42)", 42, true);
    guarded("def f(x); return 42 if x>=3; x*2; end", "f(4)", 42, true);
    guarded("def f(x); return 42 unless x==2; x*2; end", "f(3)", 42, true);
    guarded("def f(x); if x<=3; return x; end; x+1; end", "f(41)", 42, false);
    guarded("def f(x); if x>1; 42; else; 0; end; end", "f(3.5)", 42, false);
    guarded("def f(x); x==0 ? 'a' : 'bb'; end", "f(0).length", 1, false);
    guarded("def f(x); if x<0; 1; else; x; end; end",
            "f(9223372036854775808)-9223372036854775766", 42, false);
    interrupted();
    return EXIT_SUCCESS;
}
