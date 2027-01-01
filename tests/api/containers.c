#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static void arrays(rn_State *L) {
    assert(rn_newarray(L) && rn_type(L, 1) == RN_ARRAY && rn_len(L, 1) == 0);
    assert(rn_pushinteger(L, 40) && rn_seti(L, -2, 0));
    assert(rn_pushinteger(L, 1) && rn_seti(L, 1, 2));
    assert(rn_gettop(L) == 1 && rn_len(L, -1) == 3);
    assert(rn_pushinteger(L, 2) && rn_seti(L, -2, -1));
    assert(rn_geti(L, -1, -1) && rn_tointeger(L, -1) == 2);
    assert(rn_geti(L, 1, 1) && rn_isnil(L, -1));
    assert(rn_geti(L, 1, INT64_MIN) && rn_isnil(L, -1));
    assert(rn_geti(L, 1, INT64_MAX) && rn_isnil(L, -1));
    assert(rn_settop(L, 1));
    assert(rn_setglobal(L, "scores") && rn_gettop(L) == 0);
}

static int probe(rn_State *L) {
    (void)L;
    return 0;
}

static void globals(rn_State *L) {
    rn_gc(L);
    assert(rn_getglobal(L, "$scores") && rn_len(L, -1) == 3);
    assert(rn_geti(L, -1, -1) && rn_setglobal(L, "Bonus"));
    assert(rn_pop(L, 1));
    assert(rn_eval(L, "$total = $scores[0] + Bonus") == RN_OK);
    assert(rn_gettop(L) == 1 && rn_tointeger(L, -1) == 42);
    assert(rn_getglobal(L, "total") && rn_tointeger(L, -1) == 42);
    assert(rn_getglobal(L, "Bonus") && rn_tointeger(L, -1) == 2);
    assert(rn_getglobal(L, "$missing") && rn_isnil(L, -1));

    /* Straddle the small stack buffer used for implicit dollar prefixes. */
    char key[131];
    for (size_t n = 126; n < sizeof key; ++n) {
        memset(key, 'a', n);
        key[n] = '\0';
        assert(rn_pushinteger(L, (int64_t)n) && rn_setglobal(L, key));
        assert(rn_getglobal(L, key) && rn_tointeger(L, -1) == (int64_t)n);
        assert(rn_pop(L, 1));
    }

    /* An explicit nil shadows a registered method for unprefixed lookup. */
    assert(rn_register(L, "probe", probe));
    assert(rn_getglobal(L, "probe") && rn_type(L, -1) == RN_NATIVE);
    assert(rn_getglobal(L, "$probe") && rn_isnil(L, -1));
    assert(rn_setglobal(L, "$probe"));
    assert(rn_getglobal(L, "probe") && rn_isnil(L, -1));
    assert(rn_settop(L, 0));
}

static void hashes(rn_State *L) {
    rn_gc(L);
    size_t baseline = rn_stats(L).memory_used;
    assert(rn_newhash(L) && rn_type(L, -1) == RN_HASH);
    assert(rn_pushinteger(L, 7) && rn_seti(L, -2, -1));
    assert(rn_pushstring(L, "abc") && rn_setfield(L, 1, "-1"));
    assert(rn_pushvalue(L, 1) && rn_setfield(L, -2, "self"));
    assert(rn_pushinteger(L, 9) && rn_seti(L, 1, -1));
    assert(rn_gettop(L) == 1 && rn_len(L, 1) == 3);
    rn_gc(L);
    assert(rn_getfield(L, -1, "self") && rn_len(L, -1) == 3);
    assert(rn_geti(L, -1, -1) && rn_tointeger(L, -1) == 9);
    assert(rn_getfield(L, 1, "-1") && rn_isstring(L, -1));
    assert(rn_len(L, -1) == 3 && strcmp(rn_tostring(L, -1), "abc") == 0);
    assert(rn_getfield(L, 1, "missing") && rn_isnil(L, -1));
    assert(rn_geti(L, 1, 0) && rn_isnil(L, -1));
    assert(rn_len(L, 1) == 3 && rn_settop(L, 0));
    rn_gc(L);
    assert(rn_stats(L).memory_used == baseline);
}

static void errors(rn_State *L) {
    assert(!rn_setglobal(L, "empty") && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_newarray(L) && rn_pushinteger(L, 17));
    assert(!rn_setfield(L, -2, "key") && rn_status(L) == RN_TYPE);
    rn_clearerror(L);
    assert(!rn_seti(L, 0, 0) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(!rn_seti(L, 1, INT64_MAX) && rn_status(L) == RN_RANGE);
    rn_clearerror(L);
    assert(!rn_seti(L, 1, INT64_MIN) && rn_status(L) == RN_RANGE);
    rn_clearerror(L);
    assert(!rn_setglobal(L, NULL) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_gettop(L) == 2 && rn_tointeger(L, -1) == 17);
    assert(rn_len(L, 1) == 0 && rn_settop(L, 0));
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    arrays(L);
    globals(L);
    hashes(L);
    errors(L);
    assert(rn_status(L) == RN_OK);
    rn_close(L);
    return 0;
}
