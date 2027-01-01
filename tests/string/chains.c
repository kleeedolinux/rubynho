#include "internal.h"
#include <assert.h>

static rn_State *load(const char *source)
{
    rn_State *L = rn_open();
    assert(L && rn_loadstring(L, source) == RN_OK);
    Function *fn = L->stack[0].as.fn;
    for (uint32_t i = 0; i < fn->count; ++i) fn->code[i].line = i + 1;
    rn_gc(L);
    return L;
}

static rn_Status run(rn_State *L, int64_t expected)
{
    assert(rn_pushvalue(L, 1));
    rn_Status status = rn_pcall(L, 0);
    if (status == RN_OK) {
        assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
        assert(rn_pop(L, 1));
    }
    return status;
}

static void parity(const char *code, int64_t expected, uint64_t fused)
{
    rn_State *cold = load(code), *hot = load(code);
    uint64_t before = rn_stats(hot).instructions;
    assert(run(hot, expected) == RN_OK);
    uint64_t cost = rn_stats(hot).instructions - before;
    before = rn_stats(hot).specialized_ops;
    assert(run(hot, expected) == RN_OK);
#ifndef RN_GC_STRESS
    assert(rn_stats(hot).specialized_ops - before == fused);
#else
    (void)fused;
#endif
    /* Every instruction has a distinct line, including both sends and +. */
    for (uint64_t i = 1; i <= cost; ++i) {
        cold->config.instruction_limit = hot->config.instruction_limit = i;
        rn_invalidate_dispatch(cold);
        before = rn_stats(cold).instructions;
        rn_Status status = run(cold, expected);
        assert(status == (i == cost ? RN_OK : RN_LIMIT));
        assert(rn_stats(cold).instructions - before == i);
        before = rn_stats(hot).instructions;
        assert(run(hot, expected) == status);
        assert(rn_stats(hot).instructions - before == i);
        assert(!strcmp(rn_lasterror(cold), rn_lasterror(hot)));
        rn_clearerror(cold);
        rn_clearerror(hot);
    }
    hot->config.call_limit = 1;
    assert(run(hot, expected) == RN_LIMIT && strstr(rn_lasterror(hot), "call depth"));
    rn_close(hot);
    rn_close(cold);
}

static int replacement(rn_State *L)
{
    assert(rn_gettop(L) == 0);
    rn_gc(L);
    return rn_pushstring(L, "data") ? 1 : -1;
}

static int host_length(rn_State *L)
{
    assert(rn_gettop(L) == 0);
    return rn_pushinteger(L, 17) ? 1 : -1;
}

static void overrides(void)
{
    rn_State *L = load("prefix='a'; n=42; (prefix + n.to_s).upcase.length");
    assert(rn_register(L, "unrelated", replacement));
    assert(run(L, 3) == RN_OK && run(L, 3) == RN_OK);
    assert(rn_register(L, "to_s", replacement));
    assert(run(L, 5) == RN_OK && run(L, 5) == RN_OK);
    assert(rn_register(L, "upcase", replacement));
    assert(run(L, 4) == RN_OK && run(L, 4) == RN_OK);
    assert(rn_register(L, "length", host_length));
    assert(run(L, 17) == RN_OK && run(L, 17) == RN_OK);
    rn_close(L);

    L = load("('a' + 42.to_s).upcase.length");
    assert(run(L, 3) == RN_OK && run(L, 3) == RN_OK);
    assert(rn_eval(L, "class String; def +(x) = 'new!'; end") == RN_OK);
    assert(run(L, 4) == RN_OK && run(L, 4) == RN_OK);
    assert(rn_eval(L, "class String; def upcase = 'other'; end") == RN_OK);
    assert(run(L, 5) == RN_OK && run(L, 5) == RN_OK);
    assert(rn_eval(L, "class String; def length = 91; undef_method :length; end") == RN_OK);
    assert(run(L, 0) == RN_NAME);
    rn_close(L);
}

static void decimal(void)
{
    rn_State *L = load("\"id:#{-9223372036854775808}\"");
    for (int i = 0; i < 3; ++i) {
        assert(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_OK);
        String *s = L->stack[L->top - 1].as.str;
        assert(rn_name_is(s, "id:-9223372036854775808") && !s->frozen);
        assert(s->hash == rn_string_hash(s->data, s->len));
        if (i) assert(s != L->stack[L->top - 2].as.str);
    }
    rn_close(L);
}

static void limits(void)
{
    rn_State *L = load("prefix='a'; n=42; (prefix+n.to_s).upcase.length");
    assert(run(L, 3) == RN_OK && run(L, 3) == RN_OK);
    /* Both operands fit. The ordinary + still needs a method-name slot. */
    size_t slots = RN_STACK_MAX - L->stack[0].as.fn->locals - 3;
    assert(rn_settop(L, (int)slots));
    assert(run(L, 3) == RN_LIMIT && strstr(rn_lasterror(L), "stack"));
    rn_close(L);

    L = load("'abc'.upcase.length");
    assert(run(L, 3) == RN_OK && run(L, 3) == RN_OK);
#ifdef RN_GC_STRESS
    /* The next forced collection would otherwise reclaim the warmup
     * results after establishing the cap and leave room for upcase. */
    rn_gc(L);
#endif
    /* Keep only enough space to duplicate the literal. */
    L->config.memory_limit = L->stats.memory_used + sizeof(String) + 4;
    assert(run(L, 3) == RN_MEMORY);
    rn_close(L);
}

int main(void)
{
    parity("prefix='id'; n=42; sum=0; label=prefix+n.to_s; "
           "sum+=label.upcase.length; sum", 4, 11);
    parity("sum=9223372036854775807; s='x'; sum+=s.length; "
           "sum-9223372036854775807", 1, 2);
    parity("('a' + 42.to_s).upcase.length", 3, 2);
    parity("('abc' + 0.to_s).downcase.size", 4, 2);
    parity("'abc'.downcase.bytesize", 3, 1);
    parity("('ß' + 42.to_s).upcase.length", 4, 1);
    parity("('a' + 9223372036854775807.to_s).upcase.length", 20, 2);
    overrides();
    decimal();
    limits();
    return 0;
}
