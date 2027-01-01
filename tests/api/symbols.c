#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>

static void reuse_and_redefine(rn_State *L)
{
    char name[] = "tick";
    assert(rn_pushsymbol(L, name) && rn_type(L, 1) == RN_SYMBOL);
    name[0] = 'x';
    assert(rn_eval(L, "class Game; def tick(n) = n + 1; end; Game.new") == RN_OK);
    rn_gc(L);
    rn_Stats before = rn_stats(L);
    for (int i = 0; i < 4096; ++i) {
        assert(rn_pushvalue(L, 2) && rn_pushinteger(L, i));
        assert(rn_callmethodat(L, i % 2 ? 1 : -4, 1) == RN_OK);
        assert(rn_gettop(L) == 3 && rn_tointeger(L, -1) == i + 1 && rn_pop(L, 1));
    }
    rn_Stats after = rn_stats(L);
    assert(after.memory_used == before.memory_used);
    assert(after.peak_memory == before.peak_memory);
    assert(after.collections == before.collections);

    assert(rn_eval(L, "class Game; def tick(n) = n * 2; end") == RN_OK);
    assert(rn_pop(L, 1) && rn_pushvalue(L, 2) && rn_pushinteger(L, 21));
    assert(rn_callmethodat(L, 1, 1) == RN_OK && rn_tointeger(L, -1) == 42);
    assert(rn_pop(L, 1) && rn_pushvalue(L, 2));
    assert(rn_callmethodat(L, 1, 0) == RN_ARGUMENT && rn_gettop(L) == 2);
    rn_clearerror(L);
    rn_Ref ref = rn_ref(L, 1);
    assert(ref != RN_NOREF && rn_settop(L, 0));
    rn_gc(L);
    assert(rn_getref(L, ref) && rn_unref(L, ref));
    assert(rn_eval(L, "Game.new") == RN_OK && rn_pushinteger(L, 7));
    assert(rn_callmethodat(L, -3, 1) == RN_OK && rn_tointeger(L, -1) == 14);
    assert(rn_settop(L, 0));
}

static int nested(rn_State *L)
{
    assert(rn_gettop(L) == 1 && rn_haskeywords(L));
    assert(rn_getkeyword(L, 1, "value") && rn_tointeger(L, -1) == 42);
    assert(rn_settop(L, 0));
    rn_gc(L);
    assert(rn_pushsymbol(L, "length") && rn_pushstring(L, "abc"));
    assert(rn_callmethodat(L, 1, 0) == RN_OK && rn_tointeger(L, -1) == 3);
    assert(rn_haskeywords(L));
    return 1;
}

static void keywords(rn_State *L)
{
    assert(rn_register(L, "nested", nested));
    assert(rn_eval(L, ":nested") == RN_OK);
    assert(rn_pushnil(L) && rn_newhash(L));
    assert(rn_pushinteger(L, 42) && rn_setkeyword(L, -2, "value"));
    assert(rn_callmethodatkw(L, -3, 1) == RN_OK && rn_tointeger(L, -1) == 3);
    assert(rn_type(L, 1) == RN_SYMBOL && !rn_haskeywords(L));
    assert(rn_settop(L, 0));

    assert(rn_pushsymbol(L, "scale"));
    assert(rn_eval(L, "class Unit; def scale(n, by: 2) = n * by; end; Unit.new") == RN_OK);
    assert(rn_pushvalue(L, 2) && rn_pushinteger(L, 6) && rn_newhash(L));
    assert(rn_pushinteger(L, 7) && rn_setkeyword(L, -2, "by"));
    assert(rn_callmethodatkw(L, 1, 2) == RN_OK && rn_tointeger(L, -1) == 42);
    assert(rn_pop(L, 1) && rn_pushinteger(L, 6) && rn_newhash(L));
    assert(rn_callmethodatkw(L, -4, 2) == RN_OK && rn_tointeger(L, -1) == 12);
    assert(rn_settop(L, 0));
}

static void invalid_and_interrupted(rn_State *L)
{
    assert(!rn_pushsymbol(NULL, "name") && rn_callmethodat(NULL, 1, 0) == RN_API);
    assert(!rn_pushsymbol(L, NULL) && rn_status(L) == RN_API && rn_gettop(L) == 0);
    rn_clearerror(L);
    assert(rn_pushsymbol(L, "") && rn_pushstring(L, "[]") && rn_pushsymbol(L, "[]"));
    assert(rn_eval(L, "[42]") == RN_OK && rn_pushinteger(L, 0));
    const int invalid[] = { INT_MIN, -6, -2, -1, 0, 1, 4, 5, 6, INT_MAX };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        assert(rn_callmethodat(L, invalid[i], 1) == RN_API && rn_gettop(L) == 5);
    }
    assert(rn_callmethodat(L, 2, 1) == RN_TYPE && rn_gettop(L) == 5);
    assert(rn_callmethodat(L, 3, INT_MIN) == RN_API && rn_gettop(L) == 5);
    assert(rn_callmethodat(L, 3, INT_MAX) == RN_API && rn_gettop(L) == 5);
    assert(rn_callmethodatkw(L, 3, 0) == RN_API && rn_gettop(L) == 5);
    assert(rn_callmethodat(L, 3, 1) == RN_OK && rn_tointeger(L, -1) == 42);
    assert(rn_pushnil(L) && rn_callmethodatkw(L, 3, 1) == RN_TYPE && rn_gettop(L) == 3);
    rn_clearerror(L);
    assert(rn_pushnil(L));
    rn_interrupt(L, true);
    assert(rn_callmethodat(L, 3, 0) == RN_LIMIT && rn_gettop(L) == 3);
    rn_interrupt(L, false);
    rn_clearerror(L);
    assert(rn_settop(L, 0));
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    reuse_and_redefine(L);
    keywords(L);
    invalid_and_interrupted(L);
    rn_close(L);
}
