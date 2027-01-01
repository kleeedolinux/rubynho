#include "internal.h"
#include <assert.h>

static int destroyed;
static void finalize(void *p, size_t size) {
    assert(size == sizeof(int64_t) && *(int64_t *)p == 42);
    ++destroyed;
}
static const rn_UserType point = {"Point", NULL};
static const rn_UserType other = {"Point", NULL};
static const rn_UserType transient = {"Transient", finalize};

static int plus(rn_State *L) {
    int64_t n;
    void *p;
    if (rn_gettop(L) != 2) return rn_error(L, "expected one argument");
    if (!rn_checkpayload(L, 1, &point, sizeof(int64_t), &p)) return -1;
    if (!rn_checkinteger(L, 2, &n)) return -1;
    assert(*(int64_t *)p == 40 && n == 2);
    return rn_pushinteger(L, 42) ? 1 : -1;
}

static int alternate(rn_State *L) {
    return rn_pushinteger(L, 9) ? 1 : -1;
}

static int remove_self(rn_State *L) {
    void *p;
    assert(rn_gettop(L) == 1);
    assert(rn_checkpayload(L, 1, &transient, sizeof(int64_t), &p));
    assert(rn_setusermethod(L, &transient, "finish", NULL));
    assert(rn_settop(L, 0));
    rn_gc(L);
    assert(!destroyed && *(int64_t *)p == 42);
    return rn_pushinteger(L, *(int64_t *)p) ? 1 : -1;
}

static int bad_result(rn_State *L) {
    assert(rn_settop(L, 0));
    return 1;
}

static int check_kwargs(rn_State *L) {
    assert(rn_haskeywords(L) && rn_gettop(L) == 2);
    assert(rn_getkeyword(L, 2, "delta") && rn_tointeger(L, -1) == 2);
    assert(rn_pushvalue(L, 1) && rn_pushvalue(L, 3));
    assert(rn_callmethod(L, "plus", 1) == RN_OK);
    assert(rn_haskeywords(L) && rn_gettop(L) == 4);
    return 1;
}

static void add_global(rn_State *L, const rn_UserType *type) {
    int64_t *p = rn_newuserdata(L, sizeof *p, type);
    assert(p);
    *p = 40;
    assert(rn_setglobal(L, "p"));
}

static void eval_int(rn_State *L, const char *code, int64_t expected) {
    int height = rn_gettop(L);
    assert(rn_eval(L, code) == RN_OK);
    assert(rn_gettop(L) == height + 1 && rn_isinteger(L, -1));
    assert(rn_tointeger(L, -1) == expected && rn_pop(L, 1));
}

static void binding(void) {
    rn_State *a = rn_open(), *b = rn_open();
    assert(a && b);
    add_global(a, &point);
    add_global(b, &point);
    char name[] = "plus";
    assert(rn_setusermethod(a, &point, name, plus));
    name[0] = 'X';
    assert(rn_setusermethod(a, &point, "keyword", check_kwargs));
    eval_int(a, "$p.plus(2)", 42);
    eval_int(a, "$p.send(:plus, 2)", 42);
    eval_int(a, "$p.public_send('plus', 2)", 42);
    eval_int(a, "$p.keyword(delta: 2)", 42);
    assert(!rn_haskeywords(a));
    eval_int(a, "$p.respond_to?(:plus) ? 1 : 0", 1);
    eval_int(b, "$p.respond_to?(:plus) ? 1 : 0", 0);
    assert(rn_eval(b, "$p.plus(2)") == RN_NAME);
    assert(rn_eval(a, "plus(2)") == RN_NAME);
    assert(rn_eval(a, "$p.plus") == RN_RUNTIME);
    assert(rn_eval(a, "$p.plus('2')") == RN_TYPE);
    rn_clearerror(a);
    assert(rn_pushsymbol(a, "keyword") && rn_getglobal(a, "p"));
    assert(rn_newhash(a) && rn_pushinteger(a, 2) && rn_setkeyword(a, -2, "delta"));
    assert(rn_callmethodatkw(a, 1, 1) == RN_OK && rn_tointeger(a, -1) == 42);
    assert(rn_settop(a, 0));
    assert(rn_setusermethod(a, &other, "plus", alternate));
    add_global(a, &other);
    eval_int(a, "$p.plus(2)", 9);
    add_global(a, &point);
    eval_int(a, "$p.plus(2)", 42);
    assert(rn_register(a, "plus", alternate));
    eval_int(a, "$p.plus(2)", 42);
    assert(rn_setusermethod(a, &point, "plus", NULL));
    eval_int(a, "$p.plus(2)", 9);
    assert(rn_setusermethod(a, &point, "plus", plus));
    eval_int(a, "class Userdata; def plus(x); 7; end; end; $p.plus(2)", 7);
    rn_close(a);
    rn_close(b);
}

