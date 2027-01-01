#include "rubynho.h"
#include <stdio.h>

static const char *const checks[] = {
    "(1...5).last(2) == [3, 4]",
    "('b'...'g').first(3) == ['b', 'c', 'd']",
    "(1..3).cover?(1...4)",
    "!(1...3).overlap?(3..7)",
    "(5..2).minmax == [nil, nil]",
    "(1...1000000).bsearch { |i| i >= 789123 } == 789123",
    "(1..10).bsearch { |i| 8 - i } == 8",
    "s = []; (5...1).step(-2) { |i| s.push(i) }; s == [5, 3]",
    "(1...1000000).sum == 499999500000",
    "(-4..3).sum(3) == -1",
    "(0..9223372036854775807).size - 1 == 9223372036854775807"
};

int main(void)
{
    rn_Config config = rn_default_config();
    config.instruction_limit = 2048;
    rn_State *L = rn_newstate(&config);
    if (!L) return 1;
    if (rn_eval(L, "(1..100000).first(100000)") != RN_LIMIT) {
        fprintf(stderr, "expected Range#first to stop at the instruction limit\n");
        rn_close(L);
        return 1;
    }
    for (size_t i = 0; i < sizeof checks / sizeof *checks; i++) {
        if (rn_eval(L, checks[i]) != RN_OK || rn_type(L, -1) != RN_BOOL ||
            !rn_toboolean(L, -1) || !rn_pop(L, 1)) {
            fprintf(stderr, "failed: %s (%s)\n", checks[i], rn_lasterror(L));
            rn_close(L);
            return 1;
        }
    }
    rn_close(L);
    return 0;
}
