#include "vm.h"

/* A class expression evaluates to the last value in its body. The superclass
 * slot stays rooted until the nested frame has returned successfully. */
static bool definition(rn_State *L, Frame *f, Insn insn, Value entry)
{
    if (entry.type != RN_FUNCTION || !entry.as.fn || !entry.as.fn->name || insn.b > 1)
        return rn_vm_bad(L);
    Function *body = entry.as.fn;
    bool scoped = insn.op == OP_CLASS && (insn.flags & 1);
    size_t consume = insn.op == OP_CLASS ? (scoped ? 2u : 1u) : insn.b;
    if (consume > L->top - f->base) return rn_vm_bad(L);
    Value recv = consume ? L->stack[L->top - 1] : f->self;
    Value result;
    if (insn.op == OP_CLASS) {
        Class *owner = f->owner;
        if (scoped) {
            Value scope = L->stack[L->top - 2];
            if (scope.type != RN_CLASS || !scope.as.klass)
                return rn_fail(L, RN_TYPE, "expected a class or module");
            owner = scope.as.klass;
        }
        if ((insn.flags & 2) && recv.type == RN_NIL)
            return rn_fail(L, RN_TYPE, "superclass must be a Class");
        Class *klass = NULL;
        if (!rn_open_class(L, owner, recv, body, insn.b != 0, &klass))
            return false;
        if (!klass) return rn_vm_bad(L);
        Value self = rn_obj(RN_CLASS, klass);
        if (!rn_execute(L, body, self, klass, NULL, 0, NULL, rn_nil(), &result))
            return false;
    } else {
        if (!rn_define(L, f->owner, recv, body, insn.b != 0))
            return false;
        /* A method's name already has immutable string storage. */
        result = rn_obj(RN_SYMBOL, body->name);
    }
    L->top -= consume;
    return rn_push(L, result);
}

/* A class variable belongs to the lexical owner or the first ancestor
 * that already defines it. Module inclusion nodes refer to their origin. */
static bool class_variable(rn_State *L, Frame *f, Insn ins, String *name)
{
    Class *owner = f->owner;
    if (!owner) return rn_fail(L, RN_RUNTIME, "class variable access outside a class");
    if (owner->origin) owner = owner->origin;
    Value result = rn_nil();
    bool found = false;
    for (Class *at = owner; at; at = at->super) {
        if (!rn_charge(L, 1 + name->len / 64)) return false;
        Class *source = at->origin ? at->origin : at;
        if (source->classvars && rn_hash_find(source->classvars, rn_obj(RN_SYMBOL, name), &result)) {
            found = true;
            owner = source;
            break;
        }
    }
    if (ins.op == OP_SET_IVAR) {
        if (L->top == f->base) return rn_vm_bad(L);
        if (!owner->classvars && !(owner->classvars = rn_hash(L))) return false;
        return rn_table_set(L, owner->classvars, name, L->stack[L->top - 1]);
    }
    if (ins.flags & 2) return rn_push(L, rn_bool(found));
    if (!found && !ins.b)
        return rn_fail(L, RN_NAME, "uninitialized class variable %.200s", name->data);
    return rn_push(L, result);
}

bool rn_vm_variable(rn_State *L, Frame *f, Insn insn)
{
    if (L->top < f->base || L->top > RN_STACK_MAX ||
        insn.a >= f->fn->const_count || !f->fn->constants)
        return rn_vm_bad(L);
    Value entry = f->fn->constants[insn.a];
    if (insn.op == OP_DEF || insn.op == OP_CLASS)
        return definition(L, f, insn, entry);
    if (!rn_isstr(entry) || !entry.as.str) return rn_vm_bad(L);
    String *name = entry.as.str;
    if ((insn.flags & 1) && (insn.op == OP_GET_IVAR || insn.op == OP_SET_IVAR))
        return class_variable(L, f, insn, name);
    bool defined = (insn.flags & 2) != 0;
    Value result;
    switch (insn.op) {
    case OP_GET_GLOBAL:
        if (defined) return rn_push(L, rn_bool(rn_hash_find(L->globals, rn_obj(RN_SYMBOL, name), NULL)));
        return rn_push(L, rn_table_get(L->globals, name));
    case OP_GET_CONST:
        if (!rn_get_const(L, f->owner, name, &result)) {
            if ((!defined && !insn.b) || L->status != RN_NAME) return false;
            rn_clearerror(L);
            return rn_push(L, defined ? rn_bool(false) : rn_nil());
        }
        return rn_push(L, defined ? rn_bool(true) : result);
    case OP_GET_SCOPED_CONST: {
        if (L->top == f->base) return rn_vm_bad(L);
        Value scope = L->stack[L->top - 1];
        if (scope.type != RN_CLASS || !scope.as.klass)
            return rn_fail(L, RN_TYPE, "expected a class or module");
        bool found = rn_get_scoped_const(L, scope.as.klass, name, &result);
        if (!found) {
            if (!defined || L->status != RN_NAME) return false;
            rn_clearerror(L);
        }
        L->stack[L->top - 1] = defined ? rn_bool(found) : result;
        return true;
    }
    case OP_GET_IVAR:
        if (defined) {
            Hash *ivars = f->self.type == RN_CLASS ? f->self.as.klass->ivars :
                          f->self.type == RN_OBJECT ? f->self.as.instance->ivars : NULL;
            bool found = ivars && rn_hash_find(ivars, rn_obj(RN_SYMBOL, name), NULL);
            return rn_push(L, rn_bool(found));
        }
        return rn_get_ivar(L, f->self, name, &result) && rn_push(L, result);
    case OP_SET_GLOBAL:
    case OP_SET_CONST:
    case OP_SET_IVAR:
        if (L->top == f->base) return rn_vm_bad(L);
        result = L->stack[L->top - 1];
        if (insn.op == OP_SET_GLOBAL) return rn_table_set(L, L->globals, name, result);
        if (insn.op == OP_SET_CONST) return rn_set_const(L, f->owner, name, result);
        return rn_set_ivar(L, f->self, name, result);
    default:
        return rn_vm_bad(L);
    }
}
