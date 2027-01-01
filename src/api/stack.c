#include "api.h"

#include <limits.h>
#include <string.h>

_Static_assert(RN_STACK_MAX <= INT_MAX, "stack indices must fit in an int");

int rn_gettop(const rn_State *L) {
    return L ? (int)(L->top - L->base) : 0;
}

const Value *rn_api_at(const rn_State *L, int index) {
    int count = rn_gettop(L);
    /* Adjust before converting to an unsigned offset. Even INT_MIN is valid
     * input for the bounds check. */
    int slot = index < 0 ? count + index : index - 1;
    if (slot < 0 || slot >= count) return NULL;
    return &L->stack[L->base + (size_t)slot];
}

bool rn_pop(rn_State *L, int count) {
    if (!L) return false;
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    if (count < 0 || count > rn_gettop(L))
        return rn_fail(L, RN_API, "invalid pop count");
    L->top -= (size_t)count;
    return true;
}

bool rn_settop(rn_State *L, int index) {
    if (!L) return false;
    if (L->writing) return rn_fail(L, RN_API, "writer cannot reenter its state");
    if (index < 0) return rn_pop(L, -(index + 1));
    if (L->status != RN_OK && index > rn_gettop(L)) return false;
    if ((size_t)index > RN_STACK_MAX - L->base)
        return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    size_t target = L->base + (size_t)index;
    while (L->top < target) L->stack[L->top++] = rn_nil();
    L->top = target;
    return true;
}

bool rn_api_push(rn_State *L, Value value) {
    if (!rn_api_ready(L) || !rn_push(L, value)) return false;
    rn_safepoint(L);
    return true;
}

bool rn_pushvalue(rn_State *L, int index) {
    if (!rn_api_ready(L)) return false;
    const Value *value = rn_api_at(L, index);
    if (!value) return rn_fail(L, RN_API, "invalid stack index");
    return rn_api_push(L, *value);
}

bool rn_pushnil(rn_State *L) {
    return rn_api_push(L, rn_nil());
}

bool rn_pushboolean(rn_State *L, bool value) {
    return rn_api_push(L, rn_bool(value));
}

bool rn_pushinteger(rn_State *L, int64_t value) {
    return rn_api_push(L, rn_int(value));
}

bool rn_pushnumber(rn_State *L, double value) {
    return rn_api_push(L, rn_float(value));
}

bool rn_pushstring(rn_State *L, const char *value) {
    if (!rn_api_ready(L)) return false;
    return value ? rn_pushlstring(L, value, strlen(value)) : rn_pushnil(L);
}

bool rn_pushlstring(rn_State *L, const char *value, size_t len) {
    if (!rn_api_ready(L)) return false;
    if (!value && len) return rn_fail(L, RN_API, "null string data");
    if (L->top >= RN_STACK_MAX)
        return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    String *str = rn_string(L, value ? value : "", len);
    return str && rn_api_push(L, rn_obj(RN_STRING, str));
}

bool rn_pushsymbol(rn_State *L, const char *name) {
    if (!rn_api_ready(L)) return false;
    if (!name) return rn_fail(L, RN_API, "null symbol name");
    if (L->top >= RN_STACK_MAX)
        return rn_fail(L, RN_LIMIT, "stack limit exceeded");
    Value key = rn_symbol(L, name, strlen(name));
    return key.type == RN_SYMBOL && rn_api_push(L, key);
}

bool rn_pushcfunction(rn_State *L, rn_CFunction fn) {
    if (!rn_api_ready(L)) return false;
    if (!fn) return rn_fail(L, RN_API, "null C function");
    return rn_api_push(L, rn_native(fn));
}
