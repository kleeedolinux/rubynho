#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static int reject(rn_State *L) {
    assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 7);
    assert(rn_pushstring(L, "discard on error"));
    return rn_error(L, "rejected 100% of input");
}

static int inner(rn_State *L) {
    assert(rn_gettop(L) == 1 && rn_type(L, -2) == RN_NONE);
    rn_gc(L);
    assert(rn_isstring(L, -1) && strcmp(rn_tostring(L, 1), "value") == 0);
    assert(rn_settop(L, 0));
    assert(rn_pushstring(L, "answer"));
    return 1;
}

static int outer(rn_State *L) {
    assert(rn_gettop(L) == 2 && rn_type(L, -3) == RN_NONE);
    assert(rn_tointeger(L, 1) == 7 && rn_isstring(L, -1));
    assert(rn_pushcfunction(L, reject) && rn_pushvalue(L, 1));
    assert(rn_pcall(L, 1) == RN_RUNTIME);
    assert(strstr(rn_lasterror(L), "rejected 100% of input"));
    rn_clearerror(L);
    assert(rn_gettop(L) == 2);
    assert(rn_eval(L, "42") == RN_OK);
    assert(rn_gettop(L) == 3 && rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_pushcfunction(L, inner) && rn_pushvalue(L, 2));
    assert(rn_pcall(L, 1) == RN_OK);
    assert(rn_gettop(L) == 3 && rn_tointeger(L, 1) == 7);
    assert(rn_isstring(L, 2) && strcmp(rn_tostring(L, 2), "value") == 0);
    return 1;
}

static int no_results(rn_State *L) {
    assert(rn_gettop(L) == 0 && rn_pushinteger(L, 3));
    return 0;
}

static int too_many(rn_State *L) {
    assert(rn_pushnil(L) && rn_pushnil(L));
    return 2;
}

static int missing(rn_State *L) {
    assert(rn_gettop(L) == 0);
    return 1;
}

static int unreported(rn_State *L) {
    assert(rn_status(L) == RN_OK);
    return -1;
}

static int identity(rn_State *L) {
    assert(rn_gettop(L) == 1);
    rn_gc(L);
    return 1;
}

static void ruby_callables(rn_State *L) {
    assert(rn_pushcfunction(L, identity) && rn_setglobal(L, "$fn"));
    assert(rn_loadstring(L, "21 * 2") == RN_OK && rn_setglobal(L, "$script"));
    rn_gc(L);
    assert(rn_eval(L, "$fn.call($script.call)") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_eval(L, "$fn[$script.yield]") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_eval(L, "$fn.yield($script[])") == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
}

static void borrowed_bytes(rn_State *L) {
    /* The receiver also supplies the method name. It changes during the call. */
    assert(rn_pushstring(L, "replace") && rn_pushvalue(L, -1));
    assert(rn_pushstring(L, "length"));
    assert(rn_callmethod(L, rn_tostring(L, -3), 1) == RN_OK);
    rn_gc(L);
    assert(rn_isstring(L, -2) && !strcmp(rn_tostring(L, -2), "length"));
    assert(rn_callmethod(L, rn_tostring(L, -2), 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 6 && rn_pop(L, 2));

    /* The source replaces its own backing storage and triggers GC. */
    assert(rn_pushstring(L, "") && rn_pushvalue(L, -1));
    assert(rn_setglobal(L, "$source"));
    assert(rn_eval(L, "$source.replace(\"$source.replace('done'); $fn.call(42)\")") == RN_OK);
    assert(rn_pop(L, 1));
    assert(rn_eval(L, rn_tostring(L, -1)) == RN_OK);
    assert(rn_tointeger(L, -1) == 42);
    assert(rn_isstring(L, -2) && !strcmp(rn_tostring(L, -2), "done"));
    assert(rn_pop(L, 2));
}

int main(void) {
    rn_State *L = rn_open();
    assert(L && rn_pushstring(L, "prefix"));
    ruby_callables(L);
    borrowed_bytes(L);
    assert(rn_register(L, "host_outer", outer));
    assert(rn_eval(L, "host_outer(7, 'value')") == RN_OK);
    rn_gc(L);
    assert(rn_gettop(L) == 2 && rn_isstring(L, -1));
    assert(strcmp(rn_tostring(L, -1), "answer") == 0 && rn_pop(L, 1));

    assert(rn_pushcfunction(L, reject) && rn_pushinteger(L, 7));
    assert(rn_pcall(L, 1) == RN_RUNTIME && rn_gettop(L) == 1);
    rn_clearerror(L);
    const rn_CFunction invalid[] = { too_many, missing, unreported };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        assert(rn_pushcfunction(L, invalid[i]));
        assert(rn_pcall(L, 0) == RN_API && rn_gettop(L) == 1);
        rn_clearerror(L);
    }
    assert(rn_pushcfunction(L, no_results) && rn_pcall(L, 0) == RN_OK);
    assert(rn_gettop(L) == 2 && rn_isnil(L, -1));
    assert(rn_isstring(L, 1) && strcmp(rn_tostring(L, 1), "prefix") == 0);
    rn_close(L);
    return 0;
}
