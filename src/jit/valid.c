#include "trace.h"

/* Only inputs and earlier results may be read. Commit from temporaries
 * exclusively, so each output is independent of commit order. */
bool j_valid(const JTrace *t)
{
    if (!t || !t->nlocals || t->nlocals > J_LOCALS ||
        t->nconstants > J_CONST || t->nops > J_MAX_OPS) return false;

    if (t->array && (t->branch || t->array > t->nlocals ||
                     t->output[t->array - 1])) return false;
    if (t->literal && (!t->array || t->literal >= t->cost)) return false;
    if (t->objects && (t->branch || t->array || t->objects >> t->nlocals))
        return false;

    bool defined[J_SLOTS] = {false};
    for (size_t i = 0; i < t->nlocals; ++i) {
        for (size_t j = 0; j < i; ++j)
            if (t->local[i] == t->local[j]) return false;
        bool object = (t->objects & (1u << i)) != 0;
        if (object && t->output[i]) return false;
        defined[i] = t->array != i + 1 && !object;
    }
    for (size_t i = 0; i < t->nconstants; ++i)
        defined[J_LOCALS + i] = true;

    bool guarded = false, branched = false, loaded = false, stored = false;
    unsigned items = 0;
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
        case J_ITEM:
            if (!t->literal || !guarded || loaded || stored || items == J_ITEMS ||
                op->dst || op->lhs != op->rhs) return false;
            ++items;
            break;
        case J_STORE:
            if (!t->array || stored || op->dst) return false;
            stored = true;
            break;
        case J_LOAD:
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_SET_LOCAL:
        case OP_AND: case OP_OR: case OP_XOR: case OP_MOD:
            if (op->op == J_LOAD) {
                if (!t->array || op->rhs != op->lhs) return false;
                loaded = true;
            }
            /* Reject a known zero. Dynamic divisors are checked at use. */
            if (op->op == OP_MOD && op->rhs >= J_LOCALS && op->rhs < J_TEMP &&
                !t->constants[op->rhs - J_LOCALS]) return false;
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
    if (t->array && !loaded && !stored) return false;
    if (t->literal && !items) return false;
    return guarded && (!t->branch || branched);
}
