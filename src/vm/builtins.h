#ifndef RN_VM_BUILTINS_H
#define RN_VM_BUILTINS_H
#include "numeric/num.h"
#include "string/str.h"
#include "specialize.h"

/* An unmetered negative lookup rules out a Ruby override for this exact
 * symbol. A host may also have registered a function since the last call. */
static inline bool vm_builtin_name(rn_State *L, rn_Type type, String *name)
{
    const DispatchEntry *e = &L->dispatch[name->hash % (sizeof L->dispatch / sizeof *e)];
    return e->name == name && !e->owner && e->klass == L->classes[type] &&
           (!L->natives->len || (name->len < 64 && rn_table_get(L->natives, name).type != RN_NATIVE));
}

/* Elide a temporary only when it cannot trigger a collection at the
 * following instruction or exhaust the state's memory allowance. */
static inline bool vm_skip_string(rn_State *L, size_t len)
{
    size_t used = L->stats.memory_used;
    size_t size = sizeof(String) + len + 1;
    return used < L->gc_threshold && size < L->gc_threshold - used &&
           size <= L->config.memory_limit - used;
}

/* ASCII case conversion preserves both byte and character length. Retain
 * the two original charges, instruction poll and precise error locations. */
static bool vm_case_length(rn_State *L, Frame *f, size_t pc, String *s, Value *out)
{
    if (pc >= f->fn->count) return false;
    Insn next = f->fn->code[pc];
    if (next.op != OP_SEND || next.b || next.flags || next.a >= f->fn->const_count)
        return false;
    Value key = f->fn->constants[next.a];
    if (key.type != RN_SYMBOL || !key.as.str || !key.as.str->frozen ||
        !vm_builtin_name(L, RN_STRING, key.as.str)) return false;
    bool chars = rn_name_is(key.as.str, "length") || rn_name_is(key.as.str, "size");
    if (!chars && !rn_name_is(key.as.str, "bytesize")) return false;
    /* Leave long uncached spans to the ordinary metered scan. */
    if (!vm_skip_string(L, s->len) || L->remaining < s->len ||
        (!s->chars && s->len >= 64) || !rn_str_ascii(s))
        return false;
    if (!rn_charge(L, s->len) || !rn_charge(L, s->len)) return false;
    f->line = next.line;
    if (!rn_tick(L) || (chars && !rn_charge(L, s->len))) return false;
    *out = rn_int((int64_t)s->len);
    return true;
}

typedef enum { LEAF_MISS, LEAF_SINGLE, LEAF_LENGTH, LEAF_APPEND } LeafResult;

/* Only leaf operations with no nested sends or callbacks. LEAF_MISS
 * with RN_OK requests ordinary dispatch. */
