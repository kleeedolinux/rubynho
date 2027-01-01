#ifndef RN_VM_H
#define RN_VM_H
#include "../internal.h"

/* Only a function containing a closure needs a heap environment. For
 * stack-local frames, f->env roots the lexical parent directly. */
static inline Env *rn_vm_parent(const Frame *f)
{
    return f->fn->captures && f->env ? f->env->parent : f->env;
}

/* f->base is the operand stack floor. given counts supplied leading
 * positional arguments before rest/post slots. */
bool rn_vm_run(rn_State *L, Frame *f, Value *locals, size_t given, Value *out);

/* Handlers check their own constants/stack and replace operands with result.
 * Return false to divert to rescue or unwind. */
bool rn_vm_variable(rn_State *L, Frame *f, Insn insn);
bool rn_vm_key_error(rn_State *L, Value root, Value view, Value key);
bool rn_vm_deconstruct(rn_State *L, Frame *f, Insn insn);
bool rn_vm_literal(rn_State *L, Frame *f, Insn insn);
bool rn_vm_call(rn_State *L, Frame *f, Insn insn, int argc, const Value *argv);
bool rn_vm_leaf(rn_State *L, const CallSite *site, const Value *receiver, Value *out);
bool rn_vm_recursive_plan(const Function *fn, const String *name);
bool rn_vm_recursive(rn_State *L, const Function *fn, const Value *args,
                     size_t pc, unsigned prefix, Value *out);

/* block.c owns rn_call_proc. frame.c catches nonlocal return on
 * !rn_vm_run with rn_vm_catch(L, rn_obj(RN_ENV,f->env), out).
 * call.c catches break after !rn_send with rn_vm_catch(L, block, out).
 * Proc.active tracks duration of OP_SEND_BLOCK, maintained in call.c. */
bool rn_vm_closure(rn_State *L, Frame *f, Function *fn, Value *out);
bool rn_vm_unwind(rn_State *L, Frame *f, Insn insn, Value value);
bool rn_vm_catch(rn_State *L, Value target, Value *out);

#define VM_MAX_RESCUE 16
typedef struct {
    size_t count;
    struct { size_t top, from, target; } entries[VM_MAX_RESCUE];
} VMHandlers;
bool rn_vm_try(rn_State *L, VMHandlers *handlers, size_t pc, uint32_t target);
bool rn_vm_end_try(rn_State *L, VMHandlers *handlers);
bool rn_vm_resume_unwind(rn_State *L);
bool rn_vm_rescue(rn_State *L, VMHandlers *handlers, size_t *pc);
void rn_vm_unwind_jump(VMHandlers *handlers, size_t target);

static inline bool rn_vm_bad(rn_State *L) {
    return rn_fail(L, RN_RUNTIME, "invalid bytecode");
}
#endif
