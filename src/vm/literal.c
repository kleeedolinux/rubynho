#include "vm.h"

/* Keep all input values rooted and leave the stack unchanged on failure.
 * Building a literal cannot run Ruby or trigger a GC safe point. */
bool rn_vm_literal(rn_State *L, Frame *f, Insn insn)
{
    if (f->base > L->top || L->top > RN_STACK_MAX) return rn_vm_bad(L);
    const size_t available = L->top - f->base;
    size_t count = insn.a;
    if (insn.op == OP_HASH) {
        if (count > available / 2) return rn_vm_bad(L);
        count *= 2;
    } else if (insn.op == OP_RANGE) {
        if (insn.a > 1) return rn_vm_bad(L);
        count = 2;
    } else if (insn.op != OP_ARRAY) {
        return rn_vm_bad(L);
    }
    if (count > available) return rn_vm_bad(L);
    const size_t first = L->top - count;
    const Value *items = &L->stack[first];
    Value result;
    if (insn.op == OP_ARRAY) {
        Array *array = rn_array(L, count);
        if (!array)
            return false;
        if (count)
            memcpy(array->items, items, count * sizeof(Value));
        array->len = count;
        result = rn_obj(RN_ARRAY, array);
    } else if (insn.op == OP_HASH) {
        Hash *hash = rn_hash(L);
        if (!hash)
            return false;
        for (size_t i = 0; i < count; i += 2) {
            if (!rn_hash_set(L, hash, items[i], items[i + 1]))
                return false;
        }
        result = rn_obj(RN_HASH, hash);
    } else {
        Range *range = rn_alloc_obj(L, RN_RANGE_VALUE, sizeof(*range));
        if (!range)
            return false;
        range->start = items[0];
        range->end = items[1];
        range->exclusive = insn.a != 0;
        result = rn_obj(RN_RANGE_VALUE, range);
    }
    L->top = first;
    return rn_push(L, result);
}
