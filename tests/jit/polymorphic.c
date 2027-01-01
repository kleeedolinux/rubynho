#include "rubynho.h"
#include "jit/trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "polymorphic trace line %d: %s\n", __LINE__, #expr); exit(EXIT_FAILURE); \
} } while (0)

static const char classes[] =
    "class Ball; attr_accessor :n; def initialize(n); @n=n; end;"
    "def move(x); @n+=x; end; end;"
    "class Wave < Ball; def move(x); @n-=x; @n+=3; end; end";

static void expect(rn_State *L, const char *source, int64_t expected, bool jit)
{
    uint64_t before = rn_stats(L).jit_entries;
    if (rn_eval(L, source) != RN_OK) {
        fprintf(stderr, "%s\n", rn_lasterror(L));
        exit(EXIT_FAILURE);
    }
    CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == expected);
    CHECK((rn_stats(L).jit_entries > before) == jit);
    CHECK(rn_pop(L, 1));
}

static void rotations(void)
{
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L, classes) == RN_OK);
    /* Odd length past a batch boundary. Each class has its own work cost.
     * Read and write through the other receiver after each call. */
    expect(L, "a=Ball.new(0); b=Wave.new(7); i=0; s=0; tmp=b;"
              "while i<65571; s+=a.move(i); tmp=a; a=b; b=tmp; a.n+=2; i+=1; end;"
              "s + 2*a.n + 3*b.n + 5*tmp.n", INT64_C(10750037593), true);
    /* Distinct aliases must see the last staged write. */
    expect(L, "a=Ball.new(1); b=a; i=0; while i<100; a.n+=1; b.n+=a.n; "
              "b.n-=a.n; i+=1; end; a.n", 0, true);
    expect(L, "a=Ball.new(0); b=Ball.new(5); i=0; while i<128; a.move(1);"
              "tmp=a; a=b; b=tmp; i+=1; end; a.n*1000+b.n", 64069, true);
    /* Three bindings cannot repeat within a pair. */
    expect(L, "a=Ball.new(0); b=Ball.new(1); c=Ball.new(2); i=0; while i<100;"
              "a.move(1); t=a; a=b; b=c; c=t; i+=1; end; a.n*10000+b.n*100+c.n",
              343534, false);
    expect(L, "a=Ball.new(0); b=Ball.new(0); def b.move(x); @n+=3; end;"
              "i=0; while i<101; a.move(1); tmp=a; a=b; b=tmp; i+=1; end;"
              "a.n*1000+b.n", 150051, false);
    rn_close(L);
}

typedef struct {
    uint64_t work;
    rn_Status status;
    int64_t left, right;
    char message[512];
} Run;

static Run trial(int mode, uint64_t limit)
{
    rn_Config config = rn_default_config();
    config.jit = mode != 0;
    config.native_jit = mode == 2;
    config.instruction_limit = limit;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_eval(L, classes) == RN_OK);
    CHECK(rn_eval(L, "class Wave; def move(x); @n+=2; @n/=x; end; end;"
                     "$a=Ball.new(0); $b=Wave.new(0)") == RN_OK);
    CHECK(rn_loadstring(L, "a=$a; b=$b; i=0; while i<160; a.move(121-i);"
                           "tmp=a; a=b; b=tmp; i+=1; end") == RN_OK);
    rn_gc(L);
    uint64_t before = rn_stats(L).instructions;
    Run r = {.status = rn_pcall(L, 0)};
    rn_Stats stats = rn_stats(L);
    CHECK((stats.jit_entries != 0) == (mode != 0) && !stats.jit_native_entries);
    r.work = stats.instructions - before;
    snprintf(r.message, sizeof r.message, "%s", rn_lasterror(L));
    rn_clearerror(L);
    CHECK(rn_eval(L, "$a.n") == RN_OK && rn_isinteger(L, -1));
    r.left = rn_tointeger(L, -1);
    CHECK(rn_eval(L, "$b.n") == RN_OK && rn_isinteger(L, -1));
    r.right = rn_tointeger(L, -1);
    rn_close(L);
    return r;
}

static void cutoffs(void)
{
    Run full = trial(0, 10000);
    CHECK(full.status == RN_ZERO_DIVISION && full.left == 3721 && full.right == 3);
    for (uint64_t limit = full.work - 96; limit <= full.work + 1; ++limit) {
        Run vm = trial(0, limit);
        CHECK(vm.status == (limit < full.work ? RN_LIMIT : RN_ZERO_DIVISION));
        for (int m = 1; m <= 2; ++m) {
            Run jit = trial(m, limit);
            CHECK(vm.work == jit.work && vm.status == jit.status);
            CHECK(vm.left == jit.left && vm.right == jit.right);
            CHECK(!strcmp(vm.message, jit.message));
        }
    }
}

static void invalid_pairs(void)
{
    JTrace a = {.nlocals = 3, .local = {0,1,2}, .objects = 6,
                .nconstants = 1, .constants = {100}, .nops = 1, .cost = 4,
                .ops = {{OP_LT, 0, 0, J_LOCALS}}};
    JTrace b = a;
    int64_t slots[J_SLOTS] = {[J_LOCALS] = 100};
    uint8_t code[J_CODE];
    CHECK(j_valid(&a) && !j_x64(&a, code) && !j_arm64(&a, code));
    CHECK(j_alternate(&a, &b, slots, 7) == 7);
    b.objects = 2;
    CHECK(!j_alternate(&a, &b, slots, 7));
    b = a;
    b.constants[0] = 1;
    CHECK(!j_alternate(&a, &b, slots, 7));
    b = a;
    b.local[1] = 3;
    CHECK(!j_alternate(&a, &b, slots, 7));
    b = a;
    b.ops[0].lhs = 2;
    CHECK(!j_alternate(&a, &b, slots, 7));
}

int main(void)
{
    invalid_pairs();
    rotations();
    cutoffs();
    return EXIT_SUCCESS;
}
