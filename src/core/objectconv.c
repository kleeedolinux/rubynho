#include "core.h"
#include "object/object.h"

/* A missing hook or nil result permits fallback. Exceptions raised inside
 * a hook and non-nil results of the wrong type must propagate. */
static bool try_conversion(rn_State *L, Value v, const char *method,
                           rn_Type expected, Value *out)
{
    String *name = rn_string(L, method, strlen(method));
    if (!name) return false;
    Class *owner;
    Value fn;
    *out = rn_nil();
    if (!obj_lookup(L, v, name, &owner, &fn)) return L->status == RN_OK;
    if (!obj_invoke(L, v, owner, fn, 0, NULL, rn_nil(), out)) return false;
    return out->type == expected || out->type == RN_NIL ||
           rn_fail(L, RN_TYPE, "%s returned a value of the wrong type", method);
}

static bool as_array(rn_State *L, Value v, Value *out)
{
    if (v.type == RN_ARRAY) {
        *out = v;
        return true;
    }
    if (v.type == RN_HASH || v.type == RN_RANGE_VALUE ||
        (v.type == RN_OBJECT && v.as.instance->klass == L->enumerator_class)) {
        String *name = rn_string(L, "to_a", 4);
        if (!name || !rn_send(L, v, name, 0, NULL, rn_nil(), out)) return false;
        return out->type == RN_ARRAY || rn_fail(L, RN_TYPE, "to_a must return Array");
    }
    if (v.type == RN_OBJECT || v.type == RN_CLASS) {
        if (!try_conversion(L, v, "to_ary", RN_ARRAY, out)) return false;
        if (out->type == RN_ARRAY) return true;
        if (!try_conversion(L, v, "to_a", RN_ARRAY, out)) return false;
        if (out->type == RN_ARRAY) return true;
    }
    Array *a = rn_array(L, v.type != RN_NIL);
    if (!a || (v.type != RN_NIL && !rn_array_push(L, a, v))) return false;
    *out = rn_obj(RN_ARRAY, a);
    return true;
}

static bool as_hash(rn_State *L, Value v, Value *out)
{
    if (v.type == RN_HASH) {
        *out = v;
        return true;
    }
    if (v.type == RN_NIL || (v.type == RN_ARRAY && v.as.array->len == 0)) {
        *out = rn_obj(RN_HASH, rn_hash(L));
        return out->type == RN_HASH;
    }
    if (v.type == RN_OBJECT || v.type == RN_CLASS) {
        if (!try_conversion(L, v, "to_hash", RN_HASH, out)) return false;
        if (out->type == RN_HASH) return true;
    }
    return rn_fail(L, RN_TYPE, "cannot convert value into Hash");
}

static bool as_string(rn_State *L, Value v, Value *out)
{
    if (v.type == RN_SYMBOL) {
        if (!rn_charge(L, v.as.str->len)) return false;
        *out = rn_str(L, v.as.str->data, v.as.str->len);
        return out->type == RN_STRING;
    }
    if (v.type == RN_STRING) {
        *out = v;
        return true;
    }
    if (v.type == RN_OBJECT || v.type == RN_CLASS) {
        if (!try_conversion(L, v, "to_str", RN_STRING, out)) return false;
        if (out->type == RN_STRING) return true;
        String *name = rn_string(L, "to_s", 4);
        if (!name || !rn_send(L, v, name, 0, NULL, rn_nil(), out)) return false;
        return out->type == RN_STRING || rn_fail(L, RN_TYPE, "to_s must return String");
    }
    *out = v.type == RN_NIL ? rn_str(L, "", 0) : rn_obj(RN_STRING, rn_format(L, v, false));
    return out->type == RN_STRING;
}

bool rn_core_objectconv(RN_METHOD_ARGS)
{
    (void)block;
    bool array = rn_name_is(name, "Array");
    bool hash = rn_name_is(name, "Hash");
    if (array || hash || rn_name_is(name, "String")) {
        if (argc != 1) return rn_fail(L, RN_ARGUMENT, "expected one argument");
        if (array) return as_array(L, argv[0], out);
        if (hash) return as_hash(L, argv[0], out);
        return as_string(L, argv[0], out);
    }
    if (recv.type != RN_NIL) return false;
    if (rn_name_is(name, "to_i")) *out = rn_int(0);
    else if (rn_name_is(name, "to_f")) *out = rn_float(0.0);
    else if (rn_name_is(name, "to_a")) array = true;
    else if (rn_name_is(name, "to_h")) hash = true;
    else return false;
    if (argc) return rn_fail(L, RN_ARGUMENT, "expected no arguments");
    if (array) return as_array(L, recv, out);
    if (hash) return as_hash(L, recv, out);
    return true;
}
