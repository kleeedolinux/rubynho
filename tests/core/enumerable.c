#include "rubynho.h"
#include <stdio.h>

/* Force collection with two partially built result arrays and a captured x. */
static int collect_now(rn_State *L)
{
    rn_gc(L);
    return 0;
}

static const char *const checks[] = {
    "s = 0; [1, 4, 6].each { |n| s += n }; s == 11",
    "s = 0; (2...5).each { |n| s += n }; s == 9",
    "s = 0; [4, 8, 9].each_with_index { |n, i| s += n * i }; s == 26",
    "[2, 4].map { |n| n * n } == [4, 16]",
    "[1, 4, 5].select { |n| n > 2 } == [4, 5]",
    "[1, 4, 5].reject { |n| n > 2 } == [1]",
    "[2, 6, 5].find { |n| n % 2 == 0 } == 2",
    "[2, 6, 5].rfind { |n| n % 2 == 0 } == 6",
    "[0, 1, 2].any? { |n| n == 1 }",
    "[1, 0, 2].all? { |n| n > 0 } == false",
    "[2, 3, 4].reduce(10) { |acc, n| acc - n } == 1",
    "[2, 3, 4].count { |n| n > 2 } == 2",
    "[2, 3, 4].sum == 9",
    "[2, 9, 5].minmax == [2, 9]",
    "[3, 5, 1].minmax_by { |x| -x } == [5, 1]",
    "[3, 5].map.with_index(1) { |x, i| i*x } == [3, 10]",
    "s = []; [1, 2, 3].each_cons(2) { |a| s << a }; s == [[1, 2], [2, 3]]",
    "s = []; (1..3).each_slice(2) { |a| s << a }; s == [[1, 2], [3]]",
    "[10, 20].each_with_index.to_a == [[10, 0], [20, 1]]",
    "e = 5.times.each_slice(2); collect_now(); e.size == 3 && e.to_a == [[0,1], [2,3], [4]]",
    "e = (1..4).each_cons(2); e.size == 3 && e.next == [1,2] && e.next == [2,3]",
    "3.times.map { |n| n * n } == [0, 1, 4]",
    "0.step(0.3, 0.1).to_a == [0.0, 0.1, 0.2, 0.3]",
    "8.downto(3).first(2) == [8, 7]",
    "(2...8).step(2).to_a == [2, 4, 6]",
    "{x: 1, y: 2}.each_key.select { |k| k == :y } == [:y]",
    "e = [[4], [5]].each; collect_now(); e.peek == e.next && e.next == [5]",
    "e = 2.times; e.next; e.rewind; e.next == 0 && e.size == 2",
    "e = [1].each; e.next; begin; e.next; rescue StopIteration; true; end",
    "e = 3.times; s = []; loop { s << e.next }; s == [0, 1, 2]",
    "a = [[1], [2]]; a.find { a.clear; collect_now(); true } == [1]",
    "a = [[1], [2]]; a.select { a.clear; collect_now(); true } == [nil]",
    "[1, 2].map { |x| [3, 4].map { |y| collect_now(); x * y } } == [[3, 4], [6, 8]]"
};

int main(void)
{
    rn_Config cfg = rn_default_config();
    cfg.instruction_limit = 2048;
    rn_State *L = rn_newstate(&cfg);
    if (!L) return 1;
    if (!rn_register(L, "collect_now", collect_now)) {
        rn_close(L);
        return 1;
    }

    /* Exhaust a budget inside a block, then reuse the same state. */
    if (rn_eval(L, "(1..100000).each { |n| n }") != RN_LIMIT || rn_gettop(L) != 0) {
        fprintf(stderr, "Range#each failed to enforce the budget: %s\n", rn_lasterror(L));
        rn_close(L);
        return 1;
    }
    for (size_t i = 0; i < sizeof checks / sizeof *checks; ++i) {
        if (rn_eval(L, checks[i]) != RN_OK || rn_gettop(L) != 1 ||
            rn_type(L, -1) != RN_BOOL || !rn_toboolean(L, -1) || !rn_pop(L, 1)) {
            fprintf(stderr, "failed: %s (%s)\n", checks[i], rn_lasterror(L));
            rn_close(L);
            return 1;
        }
        rn_gc(L);
    }
    rn_close(L);
    return 0;
}
