#ifndef RN_VM_BUILTINS_H
#define RN_VM_BUILTINS_H
#include "numeric/num.h"
#include "string/str.h"

/* Only leaf operations with no nested sends or callbacks. An unmetered
 * negative name lookup proves no Ruby method overrides this exact symbol.
 * A false result with RN_OK requests ordinary dispatch. */
static inline bool vm_builtin_leaf(rn_State *L, Value recv, String *name, Value *out)
{
    if (L->natives->len || L->depth >= L->config.call_limit) return false;
    const DispatchEntry *e = &L->dispatch[name->hash % (sizeof L->dispatch / sizeof *e)];
    if (e->name != name || e->owner || e->klass != L->classes[recv.type]) return false;
    if (recv.type == RN_INTEGER) {
        if (!rn_name_is(name, "to_s")) return false;
        *out = rn_obj(RN_STRING, num_int_string(L, recv.as.i, 10));
        return out->type == RN_STRING;
    }
    if (recv.type == RN_STRING) {
        const String *s = recv.as.str;
        if (rn_name_is(name, "size") || rn_name_is(name, "length")) {
            if (!rn_charge(L, s->len)) return false;
            *out = rn_int((int64_t)rn_u8_count(s->data, s->len));
        } else if (rn_name_is(name, "bytesize")) *out = rn_int((int64_t)s->len);
        else if (rn_name_is(name, "empty?")) *out = rn_bool(!s->len);
        else if (rn_name_is(name, "upcase") || rn_name_is(name, "downcase"))
            return rn_str_case(L, recv, name, 0, NULL, rn_nil(), out);
        else return false;
        return true;
    }
    size_t n = recv.type == RN_ARRAY ? recv.as.array->len : recv.as.hash->len;
    if (rn_name_is(name, "size") || rn_name_is(name, "length")) *out = rn_int((int64_t)n);
    else if (rn_name_is(name, "empty?")) *out = rn_bool(!n);
    else return false;
    return true;
}
#endif
