#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>

/* Compare through the public API so this exercises lowering, local aliasing,
 * and partial budgets as well as the portable and native backends. */
typedef struct {
    rn_Status status;
    int64_t value;
    uint64_t cost, entries;
} Result;

static Result run(const char *source, unsigned mode, uint64_t budget)
{
    rn_Config config = rn_default_config();
    config.jit = mode != 0;
    config.native_jit = mode == 2;
    config.instruction_limit = budget;
    rn_State *L = rn_newstate(&config);
    if (!L) exit(EXIT_FAILURE);
    rn_Status status = rn_eval(L, source);
    if ((status == RN_OK && !rn_isinteger(L, -1)) ||
        (status != RN_OK && status != RN_LIMIT)) {
        fprintf(stderr, "JIT program failed: %s\n%s\n", rn_lasterror(L), source);
        exit(EXIT_FAILURE);
    }
    rn_Stats stats = rn_stats(L);
    Result result = {status, status == RN_OK ? rn_tointeger(L, -1) : 0,
                     stats.instructions, stats.jit_entries};
    rn_close(L);
    return result;
}

static void compare_modes(const char *program, uint64_t budget)
{
    Result ref = run(program, 0, budget);
    for (unsigned mode = 1; mode <= 2; ++mode) {
        Result result = run(program, mode, budget);
        if (ref.status != result.status || ref.value != result.value ||
            ref.cost != result.cost || !result.entries) {
            fprintf(stderr, "JIT mode %u disagrees with VM: %s\n", mode, program);
            exit(EXIT_FAILURE);
        }
    }
}

int main(void)
{
    static const char *const expressions[] = {
        "x+y", "y-x", "-(i+x)", "x & y", "x | y", "x ^ i", "~x", "i % 8",
        "x % 16", "x + i*y", "(x=y) + x", "y * -i", "x + (y=i)", "x", "0",
        "x + (x=i)", "x | 128", "(x=i)+(x=7)"
    };
    static const char *const conditions[] = { "i < 100", "i <= 99", "i != 100" };
    const size_t n = sizeof expressions / sizeof *expressions;
    for (size_t k = 0; k < 3 * n * n; ++k) {
        char program[256];
        int len = snprintf(program, sizeof program,
            "x = 7; y = -3; i = -100; while %s; x = (%s) %% 65536; "
            "y = (%s) %% 65536; i += 1; end; x * 65536 + y",
            conditions[k / (n*n)], expressions[k % n], expressions[(k/n) % n]);
        if (len < 0 || (size_t)len >= sizeof program) return EXIT_FAILURE;
        uint64_t budget = k % 4 ? 100000 : 2000 + k;
        compare_modes(program, budget);
    }

    /* Branches with asymmetric integer expressions and a shared prefix. */
    static const char *const comparisons[] = { "<", ">", "<=", ">=", "==", "!=" };
    for (size_t k = 0; k < 48; ++k) {
        char program[256];
        int len = snprintf(program, sizeof program,
            "x = 2; y = 3; i = -125; while i < 200; z = i %% %zu; "
            "%s z %s 2; x += z; else; y -= i * 3; end; i += 1; end; x + y",
            k / 6 + 1, (k / 6) % 2 ? "if" : "unless", comparisons[k % 6]);
        if (len < 0 || (size_t)len >= sizeof program) return EXIT_FAILURE;
        compare_modes(program, 100000);
        compare_modes(program, 2000 + 17 * k);
    }
    /* Periodic reductions include negative dividends, an empty arm, and
     * variants that cannot hoist their limit or stride out of the loop. */
    static const char *const arms[] = {
        "s += i; else; s -= 2", "s -= step; else; s += i",
        "s += i", "s -= i; else; s += 3", "s += i; else; s += s"
    };
    for (size_t k = 0; k < 120; ++k) {
        char program[256];
        int len = snprintf(program, sizeof program,
            "s=0; i=-250; step=2; stop=400; while i<stop; if i %% %zu %s 1; "
            "%s; end; i += step; end; s %% 65536",
            k / 10 + 1, (k / 5) % 2 ? "==" : "!=", arms[k % 5]);
        if (len < 0 || (size_t)len >= sizeof program) return EXIT_FAILURE;
        compare_modes(program, 1000000);
        compare_modes(program, 1500 + 7 * k);
    }
    /* Keep the quotient live after the loop. Both counter and quotient
     * comparisons may select an empty arm or a different arithmetic op. */
    static const char *const quotient_arms[] = {
        "s+=q; else; s-=q", "s-=q", "s+=i; else; s-=q", "s+=q; else; s+=limit"
    };
    for (size_t k = 0; k < 144; ++k) {
        char program[256];
        int len = snprintf(program, sizeof program,
            "s=1; i=-143; d=%d; limit=2; while i<325; q=i/d; "
            "if %s %s limit; %s; end; i+=2; end; s*1000+q",
            (k / 48 == 1) ? -7 : (k / 48 == 2) ? 3 : 9,
            k / 24 % 2 ? "q" : "i", comparisons[k % 6], quotient_arms[k / 6 % 4]);
        if (len < 0 || (size_t)len >= sizeof program) return EXIT_FAILURE;
        compare_modes(program, 50000);
        compare_modes(program, 1800 + 9 * k);
    }
    /* Divisors, comparison targets and strides that depend on the result
     * must remain live inputs, even if a single arm changes them. */
    compare_modes("i=0; s=1; while i<500; q=i/s; if i<400; s+=q; end; i+=1; end; s+q", 50000);
    compare_modes("i=0; s=1; while i<500; q=i/7; if i<s; s+=q; else; s-=q; end; "
                  "i+=1; end; s+q", 50000);
    compare_modes("i=0; s=1; while i<500; q=i/7; if i>60; s+=q; end; i+=s; end; s+q", 50000);
    compare_modes("i=0; s=9223372036854775000; while i<500; q=i/5; if i>20; "
                  "s+=q; end; i+=1; end; s%256+q", 50000);
    compare_modes("i=0; s=500; while i<s; if i%3==0; s-=1; else; s-=2; end; i+=1; end; i", 50000);
    compare_modes("i=0; s=1; while i<500; if i%101==100; s+=1; end; i+=s; end; i", 50000);
    compare_modes("i=0; s=9223372036854775707; while i<500; if i%2==0; "
                  "s+=1; end; i+=1; end; s%256", 50000);
    return EXIT_SUCCESS;
}
