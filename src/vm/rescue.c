#include "vm.h"

/* pc is the instruction following OP_TRY. A protected region can nest,
 * but its rescue target cannot escape the enclosing region. */
bool rn_vm_try(rn_State *L, VMHandlers *handlers, size_t pc, uint32_t target)
{
    if (target <= pc || target >= L->frame->fn->count ||
        (handlers->count && target >= handlers->entries[handlers->count - 1].target))
        return rn_vm_bad(L);
    if (handlers->count == VM_MAX_RESCUE)
        return rn_fail(L, RN_LIMIT, "too many nested rescue handlers");
    size_t i = handlers->count++;
    handlers->entries[i].top = L->top;
    handlers->entries[i].from = pc;
    handlers->entries[i].target = target;
    return true;
}

bool rn_vm_end_try(rn_State *L, VMHandlers *handlers)
{
    if (!handlers->count)
        return rn_vm_bad(L);
    --handlers->count;
    return true;
}

/* A break or next can skip OP_END_TRY entirely. Discard only the
 * handlers outside the new execution position. */
void rn_vm_unwind_jump(VMHandlers *handlers, size_t target)
{
    while (handlers->count) {
        size_t i = handlers->count - 1;
        if (target >= handlers->entries[i].from &&
            target < handlers->entries[i].target)
            return;
        handlers->count = i;
    }
}

static const char *exception_name(rn_Status status)
{
    switch (status) {
    case RN_RUNTIME: return "RuntimeError";
    case RN_ARGUMENT: return "ArgumentError";
    case RN_ZERO_DIVISION: return "ZeroDivisionError";
    case RN_TYPE: return "TypeError";
    case RN_RANGE: return "RangeError";
    case RN_NAME: return "NameError";
    case RN_KEY: return "KeyError";
    case RN_INDEX: return "IndexError";
    default: return NULL;
    }
}

/* Reuse a guest-raised exception, including its class and custom fields.
 * For C errors allocate an exception only when Ruby actually catches it. */
static bool push_exception(rn_State *L, const char *name)
{
    if (L->pending_exception.type == RN_OBJECT) {
        Value exception = L->pending_exception;
        rn_clearerror(L);
        return rn_push(L, exception);
    }

    /* Keep the diagnostic alive just until rn_str copies the message.
     * A failed allocation must install its own fatal diagnostic. */
    const char *message = L->error + L->message_offset;
    L->status = RN_OK;
    Value value = rn_str(L, message, strlen(message));
    if (value.type != RN_STRING) return false;
    rn_clearerror(L);

    String *key = rn_string(L, name, strlen(name));
    if (!key) return false;
    Value klass = rn_table_get(L->constants, key);
    if (klass.type != RN_CLASS)
        return rn_fail(L, RN_NAME, "missing exception class %s", name);
    /* Constants are replaceable. Never allocate a plain Instance with an
     * unrelated class whose primitives may require a larger representation. */
    Class *ancestor = klass.as.klass;
    while (ancestor && ancestor != L->exception_class) {
        if (!rn_charge(L, 1)) return false;
        ancestor = ancestor->super;
    }
    if (!ancestor) return rn_fail(L, RN_TYPE, "%s is not an exception class", name);
    Instance *obj = rn_alloc_obj(L, RN_OBJECT, sizeof *obj);
    if (!obj) return false;
    obj->klass = klass.as.klass;
    Value exception = rn_obj(RN_OBJECT, obj);
    String *ivar = rn_string(L, "@message", 8);
    return ivar && rn_set_ivar(L, exception, ivar, value) && rn_push(L, exception);
}

bool rn_vm_rescue(rn_State *L, VMHandlers *handlers, size_t *pc)
{
    if (!handlers->count) return false;

    /* Never allow Ruby to swallow exhausted budgets or memory failures.
     * A nonlocal return or break runs ensure but skips rescue clauses. */
    const char *name = exception_name(L->status);
    if (!name) return false;
    bool unwind = L->unwind_target.type != RN_NIL;
    while (unwind && handlers->count) {
        size_t from = handlers->entries[handlers->count - 1].from;
        if (L->frame->fn->code[from - 1].flags & 1) break;
        --handlers->count;
    }
    if (!handlers->count) return false;

    size_t i = handlers->count - 1;
    size_t top = handlers->entries[i].top;
    if (top < L->frame->base || top > L->top || top >= RN_STACK_MAX)
        return false;
    handlers->count = i;
    L->top = top;

    if (unwind) {
        /* Root the suspended transfer under a nil exception marker. An
         * ensure body may call Ruby, collect, or supersede the transfer. */
        Value target = L->unwind_target, value = L->unwind_value;
        rn_clearerror(L);
        if (!rn_push(L, target) || !rn_push(L, value) || !rn_push(L, rn_nil()))
            return false;
    } else if (!push_exception(L, name)) return false;
    *pc = handlers->entries[i].target;
    return true;
}

bool rn_vm_resume_unwind(rn_State *L)
{
    size_t n = L->top - L->frame->base;
    if (!n) return rn_vm_bad(L);
    if (L->stack[L->top - 1].type != RN_NIL) return true;
    if (n < 3) return rn_vm_bad(L);
    Value target = L->stack[L->top - 3];
    if (target.type != RN_ENV && target.type != RN_PROC && target.type != RN_FUNCTION)
        return rn_vm_bad(L);
    L->unwind_target = target;
    L->unwind_value = L->stack[L->top - 2];
    L->top -= 3;
    return rn_fail(L, RN_RUNTIME, target.type == RN_ENV ?
                   "unexpected return" : "break from proc-closure");
}
