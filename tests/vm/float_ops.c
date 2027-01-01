#include "internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "float VM check at line %d: %s\n", __LINE__, #condition); \
    exit(EXIT_FAILURE); \
} } while (0)

static bool same(Value a, Value b)
{
    if (a.type != b.type) return false;
    switch (a.type) {
    case RN_NIL: return true;
    case RN_BOOL: return a.as.boolean == b.as.boolean;
    case RN_INTEGER: return a.as.i == b.as.i;
    case RN_FLOAT:
        if (isnan(a.as.f)) return isnan(b.as.f);
        return a.as.f == b.as.f && !!signbit(a.as.f) == !!signbit(b.as.f);
    default: return false;
    }
}

/* Compare both the local-pair path and the generic stack opcode with
 * rn_binary. All probes share a compiled function and exercise type changes. */
static void arithmetic(rn_State *L)
{
    const int64_t edge = INT64_C(1) << 53;
    const Value operands[] = {
        rn_float(-0.0), rn_float(0.0), rn_float(1.5), rn_float(-2.5),
        rn_float(0x1p53), rn_float(-0x1p53), rn_float(0x1p63),
        rn_float(NAN), rn_float(INFINITY), rn_float(-INFINITY),
        rn_int(0), rn_int(-2), rn_int(edge), rn_int(edge + 1), rn_int(-edge - 1),
        rn_int(INT64_MAX), rn_int(INT64_MIN)
    };
    const Op ops[] = { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_EQ, OP_NE, OP_LT,
                       OP_GT, OP_LE, OP_GE, OP_CASE_EQ, OP_CMP };
    const size_t count = sizeof operands / sizeof *operands;
    CHECK(rn_loadstring(L, "x=1.5; x+2.5") == RN_OK);
    Function *f = L->stack[0].as.fn;
    CHECK(f->count == 7 && f->const_count == 2 && f->code[3].op == OP_GET_LOCAL &&
          f->code[4].op == OP_CONST && f->code[5].op == OP_ADD);
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < count; ++j) {
            Value a = operands[i], b = operands[j];
            if (a.type != RN_FLOAT && b.type != RN_FLOAT) continue;
            f->constants[f->code[0].a] = a;
            f->constants[f->code[4].a] = b;
            for (size_t k = 0; k < sizeof ops / sizeof *ops; ++k) {
                Value expected;
                CHECK(rn_binary(L, ops[k], a, b, &expected));
                f->code[5].op = (uint8_t)ops[k];
                for (int stack = 0; stack < 2; ++stack) {
                    f->code[3] = stack ? f->code[0] : (Insn){.op=OP_GET_LOCAL};
                    rn_Stats before = rn_stats(L);
                    CHECK(rn_pushvalue(L, 1) && rn_pcall(L, 0) == RN_OK);
                    CHECK(rn_gettop(L) == 2 && same(L->stack[1], expected));
                    CHECK(rn_stats(L).instructions - before.instructions == 7);
                    CHECK(rn_pop(L, 1));
                }
            }
        }
    }
    CHECK(rn_pop(L, 1));
}

static void budgets(rn_State *L)
{
    const char source[] = "x=1.5; x+=2; x>3.0";
    CHECK(rn_loadbuffer(L, source, sizeof source - 1, "float") == RN_OK);
    Function *f = L->stack[0].as.fn;
    CHECK(f->count == 12);
    for (size_t i = 0; i < f->count; ++i) f->code[i].line = (uint32_t)i + 1;
    for (size_t n = 1; n <= f->count; ++n) {
        L->config.instruction_limit = n;
        rn_Stats before = rn_stats(L);
        CHECK(rn_pushvalue(L, 1));
        rn_Status status = rn_pcall(L, 0);
        CHECK(rn_stats(L).instructions - before.instructions == n);
        if (n < f->count) {
            char line[32];
            snprintf(line, sizeof line, "float:%zu:", n + 1);
            CHECK(status == RN_LIMIT && !strncmp(rn_lasterror(L), line, strlen(line)));
            rn_clearerror(L);
        } else {
            CHECK(status == RN_OK && same(L->stack[1], rn_bool(true)));
            CHECK(rn_stats(L).specialized_ops - before.specialized_ops == 6);
            CHECK(rn_pop(L, 1));
        }
    }
    L->config.instruction_limit = 100000;
    CHECK(rn_settop(L, RN_STACK_MAX - 3) && rn_pushvalue(L, 1));
    CHECK(rn_pcall(L, 0) == RN_LIMIT && strstr(rn_lasterror(L), "float:5:"));
    rn_clearerror(L);
    CHECK(rn_settop(L, 0));
}

int main(void)
{
    rn_State *L = rn_open();
    CHECK(L);
    rn_setjit(L, false);
    arithmetic(L);
    budgets(L);
    CHECK(rn_eval(L, "def pass(x) = x; x=1.5; y=2; if x<y; pass(x+y); end") == RN_OK);
    CHECK(same(L->stack[0], rn_float(3.5)) && rn_pop(L, 1));
    CHECK(rn_eval(L, "x=1.5; x%0") == RN_ZERO_DIVISION);
    CHECK(rn_eval(L, "x=1.5; x+'3'") == RN_TYPE);
    CHECK(rn_eval(L, "x=1.5; x + (2**64)") == RN_OK && same(L->stack[0], rn_float(0x1p64)));
    CHECK(!rn_stats(L).jit_entries);
    rn_close(L);
    return EXIT_SUCCESS;
}
