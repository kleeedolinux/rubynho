#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static int remember(rn_State *L) {
    rn_Ref *saved = rn_userdata(L);
    *saved = rn_ref(L, 1);
    return *saved == RN_NOREF ? -1 : 0;
}

int main(void) {
    rn_Ref saved = RN_NOREF;
    rn_Config cfg = rn_default_config();
    cfg.userdata = &saved;
    rn_State *L = rn_newstate(&cfg);
    assert(L);
    assert(rn_ref(L, -1) == RN_NOREF && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_register(L, "remember", remember));
    assert(rn_eval(L, "remember(['keep', 42])") == RN_OK);
    assert(saved != RN_NOREF && rn_pop(L, 1));
    rn_gc(L);
    assert(rn_getref(L, saved) && rn_geti(L, 1, 0));
    assert(rn_isstring(L, 2) && !strcmp(rn_tostring(L, 2), "keep"));
    assert(rn_pop(L, 2) && rn_unref(L, saved));
    assert(!rn_getref(L, saved) && rn_status(L) == RN_API && rn_gettop(L) == 0);
    rn_clearerror(L);
    assert(!rn_unref(L, saved) && rn_status(L) == RN_API);
    rn_clearerror(L);

    /* Nil is a valid value. The reference itself survives frame teardown. */
    assert(rn_pushnil(L));
    rn_Ref nil = rn_ref(L, 1);
    assert(nil != RN_NOREF && nil != saved && rn_gettop(L) == 1);
    assert(rn_loadstring(L, "6 * 7") == RN_OK);
    rn_Ref script = rn_ref(L, -1);
    assert(script != RN_NOREF && rn_settop(L, 0));
    rn_gc(L);
    assert(rn_getref(L, nil) && rn_isnil(L, -1) && rn_pop(L, 1));
    assert(rn_unref(L, nil));
    assert(rn_getref(L, script) && rn_pcall(L, 0) == RN_OK);
    assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    assert(rn_unref(L, script));

    /* Cross the small-table boundary and remove entries out of order. */
    enum { COUNT = 64 };
    rn_Ref refs[COUNT];
    for (int round = 0; round < 100; ++round) {
        for (int i = 0; i < COUNT; ++i) {
            assert(rn_pushinteger(L, i));
            refs[i] = rn_ref(L, -1);
            assert(refs[i] != RN_NOREF && rn_pop(L, 1));
        }
        for (int i = 0; i < COUNT; ++i) {
            int j = (i * 13) % COUNT;
            assert(rn_getref(L, refs[j]) && rn_tointeger(L, -1) == j);
            assert(rn_pop(L, 1) && rn_unref(L, refs[j]));
        }
    }
    assert(rn_gettop(L) == 0);
    rn_close(L);
    return 0;
}
