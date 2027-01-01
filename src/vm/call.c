#include "vm.h"

/* Bare super forwards current parameter values, including any defaults or
 * reassignments. Expand the rest slot on the operand stack so modifications
 * to the original array during dispatch cannot invalidate argv. */
static bool forward_super(rn_State *L, Frame *f, int argc, const Value *argv,
                          Value block, Value *out)
{
    if (argc < 0 || !argv || (unsigned)argc != f->fn->arity ||
        (f->fn->keywords && f->fn->arity >= f->fn->locals)) return rn_vm_bad(L);
    bool keywords = f->fn->keywords && argv[argc].type == RN_HASH &&
                    argv[argc].as.hash && argv[argc].as.hash->len;
    if (keywords && argc == INT_MAX) return rn_vm_bad(L);
    if (!f->fn->has_rest) {
        if (keywords) L->keyword_slot = &argv[argc];
        return rn_super(L, f->owner, f->self, f->fn->name, argc + keywords, argv, block, out);
    }

    size_t post = f->fn->post_count;
    if (post >= (size_t)argc) return rn_vm_bad(L);
    size_t fixed = (size_t)argc - 1;
    size_t pre = fixed - post;
    fixed += keywords;
    post += keywords;
    Value rest = argv[pre];
    size_t len = rest.type == RN_NIL ? 0 : 1;
    const Value *items = &rest;
    if (rest.type == RN_ARRAY) {
        if (!rest.as.array) return rn_vm_bad(L);
        len = rest.as.array->len;
        items = rest.as.array->items;
    }
    size_t top = L->top;
    if (fixed > RN_STACK_MAX - top || len > RN_STACK_MAX - top - fixed)
        return rn_fail(L, RN_LIMIT, "too many arguments for super");
    Value *args = L->stack + top;
    if (pre) memcpy(args, argv, pre * sizeof(Value));
    if (len) memcpy(args + pre, items, len * sizeof(Value));
    if (post) memcpy(args + pre + len, argv + pre + 1, post * sizeof(Value));
    L->top += fixed + len;
    if (keywords) L->keyword_slot = &args[fixed + len - 1];
    bool ok = rn_super(L, f->owner, f->self, f->fn->name, (int)(fixed + len), args,
                       block, out);
    L->top = top;
    return ok;
}

/* Keep the receiver, arguments and any explicit block rooted on the
 * operand stack until dispatch (including user callbacks) has finished. */
bool rn_vm_call(rn_State *L, Frame *f, Insn insn, int argc, const Value *argv)
{
    bool send = insn.op == OP_SEND || insn.op == OP_SEND_BLOCK;
    bool with_block = insn.op == OP_SEND_BLOCK || (insn.op == OP_SUPER && (insn.flags & 4));
    size_t count = send ? insn.b : insn.a;
    if (L->top > RN_STACK_MAX || L->top < f->base || count > RN_STACK_MAX)
        return rn_vm_bad(L);
    size_t consumed = count + (size_t)send + (size_t)with_block;
    if (consumed > L->top - f->base) return rn_vm_bad(L);
    size_t base = L->top - consumed;
    Value *args = L->stack + base + (size_t)send;
    Value block = with_block ? args[count] : rn_nil();
    if (insn.flags & 2) {
        /* The compiler packs splatted arguments in one array. Replace that
         * slot in place, keeping any following block above the arguments. */
        if (count != 1 || args[0].type != RN_ARRAY || !args[0].as.array)
            return rn_vm_bad(L);
        Array *packed = args[0].as.array;
        count = packed->len;
        if (count > RN_STACK_MAX - (L->top - 1))
            return rn_fail(L, RN_LIMIT, "too many arguments after splat");
        if (count) memcpy(args, packed->items, count * sizeof(Value));
        if (with_block) args[count] = block;
        L->top = L->top - 1 + count;
    }
    const Value *keyword = NULL;
    if (insn.flags & RN_CALL_KEYWORDS) {
        if (!count) return rn_vm_bad(L);
        Value last = args[count - 1];
        if (last.type == RN_HASH && last.as.hash && last.as.hash->len) {
            keyword = &args[count - 1];
        } else {
            /* An empty **hash or the absent keyword slot in ... contributes
             * no argument. Keep the block rooted above the original args. */
            if (last.type != RN_NIL && last.type != RN_HASH)
                return rn_fail(L, RN_TYPE, "expected keyword hash");
            --count;
        }
    }
    Value result = rn_nil();
    bool ok;
    String *name = NULL;
    if (send) {
        if (!f->fn->constants || insn.a >= f->fn->const_count ||
            ((insn.flags & 1) && count == 0))
            return rn_vm_bad(L);
        Value key = f->fn->constants[insn.a];
        if (!rn_isstr(key) || !key.as.str) return rn_vm_bad(L);
        name = key.as.str;
    } else if (insn.op == OP_SUPER) {
        if (insn.b && count) return rn_vm_bad(L);
        /* A block inherits super from its lexical method. Find the active
         * invocation by captured environment, never by the caller's name. */
        Env *parent;
        while ((parent = rn_vm_parent(f)) != NULL) {
            do { f = f->prev; } while (f && (!f->fn->captures || f->env != parent));
            if (!f) return rn_fail(L, RN_NAME, "super outside active method");
            if (f->fn->arity > INT_MAX) return rn_vm_bad(L);
            argv = parent->values;
            argc = (int)f->fn->arity;
        }
        if (!f->owner || !f->fn->name)
            return rn_fail(L, RN_NAME, "super called outside of method");
        if (!with_block) block = f->block;
    } else if (insn.op != OP_YIELD) {
        return rn_vm_bad(L);
    }
    if (block.type != RN_NIL && (block.type != RN_PROC || !block.as.proc))
        return rn_fail(L, RN_TYPE, "expected a Proc for block argument");

    /* A forwarded block's break belongs to the original call. */
    bool activate = with_block && block.type == RN_PROC && !block.as.proc->active;
    if (activate) block.as.proc->active = true;
    const Value *saved = L->keyword_slot;
    L->keyword_slot = keyword;
    if (send)
        ok = rn_send(L, L->stack[base], name, (int)count, args, block, &result);
    else if (insn.op == OP_YIELD)
        ok = rn_call_proc(L, f->block, (int)count, args, &result);
    else if (insn.b)
        ok = forward_super(L, f, argc, argv, block, &result);
    else
        ok = rn_super(L, f->owner, f->self, f->fn->name, (int)count, args, block, &result);
    L->keyword_slot = saved;
    if (activate) {
        block.as.proc->active = false;
        if (!ok) ok = rn_vm_catch(L, block, &result);
    }
    if (!ok) return false;
    if (send && (insn.flags & 1)) result = args[count - 1];
    L->top = base;
    return rn_push(L, result);
}