static inline LeafResult vm_builtin_leaf(rn_State *L, Frame *f, size_t pc, size_t pos,
                                         Value recv, String *name, Value *out)
{
    if (L->depth >= L->config.call_limit || !vm_builtin_name(L, recv.type, name))
        return LEAF_MISS;
    if (recv.type == RN_INTEGER) {
        if (!rn_name_is(name, "to_s")) return LEAF_MISS;
        /* Interpolation and prefix + n.to_s consume the decimal string
         * immediately. Append its exact bytes to a fresh mutable result. */
        if (pc < f->fn->count && f->fn->code[pc].op == OP_ADD &&
            !f->fn->code[pc].flags && !f->fn->code[pc].b &&
            pos > f->base && L->stack[pos - 1].type == RN_STRING &&
            vm_skip_string(L, NUM_DECIMAL_BYTES) && rn_builtin_concat(L)) {
            f->line = f->fn->code[pc].line;
            if (!rn_tick(L)) return LEAF_MISS;
            char buf[NUM_DECIMAL_BYTES];
            size_t start = num_decimal(buf, recv.as.i);
            if (!rn_str_append_ascii(L, L->stack[pos - 1].as.str, buf + start,
                                     sizeof buf - start, out)) return LEAF_MISS;
            return LEAF_APPEND;
        }
        *out = rn_obj(RN_STRING, num_int_string(L, recv.as.i, 10));
        return out->type == RN_STRING ? LEAF_SINGLE : LEAF_MISS;
    }
    if (recv.type == RN_STRING) {
        String *s = recv.as.str;
        if (rn_name_is(name, "size") || rn_name_is(name, "length")) {
            if (!rn_charge(L, s->len)) return LEAF_MISS;
            *out = rn_int((int64_t)rn_str_length(s));
        } else if (rn_name_is(name, "bytesize")) *out = rn_int((int64_t)s->len);
        else if (rn_name_is(name, "empty?")) *out = rn_bool(!s->len);
        else if (rn_name_is(name, "upcase") || rn_name_is(name, "downcase")) {
            if (vm_case_length(L, f, pc, s, out)) return LEAF_LENGTH;
            if (L->status != RN_OK) return LEAF_MISS;
            return rn_str_case(L, recv, name, 0, NULL, rn_nil(), out) ? LEAF_SINGLE : LEAF_MISS;
        } else return LEAF_MISS;
        return LEAF_SINGLE;
    }
    size_t n = recv.type == RN_ARRAY ? recv.as.array->len : recv.as.hash->len;
    if (rn_name_is(name, "size") || rn_name_is(name, "length")) *out = rn_int((int64_t)n);
    else if (rn_name_is(name, "empty?")) *out = rn_bool(!n);
    else return LEAF_MISS;
    return LEAF_SINGLE;
}

static inline bool vm_leaf_candidate(Value recv, Value key)
{
    return key.type == RN_SYMBOL && key.as.str && key.as.str->frozen &&
           (recv.type == RN_STRING || recv.type == RN_INTEGER ||
            recv.type == RN_ARRAY || recv.type == RN_HASH);
}

/* Both the normal send and the consecutive local loads have placed the
 * receiver on the stack. A fallback can run arbitrary Ruby or C code. */
static inline bool vm_call_leaf(rn_State *L, Frame *f, size_t *pc, Value *locals, String *name)
{
    size_t pos = L->top - 1;
    Value recv = L->stack[pos], result;
    LeafResult leaf = vm_builtin_leaf(L, f, *pc, pos, recv, name, &result);
    if (leaf == LEAF_MISS) {
        if (L->status != RN_OK) return false;
        result = rn_nil();
        if (!rn_send(L, recv, name, 0, L->stack + L->top, rn_nil(), &result))
            return false;
    } else if (leaf != LEAF_SINGLE) {
        if (leaf == LEAF_APPEND) --pos;
        ++*pc;
        ++L->stats.specialized_ops;
    }
    /* A built-in result assigned directly to a local needs no intermediate
     * stack write. A count can also feed a checked integer compound update.
     * Stop at any pending GC step, callback or nontrivial assignment. */
    if (leaf != LEAF_MISS && L->stats.memory_used < L->gc_threshold &&
        *pc < f->fn->count) {
        const Insn *ops = f->fn->code + *pc;
        size_t left = f->fn->count - *pc;
        unsigned offset = ops[0].op == OP_SET_LOCAL ? 0 : 1;
        const Insn *store = ops + offset;
        if (left >= 2 + offset && L->remaining >= 2 + offset &&
            store->op == OP_SET_LOCAL && !store->b && !store->flags &&
            store->a < f->fn->locals && store[1].op == OP_POP &&
            !store[1].flags && !store[1].b &&
            (!offset || (!ops->flags && !ops->b && pos > f->base &&
                         result.type == RN_INTEGER && L->stack[pos - 1].type == RN_INTEGER &&
                         num_small((Op)ops->op, L->stack[pos - 1].as.i, result.as.i, &result)))) {
            if (!special_group(L, f, ops, 2 + offset, locals + store->a, result))
                return false;
            L->top = pos - offset;
            *pc += 2 + offset;
            return true;
        }
    }
    L->stack[pos] = result;
    L->top = pos + 1;
    return true;
}
#endif
