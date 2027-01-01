#include "internal.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "recursive.c:%d: %s\n", __LINE__, #x); exit(1); \
} } while (0)

typedef struct {
    rn_Status status;
    uint64_t work, inlined;
    int64_t answer;
    char error[512];
} Result;

static Result run(rn_State *L, bool jit, uint64_t limit, unsigned depth, int room)
{
    rn_setjit(L, jit);
    L->config.instruction_limit = limit;
    L->config.call_limit = depth;
    CHECK(rn_settop(L, RN_STACK_MAX - room) && rn_pushvalue(L, 1));
    rn_Stats before = rn_stats(L);
    Result result = {.status = rn_pcall(L, 0)};
    rn_Stats after = rn_stats(L);
    result.work = after.instructions - before.instructions;
    result.inlined = after.inlined_calls - before.inlined_calls;
    if (result.status == RN_OK) {
        CHECK(rn_isinteger(L, -1));
        result.answer = rn_tointeger(L, -1);
        CHECK(rn_pop(L, 1));
    } else {
        CHECK(result.status == RN_LIMIT);
        snprintf(result.error, sizeof result.error, "%s", rn_lasterror(L));
        rn_clearerror(L);
    }
    CHECK(!L->depth && !L->frame && !L->busy && rn_gettop(L) == RN_STACK_MAX - room);
    CHECK(rn_settop(L, 1));
    return result;
}

static void compare(rn_State *L, uint64_t limit, unsigned depth, int room)
{
    Result a = run(L, false, limit, depth, room);
    Result b = run(L, true, limit, depth, room);
    CHECK(a.status == b.status && a.work == b.work && a.answer == b.answer);
    CHECK(!strcmp(a.error, b.error));
}

/* The second child has more live operands than the first. Cross both
 * subtree limits after caching a result on the shallower path. */
static void limits(const char *source, int64_t expected)
{
    rn_State *L = rn_open();
    CHECK(L && rn_loadbuffer(L, source, strlen(source), "tree.rb") == RN_OK);
    uint8_t bytes[2048];
    size_t size;
    CHECK(rn_dumpbuffer(L, 1, RN_BC_COMPACT, bytes, sizeof bytes, &size));
    CHECK(rn_pop(L, 1) && rn_loadbytecode(L, bytes, size) == RN_OK);
    CHECK(rn_pcall(L, 0) == RN_OK && rn_pop(L, 1));
    CHECK(rn_loadstring(L, "tree(8)") == RN_OK);
    rn_gc(L);
    Result a = run(L, false, 100000, RN_MAX_DEPTH, 90);
    Result b = run(L, true, 100000, RN_MAX_DEPTH, 90);
    CHECK(a.status == RN_OK && b.status == RN_OK && a.answer == expected);
    CHECK(b.answer == expected && a.work == b.work && b.inlined > a.inlined);
    for (uint64_t i = 1; i <= a.work + 1; ++i) compare(L, i, RN_MAX_DEPTH, 90);
    for (unsigned i = 1; i <= 12; ++i) compare(L, 100000, i, 90);
    for (int i = 1; i < 60; ++i) compare(L, 100000, RN_MAX_DEPTH, i);
    rn_interrupt(L, true);
    compare(L, 100000, RN_MAX_DEPTH, 90);
    rn_interrupt(L, false);
    rn_gc(L);
    compare(L, 100000, RN_MAX_DEPTH, 90);
    L->config.instruction_limit = 100000;
    CHECK(rn_eval(L, "def tree(n); n+34; end") == RN_OK && rn_pop(L, 1));
    CHECK(run(L, true, 100000, RN_MAX_DEPTH, 90).answer == 42);
    rn_close(L);
}

static void expect(const char *source, int64_t expected)
{
    uint64_t cost = 0;
    for (int jit = 0; jit < 2; ++jit) {
        rn_State *L = rn_open();
        CHECK(L);
        rn_setjit(L, jit != 0);
        CHECK(rn_eval(L, source) == RN_OK);
        CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
        if (jit) CHECK(rn_stats(L).instructions == cost);
        cost = rn_stats(L).instructions;
        rn_close(L);
    }
}

int main(void)
{
    limits("def tree(n)\n if n<2\n n\n else\n tree(n-1) +\n tree(n-2)\n end\nend", 21);
    limits("def tree(n)\n return 1 if n<=0\n tree(n-2)+tree(n-1)\nend", 55);
    limits("def tree(n)\n n>0 ? tree(n-1)+tree(n-1) : 1\nend", 256);
    expect("def f(n); n>=5 ? n : f(n+1)+f(n+2); end; f(-2)", 183);
    expect("def f(n); n<2 ? 1 : f(n/2)*2+n%2; end; f(99)", 99);
    expect("def f(n); if n<1; 1; else; f(n-1)*n; end; end; f(22).to_s.length", 22);
    expect("def f(n); n<2 ? n : f(n-1)+1/(n-3); end; "
           "begin; f(8); rescue ZeroDivisionError; 42; end", 42);
    expect("$n=0; def f(n); n<1 ? 1 : ($n+=1)+f(n-1)+f(n-1); end; f(5); $n", 31);
    expect("class Base; def f(n); n<2 ? n : f(n-1)+f(n-2); end; end; "
           "a=Base.new; a.f(8); def a.f(n); 21; end; a.f(1)+Base.new.f(8)", 42);
    expect("def f(n); n<2 ? n : f(n-1)+f(n-2); end; alias g f; g(8); "
           "def f(n); 21; end; g(8)", 42);
    return 0;
}
