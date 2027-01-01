#include "internal.h"
#include "jit/trace.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "literal trace check failed at line %d: %s\n", __LINE__, #x); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

#define SNAPSHOT "i=0; s=0; row=[-1,-2]; $read=-> { [i,s,row] }; "

typedef struct {
    rn_Status status;
    rn_Stats stats;
    size_t cells, width;
    int64_t i, sum, row[J_ITEMS];
} Result;

static int64_t integer(rn_State *L, int index)
{
    int64_t result;
    CHECK(rn_geti(L, -1, index) && rn_checkinteger(L, -1, &result) && rn_pop(L, 1));
    return result;
}

/* A closure observes the full environment even when a partial iteration
 * exhausts the instruction budget or raises after the array was assigned. */
static Result run(const char *program, int mode, uint64_t budget, size_t step)
{
    rn_Config c = rn_default_config();
    c.instruction_limit = budget;
    c.gc_step = step;
    c.jit = mode != 0;
    c.native_jit = mode == 2;
    rn_State *L = rn_newstate(&c);
    CHECK(L && rn_loadstring(L, program) == RN_OK);
    Result r = {0};
    r.status = rn_pcall(L, 0);
    r.stats = rn_stats(L);
    CHECK(!r.stats.jit_native_entries && r.stats.gc_max_step <= step);
    for (Obj *o = L->objects; o; o = o->next) r.cells += o->type == RN_ARRAY;
    rn_clearerror(L);
    rn_gc(L);
    CHECK(rn_getglobal(L, "read") && rn_pcall(L, 0) == RN_OK);
    r.i = integer(L, 0);
    r.sum = integer(L, 1);
    CHECK(rn_geti(L, -1, 2) && rn_type(L, -1) == RN_ARRAY);
    r.width = rn_len(L, -1);
    CHECK(r.width && r.width <= J_ITEMS);
    for (size_t i = 0; i < r.width; ++i) r.row[i] = integer(L, (int)i);
    rn_close(L);
    return r;
}

static Result compare(const char *program, uint64_t budget, size_t step)
{
    Result vm = run(program, 0, budget, step);
    for (int mode = 1; mode <= 2; ++mode) {
        Result jit = run(program, mode, budget, step);
        CHECK(jit.status == vm.status && jit.stats.instructions == vm.stats.instructions);
        CHECK(jit.i == vm.i && jit.sum == vm.sum && jit.width == vm.width);
        for (size_t i = 0; i < vm.width; ++i) CHECK(jit.row[i] == vm.row[i]);
        /* Each loop cache also consumes tracked bytes, so automatic GC
         * may happen at different iterations. Without GC every cell counts. */
        if (!vm.stats.collections && !jit.stats.collections) CHECK(jit.cells == vm.cells);
#ifndef RN_GC_STRESS
        CHECK(jit.stats.jit_entries);
#endif
    }
    return vm;
}

static void overridden(void)
{
    rn_State *L = rn_open();
    CHECK(L && rn_eval(L, "def f; i=0; s=0; while i<128; "
                        "row=[i]; s+=row[0]; i+=1; end; s; end; f") == RN_OK);
    CHECK(rn_tointeger(L, -1) == 8128);
    uint64_t entries = rn_stats(L).jit_entries;
    CHECK(rn_eval(L, "class Array; def [](i); 9; end; end; f") == RN_OK);
    CHECK(rn_tointeger(L, -1) == 1152 && rn_stats(L).jit_entries == entries);
    rn_close(L);
}

static void guards(void)
{
    JTrace t = {
        .nlocals = 2, .local = {0, 1}, .array = 2, .nconstants = 2,
        .nops = 4, .cost = 20, .literal = 6, .output = {17},
        .ops = {{OP_LT, 0, 0, 8}, {J_ITEM, 0, 0, 0}, {J_LOAD, 16, 9, 9},
                {OP_ADD, 17, 0, 8}}
    };
    CHECK(j_valid(&t));
    uint8_t code[J_CODE];
    CHECK(!j_arm64(&t, code) && !j_x64(&t, code));
    JTrace broken = t;
    broken.literal = 0;
    CHECK(!j_valid(&broken));
    broken = t;
    broken.literal = t.cost;
    CHECK(!j_valid(&broken));
    broken = t;
    broken.ops[1].lhs = broken.ops[1].rhs = 1; /* the receiver itself */
    CHECK(!j_valid(&broken));
    broken = t;
    broken.ops[1] = t.ops[2];
    broken.ops[2] = t.ops[1];
    CHECK(!j_valid(&broken));
    broken = t;
    for (int i = 1; i <= J_ITEMS + 1; ++i) broken.ops[i] = t.ops[1];
    broken.ops[J_ITEMS + 2] = t.ops[2];
    broken.ops[J_ITEMS + 3] = t.ops[3];
    broken.nops = J_ITEMS + 4;
    CHECK(!j_valid(&broken));

    rn_State *L = rn_open();
    CHECK(L);
    int64_t slots[J_SLOTS] = {[8] = 1};
    Array *last = NULL;
    L->remaining = t.cost;
    size_t used = rn_stats(L).memory_used;
    L->gc_threshold = used + sizeof(Array) + sizeof(Value);
    CHECK(!j_literals(&t, slots, 1, L, &last));
    L->gc_threshold = SIZE_MAX;
    L->config.memory_limit = used + sizeof(Array) + sizeof(Value) - 1;
    CHECK(!j_literals(&t, slots, 1, L, &last));
    ++L->config.memory_limit;
    rn_interrupt(L, true);
    CHECK(!j_literals(&t, slots, 1, L, &last));
    CHECK(!last && L->remaining == t.cost && rn_stats(L).memory_used == used);
#ifndef RN_GC_STRESS
    CHECK(rn_status(L) == RN_LIMIT);
    rn_interrupt(L, false);
    rn_clearerror(L);
    CHECK(j_literals(&t, slots, 1, L, &last) == 1);
    CHECK(last && last->len == 1 && last->items[0].as.i == 0 && slots[0] == 1);
    CHECK(!L->remaining && rn_stats(L).memory_used == L->config.memory_limit);
#endif
    rn_close(L);
}

int main(void)
{
    guards();
    overridden();
    const char *updates = SNAPSHOT "while i<150; row=[i,i+1]; row[1]+=3; "
                                  "s+=row[-1]; i+=1; end";
    Result full = compare(updates, 0, 0);
    CHECK(full.status == RN_OK && full.sum == 11775 && full.i == 150);
    CHECK(full.row[0] == 149 && full.row[1] == 153);
    for (uint64_t n = 1800; n < 1868; ++n) CHECK(compare(updates, n, 0).status == RN_LIMIT);
    CHECK(compare(SNAPSHOT "while i<100; row=[i,i+1]; s+=row[1]; "
                           "q=1/(50-i); i+=1; end", 0, 0).status == RN_ZERO_DIVISION);
    CHECK(compare(SNAPSHOT "while i<100; row=[i,i+1]; s+=row[i/40]; i+=1; end",
                  0, 0).status == RN_TYPE);
    const char *wide = SNAPSHOT "while i<4096; row=[i,i+1,i+2,i+3,i+4,i+5,i+6,i+7]; "
                                "s+=row[i&7]; i+=1; end";
    for (size_t step = 0; step <= 8; step += 8) {
        Result r = compare(wide, 0, step);
        CHECK(r.status == RN_OK && r.i == 4096 && r.stats.collections);
        CHECK(r.sum == 4096 * 2051 && r.width == 8 && r.row[7] == 4102);
    }
    return EXIT_SUCCESS;
}
