#include "internal.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { \
    if (!(test)) { \
        fprintf(stderr, "specialization check failed at %d: %s\n", __LINE__, #test); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

/* Give each bytecode its own line, including the final POP and branch. */
static Function *program(rn_State *L)
{
    Insn code[] = {
        {.op=OP_CONST}, {.op=OP_SET_LOCAL}, {.op=OP_POP},
        {.op=OP_GET_LOCAL}, {.op=OP_CONST, .a=1}, {.op=OP_ADD},
        {.op=OP_SET_LOCAL}, {.op=OP_POP},
        {.op=OP_GET_LOCAL}, {.op=OP_CONST}, {.op=OP_GT},
        {.op=OP_JUMP_FALSE, .a=14}, {.op=OP_GET_LOCAL}, {.op=OP_RETURN},
        {.op=OP_NIL}, {.op=OP_RETURN}
    };
    Function *fn = rn_alloc_obj(L, RN_FUNCTION, sizeof *fn);
    CHECK(fn && rn_push(L, rn_obj(RN_FUNCTION, fn)));
    fn->locals = 1;
    fn->source = rn_string(L, "ops", 3);
    fn->code = rn_resize(L, NULL, 0, sizeof code);
    fn->constants = rn_resize(L, NULL, 0, 2 * sizeof(Value));
    CHECK(fn->source && fn->code && fn->constants);
    fn->capacity = fn->count = sizeof code / sizeof *code;
    fn->const_capacity = fn->const_count = 2;
    fn->constants[0] = rn_int(0);
    fn->constants[1] = rn_int(1);
    for (size_t i = 0; i < fn->count; ++i) code[i].line = 101 + (uint32_t)i;
    memcpy(fn->code, code, sizeof code);
    return fn;
}

static void boundaries(rn_State *L)
{
    Function *fn = program(L);
    Insn snapshot[16];
    CHECK(fn->count == sizeof snapshot / sizeof *snapshot);
    memcpy(snapshot, fn->code, sizeof snapshot);
    for (unsigned budget = 1; budget <= 14; ++budget) {
        L->config.instruction_limit = budget;
        CHECK(rn_pushvalue(L, 1));
        rn_Stats before = rn_stats(L);
        rn_Status status = rn_pcall(L, 0);
        rn_Stats after = rn_stats(L);
        CHECK(after.instructions - before.instructions == budget);
        CHECK(!memcmp(snapshot, fn->code, sizeof snapshot));
        if (budget == 14) {
            CHECK(status == RN_OK && rn_tointeger(L, -1) == 1);
            CHECK(after.specialized_ops - before.specialized_ops == 7);
            CHECK(rn_pop(L, 1));
        } else {
            char prefix[24];
            snprintf(prefix, sizeof prefix, "ops:%u:", 101 + budget);
            CHECK(status == RN_LIMIT && !strncmp(rn_lasterror(L), prefix, strlen(prefix)));
            rn_clearerror(L);
        }
    }
    L->config.instruction_limit = 10000;

    /* Short by one operand slot, so the second load must still overflow. */
    CHECK(rn_settop(L, RN_STACK_MAX - 3) && rn_pushvalue(L, 1));
    CHECK(rn_pcall(L, 0) == RN_LIMIT && strstr(rn_lasterror(L), "ops:105:"));
    rn_clearerror(L);
    CHECK(rn_settop(L, 1));

    /* A flagged rescue comparison and invalid lexical/branch targets
     * must reach the ordinary checks even when both operands are small. */
    fn->code[5] = (Insn){.op=OP_CASE_EQ, .flags=1, .line=106};
    CHECK(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_TYPE);
    rn_clearerror(L);
    fn->code[5] = snapshot[5];
    fn->code[6].b = 1;
    CHECK(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_RUNTIME);
    rn_clearerror(L);
    fn->code[6].b = 0;
    fn->code[11].a = UINT32_MAX;
    CHECK(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_RUNTIME);
    rn_clearerror(L);
    CHECK(rn_pop(L, 1));
}

int main(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    rn_setjit(L, false);
    boundaries(L);
    const struct { const char *code; int64_t value; } cases[] = {
        {"x=7; y=3; z=x*y; z+=x; z", 28},
        {"x=4; y=(x+=3); y+x", 14},
        {"x=0; unless x==1; x+=1; end; x", 1},
        {"x=0; begin; if x>1; 1; else; 5/0; end; rescue; 42; end", 42},
        {"x=9223372036854775807; x+=1; x-=9223372036854775807; x", 1},
        {"x=-19; x/=4; x", -5},
        {"x=1; 3.times { x+=2 }; x", 7}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        CHECK(rn_eval(L, cases[i].code) == RN_OK);
        CHECK(rn_isinteger(L, -1) && rn_tointeger(L, -1) == cases[i].value);
        CHECK(rn_pop(L, 1));
    }
    CHECK(!rn_stats(L).jit_entries);
    rn_close(L);
    return EXIT_SUCCESS;
}
