#include "api.h"

/* An uppercase name denotes a constant. Other names are Ruby globals,
 * with an optional leading '$' for callers using the C API. */
static String *global_key(rn_State *L, const char *name) {
    if (!name || !*name) {
        rn_fail(L, RN_API, "expected a nonempty name");
        return NULL;
    }
    size_t len = strlen(name);
    if (*name == '$' || (*name >= 'A' && *name <= 'Z'))
        return rn_string(L, name, len);

    String *key = rn_string_new(L, len + 1);
    if (!key) return NULL;
    key->data[0] = '$';
    memcpy(key->data + 1, name, len);
    rn_string_seal(key);
    return key;
}

bool rn_getglobal(rn_State *L, const char *name) {
    if (!rn_api_ready(L)) return false;
    if (L->top >= RN_STACK_MAX) return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    if (!name || !*name) return rn_fail(L, RN_API, "expected a nonempty name");
    size_t len = strlen(name);
    Value result = rn_nil();
    if (*name >= 'A' && *name <= 'Z') {
        rn_hash_find_bytes(L->constants, name, len, RN_SYMBOL, &result);
    } else if (*name == '$') {
        rn_hash_find_bytes(L->globals, name, len, RN_SYMBOL, &result);
    } else {
        /* Most unprefixed lookups fit a small stack buffer including '$'.
         * A global explicitly set to nil still shadows the native. */
        char local[128];
        const char *key = local;
        if (len < sizeof local) {
            local[0] = '$';
            memcpy(local + 1, name, len);
        } else {
            String *prefixed = global_key(L, name);
            if (!prefixed) return false;
            key = prefixed->data;
        }
        if (!rn_hash_find_bytes(L->globals, key, len + 1, RN_SYMBOL, &result))
            rn_hash_find_bytes(L->natives, name, len, RN_SYMBOL, &result);
    }
    return rn_api_push(L, result);
}

bool rn_setglobal(rn_State *L, const char *name) {
    if (!rn_api_ready(L)) return false;
    const Value *value = rn_api_at(L, -1);
    if (!value) return rn_fail(L, RN_API, "missing global value");
    String *key = global_key(L, name);
    if (!key) return false;
    bool stored = key->data[0] == '$'
        ? rn_table_set(L, L->globals, key, *value)
        : rn_set_const(L, L->object_class, key, *value);
    if (!stored) return false;
    --L->top;
    rn_safepoint(L);
    return true;
}

bool rn_register(rn_State *L, const char *name, rn_CFunction fn) {
    if (!rn_api_ready(L)) return false;
    if (!fn) return rn_fail(L, RN_API, "null C function");
    if (!name || !*name) return rn_fail(L, RN_API, "expected a nonempty name");
    String *key = rn_string(L, name, strlen(name));
    if (!key || !rn_table_set(L, L->natives, key, rn_native(fn))) return false;
    rn_safepoint(L);
    return true;
}
