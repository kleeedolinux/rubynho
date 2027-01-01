#include "rubynho.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <limits.h>
#include <string.h>

static void sequence(rn_State *L, int n) {
    assert(rn_gettop(L) == n);
    for (int i = 1; i <= n; ++i) {
        assert(rn_absindex(L, i) == i && rn_absindex(L, i - n - 1) == i);
        assert(rn_isinteger(L, i) && rn_tointeger(L, i) == i);
    }
}

static void rotations(rn_State *L) {
    enum { N = 17 };
    for (int i = 1; i <= N; ++i) assert(rn_pushinteger(L, i));
    size_t memory = rn_stats(L).memory_used;
    for (int len = 1; len <= N; ++len) {
        int first = N - len + 1;
        for (int shift = -len; shift <= len; ++shift) {
            assert(rn_rotate(L, -len, shift));
            for (int i = 0; i < len; ++i)
                assert(rn_tointeger(L, first + i) == first + (i - shift + len) % len);
            assert(rn_rotate(L, first, -shift));
            sequence(L, N);
        }
        assert(rn_insert(L, first) && rn_tointeger(L, first) == N);
        assert(rn_remove(L, -len));
        sequence(L, N - 1);
        assert(rn_pushinteger(L, N));
    }
    assert(rn_stats(L).memory_used == memory);
    assert(rn_settop(L, 0));
}

static void invalid(rn_State *L) {
    assert(!rn_checkstack(NULL, 0) && !rn_absindex(NULL, -1));
    assert(!rn_copy(NULL, 1, 1) && !rn_rotate(NULL, 1, 0));
    assert(!rn_insert(NULL, -1) && !rn_remove(NULL, 1) && !rn_replace(NULL, -1));
    assert(!rn_replace(L, -1) && !rn_gettop(L) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_pushinteger(L, 1) && rn_pushinteger(L, 2));
    const int indices[] = {INT_MIN, -3, 0, 3, INT_MAX};
    for (size_t i = 0; i < sizeof indices / sizeof *indices; ++i) {
        int bad = indices[i];
        assert(!rn_absindex(L, bad) && rn_status(L) == RN_OK);
        assert(!rn_copy(L, bad, 1));
        rn_clearerror(L);
        assert(!rn_copy(L, -1, bad));
        rn_clearerror(L);
        assert(!rn_remove(L, bad));
        rn_clearerror(L);
        assert(!rn_replace(L, bad));
        rn_clearerror(L);
        assert(!rn_insert(L, bad));
        rn_clearerror(L);
        assert(!rn_rotate(L, bad, 0));
        rn_clearerror(L);
        if (bad) {
            assert(!rn_rotate(L, -2, bad) && rn_status(L) == RN_API);
            rn_clearerror(L);
        }
        sequence(L, 2);
    }
    assert(rn_error(L, "pending") == -1);
    assert(!rn_checkstack(L, 1) && rn_absindex(L, -1) == 2);
    assert(!rn_copy(L, 1, 2) && !rn_rotate(L, 1, 1) && !rn_insert(L, 1));
    assert(!rn_remove(L, 1) && !rn_replace(L, 1));
    assert(rn_status(L) == RN_RUNTIME && !strcmp(rn_lasterror(L), "pending"));
    sequence(L, 2);
    rn_clearerror(L);
    assert(rn_settop(L, 0));
}

static int capacity;

static int nested(rn_State *L) {
    assert(!rn_haskeywords(L) && rn_gettop(L) == 2 && !rn_absindex(L, -3));
    assert(!rn_checkstack(L, capacity - 2) && rn_status(L) == RN_OK);
    assert(!rn_remove(L, -3) && rn_status(L) == RN_API);
    rn_clearerror(L);
    assert(rn_insert(L, 1) && rn_replace(L, -2));
    assert(rn_gettop(L) == 1 && rn_tointeger(L, 1) == 42);
    return 1;
}

static int callback(rn_State *L) {
    assert(rn_haskeywords(L) && rn_gettop(L) == 2);
    assert(rn_insert(L, 1) && rn_getkeyword(L, 1, "answer"));
    assert(rn_remove(L, 1) && rn_rotate(L, 1, -1));
    assert(rn_pushcfunction(L, nested) && rn_insert(L, -3));
    assert(rn_pcall(L, 2) == RN_OK && rn_haskeywords(L));
    return 1;
}

static void frames(rn_State *L) {
    assert(!rn_checkstack(L, -1) && !rn_checkstack(L, INT_MIN) && !rn_checkstack(L, INT_MAX));
    assert(rn_checkstack(L, 0) && rn_status(L) == RN_OK);
    while (rn_checkstack(L, 1)) assert(rn_pushnil(L));
    capacity = rn_gettop(L);
    assert(capacity > 1 && rn_status(L) == RN_OK && rn_checkstack(L, 0));
    assert(rn_rotate(L, 1, capacity / 2) && rn_insert(L, 1));
    assert(rn_copy(L, 1, -1) && rn_replace(L, -1) && rn_checkstack(L, 1));
    assert(!rn_checkstack(L, 2) && rn_settop(L, 0));
    assert(rn_checkstack(L, capacity) && rn_pushstring(L, "prefix"));
    assert(rn_pushcfunction(L, callback) && rn_pushinteger(L, 123));
    assert(rn_newhash(L) && rn_pushinteger(L, 42) && rn_setkeyword(L, -2, "answer"));
    assert(rn_pcallkw(L, 2) == RN_OK && rn_gettop(L) == 2);
    assert(!strcmp(rn_tostring(L, 1), "prefix") && rn_tointeger(L, 2) == 42);
    assert(rn_settop(L, 0));
}

static int finalized;

static void finalize(void *payload, size_t size) {
    assert(size == sizeof(rn_State *));
    rn_State *L = *(rn_State **)payload;
    assert(!rn_checkstack(L, 0) && !rn_absindex(L, -1));
    assert(!rn_rotate(L, 1, 0) && !rn_insert(L, 1) && !rn_remove(L, 1));
    assert(!rn_copy(L, 1, 1) && !rn_replace(L, 1));
    ++finalized;
}

static void roots(rn_State *L) {
    static const rn_UserType type = {"Test", finalize};
    assert(rn_pushnil(L));
    rn_State **slot = rn_newuserdata(L, sizeof *slot, &type);
    assert(slot);
    *slot = L;
    rn_gc(L);
    assert(!rn_gcstep(L, 1));
    assert(rn_copy(L, -1, 1) && rn_remove(L, -1));
    assert(rn_pushnil(L) && rn_insert(L, 1) && rn_replace(L, -2));
    rn_gc(L);
    assert(!finalized && rn_touserdata(L, 1, &type) == slot);
    assert(rn_pushinteger(L, 7) && rn_replace(L, 1));
    rn_gc(L);
    assert(finalized == 1 && rn_gettop(L) == 1 && rn_tointeger(L, 1) == 7);
}

int main(void) {
    rn_State *L = rn_open();
    assert(L);
    rotations(L);
    invalid(L);
    frames(L);
    roots(L);
    assert(rn_status(L) == RN_OK);
    rn_close(L);
    return 0;
}
