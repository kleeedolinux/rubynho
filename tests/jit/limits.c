#include "rubynho.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "JIT budget check failed at line %d: %s\n", __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

typedef struct {
    rn_Status status;
    uint64_t cost, entries;
} Run;

typedef enum { INTERPRETER, PORTABLE, NATIVE } Mode;

static rn_State *state(uint64_t limit, Mode mode)
{
    rn_Config config = rn_default_config();
    config.jit = mode != INTERPRETER;
    config.native_jit = mode == NATIVE;
    config.instruction_limit = limit;
    rn_State *L = rn_newstate(&config);
    CHECK(L);
    return L;
}

static Run run(const char *source, int64_t expected, uint64_t limit, Mode mode)
{
    rn_State *L = state(limit, mode);
    rn_Status status = rn_loadstring(L, source);
    uint64_t setup = rn_stats(L).instructions;
    if (status == RN_OK) status = rn_pcall(L, 0);
    rn_Stats stats = rn_stats(L);
    if (status == RN_OK) {
        CHECK(rn_gettop(L) == 1 && rn_isinteger(L, -1));
        CHECK(rn_tointeger(L, -1) == expected);
    } else {
        CHECK(status == RN_LIMIT && rn_gettop(L) == 0);
    }
    rn_close(L);
    return (Run){ status, stats.instructions - setup, stats.jit_entries };
}

static void boundaries(const char *source, int64_t expected)
{
    Run full = run(source, expected, 1000000, INTERPRETER);
    CHECK(full.status == RN_OK && full.cost > 1000 && !full.entries);
    /* Derive the exact budget from the interpreter so changes to the
     * bytecode do not change which boundary each test exercises. */
    const uint64_t limits[] = {
        0, 1, full.cost / 2, full.cost / 2 + 1, full.cost - 1, full.cost, full.cost + 1
    };
    for (size_t i = 0; i < sizeof limits / sizeof limits[0]; ++i) {
        uint64_t limit = limits[i];
        Run vm = run(source, expected, limit, INTERPRETER);
        bool exhausted = limit && limit < full.cost;
        CHECK(vm.status == (exhausted ? RN_LIMIT : RN_OK));
        CHECK(vm.cost == (exhausted ? limit : full.cost));
        const Mode modes[] = { PORTABLE, NATIVE };
        for (size_t j = 0; j < sizeof modes / sizeof modes[0]; ++j) {
            Run trace = run(source, expected, limit, modes[j]);
            CHECK(trace.status == vm.status && trace.cost == vm.cost);
            if (limit == full.cost)
                CHECK(trace.entries > 0);
        }
    }
}

/* The last loop body stores into a visible array before dividing by zero.
 * A side exit must replay that store once, even on an uncaught exception. */
static uint64_t divide_by_zero(Mode mode, uint64_t limit, rn_Status expected, int64_t *writes)
{
    rn_State *L = state(limit, mode);
    CHECK(rn_newarray(L) && rn_pushinteger(L, 0) && rn_seti(L, 1, 0));
    CHECK(rn_pushvalue(L, 1) && rn_setglobal(L, "a"));
    CHECK(rn_loadstring(L, "a=$a; i=0; d=128; while i<200; "
                           "a[0]+=1; i+=1; d-=1; q=i/d; end") == RN_OK);
    uint64_t setup = rn_stats(L).instructions;
    rn_Status status = rn_pcall(L, 0);
    rn_Stats stats = rn_stats(L);
    CHECK((stats.jit_entries != 0) == (mode != INTERPRETER));
    CHECK(status == expected);
    rn_clearerror(L);
    CHECK(rn_geti(L, 1, 0) && rn_isinteger(L, -1));
    *writes = rn_tointeger(L, -1);
    rn_close(L);
    return stats.instructions - setup;
}

static void division(void)
{
    /* Both signs, exact multiples, floor rounding and asymmetric path costs. */
    boundaries("i=-250; s=0; while i<300; q=i/7; if i>=211; "
               "s-=q; else; s+=q; end; i+=1; end; s", -4719);
    boundaries("i=-250; s=0; while i<300; s+=i / -7; i+=1; end; s", -2161);
    boundaries("i=-250; d=-5; s=0; while i<300; s+=i/d; d=-d; i+=1; end; s", -165);
    /* Form INT64_MIN at runtime so a one-step budget reaches execution. */
    boundaries("i=0; d=-9223372036854775807-1; s=0; while i<128; "
               "s+=i/d; i+=1; end; s", -127);
    /* The last quotient is 2**63. The writes before the division must
     * occur exactly once as the interpreter promotes the result. */
    boundaries("a=[0]; i=0; x=-9223372036854775680; d=-1; while i<128; "
               "a[0]+=1; i+=1; x-=1; q=x/d; end; "
               "(q-9223372036854775807)*1000+a[0]+i", 1256);

    int64_t writes;
    uint64_t cost = divide_by_zero(INTERPRETER, 0, RN_ZERO_DIVISION, &writes);
    CHECK(cost > 1000 && writes == 128);
    for (uint64_t limit = cost - 24; limit <= cost + 1; ++limit) {
        rn_Status status = limit < cost ? RN_LIMIT : RN_ZERO_DIVISION;
        uint64_t spent = limit < cost ? limit : cost;
        int64_t expected;
        CHECK(divide_by_zero(INTERPRETER, limit, status, &expected) == spent);
        for (Mode mode = PORTABLE; mode <= NATIVE; ++mode)
            CHECK(divide_by_zero(mode, limit, status, &writes) == spent && writes == expected);
    }
}

int main(void)
{
    division();
    boundaries("i = 0; s = 0; while i < 1024; s += i; i += 1; end; s", 523776);
    /* Overflow after 511 successful additions. A side exit must replay
     * the incomplete iteration without incrementing n twice. */
    boundaries("x = 9223372036854775296; i = 0; n = 0; while i < 768; "
               "n += 1; x += 1; i += 1; end; n", 768);
    /* Unequal path costs and an overflow after a write in the common prefix. */
    boundaries("i = 0; x = 9223372036854775700; s = 0; while i < 512; s += 1; "
               "if i % 3 == 0; x += 1; else; x += 2; end; i += 1; end; s", 512);
    boundaries("i = 0; score = 0; while i < 1800; if i % 3 == 0; score += i; "
               "else; score -= 1; end; i += 1; end; score", 537900);
    /* An overflowing integer operation follows an uncommitted array update. */
    boundaries("a=[0]; x=9223372036854775700; i=0; while i<512; "
               "a[-1]+=1; x+=1; i+=1; end; a[0]", 512);
    /* A zero stride must hand back control at each batch boundary. */
    for (Mode mode = INTERPRETER; mode <= NATIVE; ++mode) {
        Run stuck = run("i = 0; while i < 1; i += 0; end", 0, 1500000, mode);
        CHECK(stuck.status == RN_LIMIT && stuck.cost == 1500000);
        if (mode != INTERPRETER) CHECK(stuck.entries > 1);
    }
    return EXIT_SUCCESS;
}
