#include "rubynho.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>

static void options(rn_State *L)
{
    assert(rn_newhash(L));
    assert(rn_pushinteger(L, 7) && rn_setkeyword(L, -2, "scale"));
}

static int positional(rn_State *L)
{
    assert(!rn_haskeywords(L));
    assert(rn_gettop(L) == 1 && rn_type(L, 1) == RN_HASH);
    return 0;
}

static int nested(rn_State *L)
{
    assert(rn_haskeywords(L) && rn_gettop(L) == 1);
    assert(rn_pushcfunction(L, positional) && rn_pushvalue(L, 1));
    assert(rn_pcall(L, 1) == RN_OK && rn_isnil(L, -1));
    rn_gc(L);
    assert(rn_haskeywords(L));
    assert(rn_getkeyword(L, 1, "scale"));
    return 1;
}

static void consume(rn_State *L, int64_t answer)
{
    assert(rn_gettop(L) == 2 && rn_isinteger(L, -1));
    assert(rn_tointeger(L, -1) == answer);
    assert(rn_pop(L, 1) && rn_tointeger(L, 1) == 1234);
}

int main(void)
{
    rn_State *L = rn_open();
    assert(L && !rn_haskeywords(L) && !rn_haskeywords(NULL));
    assert(rn_pushinteger(L, 1234));
    assert(rn_eval(L, "->(n, scale:) { n * scale }") == RN_OK);
    assert(rn_pushinteger(L, 6));
    options(L);
    assert(rn_pcallkw(L, 2) == RN_OK);
    consume(L, 42);

    assert(rn_eval(L, "class Host; def scale(n, scale: 3); n*scale; end; end; Host.new") == RN_OK);
    assert(rn_pushvalue(L, -1) && rn_pushinteger(L, 6));
    options(L);
    assert(rn_callmethod(L, "scale", 2) == RN_ARGUMENT);
    assert(rn_gettop(L) == 2);
    rn_clearerror(L);
    assert(rn_pushvalue(L, -1) && rn_pushinteger(L, 6));
    options(L);
    assert(rn_callmethodkw(L, "scale", 2) == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_pushinteger(L, 6) && rn_newhash(L));
    assert(rn_callmethodkw(L, "scale", 2) == RN_OK);
    consume(L, 18);

    assert(rn_register(L, "nested", nested));
    assert(rn_eval(L, "nested(scale: 7)") == RN_OK);
    consume(L, 7);
    assert(!rn_haskeywords(L));
    assert(rn_pushcfunction(L, nested));
    options(L);
    assert(rn_pushinteger(L, 99) && rn_setfield(L, -2, "scale"));
    assert(rn_len(L, -1) == 2);
    assert(rn_getfield(L, -1, "scale") && rn_tointeger(L, -1) == 99 && rn_pop(L, 1));
    assert(rn_pcallkw(L, 1) == RN_OK);
    consume(L, 7);

    assert(rn_pushcfunction(L, positional));
    assert(rn_pcallkw(L, INT_MIN) == RN_API && rn_gettop(L) == 2);
    assert(rn_pcallkw(L, 0) == RN_API && rn_gettop(L) == 2);
    assert(rn_pcallkw(L, INT_MAX) == RN_API && rn_gettop(L) == 2);
    rn_clearerror(L);
    assert(rn_pushnil(L) && rn_pcallkw(L, 1) == RN_TYPE);
    assert(rn_gettop(L) == 1 && !rn_haskeywords(L));
    assert(rn_eval(L, "40 + 2") == RN_OK);
    consume(L, 42);
    rn_close(L);
}
