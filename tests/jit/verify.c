#include "jit/trace.h"
#include <stdio.h>
#include <stdlib.h>

static void reject(const JTrace *trace, const char *change)
{
    uint8_t code[J_CODE];
    if (j_valid(trace) || j_arm64(trace, code) || j_x64(trace, code)) {
        fprintf(stderr, "JIT accepted malformed trace: %s\n", change);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    const JTrace good = {
        .nlocals = 2, .local = {0, 1}, .nconstants = 1, .nops = 3,
        .ops = {
            {OP_LT, 0, 0, 1},
            {OP_ADD, J_TEMP, 0, J_LOCALS},
            {OP_SET_LOCAL, J_TEMP + 1, J_TEMP, 0}
        },
        .output = {J_TEMP + 1}
    };
    if (!j_valid(&good)) return EXIT_FAILURE;
    reject(NULL, "null");

    /* Mutate one field at a time so each case exercises its own check. */
#define REJECT(change) do { JTrace t = good; t.change; reject(&t, #change); } while (0)
    REJECT(array = 1); /* receiver cannot be reassigned */
    REJECT(array = 2); /* receiver cannot flow into arithmetic */
    REJECT(array = UINT8_MAX);
    REJECT(objects = 1); /* receiver cannot be reassigned */
    REJECT(objects = 2); /* receiver is never an integer operand */
    REJECT(objects = 4); /* No object outside the local map. */
    REJECT(objects = UINT8_MAX);
    REJECT(ops[1].op = J_STORE);
    REJECT(ops[1].op = J_LOAD);
    REJECT(branch = 1);
    REJECT(branch = 2);
    REJECT(branch = UINT8_MAX);
    REJECT(ops[1].op = OP_MOD); /* zero divisor */
    REJECT(ops[1] = ((JOp){OP_MOD, J_TEMP, 0, 1})); /* variable divisor */
    REJECT(nlocals = 0);
    REJECT(nlocals = J_LOCALS + 1);
    REJECT(nconstants = J_CONST + 1);
    REJECT(nops = J_MAX_OPS + 1);
    REJECT(local[1] = 0);
    REJECT(ops[0] = ((JOp){OP_ADD, J_TEMP + 2, 0, 1}));
    REJECT(ops[1].op = OP_GE);
    REJECT(ops[1].op = OP_SEND);
    REJECT(ops[0].lhs = J_TEMP);
    REJECT(ops[0].rhs = J_SLOTS);
    REJECT(ops[1].lhs = UINT8_MAX);
    REJECT(ops[1].rhs = J_LOCALS + 1);
    REJECT(ops[1].dst = J_LOCALS);
    REJECT(ops[1].dst = J_SLOTS);
    REJECT(ops[2].dst = J_TEMP);
    REJECT(output[0] = 1);
    REJECT(output[0] = J_TEMP + 2);
    REJECT(output[0] = UINT8_MAX);
#undef REJECT
    return EXIT_SUCCESS;
}
