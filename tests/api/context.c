#include "rubynho.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <string.h>

static int record(rn_State *L) {
    int64_t *counter = rn_userdata(L);
    int64_t amount;
    if (!rn_checkinteger(L, 1, &amount)) return -1;
    *counter = amount;
    return 1;
}

static int exhaust(rn_State *L) {
    assert(rn_pushcfunction(L, record) && rn_pushinteger(L, 99));
    assert(!rn_settop(L, INT_MAX) && rn_status(L) == RN_LIMIT);
    rn_clearerror(L);
    assert(rn_pcall(L, 1) == RN_LIMIT);
    assert(rn_gettop(L) == 2);
    return 0;
}

static void check_types(rn_State *L) {
    double number = 0;
    int64_t integer = -1;
    const char *text = NULL;
    size_t len = 0;
    assert(rn_pushinteger(L, 12) && rn_checknumber(L, -1, &number) && number == 12);
    assert(rn_pushlstring(L, "A\0B", 3));
    assert(rn_checkstring(L, 2, &text, &len) && len == 3 && !memcmp(text, "A\0B", 3));
    assert(!rn_checkinteger(L, 2, &integer) && integer == -1 && rn_status(L) == RN_TYPE);
    rn_clearerror(L);
    assert(!rn_checknumber(L, 2, &number) && number == 12 && rn_status(L) == RN_TYPE);
    rn_clearerror(L);
    assert(!rn_checkstring(L, 1, &text, &len) && text && len == 3);
    rn_clearerror(L);
    assert(!rn_checkinteger(L, 1, NULL) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_settop(L, 0));
}

int main(void) {
    int64_t counter = 0;
    rn_Config config = rn_default_config();
    config.userdata = &counter;
    config.memory_limit = 512u * 1024u;
    rn_State *L = rn_newstate(&config);
    assert(L && rn_userdata(L) == &counter);
    check_types(L);
    assert(rn_register(L, "record", record));
    assert(rn_getglobal(L, "record") && rn_pushinteger(L, 42));
    assert(rn_pcall(L, 1) == RN_OK && counter == 42 && rn_pop(L, 1));
    assert(rn_pushnil(L) && rn_setglobal(L, "record"));
    assert(rn_getglobal(L, "record") && rn_isnil(L, -1) && rn_pop(L, 1));
    assert(rn_pushcfunction(L, record) && rn_pushinteger(L, 67));
    rn_interrupt(L, true);
    assert(rn_pcall(L, 1) == RN_LIMIT && rn_gettop(L) == 0 && counter == 42);
    assert(rn_loadstring(L, "1") == RN_LIMIT && rn_gettop(L) == 0);
    rn_interrupt(L, false);
    rn_clearerror(L);
    assert(rn_pushcfunction(L, exhaust) && rn_pcall(L, 0) == RN_LIMIT);
    assert(counter == 42 && rn_gettop(L) == 0);
    rn_clearerror(L);

    /* The host can read a field without allocating, even in a tight loop. */
    assert(rn_newhash(L) && rn_pushstring(L, "value") && rn_setfield(L, 1, "key"));
    rn_gc(L);
    rn_Stats before = rn_stats(L);
    for (int i = 0; i < 2000; ++i) {
        assert(rn_getfield(L, 1, "key") && rn_isstring(L, -1));
        assert(rn_getglobal(L, "record") && rn_isnil(L, -1) && rn_pop(L, 2));
    }
    assert(rn_stats(L).memory_used == before.memory_used);
    assert(rn_stats(L).collections == before.collections);

    /* A host that never enters the interpreter still reclaims temporary data. */
    for (int i = 0; i < 20000; ++i) {
        assert(rn_getfield(L, 1, "key") && rn_isstring(L, -1));
        assert(rn_pushstring(L, rn_tostring(L, -1)) && rn_pop(L, 2));
    }
    assert(rn_stats(L).collections > before.collections);
    rn_close(L);
    return 0;
}
