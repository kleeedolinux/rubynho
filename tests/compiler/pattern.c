#include "rubynho.h"
#include <assert.h>
#include <string.h>

static void result(rn_State *L, const char *source, int64_t value)
{
    int top = rn_gettop(L);
    assert(rn_eval(L, source) == RN_OK);
    assert(rn_gettop(L) == top + 1 && rn_isinteger(L, -1));
    assert(rn_tointeger(L, -1) == value);
    assert(rn_pop(L, 1));
}

static void errors(void)
{
    rn_State *L = rn_open();
    assert(L && rn_pushinteger(L, 12));
    static const char *const invalid[] = {
        "[] => [*, *]", "[] => [x, *rest, *more]",
        "[] => [*, 1, *rest, 2]", "[] => [*, 1, *, *]",
        "[1,2] => [n,n]", "[1,2] => [x,*x]", "[] => [*x, 2, *x]",
        "{} => {a: 2, a: 3}", "{} => {x:, **x}", "{} => {x:, **y, z:}",
        "{} => {a: ^undefined}", "[] => [a, [b, {c: }]",
        "{} => {'bad name':}", "{} => {'A':}", "{} => {'':}", "{} => {'v?':}",
        "{} => {a: 1, \"\\x61\": 2}", "{} => {\"#{'x'}\": a}", "{} => {'x' : 2}",
        "{} => {\"a\\x62\":}", "{} => {'x':, x: 3}", "{} => {%q[key]: n}",
        "[] => [1 | x]", "42 => (Integer | String", "1 => Point("
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        assert(rn_loadstring(L, invalid[i]) == RN_SYNTAX);
        assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 12);
        result(L, "42", 42);
    }
    char deep[520];
    memcpy(deep, "1 in ", 5);
    memset(deep + 5, '[', 240);
    deep[245] = '1';
    memset(deep + 246, ']', 240);
    deep[486] = 0;
    assert(rn_loadstring(L, deep) == RN_LIMIT);
    result(L, "begin; [1] => [1,2]; rescue NoMatchingPatternError; 42; end", 42);
    rn_close(L);
}

static void constrained(void)
{
    rn_Config c = rn_default_config();
    c.gc_step = 1;
    c.instruction_limit = 2000;
    rn_State *L = rn_newstate(&c);
    assert(L);
    assert(rn_eval(L, "begin; Array.new(500,0) in [*,1,*]; rescue; 99; end") == RN_LIMIT);
    assert(rn_gettop(L) == 0);
    result(L, "[4,5] => [x,y]; x + y", 9);
    rn_close(L);
    c.instruction_limit = 100000;
    unsigned ok = 0, failures = 0;
    for (size_t cap = 46000; cap < 72000; cap += 113) {
        c.memory_limit = cap;
        L = rn_newstate(&c);
        if (!L) continue;
        size_t base = rn_stats(L).memory_used;
        rn_Status status = rn_eval(L,
            "{a:[1,2,3,4], b:6} => {a:[x, *ys, 4], **extra}; x + ys.sum + extra[:b]");
        if (status == RN_OK) {
            assert(rn_tointeger(L, -1) == 12 && rn_pop(L, 1));
            ++ok;
        } else {
            assert(status == RN_MEMORY && rn_gettop(L) == 0);
            rn_clearerror(L);
            ++failures;
        }
        rn_gc(L);
        assert(rn_stats(L).peak_memory <= cap && rn_stats(L).memory_used == base);
        rn_close(L);
    }
    assert(ok && failures);
}

int main(void)
{
    errors();
    constrained();
    rn_Config config = rn_default_config();
    config.gc_step = 1;
    rn_State *L = rn_newstate(&config);
    assert(L);
    result(L, "{'user-id': 40, 'v': 2} => {'user-id': x, 'v':}; x + v", 42);
    result(L, "class Row; def deconstruct_keys(keys); size = keys.length; keys.clear; "
              "{x: size, y: 3}; end; end; total = 0; 300.times { Row.new => Row(x:,y:); "
              "total += x + y }; total", 1500);
    result(L, "class Dynamic; def respond_to_missing?(k, priv); k == :deconstruct; end; "
              "def method_missing(name, *args); [4,2]; end; end; "
              "Dynamic.new => [a,b]; a * 10 + b", 42);
    result(L, "class Hidden; def respond_to?(key); false; end; "
              "def deconstruct; raise 'unreachable'; end; end; "
              "case Hidden.new; in [x]; 0; else; 42; end", 42);
    result(L, "module M; class V; def deconstruct; [21,42]; end; end; end; "
              "M::V.new => M::V[21, n]; n", 42);
    result(L, "([0,1,2,4,1,2,5] in [*l,1,2,5,*r]) ? l.length + r.length : 99", 4);
    rn_close(L);
    return 0;
}
