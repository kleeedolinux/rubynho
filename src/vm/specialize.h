#ifndef RN_VM_SPECIALIZE_H
#define RN_VM_SPECIALIZE_H
#include "vm.h"
#include "../numeric/small.h"

/* Both helpers are called inside the dispatch loop. Inlining the fixed
 * group width lets the compiler unroll the interrupt polls. */
#if defined(__GNUC__) || defined(__clang__)
#define RN_VM_INLINE static inline __attribute__((always_inline))
#else
#define RN_VM_INLINE static inline
#endif

/* pc points just past a checked GET_LOCAL. The caller has checked the two
 * load slots and the cost of loading the right operand and combining it.
 * The bytecode remains the source of locations, indices and jump targets. */
RN_VM_INLINE bool integer_pair(const Function *fn, const Value *locals,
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
    /* num_small leaves the original left value intact if promotion,
     * Ruby floor division, or a general operation is needed. */
    return rhs->type == RN_INTEGER &&
           num_small((Op)right[1].op, value->as.i, rhs->as.i, value);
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
        if (i == 2 && target) {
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
