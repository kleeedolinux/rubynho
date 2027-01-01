#include "internal.h"
#include <assert.h>

static int host_add(rn_State *L)
{
    /* A dispatched callback may invalidate the entire weak cache. */
    assert(rn_gettop(L) == 1 && rn_type(L, 1) == RN_STRING);
    rn_gc(L);
    return rn_pushinteger(L, 41) ? 1 : -1;
}

static void limits(rn_State *L)
{
    Value a = rn_str(L, "a", 1), b = rn_str(L, "bc", 2), out;
    assert(a.type == RN_STRING && b.type == RN_STRING);
    assert(rn_push(L, a) && rn_push(L, b));
    uint64_t saved = L->remaining;
    for (int i = 0; i < 2; ++i) {
        L->remaining = 3;
        size_t before = rn_stats(L).memory_used;
        assert(rn_binary(L, OP_ADD, a, b, &out));
        assert(!L->remaining && out.type == RN_STRING && rn_name_is(out.as.str, "abc"));
        if (i) assert(rn_stats(L).memory_used - before == sizeof(String) + 4);
    }
    L->remaining = 2;
    assert(!rn_binary(L, OP_ADD, a, b, &out));
    assert(rn_status(L) == RN_LIMIT && !L->remaining);
    rn_clearerror(L);
    L->remaining = saved;
    L->depth = L->config.call_limit;
    assert(!rn_binary(L, OP_ADD, a, b, &out));
    assert(rn_status(L) == RN_LIMIT);
    L->depth = 0;
    rn_clearerror(L);
    assert(rn_settop(L, RN_STACK_MAX));
    assert(!rn_binary(L, OP_ADD, a, b, &out));
    assert(rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    assert(rn_settop(L, 2));
    rn_gc(L);
    assert(rn_binary(L, OP_ADD, a, b, &out) && rn_name_is(out.as.str, "abc"));
    assert(rn_pop(L, 2));
}

static void run(rn_State *L, int64_t expected)
{
    assert(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_OK);
    if (expected == 0) {
        assert(rn_type(L, -1) == RN_STRING && !strcmp(rn_tostring(L, -1), "abc"));
    } else assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    assert(rn_pop(L, 1));
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    limits(L);
    assert(rn_loadstring(L, "'a' + 'bc'") == RN_OK);
    run(L, 0);
    run(L, 0);
    assert(rn_register(L, "+", host_add));
    run(L, 41);
    run(L, 41);
    assert(rn_eval(L, "class String; def +(rhs); 42; end; end") == RN_OK);
    assert(rn_pop(L, 1));
    run(L, 42);
    run(L, 42);
    assert(rn_eval(L, "class String; undef_method :+; end") == RN_OK);
    assert(rn_pop(L, 1) && rn_pushvalue(L, 1));
    assert(rn_pcall(L, 0) == RN_NAME);
    rn_close(L);
    return 0;
}
