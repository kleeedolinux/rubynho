#include "api.h"
#include "numeric/num.h"

rn_Type rn_type(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v ? v->type : RN_NONE;
}

const char *rn_typename(rn_Type type) {
    static const char *const names[] = {
        [RN_NIL] = "nil", [RN_BOOL] = "boolean", [RN_INTEGER] = "integer",
        [RN_FLOAT] = "float", [RN_STRING] = "string", [RN_SYMBOL] = "symbol",
        [RN_ARRAY] = "array", [RN_HASH] = "hash", [RN_RANGE_VALUE] = "range",
        [RN_CLASS] = "class", [RN_OBJECT] = "object", [RN_FUNCTION] = "function",
        [RN_NATIVE] = "native", [RN_PROC] = "proc", [RN_BIGINT] = "bigint",
        [RN_ENV] = "environment", [RN_USERDATA] = "userdata"
    };
    if ((unsigned)type >= sizeof names / sizeof names[0]) return "none";
    return names[type];
}

bool rn_toboolean(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v && rn_truthy(*v);
}

int64_t rn_tointeger(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    if (!v) return 0;
    if (v->type == RN_INTEGER) return v->as.i;
    /* INT64_MAX rounds up to 2^63 as a double. Use an exclusive upper bound
     * to keep the cast defined even at the nearest representable values. */
    if (v->type == RN_FLOAT && v->as.f >= -0x1p63 && v->as.f < 0x1p63)
        return (int64_t)v->as.f;
    return 0;
}

double rn_tonumber(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v && rn_isnum(*v) ? num_double(*v) : 0.0;
}

const char *rn_tolstring(const rn_State *L, int index, size_t *len) {
    const Value *v = rn_api_at(L, index);
    const String *s = v && v->type == RN_STRING ? v->as.str : NULL;
    if (len) *len = s ? s->len : 0;
    return s ? s->data : NULL;
}

const char *rn_tostring(const rn_State *L, int index) {
    return rn_tolstring(L, index, NULL);
}

bool rn_isinteger(const rn_State *L, int index) {
    return rn_type(L, index) == RN_INTEGER;
}

bool rn_isnumber(const rn_State *L, int index) {
    const Value *v = rn_api_at(L, index);
    return v && rn_isnum(*v);
}

bool rn_isstring(const rn_State *L, int index) {
    return rn_type(L, index) == RN_STRING;
}

bool rn_isnil(const rn_State *L, int index) {
    return rn_type(L, index) == RN_NIL;
}

void *rn_userdata(const rn_State *L) {
    return L ? L->config.userdata : NULL;
}

static bool require_type(rn_State *L, int index, const char *expected) {
    return rn_fail(L, RN_TYPE, "expected %s at index %d, got %s",
                   expected, index, rn_typename(rn_type(L, index)));
}

bool rn_checkinteger(rn_State *L, int index, int64_t *out) {
    if (!rn_api_ready(L)) return false;
    if (!out) return rn_fail(L, RN_API, "missing integer destination");
    if (!rn_isinteger(L, index)) return require_type(L, index, "64-bit integer");
    *out = rn_tointeger(L, index);
    return true;
}

bool rn_checknumber(rn_State *L, int index, double *out) {
    if (!rn_api_ready(L)) return false;
    if (!out) return rn_fail(L, RN_API, "missing number destination");
    if (!rn_isnumber(L, index)) return require_type(L, index, "number");
    *out = rn_tonumber(L, index);
    return true;
}

bool rn_checkstring(rn_State *L, int index, const char **out, size_t *len) {
    if (!rn_api_ready(L)) return false;
    if (!out) return rn_fail(L, RN_API, "missing string destination");
    if (!rn_isstring(L, index)) return require_type(L, index, "string");
    *out = rn_tolstring(L, index, len);
    return true;
}
