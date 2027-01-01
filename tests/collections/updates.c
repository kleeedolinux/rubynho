#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Collect after a guest has removed objects that an ongoing lookup or
 * comparison still needs. */
static int collect(rn_State *L)
{
    rn_gc(L);
    return 0;
}

static void evaluate(rn_State *L, const char *script, rn_Status expected)
{
    int top = rn_gettop(L);
    rn_Status s = rn_eval(L, script);
    if (s != expected)
        fprintf(stderr, "%s returned %d instead of %d (%s)\n", script, s, expected, rn_lasterror(L));
    assert(s == expected);
    assert(rn_gettop(L) == top + (expected == RN_OK));
    if (s != RN_OK) rn_clearerror(L);
}

static void expect(rn_State *L, const char *script, const char *result)
{
    evaluate(L, script, RN_OK);
    rn_gc(L);
    size_t len = 0;
    const char *s = rn_tolstring(L, -1, &len);
    if (!s || len != strlen(result) || memcmp(s, result, len))
        fprintf(stderr, "%s produced %s, expected %s\n", script, s ? s : "non-string", result);
    assert(s && len == strlen(result) && !memcmp(s, result, len));
    assert(rn_pop(L, 1));
}

static void mutation_tests(rn_State *L)
{
    expect(L, "a = [['x'], ['y']]; a.fetch_values(0, 6, 1) { |i| "
              "a.clear; collect(); [i] }.join(',')", "x,6,1");
    expect(L, "h={a:['x']}; h.fetch_values(:a, :b, :a) { |k| "
              "h.clear; collect(); [k] }.join(',')", "x,b,a");
    expect(L, "h={}; h.fetch_values(:x) { break 'done' }", "done");
    expect(L, "a=[1,2,3]; a.fill(1, 2) { |i| a.replace([7]*16); "
              "collect(); i }; a[0..3].join", "7727");
    expect(L, "a=[1,2,3]; a.fill { |i| a.clear; collect(); i }; a.length.to_s", "0");
    expect(L, "a=[]; a.insert(1,a); a[1].equal?(a).to_s", "true");
    expect(L, "a=[1,2,3]; a[1,0]=a; a.join", "112323");
    expect(L, "a=[1,2,3,4,5]; a.rotate!(-9223372036854775808).join", "34512");
    expect(L, "a=[1,2]; a.insert(-9).equal?(a).to_s", "true");
    expect(L, "class Match; def ==(other); $rows.clear; collect(); true; end; end; "
              "$rows = [[Match.new, ['pinned']]]; $rows.assoc(0)[1][0]", "pinned");
    expect(L, "$rows = {'k' => ['v']}; $rows.rassoc(Match.new).join", "kv");
    expect(L, "class Row; def to_ary; $rows.clear; collect(); "
              "[Match.new, 'ok']; end; end; $rows = [Row.new]; $rows.assoc(1)[1]", "ok");
    expect(L, "class Table; def to_hash; {a:1,b:['temp']}; end; end; "
              "({a:Match.new,b:['temp']} <= Table.new).to_s", "true");
    expect(L, "h = {}; 32.times { |i| h[i] = i.even? ? nil : i }; "
              "h.compact!; collect(); [h.length,h[3],h[30],h[31]].join(',')", "16,3,,31");
    expect(L, "x={a:1}; h=Hash.new { |k,i| k[i]=i*3 }; "
              "32.times { |i| h[i]=i }; x.replace(h); h.clear; collect(); "
              "x.replace(x); [x[31], x[100], x.length].join(',')", "31,300,33");
    expect(L, "h={}; x=Hash.new('fallback'); 32.times { |i| h[-i]=i; x[i]=i }; "
              "h.replace(x); x.clear; collect(); [h[0], h[-3], h[31]].join(',')",
              "0,fallback,31");
    expect(L, "class Miss; def ==(o); collect(); false; end; end; "
              "rows = [[Miss.new], [Miss.new], [:yes, 'hit']]; rows.assoc(:yes)[1]", "hit");
    expect(L, "h={a:[1,[2,3]]}; h.flatten(2).length.to_s", "3");
    expect(L, "h={}; h.flatten(-1).length.to_s", "0");
    expect(L, "a={1=>nil}; b=Hash.new(nil); b[2]=nil; (a <= b).to_s", "false");
    expect(L, "a={1=>2}; b={1=>2.0}; [a <= b,b >= a,a < b,b > a].join(',')",
              "true,true,false,false");
}