static void lifetime(void) {
    rn_State *L = rn_open();
    assert(L && rn_setusermethod(L, &transient, "finish", remove_self));
    int64_t *p = rn_newuserdata(L, sizeof *p, &transient);
    assert(p);
    *p = 42;
    assert(rn_callmethod(L, "finish", 0) == RN_OK && rn_tointeger(L, 1) == 42);
    assert(!destroyed);
    rn_gc(L);
    assert(destroyed == 1);
    assert(rn_setusermethod(L, &point, "bad", bad_result));
    assert(rn_newuserdata(L, 0, &point));
    void *out = L;
    assert(!rn_checkpayload(L, -1, &point, 1, &out) && out == L);
    assert(rn_status(L) == RN_TYPE);
    rn_clearerror(L);
    assert(rn_checkpayload(L, -1, &point, 0, &out) && out);
    assert(rn_callmethod(L, "bad", 0) == RN_API && rn_gettop(L) == 1);
    rn_close(L);
    assert(destroyed == 1);
}

static void limits(void) {
    rn_State *L = rn_open();
    assert(L && !rn_setusermethod(L, NULL, "x", plus));
    rn_clearerror(L);
    assert(!rn_setusermethod(L, &point, "", plus));
    rn_clearerror(L);
    assert(rn_setusermethod(L, &point, "x", NULL));
    size_t idle = rn_stats(L).memory_used;
    assert(rn_setusermethod(L, &point, "x", plus));
    size_t bytes = rn_stats(L).memory_used - idle;
    assert(bytes && rn_setusermethod(L, &point, "x", alternate));
    assert(rn_stats(L).memory_used == idle + bytes);
    assert(rn_setusermethod(L, &point, "x", NULL));
    assert(rn_stats(L).memory_used == idle);
    size_t limit = L->config.memory_limit;
    L->config.memory_limit = idle + bytes - 1;
    assert(!rn_setusermethod(L, &point, "x", plus) && rn_status(L) == RN_MEMORY);
    assert(rn_stats(L).memory_used == idle && !L->user_methods);
    L->config.memory_limit = limit;
    rn_clearerror(L);
    assert(rn_setusermethod(L, &point, "x", alternate));
    assert(rn_pushsymbol(L, "x") && rn_settop(L, RN_STACK_MAX - 2));
    assert(rn_newuserdata(L, 1, &point));
    assert(rn_callmethodat(L, 1, 0) == RN_LIMIT && rn_gettop(L) == RN_STACK_MAX - 2);
    rn_clearerror(L);
    assert(rn_settop(L, 1));
    rn_UserType types[16] = {{0}};
    for (unsigned i = 0; i < 16; ++i) assert(rn_setusermethod(L, &types[i], "x", alternate));
    L->config.instruction_limit = 7;
    assert(rn_newuserdata(L, 1, &point));
    assert(rn_callmethodat(L, 1, 0) == RN_LIMIT);
    L->config.instruction_limit = 16;
    rn_clearerror(L);
    assert(rn_newuserdata(L, 1, &point));
    assert(rn_callmethodat(L, 1, 0) == RN_OK && rn_tointeger(L, -1) == 9);
    rn_close(L);
}

int main(void) {
    binding();
    lifetime();
    limits();
    return 0;
}
