#include "vm.h"

/* A closure shares local slots with its defining frame. Its implicit block
 * is lexical too, so yield inside a nested iterator still reaches the
 * defining method's caller. */
bool rn_vm_closure(rn_State *L, Frame *f, Function *fn, Value *out)
{
    if (!fn || !f->fn->captures || !f->env) return rn_vm_bad(L);
    Proc *p = rn_alloc_obj(L, RN_PROC, sizeof(*p));
    if (!p) return false;
    p->fn = fn;
    p->env = f->env;
    p->owner = f->owner;
    p->self = f->self;
    p->block = f->block;
    *out = rn_obj(RN_PROC, p);
    return true;
}

bool rn_call_proc(rn_State *L, Value proc, int argc, const Value *argv, Value *out)
{
    if (proc.type == RN_NIL)
        return rn_fail(L, RN_RUNTIME, "no block given (yield)");
    if (proc.type != RN_PROC || !proc.as.proc)
        return rn_fail(L, RN_TYPE, "expected a Proc");

    Proc *p = proc.as.proc;
    if (rn_execute(L, p->fn, p->self, p->owner, p->env, argc, argv, p->block, out))
        return true;

    /* Bind break to this invocation's specific closure. Two closures can
     * share code while belonging to distinct, nested iterator calls. */
    if (L->unwind_target.type == RN_FUNCTION && L->unwind_target.as.fn == p->fn) {
        if (p->active) L->unwind_target = proc;
        else {
            L->unwind_target = rn_nil();
            L->unwind_value = rn_nil();
        }
    }
    return false;
}

/* Propagate control through the normal failure path, bypassing rescue.
 * A proc which outlives its defining call cannot return from it. */
bool rn_vm_unwind(rn_State *L, Frame *f, Insn insn, Value value)
{
    if (insn.op == OP_BREAK) {
        L->unwind_target = rn_obj(RN_FUNCTION, f->fn);
        L->unwind_value = value;
        return rn_fail(L, RN_RUNTIME, "break from proc-closure");
    }

    if (insn.op != OP_RETURN || !insn.b) return rn_vm_bad(L);
    Env *env = rn_vm_parent(f);
    for (unsigned depth = 1; depth < insn.b && env; ++depth)
        env = env->parent;
    if (!env) return rn_vm_bad(L);
    for (Frame *caller = f->prev; caller; caller = caller->prev) {
        if (caller->fn->captures && caller->env == env && !caller->fn->block) {
            L->unwind_target = rn_obj(RN_ENV, env);
            L->unwind_value = value;
            break;
        }
    }
    return rn_fail(L, RN_RUNTIME, "unexpected return");
}

bool rn_vm_catch(rn_State *L, Value target, Value *out)
{
    if ((target.type != RN_ENV && target.type != RN_PROC) ||
        L->unwind_target.type != target.type || L->unwind_target.as.obj != target.as.obj)
        return false;

    *out = L->unwind_value;
    rn_clearerror(L);
    return true;
}
