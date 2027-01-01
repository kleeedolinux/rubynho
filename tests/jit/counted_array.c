#include "internal.h"
#include "jit/trace.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "counted array check failed at line %d: %s\n", __LINE__, #x); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

/* Preserve the complete array and instruction count for comparison even
 * when execution stops between a store and the following increment. */
typedef struct {
    int64_t items[3], value;
    uint64_t instructions;
    rn_Status status;
} Result;

static Result run(const char *program, bool jit, uint64_t budget)
{
    rn_Config config = rn_default_config();
    config.jit = jit;
    config.instruction_limit = budget;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_newarray(L));
    for (int i = 0; i < 3; ++i)
        CHECK(rn_pushinteger(L, i + 1) && rn_seti(L, 1, i));
    CHECK(rn_pushvalue(L, 1) && rn_setglobal(L, "a"));
    rn_Status status = rn_eval(L, program);
    CHECK(status == RN_OK || status == RN_LIMIT);
    CHECK((rn_stats(L).jit_entries > 0) == jit);
    Result r = {.status = status, .instructions = rn_stats(L).instructions};
    if (status == RN_OK) {
        CHECK(rn_isinteger(L, -1));
        r.value = rn_tointeger(L, -1);
    } else rn_clearerror(L);
    for (int i = 0; i < 3; ++i) {
        CHECK(rn_geti(L, 1, i) && rn_isinteger(L, -1));
        r.items[i] = rn_tointeger(L, -1);
    }
    rn_close(L);
    return r;
}

static void compare(const char *program, uint64_t budget)
{
    Result vm = run(program, false, budget), trace = run(program, true, budget);
    CHECK(vm.status == trace.status && vm.instructions == trace.instructions);
    CHECK(vm.value == trace.value);
    for (unsigned i = 0; i < 3; ++i) CHECK(vm.items[i] == trace.items[i]);
}

/* Negative direct indexing, a side exit after committed laps, and failed
 * cancellation, budget or arithmetic checks immediately before a write. */
static void exits(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    Value items[] = {rn_int(1), rn_int(2), rn_nil()};
    Array a = {.items = items, .len = 3, .cap = 3};
    JTrace t = {
        .nlocals = 3, .local = {0, 1, 2}, .array = 3, .nconstants = 2,
        .nops = 5, .cost = 19, .output = {18, 17},
        .ops = {{OP_LT, 0, 0, 8}, {J_LOAD, 16, 0, 0}, {OP_ADD, 17, 1, 16},
                {J_STORE, 0, 0, 17}, {OP_ADD, 18, 0, 9}}
    };
    int64_t slots[J_SLOTS] = {-3, 10, [8]=100, [9]=1};
    uint64_t start = rn_stats(L).instructions;
    CHECK(j_array(&t, slots, 10, L, &a) == 2);
    CHECK(slots[0] == -1 && slots[1] == 13);
    CHECK(items[0].as.i == 11 && items[1].as.i == 13 && items[2].type == RN_NIL);
    items[2] = rn_int(4);
    slots[0] = 3;
    CHECK(!j_array(&t, slots, 1, L, &a));
    slots[0] = INT64_MIN;
    CHECK(!j_array(&t, slots, 1, L, &a));
    slots[0] = 2;
    slots[1] = INT64_MAX;
    CHECK(!j_array(&t, slots, 1, L, &a));
    CHECK(slots[1] == INT64_MAX && items[2].as.i == 4);
    slots[1] = 13;
    slots[9] = INT64_MAX;
    CHECK(!j_array(&t, slots, 1, L, &a));
    slots[9] = 1;
    rn_interrupt(L, true);
    CHECK(!j_array(&t, slots, 1, L, &a) && rn_status(L) == RN_LIMIT);
    CHECK(rn_stats(L).instructions - start == 2 * t.cost);
    rn_interrupt(L, false);
    rn_clearerror(L);
    L->remaining = t.cost - 1u;
    CHECK(!j_array(&t, slots, 1, L, &a) && rn_status(L) == RN_LIMIT);
    CHECK(!L->remaining && slots[0] == 2 && slots[1] == 13 && items[2].as.i == 4);

    /* Guard and stride normalization can overflow where the original
     * comparison and subtraction are representable. */
    rn_clearerror(L);
    L->remaining = 2u * t.cost;
    slots[8] = INT64_MAX;
    t.ops[0].op = OP_LE;
    CHECK(j_array(&t, slots, 1, L, &a) == 1 && slots[0] == 3);
    t.ops[0].op = OP_LT;
    t.ops[4].op = OP_SUB;
    slots[0] = -1;
    slots[9] = INT64_MIN;
    CHECK(j_array(&t, slots, 1, L, &a) == 1 && slots[0] == INT64_MAX);
    CHECK(!L->remaining && slots[1] == 34 && items[2].as.i == 34);
    rn_close(L);
}

int main(void)
{
    const char *reduce = "a=$a; i=-110; s=2; while i<=170; k=i%3; v=a[k]; "
                         "s-=v; a[k]=i; i+=1; end; s+k+v";
    compare(reduce, 50000);
    for (uint64_t n = 1800; n < 1840; ++n) compare(reduce, n);
    compare("a=$a; i=0; while i<300; a[i%2]+=3; i+=1; end; i", 50000);
    compare("a=$a; i=0; while i<300; a[i%3]=6; i+=1; end; i", 50000);
    compare("a=$a; i=0; s=0; while i<300; s+=a[i%3]; i+=1; end; s", 50000);
    /* A changing bound, changing stride and a read after a store must
     * retain the general evaluator's order and dependencies. */
    compare("a=$a; i=0; s=400; while i<s; s-=a[i%3]; i+=1; end; i", 50000);
    compare("a=$a; i=0; while i<300; d=a[i%3]; i+=d; end; i", 50000);
    compare("a=$a; i=0; s=0; while i<300; k=i%3; a[k]=i; s+=a[k]; i+=1; end; s", 50000);
    exits();
    return EXIT_SUCCESS;
}
