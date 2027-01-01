#include "jit/trace.h"
#include "rubynho.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "batch verification failed at %d: %s\n", __LINE__, #x); \
    exit(EXIT_FAILURE); \
} } while (0)

/* Force the generic evaluator by adding an unused copy after the step.
 * Keep the exact same guard, output map and charge for each path. */
static JTrace unfused(JTrace t)
{
    t.ops[t.nops++] = (JOp){OP_SET_LOCAL, J_SLOTS - 1, 0, 0};
    CHECK(j_valid(&t));
    return t;
}

static size_t execute(const JTrace *a, const JTrace *b, int64_t *slots,
                      size_t n, size_t *spent)
{
    if (a->branch) return j_paths(a, b, slots, n, spent);
    if (a == b) return j_portable(a, slots, n);
    return j_alternate(a, b, slots, n);
}

static void compare(const JTrace *a, const JTrace *b, int64_t i, int64_t x,
                    int64_t y, int64_t delta, size_t limit)
{
    int64_t actual[J_SLOTS] = {i, x, y, delta, 0}, expected[J_SLOTS];
    memcpy(actual + J_LOCALS, a->constants, sizeof a->constants);
    memcpy(expected, actual, sizeof expected);
    JTrace slow = unfused(*a), other = unfused(*b);
    size_t work = 0, reference = 0;
    size_t n = execute(a, b, actual, limit, &work);
    size_t steps = execute(&slow, a == b ? &slow : &other, expected, limit, &reference);
    CHECK(n == steps && work == reference);
    CHECK(memcmp(actual, expected, a->nlocals * sizeof *actual) == 0);
}

static void movement(void)
{
    JTrace a = {
        .nlocals = 5, .local = {0, 1, 2, 3, 4}, .objects = 16,
        .nconstants = 3, .constants = {100000, 3, 2}, .cost = 21, .nops = 4,
        .ops = {{OP_LT, 0, 0, 8}, {OP_ADD, 16, 1, 9},
                {OP_SUB, 17, 2, 3}, {OP_ADD, 18, 0, 10}},
        .output = {18, 16, 17}
    };
    JTrace b = a;
    b.ops[1].op = OP_SUB;
    b.ops[2].op = OP_ADD;
    b.cost = 23;
    static const int64_t edges[] = {
        INT64_MIN, INT64_MIN + 1, INT64_MIN + 120, -701, 0, 19, 100000,
        INT64_MAX - 120, INT64_MAX - 1, INT64_MAX
    };
    for (size_t k = 0; k < sizeof edges / sizeof *edges; ++k) {
        for (size_t n = 0; n <= 100; ++n) {
            compare(&a, &a, edges[k], edges[k], edges[k], 4, n);
            /* An overflow on an odd lap must not be hidden by cancellation. */
            compare(&a, &b, -5, edges[k], edges[k], 4, n);
            compare(&a, &b, 99969, -2, 3, edges[k], n);
        }
    }
    compare(&a, &a, INT64_MIN, 0, 0, -3, 65536);
    compare(&a, &b, 4, 7, 5, -3, 65535);
    a.constants[0] = INT64_MAX;
    compare(&a, &a, INT64_MAX - 19, 1, 2, 4, 100);
    /* Extra writes and dependencies on changing inputs use the slow path. */
    a.output[3] = 16;
    compare(&a, &a, 9, 2, 4, 3, 100);
    a.output[3] = 0;
    a.ops[2].rhs = 16;
    compare(&a, &a, 0, 1, 2, 5, 99);
}

static void progressions(void)
{
    JTrace t = {
        .nlocals = 2, .local = {0, 1}, .nconstants = 2,
        .constants = {INT64_MAX, 3}, .cost = 10, .nops = 3,
        .ops = {{OP_LT, 0, 0, 8}, {OP_ADD, 16, 1, 0}, {OP_ADD, 17, 0, 9}},
        .output = {17, 16}
    };
    compare(&t, &t, 11, 1, 0, 0, 65536);
    compare(&t, &t, INT64_MAX - 11, 12, 0, 0, 100);
    compare(&t, &t, 0, INT64_MAX - 6000, 0, 0, 100);
    compare(&t, &t, -100, INT64_MIN + 300, 0, 0, 100);
    t.constants[1] = INT64_MAX;
    compare(&t, &t, 1, 0, 0, 0, 88);
    t.constants[1] = -1;
    compare(&t, &t, 0, -12, 0, 0, 99);
}