static void failure_tests(rn_State *L)
{
    static const struct { const char *script; rn_Status status; } cases[] = {
        {"[].fetch_values(0)", RN_INDEX}, {"{}.fetch_values(:x)", RN_KEY},
        {"[1].fetch_values(0..1)", RN_TYPE}, {"[1].fetch_values(2**80)", RN_RANGE},
        {"[].insert", RN_ARGUMENT}, {"[1].insert(-3,9)", RN_INDEX},
        {"[].insert(9223372036854775807, 2)", RN_RANGE},
        {"[].rotate(nil)", RN_TYPE}, {"[].rotate!(2,3)", RN_ARGUMENT},
        {"[1].fill", RN_ARGUMENT}, {"[1].fill(1,2,3) { 5 }", RN_ARGUMENT},
        {"[1].fill(0, -2..1)", RN_RANGE}, {"[].fill(2,0..9223372036854775807)", RN_RANGE},
        {"{}.flatten(nil)", RN_TYPE}, {"a=[]; a<<a; {a:a}.flatten(-1)", RN_ARGUMENT},
        {"{}.replace(1)", RN_TYPE}, {"{} < 4", RN_TYPE}, {"{}.compact!(nil)", RN_ARGUMENT},
        {"class NotHash; def to_hash; nil; end; end; {}.replace(NotHash.new)", RN_TYPE},
        {"[].assoc", RN_ARGUMENT}, {"{}.rassoc(1,2)", RN_ARGUMENT},
        {"class Bad; def to_ary; 1; end; end; [Bad.new].assoc(1)", RN_TYPE}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
        evaluate(L, cases[i].script, cases[i].status);
}

static void budgets(void)
{
    rn_Config c = rn_default_config();
    c.instruction_limit = 4096;
    c.gc_step = 1;
    c.memory_limit = 192 * 1024;
    rn_State *L = rn_newstate(&c);
    assert(L);
    expect(L, "$a = [1,2]; $a.join", "12");
    evaluate(L, "$a.insert(100000, 3)", RN_LIMIT);
    evaluate(L, "begin; $a.fill(0, 0, 100000); rescue; 1; end", RN_LIMIT);
    expect(L, "$a.join", "12");
    evaluate(L, "([0]*3000).rotate!(1)", RN_LIMIT);
    evaluate(L, "([0]*3000).assoc(7)", RN_LIMIT);
    evaluate(L, "a=[0]*3000; {a:a}.flatten(-1)", RN_LIMIT);
    expect(L, "$a.join", "12");
    rn_close(L);

    c.memory_limit = 512 * 1024;
    L = rn_newstate(&c);
    assert(L);
    expect(L, "$h={}; $x={}; 'ready'", "ready");
    for (int i = 0; i < 12; ++i)
        expect(L, "100.times { $h[$h.size]=nil; $x[$x.size]=42 }; 'ok'", "ok");
    evaluate(L, "$h.compact!", RN_LIMIT);
    evaluate(L, "$h.replace($x)", RN_LIMIT);
    expect(L, "[$h.size, $h[50], $x[50]].join(',')", "1200,,42");
    rn_close(L);

    c.memory_limit = 192 * 1024;
    c.instruction_limit = 1000000;
    L = rn_newstate(&c);
    assert(L);
    expect(L, "$a = [1,2]; $a.join", "12");
    evaluate(L, "$a.fill(9,0,50000)", RN_MEMORY);
    evaluate(L, "$a.insert(50000,3)", RN_MEMORY);
    expect(L, "$a.join", "12");
    assert(rn_stats(L).peak_memory <= c.memory_limit);
    rn_close(L);
}

int main(void)
{
    rn_Config c = rn_default_config();
    c.gc_step = 1;
    rn_State *L = rn_newstate(&c);
    assert(L && rn_register(L, "collect", collect));
    mutation_tests(L);
    failure_tests(L);
    rn_close(L);
    budgets();
    return 0;
}
