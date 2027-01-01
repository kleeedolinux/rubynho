#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <string.h>

static void check_prefix(rn_State *L, int top) {
    assert(rn_gettop(L) == top);
    assert(rn_isstring(L, 1) && strcmp(rn_tostring(L, 1), "prefix") == 0);
}

static void check_result(rn_State *L) {
    check_prefix(L, 2);
    assert(rn_status(L) == RN_OK);
    assert(rn_isinteger(L, -1) && rn_tointeger(L, -1) == 42);
    assert(rn_pop(L, 1));
}

static void load_and_eval(rn_State *L) {
    /* Only the explicit slice is source, even if the following byte is invalid. */
    char source[] = {'6', '*', '7', ')'};
    assert(rn_loadbuffer(L, source, 3, "slice.rb") == RN_OK);
    source[0] = '0';
    rn_gc(L);
    assert(rn_pcall(L, 0) == RN_OK);
    check_result(L);

    assert(rn_loadstring(L, "(") == RN_SYNTAX);
    assert(rn_status(L) == RN_SYNTAX && rn_lasterror(L)[0]);
    check_prefix(L, 1);
    assert(rn_evalbuffer(L, "42)", 2, "expr.rb") == RN_OK);
    check_result(L);

    const char binary[] = {'4', '2', '\0', '1'};
    assert(rn_evalbuffer(L, binary, sizeof binary, "nul.rb") == RN_SYNTAX);
    check_prefix(L, 1);
    assert(rn_loadstring(L, "1 / 0") == RN_OK);
    check_prefix(L, 2);
    assert(rn_pcall(L, 0) == RN_ZERO_DIVISION);
    assert(rn_status(L) == RN_ZERO_DIVISION && rn_lasterror(L)[0]);
    check_prefix(L, 1);
    assert(rn_eval(L, "40 + 2") == RN_OK);
    check_result(L);
}

static void protected_calls(rn_State *L) {
    const int invalid[] = {-1, INT_MIN, 2, INT_MAX};
    assert(rn_loadstring(L, "42") == RN_OK);
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        assert(rn_pcall(L, invalid[i]) == RN_API);
        check_prefix(L, 2);
        assert(rn_callmethod(L, "length", invalid[i]) == RN_API);
        check_prefix(L, 2);
    }
    assert(rn_pcall(L, 0) == RN_OK);
    check_result(L);

    assert(rn_eval(L, "[4, 42]") == RN_OK);
    assert(rn_pushinteger(L, 1));
    assert(rn_callmethod(L, "[]", 3) == RN_API);
    check_prefix(L, 3);
    assert(rn_callmethod(L, "[]", 1) == RN_OK);
    check_result(L);

    assert(rn_pushnil(L) && rn_pushinteger(L, 7));
    assert(rn_callmethod(L, "missing_method", 1) != RN_OK);
    check_prefix(L, 1);
    assert(rn_eval(L, "1 / 0") == RN_ZERO_DIVISION);
    check_prefix(L, 1);
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    assert(rn_pcall(L, 0) == RN_API && rn_gettop(L) == 0);
    rn_clearerror(L);
    assert(rn_pushstring(L, "prefix"));
    load_and_eval(L);
    protected_calls(L);
    rn_close(L);
    return 0;
}
