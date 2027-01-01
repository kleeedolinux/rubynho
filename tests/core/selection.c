#include "rubynho.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>

static int collect(rn_State *L)
{
    rn_gc(L);
    return 0;
}

static void check(rn_State *L, const char *code)
{
    if (rn_eval(L, code) != RN_OK || rn_gettop(L) != 1 ||
        rn_type(L, -1) != RN_BOOL || !rn_toboolean(L, -1)) {
        fprintf(stderr, "selection failed: %s (%s)\n", code, rn_lasterror(L));
        assert(0);
    }
    assert(rn_pop(L, 1));
    rn_gc(L);
}

int main(void)
{
    rn_Config cfg = rn_default_config();
    cfg.gc_step = 2;
    cfg.memory_limit = 256 * 1024;
    cfg.instruction_limit = 2000000;
    rn_State *L = rn_newstate(&cfg);
    assert(L && rn_register(L, "collect_now", collect));

    /* More input than a materialized array could fit in this state. */
    check(L, "50000.times.max(4) == [49999,49998,49997,49996]");
    check(L, "(1..50000).min_by(3) { |x| -x } == [50000,49999,49998]");
    check(L, "(1..1000000000000).max(2) == [1000000000000,999999999999]");
    check(L, "[2,3].min(1000000) == [2,3]");
    check(L, "[1,2,3].max_by(0) { raise } == []");

    /* The current input and previously selected keys may be reachable
     * only through the selection workspace after a yielding callback. */
    check(L, "a = [[4],[2],[3],[1]]; "
             "a.min_by(2) { |x| a.clear if x[0] == 1; collect_now(); [x[0]] } == [[1],[2]]");
    check(L, "a = [[2],[1],[3]]; "
             "a.max(3) { |a,b| collect_now(); a[0] <=> b[0] } == [[3],[2],[1]]");
    check(L, "e = [3,1,2].max_by(2); collect_now(); "
             "e.each { |x| collect_now(); -x } == [1,2]");
    check(L, "e = [3,1,2].sort_by; collect_now(); "
             "e.with_index { |x,i| collect_now(); -i } == [2,1,3]");
    check(L, "(1..5).sort { |a,b| collect_now(); b <=> a } == [5,4,3,2,1]");
    check(L, "{a: 3, b: 1, c: 2}.sort_by { |k,v| collect_now(); [v] } == "
             "[[:b,1],[:c,2],[:a,3]]");
    check(L, "(1..40).max_by(3) { |x| break :finished if x == 22; x } == :finished");
    assert(rn_eval(L, "[1,2,3].min(2) { nil }") == RN_ARGUMENT && !rn_gettop(L));
    assert(rn_eval(L, "[1,2].max(-1)") == RN_ARGUMENT && !rn_gettop(L));
    assert(rn_eval(L, "[1].min_by(1 << 90) { |x| x }") == RN_RANGE && !rn_gettop(L));
    assert(rn_eval(L, "50000.times.sort") == RN_MEMORY && !rn_gettop(L));
    rn_gc(L);
    check(L, "[4,9,1].min(2) == [1,4]");
    rn_close(L);

    /* The comparison passes allocate temporary strings. The sort must
     * reach a safe point even when the keys need no Ruby callbacks. */
    cfg.gc_step = 0;
    L = rn_newstate(&cfg);
    assert(L);
    check(L, "(1..1024).sort_by { |x| x.to_s }.first(3) == [1,10,100]");
    rn_close(L);

    cfg.instruction_limit = 500;
    L = rn_newstate(&cfg);
    assert(L);
    assert(rn_eval(L, "100000.times.max(2)") == RN_LIMIT && !rn_gettop(L));
    assert(rn_eval(L, "(1..1000).sort_by { |x| x }") == RN_LIMIT && !rn_gettop(L));
    check(L, "(1..1000000000).min(3) == [1,2,3]");
    rn_close(L);
    return 0;
}
