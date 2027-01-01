#include "internal.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "leaf.c:%d: %s\n", __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

static rn_State *setup(void)
{
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L,
        "class Point\n"
        "  def initialize; @x=1; @y=2; end\n"
        "  def advance(n)\n"
        "    @x+=n\n"
        "    @y+=@x\n"
        "    @x+=@y\n"
        "    @y+=@x\n"
        "  end\n"
        "end\n"
        "$point=Point.new") == RN_OK);
    CHECK(rn_loadstring(L, "$point.advance(3)") == RN_OK);
    rn_gc(L);
    return L;
}

typedef struct {
    rn_Status status;
    uint64_t cost, calls;
    int64_t x, y;
    char error[512];
} Run;

static Run execute(rn_State *L, size_t budget)
{
    Fields *fields = L->stack[0].as.instance->ivars;
    CHECK(fields && fields->len == 2);
    fields->entries[0].value = rn_int(1);
    fields->entries[1].value = rn_int(2);
    L->config.instruction_limit = budget;
    rn_Stats before = rn_stats(L);
    CHECK(rn_pushvalue(L, 2));
    Run r = {.status = rn_pcall(L, 0)};
    rn_Stats after = rn_stats(L);
    r.cost = after.instructions - before.instructions;
    r.calls = after.inlined_calls - before.inlined_calls;
    r.x = fields->entries[0].value.as.i;
    r.y = fields->entries[1].value.as.i;
    if (r.status == RN_OK) {
        CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == 16);
        CHECK(r.x == 10 && r.y == 16 && rn_pop(L, 1));
    } else {
        CHECK(r.status == RN_LIMIT);
        snprintf(r.error, sizeof r.error, "%s", rn_lasterror(L));
        rn_clearerror(L);
    }
    return r;
}

/* Compare a cold call against a warm site down to partial writes and
 * source locations, including a limit between a store and its discard. */
static void parity(rn_State *cold, rn_State *warm, size_t budget)
{
    rn_invalidate_dispatch(cold);
    Run a = execute(cold, budget), b = execute(warm, budget);
    CHECK(a.status == b.status && a.cost == b.cost);
    CHECK(a.x == b.x && a.y == b.y && !strcmp(a.error, b.error));
    CHECK(!a.calls);
}

static void boundaries(void)
{
    rn_State *cold = setup(), *warm = setup();
    Run first = execute(warm, 1000);
    CHECK(first.status == RN_OK && !first.calls);
    CHECK(execute(warm, 1000).calls == 1);
    for (size_t i = 1; i <= first.cost + 1; ++i) parity(cold, warm, i);
    cold->config.call_limit = warm->config.call_limit = 1;
    parity(cold, warm, 1000);
    CHECK(execute(warm, 1000).status == RN_LIMIT);
    cold->config.call_limit = warm->config.call_limit = 10;
    CHECK(rn_settop(cold, RN_STACK_MAX - 5) && rn_settop(warm, RN_STACK_MAX - 5));
    parity(cold, warm, 1000);
    CHECK(execute(warm, 1000).status == RN_LIMIT);
    CHECK(rn_settop(warm, 2));
    CHECK(execute(warm, 1000).calls == 1);
    rn_gc(warm);
    CHECK(!execute(warm, 1000).calls);
    rn_close(warm);
    rn_close(cold);
}

static void evaluate(rn_State *L, const char *program, int64_t expected)
{
    if (rn_eval(L, program) != RN_OK) {
        fprintf(stderr, "%s\n", rn_lasterror(L));
        exit(EXIT_FAILURE);
    }
    CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    CHECK(rn_pop(L, 1));
}

static void guards(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    /* Each receiver has its own insertion order. An inherited method may
     * be replaced after the site warms up, including by a singleton. */
    evaluate(L, "class Box; attr_accessor :a, :b; def diff = @a - @b; end;"
                "x=Box.new; y=Box.new; x.a=7; x.b=4; y.b=5; y.a=44;"
                "def delta(v); v.diff; end; delta(x)+delta(y)", 42);
    evaluate(L, "class Box; def diff = 20; end; x=Box.new; delta(x); "
                "y=Box.new; def y.diff = 22; delta(y)+delta(x)", 42);
    /* No cached result, even for a mutable literal. */
    evaluate(L, "def word = 'ok'; def fresh = word; fresh << 'x'; "
                "fresh << 'y'; fresh.length", 2);
    evaluate(L, "class DataBox; attr_accessor :item; end; v=DataBox.new;"
                "def put(v,x); v.item=x; v.item; end; put(v,[]); "
                "put(v,[41,1]).sum", 42);
    /* A Ruby setter expression returns its argument, even if its method
     * returns a different value. Calls via send expose the actual result. */
    evaluate(L, "class DataBox; def item=(x); @item=x+1; end; end;"
                "def assign(v,x); v.item=x; end; v=DataBox.new;"
                "assign(v,2); assign(v,20) + v.send(:item=,21)", 42);
    /* An exception on the second operation must leave the first visible
     * exactly once, and preserve the old value of the second field. */
    evaluate(L, "class Account; attr_reader :x,:y; "
                "def initialize; @x=0; @y=80; end;"
                "def apply(d); @x+=1; @y/=d; end; end;"
                "def run(a,d); a.apply(d); end; a=Account.new; run(a,2);"
                "begin; run(a,0); rescue ZeroDivisionError; end; a.x+a.y", 42);
    evaluate(L, "class Add; def initialize; @v=0; end;"
                "def add(x); @v+=x; end; end; def add_to(a,x); a.add(x); end;"
                "a=Add.new; add_to(a,1); add_to(a,9223372036854775807)"
                " - 9223372036854775766", 42);
    evaluate(L, "def plus(a,b); a+b; end; def join_pair(a,b); plus(a,b); end;"
                "join_pair(1,2); join_pair('a','b').length", 2);
    rn_close(L);
}

int main(void)
{
    boundaries();
    guards();
    return EXIT_SUCCESS;
}
