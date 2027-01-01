#include "api.h"

#include <string.h>

bool rn_newarray(rn_State *L) {
    if (!rn_api_ready(L)) return false;
    if (L->top >= RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    Array *array = rn_array(L, 0);
    return array && rn_api_push(L, rn_obj(RN_ARRAY, array));
}

bool rn_newhash(rn_State *L) {
    if (!rn_api_ready(L)) return false;
    if (L->top >= RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    Hash *hash = rn_hash(L);
    return hash && rn_api_push(L, rn_obj(RN_HASH, hash));
}

size_t rn_len(const rn_State *L, int index) {
    const Value *value = rn_api_at(L, index);
    if (!value) return 0;
    switch (value->type) {
    case RN_ARRAY:  return value->as.array->len;
    case RN_HASH:   return value->as.hash->len;
    case RN_STRING: return value->as.str->len;
    default:        return 0;
    }
}

static const Value *container(rn_State *L, int index, bool allow_array) {
    const Value *v = rn_api_at(L, index);
    if (!v) {
        rn_fail(L, RN_API, "invalid stack index");
        return NULL;
    }
    if (v->type == RN_HASH || (allow_array && v->type == RN_ARRAY)) return v;
    rn_fail(L, RN_TYPE, allow_array ? "expected Array or Hash" : "expected Hash");
    return NULL;
}

bool rn_geti(rn_State *L, int index, int64_t key) {
    if (!rn_api_ready(L)) return false;
    const Value *v = container(L, index, true);
    if (!v) return false;
    return rn_api_push(L, v->type == RN_ARRAY ? rn_array_get(v->as.array, key)
                                              : rn_hash_get(v->as.hash, rn_int(key)));
}

bool rn_seti(rn_State *L, int index, int64_t key) {
    if (!rn_api_ready(L)) return false;
    const Value *v = container(L, index, true);
    if (!v) return false;
    /* A valid container index also guarantees a value at the top. */
    Value value = L->stack[L->top - 1];
    bool ok = v->type == RN_ARRAY ? rn_array_set(L, v->as.array, key, value)
                                  : rn_hash_set(L, v->as.hash, rn_int(key), value);
    if (!ok) return false;
    --L->top;
    rn_safepoint(L);
    return true;
}

static bool get_field(rn_State *L, int index, const char *key, rn_Type type) {
    if (!rn_api_ready(L)) return false;
    if (!key) return rn_fail(L, RN_API, "null field name");
    const Value *v = container(L, index, false);
    if (!v) return false;
    if (L->top >= RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    Value result = rn_nil();
    rn_hash_find_bytes(v->as.hash, key, strlen(key), type, &result);
    return rn_api_push(L, result);
}

static bool set_field(rn_State *L, int index, const char *key, rn_Type type) {
    if (!rn_api_ready(L)) return false;
    if (!key) return rn_fail(L, RN_API, "null field name");
    const Value *v = container(L, index, false);
    if (!v) return false;
    Value name = type == RN_SYMBOL ? rn_symbol(L, key, strlen(key)) : rn_str(L, key, strlen(key));
    if (name.type != type || !rn_hash_set(L, v->as.hash, name, L->stack[L->top - 1]))
        return false;
    --L->top;
    rn_safepoint(L);
    return true;
}

bool rn_getfield(rn_State *L, int index, const char *key) {
    return get_field(L, index, key, RN_STRING);
}

bool rn_setfield(rn_State *L, int index, const char *key) {
    return set_field(L, index, key, RN_STRING);
}

bool rn_getkeyword(rn_State *L, int index, const char *key) {
    return get_field(L, index, key, RN_SYMBOL);
}

bool rn_setkeyword(rn_State *L, int index, const char *key) {
    return set_field(L, index, key, RN_SYMBOL);
}
