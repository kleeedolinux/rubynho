#include "vm.h"
#include "string/str.h"

/* The compiler tests respond_to? first, then requests exactly the named
 * keys or all keys (nil) when an exact match or rest binding needs them.
 * Never share the argument array with another call or with the program. */
bool rn_vm_deconstruct(rn_State *L, Frame *f, Insn ins)
{
    Function *fn = f->fn;
    if (L->top <= f->base || L->top > RN_STACK_MAX || !fn->constants ||
        ins.a >= fn->const_count || ins.b > fn->const_count - ins.a - 1 ||
        ins.flags > RN_PATTERN_KEYS || (ins.b && ins.flags != RN_PATTERN_KEYS))
        return rn_vm_bad(L);
    Value key = fn->constants[ins.a];
    bool hash = ins.flags != RN_PATTERN_ARRAY;
    if (key.type != RN_SYMBOL || !key.as.str ||
        !rn_name_is(key.as.str, hash ? "deconstruct_keys" : "deconstruct"))
        return rn_vm_bad(L);

    size_t top = L->top;
    Value result = rn_nil(), receiver = L->stack[top - 1];
    if (hash) {
        Value argument = rn_nil();
        if (ins.flags == RN_PATTERN_KEYS) {
            if (!rn_charge(L, ins.b)) return false;
            Array *keys = rn_array(L, ins.b);
            if (!keys) return false;
            for (size_t i = 1; i <= ins.b; ++i) {
                Value field = fn->constants[ins.a + i];
                if (field.type != RN_SYMBOL || !field.as.str) return rn_vm_bad(L);
                keys->items[keys->len++] = field;
            }
            argument = rn_obj(RN_ARRAY, keys);
        }
        if (!rn_push(L, argument)) return false;
    }
    const Value *saved = L->keyword_slot;
    L->keyword_slot = NULL;
    bool ok = rn_send(L, receiver, key.as.str, hash, L->stack + top, rn_nil(), &result);
    L->keyword_slot = saved;
    L->top = top;
    if (!ok) return false;
    if (result.type != (hash ? RN_HASH : RN_ARRAY) || !result.as.obj)
        return rn_fail(L, RN_TYPE, hash ? "deconstruct_keys must return Hash"
                                        : "deconstruct must return Array");
    L->stack[top - 1] = result;
    return true;
}

/* Use the original exception class even if guest code changes its constant.
 * This path has no callbacks or safepoints until the pending exception owns
 * the matchee, key and rendered message. */
bool rn_vm_key_error(rn_State *L, Value root, Value view, Value key)
{
    Instance *instance = rn_alloc_obj(L, RN_OBJECT, sizeof(*instance));
    if (!instance) return false;
    instance->klass = L->pattern_key_error;
    Value error = rn_obj(RN_OBJECT, instance);
    String *description = rn_format(L, root, true);
    String *field = description ? rn_format(L, key, true) : NULL;
    if (!field) return false;
    StrBuf text = {0};
    Value message;
    if (!sb_add(L, &text, description->data, description->len) ||
        !sb_add(L, &text, ": key not found: ", 17) ||
        !sb_add(L, &text, field->data, field->len)) {
        sb_free(L, &text);
        return false;
    }
    if (!sb_finish(L, &text, &message)) return false;
    String *k = rn_string(L, "@key", 4);
    if (!k || !rn_set_ivar(L, error, k, key)) return false;
    k = rn_string(L, "@matchee", 8);
    if (!k || !rn_set_ivar(L, error, k, view)) return false;
    k = rn_string(L, "@message", 8);
    if (!k || !rn_set_ivar(L, error, k, message)) return false;
    L->pending_exception = error;
    return rn_fail(L, RN_RUNTIME, "%.511s", message.as.str->data);
}
