#ifndef RN_VM_SPECIALIZE_H
#define RN_VM_SPECIALIZE_H
#include "vm.h"
#include "../numeric/small.h"

/* Helpers are called inside the dispatch loop. Inlining the fixed
 * group width lets the compiler unroll the interrupt polls. */
#if !defined(__OPTIMIZE_SIZE__) && (defined(__GNUC__) || defined(__clang__))
#define RN_VM_INLINE static inline __attribute__((always_inline))
#else
#define RN_VM_INLINE static inline
#endif

/* The caller has excluded Integer/Integer. Validate both tags before
 * reading either payload. Ordinary arithmetic converts integers to double,
 * but comparisons must not round an integer beyond the exact range. */
static bool vm_float_binary(Op op, Value a, Value b, Value *out)
{
    if ((a.type != RN_FLOAT && a.type != RN_INTEGER) ||
        (b.type != RN_FLOAT && b.type != RN_INTEGER)) return false;
    if (op >= OP_EQ) {
        const int64_t exact = INT64_C(1) << 53;
        if ((a.type == RN_INTEGER && (a.as.i < -exact || a.as.i > exact)) ||
            (b.type == RN_INTEGER && (b.as.i < -exact || b.as.i > exact))) return false;
    }
    double x = a.type == RN_INTEGER ? (double)a.as.i : a.as.f;
    double y = b.type == RN_INTEGER ? (double)b.as.i : b.as.f;
    switch (op) {
    case OP_ADD: *out = rn_float(x + y); break;
    case OP_SUB: *out = rn_float(x - y); break;
    case OP_MUL: *out = rn_float(x * y); break;
    case OP_DIV:
        /* Leave both signs of zero to the ordinary IEEE result logic. */
        if (y == 0) return false;
        *out = rn_float(x / y);
        break;
    case OP_EQ: case OP_CASE_EQ: *out = rn_bool(x == y); break;
    case OP_NE: *out = rn_bool(x != y); break;
    case OP_LT: *out = rn_bool(x < y); break;
    case OP_GT: *out = rn_bool(x > y); break;
    case OP_LE: *out = rn_bool(x <= y); break;
    case OP_GE: *out = rn_bool(x >= y); break;
    case OP_CMP:
        *out = x < y ? rn_int(-1) : x > y ? rn_int(1) : x == y ? rn_int(0) : rn_nil();
        break;
    default: return false;
    }
    return true;
}

static inline bool vm_numeric_binary(Op op, Value a, Value b, Value *out)
{
    if (a.type == RN_INTEGER && b.type == RN_INTEGER)
        return num_small(op, a.as.i, b.as.i, out);
    return vm_float_binary(op, a, b, out);
}

/* pc points just past a checked GET_LOCAL. The caller has checked the two
 * load slots and the cost of loading the right operand and combining it.
 * The bytecode remains the source of locations, indices and jump targets. */
RN_VM_INLINE bool numeric_pair(const Function *fn, const Value *locals,
                                size_t pc, Value *value)
{
    const Insn *right = fn->code + pc;
    if (right->flags || right->b || right[1].flags || right[1].b) return false;
    const Value *rhs;
    if (right->op == OP_CONST && right->a < fn->const_count)
        rhs = &fn->constants[right->a];
    else if (right->op == OP_GET_LOCAL && right->a < fn->locals)
        rhs = &locals[right->a];
    else return false;
    /* On a miss both operands remain intact for general dispatch. */
    return vm_numeric_binary((Op)right[1].op, *value, *rhs, value);
}

/* No calls or allocations occur in these sequences. Reserve the peak
 * stack space and full quota up front, poll on every original instruction
 * and publish an assignment at SET_LOCAL, before polling its POP. */
RN_VM_INLINE bool special_group(rn_State *L, Frame *f, const Insn *ops,
                                 unsigned count, Value *target, Value result)
{
    for (unsigned i = 0; i < count; ++i) {
        if (atomic_load_explicit(&L->interrupted, memory_order_relaxed)) {
            L->remaining -= i;
            L->stats.instructions += i;
            L->stats.specialized_ops += i;
            f->line = ops[i].line;
            return rn_fail(L, RN_LIMIT, "execution interrupted");
        }
        if (target && i == count - 2) {
            rn_gc_preserve(L, *target);
            *target = result;
        }
    }
    f->line = ops[count - 1].line;
    L->remaining -= count;
    L->stats.instructions += count;
    L->stats.specialized_ops += count;
    return true;
}
#undef RN_VM_INLINE
#endif