static void periods(void)
{
    JTrace a = {
        .nlocals = 3, .local = {0, 1, 2}, .branch = 3, .nops = 5, .cost = 19,
        .nconstants = 5, .constants = {100000, 3, 0, 1, 1},
        .ops = {{OP_LT, 0, 0, 8}, {OP_MOD, 16, 0, 9}, {OP_EQ, 0, 16, 10},
                {OP_ADD, 17, 1, 0}, {OP_ADD, 18, 0, 12}},
        .output = {18, 17, 16}
    };
    static const int64_t divisors[] = {1, 2, 3, 17, 128, INT64_MAX};
    for (unsigned d = 0; d < sizeof divisors / sizeof *divisors; ++d) {
        int64_t m = divisors[d];
        for (unsigned i = 0; i < 128; ++i) {
            a.ops[1].op = i & 1 ? OP_MOD : OP_AND;
            a.constants[1] = i & 1 ? m : m - 1;
            a.constants[2] = i & 2 ? m - 1 : 0;
            a.ops[2].op = i & 4 ? OP_EQ : OP_NE;
            a.ops[3].op = i & 8 ? OP_ADD : OP_SUB;
            JTrace b = a;
            b.ops[3] = (JOp){OP_SUB, 17, 1, 11};
            b.cost = 18;
            if (i & 16) {
                b.ops[3] = b.ops[4];
                b.nops = 4;
                b.output[1] = 0;
            }
            int64_t initial = i & 32 ? INT64_MAX - 513 : i & 64 ? INT64_MIN + 211 : 0;
            compare(&a, &b, i, initial, 17, 0, i);
            compare(&a, &b, 99901, initial, 10, 0, 222);
        }
    }
    a.ops[1].op = OP_MOD;
    a.constants[1] = 3;
    a.constants[2] = 1;
    a.constants[0] = INT64_MAX;
    JTrace b = a;
    b.ops[3] = (JOp){OP_ADD, 17, 1, 11};
    compare(&a, &b, INT64_MAX - 1023, -8, 0, 0, 1024);
    compare(&a, &b, 6, -23, 1, 0, 65536);
    compare(&a, &b, -2, 0, 1, 0, 101);
}

typedef struct {
    rn_Status status;
    uint64_t work;
    int64_t visible;
    char error[512];
} Run;

/* Captured locals and fields let the host observe partial writes even
 * after a protected call exhausts its work allowance. */
static Run trial(const char *source, int mode, uint64_t budget)
{
    rn_Config c = rn_default_config();
    c.instruction_limit = budget;
    c.jit = mode != 0;
    c.native_jit = mode == 2;
    rn_State *L = rn_newstate(&c);
    CHECK(L && rn_loadstring(L, source) == RN_OK);
    uint64_t before = rn_stats(L).instructions;
    Run r = {.status = rn_pcall(L, 0)};
    r.work = rn_stats(L).instructions - before;
    CHECK((rn_stats(L).jit_entries != 0) == (mode != 0));
    if (r.status != RN_OK) snprintf(r.error, sizeof r.error, "%s", rn_lasterror(L));
    rn_clearerror(L);
    CHECK(rn_eval(L, "$snapshot.call") == RN_OK && rn_isinteger(L, -1));
    r.visible = rn_tointeger(L, -1);
    rn_close(L);
    return r;
}

static void cutoffs(const char *source)
{
    Run full = trial(source, 0, 100000);
    CHECK(full.status == RN_OK && full.work > 1000);
    for (uint64_t limit = full.work - 80; limit <= full.work + 1; ++limit) {
        Run vm = trial(source, 0, limit);
        CHECK(vm.status == (limit < full.work ? RN_LIMIT : RN_OK));
        for (int mode = 1; mode <= 2; ++mode) {
            Run jit = trial(source, mode, limit);
            CHECK(vm.status == jit.status && vm.work == jit.work);
            CHECK(vm.visible == jit.visible && !strcmp(vm.error, jit.error));
        }
    }
}

int main(void)
{
    cutoffs("class Dot; def initialize; @x=4; @y=6; @dx=3; @dy=2; end;"
            "def tick; @x += @dx; @y -= @dy; end; def read; @x * 1000 + @y; end; end;"
            "d=Dot.new; i=0; $snapshot=proc { d.read * 1000 + i };"
            "while i < 130; d.tick; i+=1; end");
    cutoffs("i=0; sum=0; k=0; $snapshot=proc { (sum*1000+i)*10+k };"
            "while i<135; k=i%3; if k==0; sum+=i; else; sum-=1; end; i+=1; end");
    movement();
    periods();
    progressions();
    return EXIT_SUCCESS;
}
