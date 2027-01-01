#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <string.h>

static void stack_indices(rn_State *L) {
    assert(rn_gettop(L) == 0 && rn_pop(L, 0));
    assert(rn_pushinteger(L, 42) && rn_pushnil(L));
    assert(rn_pushvalue(L, -2) && rn_tointeger(L, 3) == 42);
    assert(rn_settop(L, -1) && rn_gettop(L) == 3);
    assert(rn_settop(L, -2) && rn_gettop(L) == 2);
    assert(rn_settop(L, 4) && rn_isnil(L, 3) && rn_isnil(L, -1));
    assert(rn_pop(L, 3) && rn_gettop(L) == 1);

    const int invalid[] = {0, 2, -2, INT_MIN, INT_MAX};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        int index = invalid[i];
        assert(rn_type(L, index) == RN_NONE && !rn_isnil(L, index));
        assert(!rn_toboolean(L, index) && !rn_tostring(L, index));
        assert(rn_status(L) == RN_OK);
        assert(!rn_pushvalue(L, index) && rn_status(L) == RN_API);
        rn_clearerror(L);
    }
    assert(!rn_settop(L, INT_MIN) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_settop(L, INT_MAX) && rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    assert(!rn_pop(L, -1) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_pop(L, INT_MAX) && rn_status(L) == RN_API);
    assert(rn_gettop(L) == 1 && rn_tointeger(L, -1) == 42);
    assert(rn_pop(L, 1));
    rn_clearerror(L);
}

static void conversions(rn_State *L) {
    assert(strcmp(rn_typename(RN_NONE), "none") == 0);
    assert(strcmp(rn_typename((rn_Type)INT_MAX), "none") == 0);
    assert(rn_pushnil(L) && !rn_toboolean(L, -1));
    assert(rn_pushboolean(L, false) && !rn_toboolean(L, -1));
    assert(rn_pushboolean(L, true) && rn_toboolean(L, -1));
    assert(rn_pushinteger(L, 0) && rn_toboolean(L, -1));
    assert(rn_pushinteger(L, INT64_MAX) && rn_tointeger(L, -1) == INT64_MAX);
    assert(rn_isnumber(L, -1) && rn_isinteger(L, -1));
    assert(strcmp(rn_typename(rn_type(L, -1)), "integer") == 0);
    assert(rn_pushnumber(L, -2.75) && rn_tointeger(L, -1) == -2);
    assert(!rn_isinteger(L, -1) && rn_tonumber(L, -1) == -2.75);
    assert(rn_pushnumber(L, -0x1p63) && rn_tointeger(L, -1) == INT64_MIN);
    const double out_of_range[] = {0x1p63, -0x1.0000000000001p63, NAN, INFINITY};
    for (size_t i = 0; i < sizeof out_of_range / sizeof *out_of_range; ++i) {
        assert(rn_pushnumber(L, out_of_range[i]));
        assert(rn_tointeger(L, -1) == 0);
    }
    assert(rn_pushstring(L, "23") && !rn_isnumber(L, -1));
    assert(rn_tonumber(L, -1) == 0 && rn_tointeger(L, -1) == 0);
    assert(rn_settop(L, 0));
}

static void stack_limit(rn_State *L) {
    int count = 0;
    while (rn_pushnil(L)) {
        assert(count < INT_MAX);
        ++count;
        assert(rn_gettop(L) == count);
    }
    assert(rn_status(L) == RN_LIMIT && rn_gettop(L) == count);
    rn_clearerror(L);
    assert(!rn_pushstring(L, "full") && rn_status(L) == RN_LIMIT);
    assert(rn_pop(L, 1));
    rn_clearerror(L);
    assert(rn_pushinteger(L, 7) && rn_tointeger(L, -1) == 7);
    assert(rn_settop(L, 0));
}

static void strings(rn_State *L) {
    char bytes[] = {'x', '\0', 'y'};
    assert(rn_pushlstring(L, bytes, sizeof bytes));
    bytes[0] = 'z';
    assert(rn_pushvalue(L, 1) && rn_isstring(L, -1));
    rn_gc(L);
    size_t len = 0;
    const char *value = rn_tolstring(L, -1, &len);
    assert(value && len == 3 && memcmp(value, "x\0y", len) == 0);
    assert(rn_pushstring(L, NULL) && rn_isnil(L, -1));
    assert(!rn_tolstring(L, -1, &len) && len == 0);
    assert(rn_pushlstring(L, NULL, 0) && rn_toboolean(L, -1));
    assert(strcmp(rn_tostring(L, -1), "") == 0);
    assert(!rn_pushlstring(L, NULL, 1) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_pushcfunction(L, NULL) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_gettop(L) == 4 && rn_settop(L, 0));
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    stack_indices(L);
    conversions(L);
    strings(L);
    stack_limit(L);
    assert(rn_status(L) == RN_OK);
    rn_close(L);
    return 0;
}
