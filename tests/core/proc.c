#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

int main(void)
{
    rn_State *L = rn_open();
    assert(L);
    /* The caller frame has exited. Only the API stack still owns the closure. */
    assert(rn_eval(L, "offset = 5; ->(n) { n + offset }") == RN_OK);
    const char *calls[] = {"call", "[]", "yield", "==="};
    for (size_t i = 0; i < sizeof calls / sizeof *calls; ++i) {
        rn_gc(L);
        assert(rn_pushvalue(L, 1) && rn_pushinteger(L, 37));
        assert(rn_callmethod(L, calls[i], 1) == RN_OK);
        assert(rn_tointeger(L, -1) == 42 && rn_pop(L, 1));
    }
    assert(rn_callmethod(L, "call", 0) == RN_ARGUMENT && rn_gettop(L) == 0);
    assert(rn_eval(L, "proc { |n| n }.call()") == RN_OK);
    assert(rn_isnil(L, -1) && rn_pop(L, 1));
    assert(rn_eval(L, "f = lambda { |x, y=1| x + y }; f.lambda? && f.arity == -2") == RN_OK);
    assert(rn_toboolean(L, -1) && rn_pop(L, 1));
    assert(rn_eval(L, "20.tap { |n| n + 1 }.then { |n| n * 2 }") == RN_OK);
    assert(rn_tointeger(L, -1) == 40);
    rn_close(L);
    return 0;
}
