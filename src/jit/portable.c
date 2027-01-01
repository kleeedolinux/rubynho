#include "trace.h"
#include "internal.h"
#include <string.h>

#if !defined(RN_JIT_C11) && (defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 5))
#define add_overflow __builtin_add_overflow
#define sub_overflow __builtin_sub_overflow
#define mul_overflow __builtin_mul_overflow
#else
static bool add_overflow(int64_t a, int64_t b, int64_t *out)
{
    if (b > 0 ? a > INT64_MAX - b : a < INT64_MIN - b) return true;
    *out = a + b;
    return false;
}

static bool sub_overflow(int64_t a, int64_t b, int64_t *out)
{
    if (b > 0 ? a < INT64_MIN + b : a > INT64_MAX + b) return true;
    *out = a - b;
    return false;
}

static bool mul_overflow(int64_t a, int64_t b, int64_t *out)
{
    /* Divide INT64_MIN only by positive operands. */
    if (a > 0 && (b > INT64_MAX / a || b < INT64_MIN / a)) return true;
    if (a < 0 && (b > 0 ? a < INT64_MIN / b : b < INT64_MAX / a)) return true;
    *out = a * b;
    return false;
}
#endif

/* Fuse a counted loop and optional additive reduction. Only the counter
 * and accumulator may change, so we can hoist the bound and stride. */
static bool counted(const JTrace *t, int64_t *slots, size_t limit, size_t *done)
{
    if (t->nops != 2 && t->nops != 3) return false;
    const JOp guard = t->ops[0], step = t->ops[t->nops - 1];
    const unsigned index = guard.lhs;
    if (guard.op != OP_LT || index >= t->nlocals ||
        step.op != OP_ADD || step.lhs != index || step.rhs >= J_TEMP ||
        t->output[index] != step.dst) return false;

    const bool reduce = t->nops == 3;
    const JOp add = t->ops[1];
    const unsigned acc = add.lhs;
    if (reduce && (add.op != OP_ADD || acc >= t->nlocals || acc == index ||
                   add.rhs != index || t->output[acc] != add.dst)) return false;
    for (unsigned i = 0; i < t->nlocals; ++i) {
        if (!t->output[i]) continue;
        if (i == guard.rhs || i == step.rhs) return false;
        if (i != index && !(reduce && i == acc)) return false;
    }

    const int64_t bound = slots[guard.rhs], stride = slots[step.rhs];
    int64_t value = slots[index], sum = reduce ? slots[acc] : 0;
    size_t n = 0;
    for (; n < limit && value < bound; ++n) {
        int64_t next, total;
        if (add_overflow(value, stride, &next)) break;
        if (reduce) {
            if (add_overflow(sum, value, &total)) break;
            sum = total;
        }
        value = next;
    }
    slots[index] = value;
    if (reduce) slots[acc] = sum;
    *done = n;
    return true;
}

/* Both paths execute the same prefix. On a false internal guard switch
 * suffixes without recomputing the condition or committing pending writes. */
static size_t j_execute(const JTrace *first, const JTrace *other, int64_t *slots,
                        size_t limit, size_t *spent, rn_State *L, Array *array)
{
    for (size_t done = 0; done < limit; ++done) {
        const JTrace *t = first;
        Value *write = NULL;
        int64_t pending = 0;
        for (unsigned i = 0; i < t->nops; ++i) {
            const JOp op = t->ops[i];
            const int64_t a = slots[op.lhs];
            const int64_t b = op.op == OP_SET_LOCAL ? 0 : slots[op.rhs];
            bool pass = true;
            switch (op.op) {
            case OP_EQ: pass = a == b; break;
            case OP_NE: pass = a != b; break;
            case OP_LT: pass = a < b; break;
            case OP_LE: pass = a <= b; break;
            case OP_GT: pass = a > b; break;
            case OP_GE: pass = a >= b; break;
            case OP_AND: slots[op.dst] = a & b; break;
            case OP_OR: slots[op.dst] = a | b; break;
            case OP_XOR: slots[op.dst] = a ^ b; break;
            case OP_SET_LOCAL: slots[op.dst] = a; break;
            case OP_ADD: if (add_overflow(a, b, &slots[op.dst])) return done; break;
            case OP_SUB: if (sub_overflow(a, b, &slots[op.dst])) return done; break;
            case OP_MUL: if (mul_overflow(a, b, &slots[op.dst])) return done; break;
            case J_LOAD: case J_STORE: {
                if (!array) return done;
                int64_t index = a < 0 ? a + (int64_t)array->len : a;
                if (index < 0 || (uint64_t)index >= array->len) return done;
                Value *item = &array->items[(size_t)index];
                if (item->type != RN_INTEGER) return done;
                if (op.op == J_STORE) {
                    write = item;
                    pending = b;
                } else {
                    slots[op.dst] = item == write ? pending : item->as.i;
                }
                break;
            }
            case OP_MOD:
                if (b <= 0) return done;
                slots[op.dst] = a % b;
                if (slots[op.dst] < 0) slots[op.dst] += b;
                break;
            default: return done;
            }
            if (!pass) {
                if (!other || t->branch != i + 1) return done;
                t = other;
            }
        }
        /* Charge each array lap before publishing its write. An interrupt
         * or a failed guard cannot expose a partially executed iteration. */
        if (array && !rn_charge(L, t->cost)) return done;
        if (write) *write = rn_int(pending);
        for (unsigned i = 0; i < t->nlocals; ++i)
            if (t->output[i]) slots[i] = slots[t->output[i]];
        if (spent) *spent += t->cost;
    }
    return limit;
}

size_t j_paths(const JTrace *t, const JTrace *other, int64_t *slots,
               size_t limit, size_t *spent)
{
    if (!slots || !spent || !j_valid(t) || !j_valid(other) ||
        !t->branch || t->branch != other->branch ||
        !t->cost || !other->cost || limit > SIZE_MAX / UINT8_MAX ||
        t->nlocals != other->nlocals || t->nconstants != other->nconstants ||
        memcmp(t->local, other->local, t->nlocals * sizeof *t->local) ||
        memcmp(t->constants, other->constants, t->nconstants * sizeof *t->constants) ||
        memcmp(t->ops, other->ops, t->branch * sizeof(JOp))) return 0;
    *spent = 0;
    return j_execute(t, other, slots, limit, spent, NULL, NULL);
}

size_t j_portable(const JTrace *t, int64_t *slots, size_t limit)
{
    if (!slots || !limit || !j_valid(t) || t->branch || t->array) return 0;
    size_t fused;
    if (counted(t, slots, limit, &fused)) return fused;
    return j_execute(t, NULL, slots, limit, NULL, NULL, NULL);
}

size_t j_array(const JTrace *t, int64_t *slots, size_t limit,
               rn_State *L, Array *array)
{
    if (!slots || !L || !array || !array->items || array->len > array->cap ||
        array->cap > SIZE_MAX / sizeof(Value) || !j_valid(t) || !t->array || !t->cost) return 0;
    return j_execute(t, NULL, slots, limit, NULL, L, array);
}
