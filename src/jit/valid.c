#include "trace.h"

/* Only inputs and earlier results may be read. Commit from temporaries
 * exclusively, so each output is independent of commit order. */
bool j_valid(const JTrace *t)
{
    if (!t || !t->nlocals || t->nlocals > J_LOCALS ||
        t->nconstants > J_CONST || t->nops > J_MAX_OPS) return false;

    bool defined[J_SLOTS] = {false};
    for (size_t i = 0; i < t->nlocals; ++i) {
        for (size_t j = 0; j < i; ++j)
            if (t->local[i] == t->local[j]) return false;
        defined[i] = true;
    }
    for (size_t i = 0; i < t->nconstants; ++i)
        defined[J_LOCALS + i] = true;

    bool guarded = false, branched = false;
    for (size_t i = 0; i < t->nops; ++i) {
        const JOp *op = &t->ops[i];
        if (op->lhs >= J_SLOTS || !defined[op->lhs]) return false;
        if (op->op != OP_SET_LOCAL &&
            (op->rhs >= J_SLOTS || !defined[op->rhs])) return false;
        switch (op->op) {
        case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE:
            if (t->branch == i + 1) {
                if (!guarded) return false;
                branched = true;
            } else {
                if (guarded) return false;
                guarded = true;
            }
            break;
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_SET_LOCAL:
        case OP_AND: case OP_OR: case OP_XOR: case OP_MOD:
            if (op->op == OP_MOD && (op->rhs < J_LOCALS || op->rhs >= J_TEMP ||
                t->constants[op->rhs - J_LOCALS] <= 0)) return false;
            if (op->dst < J_TEMP || op->dst >= J_SLOTS || defined[op->dst])
                return false;
            defined[op->dst] = true;
            break;
        default:
            return false;
        }
    }
    for (size_t i = 0; i < t->nlocals; ++i) {
        unsigned out = t->output[i];
        if (out && (out < J_TEMP || out >= J_SLOTS || !defined[out]))
            return false;
    }
    return guarded && (!t->branch || branched);
}
