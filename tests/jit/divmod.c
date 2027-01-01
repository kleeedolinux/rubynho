#include "jit/trace.h"
#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "divmod test failed on line %d: %s\n", __LINE__, #x); \
    exit(EXIT_FAILURE); \
} } while (0)

/* Adding a dead copy disables the reduction but leaves scalar arithmetic,
 * guard and outputs unchanged. Compare every visible local and the charges. */
static void compare(JTrace a, JTrace b, int64_t first, int64_t sum,
                    int64_t divisor, size_t limit)
{
    int64_t slots[J_SLOTS] = {first, sum, -101, divisor}, slow[J_SLOTS];
    memcpy(slots + J_LOCALS, a.constants, sizeof a.constants);
    memcpy(slow, slots, sizeof slots);
    CHECK(j_valid(&a) && j_valid(&b));
    size_t cost = 0, other = 0;
    size_t n = a.branch ? j_paths(&a, &b, slots, limit, &cost)
                        : j_portable(&a, slots, limit);
    a.ops[a.nops++] = b.ops[b.nops++] = (JOp){OP_SET_LOCAL, J_SLOTS - 1, 0, 0};
    CHECK(j_valid(&a) && j_valid(&b));
    size_t m = a.branch ? j_paths(&a, &b, slow, limit, &other)
                        : j_portable(&a, slow, limit);
    CHECK(n == m && cost == other);
    CHECK(!memcmp(slots, slow, a.nlocals * sizeof *slots));
}

static void reductions(void)
{
    static const int64_t divisors[] = {INT64_MIN, -65536, -17, -2, -1, 0, 1,
                                        2, 3, 7, 111, 65536, INT64_MAX};
    static const int64_t starts[] = {INT64_MIN, INT64_MIN + 89, -217, -40,
                                     -1, 0, 17, INT64_MAX - 150, INT64_MAX};
    static const uint8_t comparisons[] = {OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE};
    for (unsigned k = 0; k < 2; ++k) {
        JTrace a = {
            .nlocals = 4, .local = {0, 1, 2, 3}, .nconstants = 3,
            .constants = {INT64_MAX, 1, 3}, .cost = 19, .branch = 3, .nops = 5,
            .ops = {{OP_LT, 0, 0, 8}, {k ? OP_DIV : OP_MOD, 16, 0, 3},
                    {OP_LT, 0, 0, 10}, {OP_ADD, 17, 1, 16}, {OP_ADD, 18, 0, 9}},
            .output = {18, 17, 16}
        };
        for (size_t i = 0; i < sizeof divisors / sizeof *divisors; ++i) {
            int64_t d = divisors[i];
            JTrace straight = a;
            straight.branch = 0;
            straight.nops = 4;
            straight.ops[2] = a.ops[3];
            straight.ops[3] = a.ops[4];
            compare(straight, straight, -33000, 0, d, 65536);
            for (size_t j = 0; j < sizeof starts / sizeof *starts; ++j) {
                compare(straight, straight, starts[j], 0, d, 137);
                for (unsigned c = 0; c < 12; ++c) {
                    a.ops[2].op = comparisons[c % 6];
                    a.ops[2].lhs = c < 6 ? 0 : 16;
                    JTrace b = a;
                    b.cost = 22;
                    b.ops[3].op = OP_SUB;
                    compare(a, b, starts[j], 0, d, 163);
                    compare(a, b, starts[j], INT64_MAX - 61, d, 163);
                    compare(a, b, starts[j], INT64_MIN + 71, d, 163);
                    b.ops[3].rhs = 0;
                    compare(a, b, starts[j], 49, d, 163);
                    b.ops[3] = b.ops[4];
                    b.nops = 4;
                    b.output[1] = 0;
                    compare(a, b, starts[j], -37, d, 163);
                }
            }
            /* Opposing updates can overflow early and finish in range. */
            a.ops[2] = (JOp){OP_LT, 0, 0, 10};
            JTrace b = a;
            b.ops[3].op = OP_SUB;
            for (size_t n = 0; n < 100; ++n)
                compare(a, b, -50, INT64_MIN + 32, d, n);
        }
    }
}

typedef struct {
    rn_Status status;
    uint64_t work;
    int64_t snapshot;
    char error[512];
} Trial;

static Trial run(const char *code, int mode, uint64_t limit)
{
    rn_Config cfg = rn_default_config();
    cfg.instruction_limit = limit;
    cfg.jit = mode != 0;
    cfg.native_jit = mode == 2;
    rn_State *L = rn_newstate(&cfg);
    CHECK(L && rn_loadstring(L, code) == RN_OK);
    uint64_t before = rn_stats(L).instructions;
    Trial trial = {.status = rn_pcall(L, 0)};
    trial.work = rn_stats(L).instructions - before;
    CHECK((rn_stats(L).jit_entries > 0) == (mode != 0));
    snprintf(trial.error, sizeof trial.error, "%s", rn_lasterror(L));
    rn_clearerror(L);
    CHECK(rn_eval(L, "$read.call") == RN_OK && rn_isinteger(L, -1));
    trial.snapshot = rn_tointeger(L, -1);
    rn_close(L);
    return trial;
}

static void cutoffs(const char *code, rn_Status end)
{
    Trial full = run(code, 0, 100000);
    CHECK(full.status == end && full.work > 1000);
    for (uint64_t budget = full.work - 60; budget <= full.work + 1; ++budget) {
        Trial expected = run(code, 0, budget);
        for (int mode = 1; mode <= 2; ++mode) {
            Trial actual = run(code, mode, budget);
            CHECK(actual.status == expected.status && actual.work == expected.work);
            CHECK(actual.snapshot == expected.snapshot && !strcmp(actual.error, expected.error));
        }
    }
}

int main(void)
{
    reductions();
    cutoffs("i=-68; s=0; q=0; $read=proc { (s*1000+i)*100+q };\n"
            "while i<135; q=i/7; if i>=133; s-=q; else; s+=q; end; i+=1; end", RN_OK);
    cutoffs("i=-68; s=0; q=0; $read=proc { (s*1000+i)*100+q };\n"
            "while i<135; q=i % -7; s+=q; i+=1; end", RN_OK);
    cutoffs("i=-68; s=0; q=0; $read=proc { (s*1000+i)*100+q };\n"
            "while i<135; q=i/-7; if q==-19; s-=q; else; s+=q; end; i+=1; end", RN_OK);
    cutoffs("i=-100; s=0; q=0; $read=proc { (s*1000+i)*100+q };\n"
            "while i<135; q=173 % i; s+=q; i+=1; end", RN_ZERO_DIVISION);
    return EXIT_SUCCESS;
}
