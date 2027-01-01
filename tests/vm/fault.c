#include "../../src/internal.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { \
    if (!(test)) { \
        fprintf(stderr, "VM fault test failed at line %d: %s\n", __LINE__, #test); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

/* Use a real, rooted Function. Change only instructions, never heap metadata. */
static void reject(rn_State *L, Insn first, Insn second, rn_Status expected)
{
    CHECK(rn_loadstring(L, "x = 42") == RN_OK);
    CHECK(rn_type(L, -1) == RN_FUNCTION);
    Function *fn = L->stack[L->top - 1].as.fn;
    CHECK(fn->count >= 3);
    fn->code[0] = first;
    fn->code[1] = second;
    fn->code[2] = (Insn){.op = OP_RETURN};

    rn_Status status = rn_pcall(L, 0);
    if (status != expected)
        fprintf(stderr, "opcodes %u, %u: %s\n", (unsigned)first.op,
                (unsigned)second.op, rn_lasterror(L));
    CHECK(status == expected);
    CHECK(rn_status(L) == expected && *rn_lasterror(L));
    CHECK(!L->frame && L->depth == 0 && L->base == 0);
    rn_clearerror(L);
    CHECK(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 123);
    rn_gc(L);
}

int main(void)
{
    rn_Config config = rn_default_config();
    config.jit = false;
    config.instruction_limit = 4 * RN_STACK_MAX;
    rn_State *L = rn_newstate(&config);
    CHECK(L && rn_pushinteger(L, 123));

    const Insn invalid[] = {
        {.op = UINT8_MAX}, {.op = OP_POP}, {.op = OP_DUP}, {.op = OP_SWAP},
        {.op = OP_ADD}, {.op = OP_NEG}, {.op = OP_JUMP_FALSE},
        {.op = OP_CONST, .a = UINT32_MAX}, {.op = OP_JUMP, .a = UINT32_MAX},
        {.op = OP_GET_LOCAL, .a = UINT32_MAX}, {.op = OP_GET_LOCAL, .b = UINT16_MAX},
        {.op = OP_ARRAY, .a = UINT32_MAX}, {.op = OP_HASH, .a = UINT32_MAX},
        {.op = OP_RANGE}, {.op = OP_YIELD, .a = UINT32_MAX},
        {.op = OP_DUP_N, .a = UINT32_MAX}, {.op = OP_END_TRY},
        {.op = OP_CLOSURE, .a = UINT32_MAX},
        {.op = OP_MARK_STACK, .a = UINT32_MAX}, {.op = OP_JUMP, .b = 1},
        {.op = OP_DECONSTRUCT}, {.op = OP_PATTERN_KEY, .b = UINT16_MAX},
        {.op = OP_END_TRY, .flags = 1}
    };
    const Insn push = {.op = OP_NIL};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i)
        reject(L, invalid[i], push, RN_RUNTIME);

    /* Each iteration pushes a value. Stack exhaustion must precede timeout. */
    const Insn jump = {.op = OP_JUMP, .a = 0};
    uint64_t before = rn_stats(L).instructions;
    reject(L, push, jump, RN_LIMIT);
    CHECK(rn_stats(L).instructions - before < config.instruction_limit);

    /* A jump without a stack effect must instead run out of instructions. */
    before = rn_stats(L).instructions;
    reject(L, jump, push, RN_LIMIT);
    CHECK(rn_stats(L).instructions - before >= config.instruction_limit);

    /* A rescue handler cannot swallow a resource limit. */
    reject(L, (Insn){.op = OP_TRY, .a = 2}, (Insn){.op = OP_JUMP, .a = 1}, RN_LIMIT);
    CHECK(rn_eval(L, "6 * 7") == RN_OK && rn_tointeger(L, -1) == 42);
    /* Interpreter fusion must charge each instruction at quota boundaries. */
    CHECK(rn_loadstring(L, "a = 40; a + 2") == RN_OK);
    size_t count = L->stack[L->top - 1].as.fn->count;
    for (size_t budget = 1; budget <= count; ++budget) {
        L->config.instruction_limit = budget;
        CHECK(rn_pushvalue(L, -1));
        before = rn_stats(L).instructions;
        rn_Status status = rn_pcall(L, 0);
        CHECK(rn_stats(L).instructions - before == budget);
        CHECK(status == (budget == count ? RN_OK : RN_LIMIT));
        rn_clearerror(L);
    }
    CHECK(rn_tointeger(L, -1) == 42);
    rn_close(L);
    return EXIT_SUCCESS;
}
